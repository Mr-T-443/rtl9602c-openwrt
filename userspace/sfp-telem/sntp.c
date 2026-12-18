/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _GNU_SOURCE
#include "telem.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#ifdef HAVE_ADJTIMEX
#include <sys/timex.h>
#endif
#include <time.h>
#include <unistd.h>

#define NTP_EPOCH_DELTA     2208988800ULL
#define SNTP_RETRY_INIT_MS  10000ULL
#define SNTP_POLL_OK_MS     900000ULL
#define SNTP_POLL_VERIFY_MS 5000ULL
#define SNTP_TIMEOUT_MS     3000ULL
#define EPOCH_MIN_S         1700000000LL
#define EPOCH_MAX_S         4102444800LL

static uint32_t read_be32(const uint8_t *p)
{
	return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
	       ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static void write_be32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)(v >> 24);
	p[1] = (uint8_t)(v >> 16);
	p[2] = (uint8_t)(v >> 8);
	p[3] = (uint8_t)v;
}

static int64_t ntp_to_unix_ms(uint32_t sec, uint32_t frac)
{
	int64_t usec_s = (int64_t)sec - (int64_t)NTP_EPOCH_DELTA;
	int64_t ms_frac = (int64_t)(((uint64_t)frac * 1000ULL) >> 32);

	return usec_s * 1000LL + ms_frac;
}

static int64_t wall_now_ms(void)
{
	struct timeval tv;

	if (gettimeofday(&tv, NULL) != 0)
		return 0;
	return (int64_t)tv.tv_sec * 1000LL + (int64_t)(tv.tv_usec / 1000L);
}

static void set_nonblock_cloexec(int fd)
{
	int fl = fcntl(fd, F_GETFL, 0);

	if (fl >= 0)
		(void)fcntl(fd, F_SETFL, fl | O_NONBLOCK);
	(void)fcntl(fd, F_SETFD, FD_CLOEXEC);
}

void sntp_init(struct sntp_client *c, const char *server_ip, uint16_t port,
	       bool enabled, bool allow_setclock)
{
	struct in_addr addr;

	memset(c, 0, sizeof(*c));
	c->fd = -1;
	c->port = port ? port : 123U;
	c->allow_setclock = allow_setclock;
	copy_trimmed(c->clk.src, sizeof(c->clk.src), "none");
	if (!enabled || !server_ip || !server_ip[0] || strcmp(server_ip, "none") == 0)
		return;
	if (inet_pton(AF_INET, server_ip, &addr) != 1)
		return;
	c->fd = socket(AF_INET, SOCK_DGRAM, 0);
	if (c->fd < 0)
		return;
	set_nonblock_cloexec(c->fd);
	c->server_ip_be = addr.s_addr;
	c->enabled = true;
	c->next_tx_ms = mono_now_ms() + 1000ULL;
}

void sntp_close(struct sntp_client *c)
{
	if (c->fd >= 0) {
		close(c->fd);
		c->fd = -1;
	}
}

void sntp_trigger_now(struct sntp_client *c, uint64_t now_ms)
{
	if (!c->enabled || c->fd < 0)
		return;
	c->waiting = false;
	c->next_tx_ms = now_ms;
}

static void sntp_send(struct sntp_client *c, uint64_t now_ms)
{
	uint8_t pkt[48];
	struct sockaddr_in dst;
	struct timeval tv;
	ssize_t n;

	memset(pkt, 0, sizeof(pkt));
	pkt[0] = 0x23;
	gettimeofday(&tv, NULL);
	c->orig_sec = (uint32_t)((uint64_t)tv.tv_sec + NTP_EPOCH_DELTA);
	c->orig_frac = (uint32_t)(((uint64_t)tv.tv_usec << 32) / 1000000ULL);
	write_be32(pkt + 40, c->orig_sec);
	write_be32(pkt + 44, c->orig_frac);

	memset(&dst, 0, sizeof(dst));
	dst.sin_family = AF_INET;
	dst.sin_port = htons(c->port);
	dst.sin_addr.s_addr = c->server_ip_be;
	n = sendto(c->fd, pkt, sizeof(pkt), 0, (struct sockaddr *)&dst, sizeof(dst));
	if (n == (ssize_t)sizeof(pkt)) {
		c->waiting = true;
		c->tx_mono_ms = now_ms;
	} else {
		c->clk.err_count++;
		c->next_tx_ms = now_ms + SNTP_RETRY_INIT_MS;
	}
}

void sntp_tick(struct sntp_client *c, uint64_t now_ms)
{
	if (!c->enabled || c->fd < 0)
		return;
	if (c->waiting) {
		if (now_ms >= c->tx_mono_ms + SNTP_TIMEOUT_MS) {
			c->waiting = false;
			c->clk.err_count++;
			c->next_tx_ms = now_ms + SNTP_RETRY_INIT_MS;
		}
		return;
	}
	if (now_ms >= c->next_tx_ms)
		sntp_send(c, now_ms);
}

