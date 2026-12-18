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

#define TIME_RETRY_INIT_MS  2000ULL
#define TIME_VERIFY_MS      3000ULL
#define TIME_TIMEOUT_MS     2000ULL
#define EPOCH_MIN_S         1700000000LL
#define EPOCH_MAX_S         4102444800LL

static void set_fd_nonblock_cloexec(int fd)
{
	int fl = fcntl(fd, F_GETFL, 0);

	if (fl >= 0)
		(void)fcntl(fd, F_SETFL, fl | O_NONBLOCK);
	(void)fcntl(fd, F_SETFD, FD_CLOEXEC);
}

bool udp_peer_init(struct udp_peer *u, const struct app_cfg *cfg)
{
	struct in_addr peer;
	struct sockaddr_in bind_sa;
	int one = 1;

	memset(u, 0, sizeof(*u));
	u->fd = -1;
	u->peer_port = cfg->router_port ? cfg->router_port : 4177U;
	u->local_port = cfg->local_port;
	u->allow_setclock = cfg->allow_setclock;
	u->time_enabled = cfg->time_sync;
	u->time_period_s = cfg->time_sync_s ? cfg->time_sync_s : 3600U;
	u->stats.interval_ms = cfg->interval_ms;
	u->stats.paused = cfg->paused;
	copy_trimmed(u->clk.src, sizeof(u->clk.src), "none");

	if (!cfg->router_ip[0] || inet_pton(AF_INET, cfg->router_ip, &peer) != 1)
		return false;
	u->peer_ip_be = peer.s_addr;
	u->fd = socket(AF_INET, SOCK_DGRAM, 0);
	if (u->fd < 0)
		return false;
	set_fd_nonblock_cloexec(u->fd);
	(void)setsockopt(u->fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));

	memset(&bind_sa, 0, sizeof(bind_sa));
	bind_sa.sin_family = AF_INET;
	bind_sa.sin_addr.s_addr = htonl(INADDR_ANY);
	bind_sa.sin_port = htons(u->local_port);
	if (bind(u->fd, (struct sockaddr *)&bind_sa, sizeof(bind_sa)) != 0) {
		close(u->fd);
		u->fd = -1;
		return false;
	}
	u->next_time_ms = mono_now_ms(); /* Immediate boot/restart time sync */
	return true;
}

void udp_peer_close(struct udp_peer *u)
{
	if (u->fd >= 0) {
		close(u->fd);
		u->fd = -1;
	}
}

bool udp_send_jsonl(struct udp_peer *u, const char *buf, size_t len)
{
	struct sockaddr_in dst;
	ssize_t n;

	if (u->fd < 0 || !buf || len == 0)
		return false;
	memset(&dst, 0, sizeof(dst));
	dst.sin_family = AF_INET;
	dst.sin_port = htons(u->peer_port);
	dst.sin_addr.s_addr = u->peer_ip_be;
	n = sendto(u->fd, buf, len, 0, (struct sockaddr *)&dst, sizeof(dst));
	if (n == (ssize_t)len) {
		u->stats.tx_ok++;
		return true;
	}
	u->stats.tx_err++;
	return false;
}

