/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _GNU_SOURCE
#include "telem.h"

#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

struct app_cfg {
	uint16_t http_port;
	uint16_t ntp_port;
	uint32_t interval_ms;
	const char *ntp_server;
	const char *root;
	bool oneshot;
	bool allow_setclock;
};

static volatile sig_atomic_t g_stop;

static void on_sig(int sig)
{
	(void)sig;
	g_stop = 1;
}

static uint32_t clamp_u32(int v, int lo, int hi)
{
	if (v < lo)
		return (uint32_t)lo;
	if (v > hi)
		return (uint32_t)hi;
	return (uint32_t)v;
}

static void parse_args(int argc, char **argv, struct app_cfg *cfg)
{
	int opt;

	cfg->http_port = 80;
	cfg->ntp_port = 123;
	cfg->interval_ms = 2000;
	cfg->ntp_server = "192.168.0.2";
	cfg->root = "";
	cfg->oneshot = false;
	cfg->allow_setclock = true;

	while ((opt = getopt(argc, argv, "p:i:n:N:R:1T")) != -1) {
		switch (opt) {
		case 'p':
			cfg->http_port = (uint16_t)atoi(optarg);
			break;
		case 'i':
			cfg->interval_ms = clamp_u32(atoi(optarg), 500, 60000);
			break;
		case 'n':
			cfg->ntp_server = optarg;
			break;
		case 'N':
			cfg->ntp_port = (uint16_t)atoi(optarg);
			break;
		case 'R':
			cfg->root = optarg;
			break;
		case '1':
			cfg->oneshot = true;
			break;
		case 'T':
			cfg->allow_setclock = false;
			break;
		default:
			break;
		}
	}
}

static size_t take_sample(struct telem_ctx *ctx, const struct sntp_client *sntp,
			  uint64_t now_ms, char *line, size_t cap)
{
	struct telem_sample s;

	memset(&s, 0, sizeof(s));
	ctx->seq++;
	s.seq = ctx->seq;
	s.mono_ms = now_ms;
	collect_sys(ctx, &s.sys);
	collect_optics(ctx, &s.opt);
	collect_epon(ctx, &s.epon);
	collect_switch(ctx, now_ms, &s.sw);
	s.ntp = sntp->st;
	return format_telem_jsonl(&s, line, cap);
}

static int run_loop(struct telem_ctx *ctx, struct http_server *srv,
		    struct sntp_client *sntp, uint32_t interval_ms)
{
	char line[TELEM_LINE_MAX];
	uint64_t next_sample = 0;

	while (!g_stop) {
		struct pollfd pfds[HTTP_MAX_CLIENTS + 3];
		int nfds, sntp_idx = -1, timeout_ms;
		uint64_t now = mono_now_ms();

		if (now >= next_sample) {
			size_t len = take_sample(ctx, sntp, now, line, sizeof(line));
			if (len > 0)
				ring_push(&ctx->ring, line, len);
			next_sample = now + interval_ms;
		}
		sntp_tick(sntp, now);

		nfds = http_fill_pollfds(srv, pfds, HTTP_MAX_CLIENTS + 1);
		if (sntp->fd >= 0) {
			sntp_idx = nfds;
			pfds[nfds].fd = sntp->fd;
			pfds[nfds].events = POLLIN;
			pfds[nfds].revents = 0;
			nfds++;
		}
		timeout_ms = (next_sample > now) ? (int)(next_sample - now) : 10;
		if (timeout_ms > 250)
			timeout_ms = 250;

		if (poll(pfds, (nfds_t)nfds, timeout_ms) < 0)
			continue;
		now = mono_now_ms();
		if (sntp_idx >= 0 && (pfds[sntp_idx].revents & POLLIN))
			sntp_on_readable(sntp, now);
		http_service(srv, &ctx->ring, now);
	}
	return 0;
}

int main(int argc, char **argv)
{
	static struct telem_ctx ctx;
	static struct http_server srv;
	struct sntp_client sntp;
	struct app_cfg cfg;
	char line[TELEM_LINE_MAX];

	parse_args(argc, argv, &cfg);
	memset(&ctx, 0, sizeof(ctx));
	ctx.root = cfg.root;
	ctx.sw_fd = -1;

	signal(SIGPIPE, SIG_IGN);
	signal(SIGINT, on_sig);
	signal(SIGTERM, on_sig);

	sntp_init(&sntp, cfg.oneshot ? "none" : cfg.ntp_server, cfg.ntp_port, cfg.allow_setclock);
	if (cfg.oneshot) {
		size_t len = take_sample(&ctx, &sntp, mono_now_ms(), line, sizeof(line));
		if (len > 0)
			(void)fwrite(line, 1, len, stdout);
		sntp_close(&sntp);
		if (ctx.sw_fd >= 0)
			close(ctx.sw_fd);
		return 0;
	}
	if (http_init(&srv, cfg.http_port) != 0) {
		fprintf(stderr, "sfp-telem: bind port %u failed\n", cfg.http_port);
		sntp_close(&sntp);
		return 1;
	}
	run_loop(&ctx, &srv, &sntp, cfg.interval_ms);
	http_close(&srv);
	sntp_close(&sntp);
	if (ctx.sw_fd >= 0)
		close(ctx.sw_fd);
	return 0;
}