static void step_clock_ms(int64_t off_ms)
{
	struct timeval now_tv;
	int64_t target_us;

	if (gettimeofday(&now_tv, NULL) != 0)
		return;
	target_us = (int64_t)now_tv.tv_sec * 1000000LL +
		    (int64_t)now_tv.tv_usec + off_ms * 1000LL;
	if (target_us < 0)
		return;
	now_tv.tv_sec = (time_t)(target_us / 1000000LL);
	now_tv.tv_usec = (suseconds_t)(target_us % 1000000LL);
	(void)settimeofday(&now_tv, NULL);
}

static void apply_clock_offset(int64_t off_ms, bool allow_set)
{
	if (!allow_set)
		return;
	if (off_ms > 500LL || off_ms < -500LL) {
		step_clock_ms(off_ms);
		return;
	}
#ifdef HAVE_ADJTIMEX
	{
		struct timex tx;

		memset(&tx, 0, sizeof(tx));
		tx.modes = ADJ_OFFSET_SINGLESHOT;
		tx.offset = (long)(off_ms * 1000LL);
		(void)adjtimex(&tx);
	}
#else
	if (off_ms > 50LL || off_ms < -50LL)
		step_clock_ms(off_ms);
#endif
}

static bool sntp_reply_valid(const struct sntp_client *c, const uint8_t *pkt, ssize_t n)
{
	uint8_t mode, stratum;

	if (n < 48 || !c->waiting)
		return false;
	mode = pkt[0] & 0x07U;
	stratum = pkt[1];
	if (mode != 4U || stratum == 0U || stratum > 15U)
		return false;
	return read_be32(pkt + 24) == c->orig_sec && read_be32(pkt + 28) == c->orig_frac;
}

static int32_t clamp_offset_ms(int64_t v)
{
	if (v > 2000000000LL)
		return 2000000000;
	if (v < -2000000000LL)
		return -2000000000;
	return (int32_t)v;
}

bool clk_apply_external_epoch(struct sntp_client *c, int64_t target_ms,
			      uint8_t stratum, const char *src, uint64_t now_ms,
			      int32_t *out_off_ms)
{
	int64_t target_s = target_ms / 1000LL;
	int64_t off_ms;

	if (target_s < EPOCH_MIN_S || target_s > EPOCH_MAX_S)
		return false;
	off_ms = target_ms - wall_now_ms();
	apply_clock_offset(off_ms, c->allow_setclock);
	c->clk.synced = true;
	copy_trimmed(c->clk.src, sizeof(c->clk.src), src ? src : "mqtt");
	c->clk.stratum = stratum ? stratum : 8U;
	c->clk.offset_ms = clamp_offset_ms(off_ms);
	c->clk.rtt_ms = 0U;
	c->clk.last_sync_mono_s = now_ms / 1000ULL;
	c->clk.sync_count++;
	if (out_off_ms)
		*out_off_ms = c->clk.offset_ms;
	return true;
}

void sntp_on_readable(struct sntp_client *c, uint64_t now_ms)
{
	uint8_t pkt[64];
	ssize_t n;
	int64_t t1, t2, t3, t4, off_ms;

	if (c->fd < 0)
		return;
	n = recv(c->fd, pkt, sizeof(pkt), 0);
	if (!sntp_reply_valid(c, pkt, n))
		return;

	t1 = ntp_to_unix_ms(c->orig_sec, c->orig_frac);
	t2 = ntp_to_unix_ms(read_be32(pkt + 32), read_be32(pkt + 36));
	t3 = ntp_to_unix_ms(read_be32(pkt + 40), read_be32(pkt + 44));
	t4 = wall_now_ms();
	off_ms = ((t2 - t1) + (t3 - t4)) / 2LL;

	c->waiting = false;
	c->clk.synced = true;
	copy_trimmed(c->clk.src, sizeof(c->clk.src), "sntp");
	c->clk.stratum = pkt[1];
	c->clk.offset_ms = clamp_offset_ms(off_ms);
	c->clk.rtt_ms = (now_ms >= c->tx_mono_ms) ? (uint32_t)(now_ms - c->tx_mono_ms) : 0U;
	c->clk.last_sync_mono_s = now_ms / 1000ULL;
	c->clk.sync_count++;
	c->next_tx_ms = now_ms + ((off_ms > 10000LL || off_ms < -10000LL) ?
				  SNTP_POLL_VERIFY_MS : SNTP_POLL_OK_MS);
	apply_clock_offset(off_ms, c->allow_setclock);
}
