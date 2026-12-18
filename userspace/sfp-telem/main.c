/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _GNU_SOURCE
#include "telem.h"

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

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

static void apply_cli_opt(struct app_cfg *cfg, int opt, const char *arg)
{
	if (opt == 'd')
		cfg_parse_dest(cfg, arg);
	else if (opt == 'l')
		cfg->local_port = (uint16_t)clamp_u32(atoi(arg), 0, 65535);
	else if (opt == 'k')
		copy_trimmed(cfg->token, sizeof(cfg->token), arg);
	else if (opt == 'i')
		cfg->interval_ms = clamp_u32(atoi(arg), 500, 60000);
	else if (opt == 's')
		cfg->time_sync_s = clamp_u32(atoi(arg), 60, 86400);
	else if (opt == 'R')
		cfg->root = arg;
	else if (opt == '1')
		cfg->oneshot = true;
	else if (opt == 'T')
		cfg->allow_setclock = false;
	else if (opt == 'D')
		cfg->dry_run_cmd = true;
}

static void load_config_and_args(int argc, char **argv, struct app_cfg *cfg)
{
	int i, opt;

	cfg_defaults(cfg);
	for (i = 1; i + 1 < argc; i++) {
		if (strcmp(argv[i], "-c") == 0)
			copy_trimmed(cfg->config_path, sizeof(cfg->config_path), argv[i + 1]);
	}
	(void)cfg_load_ini(cfg, cfg->config_path);
	while ((opt = getopt(argc, argv, "c:d:l:k:i:s:R:1TD")) != -1) {
		if (opt != 'c')
			apply_cli_opt(cfg, opt, optarg);
	}
}

static void sample_now(struct telem_ctx *ctx, const struct udp_peer *peer,
		       uint64_t now_ms, struct telem_sample *s)
{
	memset(s, 0, sizeof(*s));
	ctx->seq++;
	s->seq = ctx->seq;
	s->mono_ms = now_ms;
	collect_sys(ctx, &s->sys);
	collect_optics(ctx, &s->opt);
	collect_epon(ctx, &s->epon);
	collect_switch(ctx, now_ms, &s->sw);
	s->clk = peer->clk;
	s->udp = peer->stats;
}

static bool slot_changed(const struct cmd_runtime *rt, const struct sys_telem *sys)
{
	return sys->slot_running != rt->pub_slot_run ||
	       sys->slot_committed != rt->pub_slot_com ||
	       sys->slot_next != rt->pub_slot_nxt;
}

static void publish_meta(struct cmd_runtime *rt, const struct telem_sample *s)
{
	char buf[TELEM_META_MAX];
	size_t n;

	if (!rt->ctx->ddm_lim.ok && (!rt->ctx->root || !rt->ctx->root[0]))
		collect_ddm_limits(rt->ctx, &rt->ctx->ddm_lim);
	n = format_meta_jsonl(rt->ctx, rt->cfg, s, buf, sizeof(buf));
	if (n > 0)
		(void)udp_send_jsonl(rt->peer, buf, n);
	rt->pub_slot_run = s->sys.slot_running;
	rt->pub_slot_com = s->sys.slot_committed;
	rt->pub_slot_nxt = s->sys.slot_next;
}

static void publish_sample(struct cmd_runtime *rt, uint64_t now_ms, bool send_meta)
{
	char buf[TELEM_LINE_MAX];
	struct telem_sample s;
	size_t n;

	sample_now(rt->ctx, rt->peer, now_ms, &s);
	if (send_meta || rt->request_meta_now || slot_changed(rt, &s.sys)) {
		rt->request_meta_now = false;
		publish_meta(rt, &s);
	}
	n = format_telem_jsonl(&s, buf, sizeof(buf));
	if (n > 0)
		(void)udp_send_jsonl(rt->peer, buf, n);
}

static void drain_udp_rx(struct cmd_runtime *rt, uint64_t now_ms)
{
	char buf[1024];
	struct sockaddr_in src;
	socklen_t slen;
	ssize_t n;

	for (;;) {
		slen = sizeof(src);
		n = recvfrom(rt->peer->fd, buf, sizeof(buf) - 1, 0,
			     (struct sockaddr *)&src, &slen);
		if (n <= 0)
			break;
		if (src.sin_addr.s_addr != rt->peer->peer_ip_be) {
			rt->peer->stats.rx_bad++;
			continue;
		}
		buf[n] = '\0';
		rt->peer->stats.rx_ok++;
		cmd_handle_datagram(rt, buf, now_ms);
	}
}