static void step_clock_ms(int64_t off_ms)
{
	struct timeval tv;
	int64_t target_us;

	if (gettimeofday(&tv, NULL) != 0)
		return;
	target_us = (int64_t)tv.tv_sec * 1000000LL +
		    (int64_t)tv.tv_usec + off_ms * 1000LL;
	if (target_us < 0)
		return;
	tv.tv_sec = (time_t)(target_us / 1000000LL);
	tv.tv_usec = (suseconds_t)(target_us % 1000000LL);
	(void)settimeofday(&tv, NULL);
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

static int32_t clamp_off_ms(int64_t v)
{
	if (v > 2000000000LL)
		return 2000000000;
	if (v < -2000000000LL)
		return -2000000000;
	return (int32_t)v;
}

void udp_time_trigger(struct udp_peer *u, uint64_t now_ms, const char *reason)
{
	char buf[128];
	size_t n;

	if (u->fd < 0)
		return;
	u->time_req_id++;
	if (u->time_req_id == 0)
		u->time_req_id = 1;
	u->time_t1_ms = wall_now_ms();
	u->time_tx_mono_ms = now_ms;
	n = format_time_req_jsonl(u->time_req_id, u->time_t1_ms, reason, buf, sizeof(buf));
	if (n > 0 && udp_send_jsonl(u, buf, n)) {
		u->time_waiting = true;
	} else {
		u->clk.err_count++;
		u->next_time_ms = now_ms + TIME_RETRY_INIT_MS;
	}
}

void udp_time_tick(struct udp_peer *u, uint64_t now_ms)
{
	if (!u->time_enabled || u->fd < 0)
		return;
	if (u->time_waiting) {
		if (now_ms >= u->time_tx_mono_ms + TIME_TIMEOUT_MS) {
			u->time_waiting = false;
			u->clk.err_count++;
			u->next_time_ms = now_ms + (u->clk.synced ? 30000ULL : TIME_RETRY_INIT_MS);
		}
		return;
	}
	if (now_ms >= u->next_time_ms)
		udp_time_trigger(u, now_ms, u->clk.synced ? "periodic" : "boot");
}

static bool valid_epoch_ms(int64_t ms)
{
	int64_t s = ms / 1000LL;
	return s >= EPOCH_MIN_S && s <= EPOCH_MAX_S;
}

bool udp_apply_time_rsp(struct udp_peer *u, uint32_t id, int64_t t1_ms,
			int64_t t2_ms, int64_t t3_ms, uint8_t stratum, uint64_t now_ms)
{
	int64_t off_ms;
	uint64_t period_ms;

	if (!u->time_waiting || id != u->time_req_id || t1_ms != u->time_t1_ms)
		return false;
	if (!valid_epoch_ms(t3_ms))
		return false;
	off_ms = ((t2_ms - t1_ms) + (t3_ms - wall_now_ms())) / 2LL;
	apply_clock_offset(off_ms, u->allow_setclock);

	u->time_waiting = false;
	u->clk.synced = true;
	copy_trimmed(u->clk.src, sizeof(u->clk.src), "udp");
	u->clk.stratum = (stratum >= 1 && stratum <= 15) ? stratum : 4U;
	u->clk.offset_ms = clamp_off_ms(off_ms);
	u->clk.rtt_ms = (now_ms >= u->time_tx_mono_ms) ? (uint32_t)(now_ms - u->time_tx_mono_ms) : 0U;
	u->clk.last_sync_mono_s = now_ms / 1000ULL;
	u->clk.sync_count++;
	period_ms = (uint64_t)u->time_period_s * 1000ULL;
	u->next_time_ms = now_ms + ((off_ms > 10000LL || off_ms < -10000LL) ? TIME_VERIFY_MS : period_ms);
	return true;
}

bool udp_apply_external_epoch(struct udp_peer *u, int64_t target_ms,
			      uint8_t stratum, const char *src, uint64_t now_ms,
			      int32_t *out_off_ms)
{
	int64_t target_s = target_ms / 1000LL;
	int64_t off_ms;

	if (target_s < EPOCH_MIN_S || target_s > EPOCH_MAX_S)
		return false;
	off_ms = target_ms - wall_now_ms();
	apply_clock_offset(off_ms, u->allow_setclock);
	u->clk.synced = true;
	copy_trimmed(u->clk.src, sizeof(u->clk.src), src ? src : "udp-push");
	u->clk.stratum = (stratum >= 1 && stratum <= 15) ? stratum : 6U;
	u->clk.offset_ms = clamp_off_ms(off_ms);
	u->clk.rtt_ms = 0U;
	u->clk.last_sync_mono_s = now_ms / 1000ULL;
	u->clk.sync_count++;
	u->next_time_ms = now_ms + (uint64_t)u->time_period_s * 1000ULL;
	if (out_off_ms)
		*out_off_ms = u->clk.offset_ms;
	return true;
}