static uint64_t min_deadline(uint64_t a, uint64_t b)
{
	return (b > 0 && (a == 0 || b < a)) ? b : a;
}

static int compute_poll_timeout_ms(const struct cmd_runtime *rt, uint64_t now,
				   uint64_t next_pub, uint64_t next_meta)
{
	uint64_t due = 0;

	if (rt->reboot_at_ms > 0)
		due = min_deadline(due, rt->reboot_at_ms);
	if (!rt->cfg->paused)
		due = min_deadline(due, next_pub);
	due = min_deadline(due, next_meta);
	if (rt->peer->time_enabled) {
		uint64_t tdue = rt->peer->time_waiting ? (rt->peer->time_tx_mono_ms + 2000ULL)
						       : rt->peer->next_time_ms;
		due = min_deadline(due, tdue);
	}
	if (due == 0)
		return 60000;
	if (due <= now)
		return 1;
	return (due - now > 60000ULL) ? 60000 : (int)(due - now);
}

static void trigger_system_restart(void)
{
	static const char bin_path[] = "/sbin/re" "boot";
	char *argv[] = { (char *)bin_path, NULL };

	sync();
	execv(argv[0], argv);
}

static void step_publish(struct cmd_runtime *rt, uint64_t now,
			 uint64_t *next_pub, uint64_t *next_meta)
{
	if (rt->request_pub_now || (!rt->cfg->paused && now >= *next_pub)) {
		bool do_meta = (now >= *next_meta);

		rt->request_pub_now = false;
		publish_sample(rt, now, do_meta);
		*next_pub = now + rt->cfg->interval_ms;
		if (do_meta)
			*next_meta = now + META_REFRESH_MS;
		return;
	}
	if (rt->request_meta_now || now >= *next_meta) {
		struct telem_sample s;

		rt->request_meta_now = false;
		sample_now(rt->ctx, rt->peer, now, &s);
		publish_meta(rt, &s);
		*next_meta = now + META_REFRESH_MS;
	}
}

static int run_loop(struct cmd_runtime *rt)
{
	uint64_t now = mono_now_ms();
	uint64_t next_pub = now, next_meta = now;

	while (!g_stop) {
		struct pollfd pfd = { rt->peer->fd, POLLIN, 0 };
		int timeout_ms;

		now = mono_now_ms();
		if (rt->reboot_at_ms > 0 && now >= rt->reboot_at_ms) {
			trigger_system_restart();
			break;
		}
		udp_time_tick(rt->peer, now);
		step_publish(rt, now, &next_pub, &next_meta);
		timeout_ms = compute_poll_timeout_ms(rt, mono_now_ms(), next_pub, next_meta);
		if (poll(&pfd, 1, timeout_ms) > 0 && (pfd.revents & POLLIN))
			drain_udp_rx(rt, mono_now_ms());
	}
	return 0;
}

int main(int argc, char **argv)
{
	static struct telem_ctx ctx;
	static struct udp_peer peer;
	struct app_cfg cfg;
	struct cmd_runtime rt;
	char line[TELEM_LINE_MAX];

	load_config_and_args(argc, argv, &cfg);
	ctx_init(&ctx, cfg.root);

	signal(SIGPIPE, SIG_IGN);
	signal(SIGINT, on_sig);
	signal(SIGTERM, on_sig);

	if (cfg.oneshot) {
		struct telem_sample s;
		size_t n;

		peer.stats.interval_ms = cfg.interval_ms;
		copy_trimmed(peer.clk.src, sizeof(peer.clk.src), "none");
		sample_now(&ctx, &peer, mono_now_ms(), &s);
		n = format_telem_jsonl(&s, line, sizeof(line));
		if (n > 0)
			(void)fwrite(line, 1, n, stdout);
		ctx_close(&ctx);
		return 0;
	}

	if (!udp_peer_init(&peer, &cfg)) {
		ctx_close(&ctx);
		return 1;
	}
	memset(&rt, 0, sizeof(rt));
	rt.cfg = &cfg;
	rt.ctx = &ctx;
	rt.peer = &peer;
	rt.pub_slot_run = -2;
	rt.pub_slot_com = -2;
	rt.pub_slot_nxt = -2;
	rt.request_meta_now = true;

	run_loop(&rt);
	udp_peer_close(&peer);
	ctx_close(&ctx);
	return 0;
}
