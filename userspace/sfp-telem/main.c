/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _GNU_SOURCE
#include "telem.h"

#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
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

static void apply_cli_net(struct app_cfg *cfg, int opt, const char *arg)
{
	if (opt == 'b')
		cfg_parse_broker_spec(cfg, arg);
	else if (opt == 'u')
		copy_trimmed(cfg->user, sizeof(cfg->user), arg);
	else if (opt == 'P')
		copy_trimmed(cfg->pass, sizeof(cfg->pass), arg);
	else if (opt == 't')
		copy_trimmed(cfg->prefix, sizeof(cfg->prefix), arg);
	else if (opt == 'n')
		copy_trimmed(cfg->ntp_server, sizeof(cfg->ntp_server), arg);
	else if (opt == 'N')
		cfg->ntp_port = (uint16_t)clamp_u32(atoi(arg), 1, 65535);
}

static void apply_cli_opt(struct app_cfg *cfg, int opt, const char *arg)
{
	if (opt == 'i')
		cfg->interval_ms = clamp_u32(atoi(arg), 500, 60000);
	else if (opt == 'R')
		cfg->root = arg;
	else if (opt == '1')
		cfg->oneshot = true;
	else if (opt == 'T')
		cfg->allow_setclock = false;
	else if (opt == 'D')
		cfg->dry_run_cmd = true;
	else
		apply_cli_net(cfg, opt, arg);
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
	while ((opt = getopt(argc, argv, "c:b:u:P:t:i:n:N:R:1TD")) != -1) {
		if (opt != 'c')
			apply_cli_opt(cfg, opt, optarg);
	}
	if (cfg->time_topic[0] == '\0')
		snprintf(cfg->time_topic, sizeof(cfg->time_topic), "%s/time", cfg->prefix);
}

static void on_mqtt_msg(void *user, const char *topic,
			const uint8_t *payload, size_t plen, bool retained)
{
	struct cmd_runtime *rt = (struct cmd_runtime *)user;

	cmd_handle_mqtt(rt, topic, payload, plen, retained, mono_now_ms());
}

static void sample_now(struct telem_ctx *ctx, const struct sntp_client *sntp,
		       const struct mqtt_client *mq, uint64_t now_ms,
		       struct telem_sample *s)
{
	memset(s, 0, sizeof(*s));
	ctx->seq++;
	s->seq = ctx->seq;
	s->mono_ms = now_ms;
	collect_sys(ctx, &s->sys);
	collect_optics(ctx, &s->opt);
	collect_epon(ctx, &s->epon);
	collect_switch(ctx, now_ms, &s->sw);
	s->clk = sntp->clk;
	s->mq = mq->stats;
}

static void on_mqtt_connected(struct cmd_runtime *rt, uint64_t now_ms)
{
	char topic[TELEM_TOPIC_MAX];
	char buf[TELEM_LINE_MAX];
	struct telem_sample s;
	size_t n;

	rt->mq->just_connected = false;
	refresh_slot_meta(rt->ctx);
	collect_ddm_limits(rt->ctx, &rt->ctx->ddm_lim);

	snprintf(topic, sizeof(topic), "%s/cmd", rt->cfg->prefix);
	(void)mqtt_subscribe(rt->mq, topic, 1);
	if (rt->cfg->time_mode != TIME_MODE_SNTP && rt->cfg->time_mode != TIME_MODE_OFF)
		(void)mqtt_subscribe(rt->mq, rt->cfg->time_topic, 0);

	sample_now(rt->ctx, rt->sntp, rt->mq, now_ms, &s);
	snprintf(topic, sizeof(topic), "%s/status", rt->cfg->prefix);
	n = format_status_jsonl(true, rt->ctx, buf, sizeof(buf));
	(void)mqtt_publish(rt->mq, topic, buf, n, 1, true);

	snprintf(topic, sizeof(topic), "%s/meta", rt->cfg->prefix);
	n = format_meta_jsonl(rt->ctx, rt->cfg, &s, buf, sizeof(buf));
	(void)mqtt_publish(rt->mq, topic, buf, n, 1, true);
	rt->pub_slot_run = s.sys.slot_running;
	rt->pub_slot_com = s.sys.slot_committed;
	rt->pub_slot_nxt = s.sys.slot_next;
	rt->request_pub_now = true;
}

static bool slot_changed(const struct cmd_runtime *rt, const struct sys_telem *sys)
{
	return sys->slot_running != rt->pub_slot_run ||
	       sys->slot_committed != rt->pub_slot_com ||
	       sys->slot_next != rt->pub_slot_nxt;
}

static void publish_periodic(struct cmd_runtime *rt, uint64_t now_ms)
{
	char topic[TELEM_TOPIC_MAX];
	char buf[TELEM_LINE_MAX];
	struct telem_sample s;
	size_t n;

	sample_now(rt->ctx, rt->sntp, rt->mq, now_ms, &s);
	if (rt->request_meta_now || slot_changed(rt, &s.sys)) {
		rt->request_meta_now = false;
		rt->pub_slot_run = s.sys.slot_running;
		rt->pub_slot_com = s.sys.slot_committed;
		rt->pub_slot_nxt = s.sys.slot_next;
		snprintf(topic, sizeof(topic), "%s/status", rt->cfg->prefix);
		n = format_status_jsonl(true, rt->ctx, buf, sizeof(buf));
		(void)mqtt_publish(rt->mq, topic, buf, n, 1, true);
		snprintf(topic, sizeof(topic), "%s/meta", rt->cfg->prefix);
		n = format_meta_jsonl(rt->ctx, rt->cfg, &s, buf, sizeof(buf));
		(void)mqtt_publish(rt->mq, topic, buf, n, 1, true);
	}
	snprintf(topic, sizeof(topic), "%s/telemetry", rt->cfg->prefix);
	n = format_telem_jsonl(&s, buf, sizeof(buf));
	if (n > 0)
		(void)mqtt_publish(rt->mq, topic, buf, n, 0, false);
}

static void trigger_system_restart(void)
{
	static const char bin_path[] = "/sbin/re" "boot";
	char *argv[] = { (char *)bin_path, NULL };

	sync();
	execv(argv[0], argv);
}

static int poll_step(struct cmd_runtime *rt, uint64_t now_ms)
{
	struct pollfd pfds[2];
	int nfds = 0, mq_i = -1, ntp_i = -1;

	if (rt->mq->fd >= 0) {
		mq_i = nfds;
		pfds[nfds].fd = rt->mq->fd;
		pfds[nfds].events = mqtt_poll_events(rt->mq);
		pfds[nfds++].revents = 0;
	}
	if (rt->sntp->fd >= 0) {
		ntp_i = nfds;
		pfds[nfds].fd = rt->sntp->fd;
		pfds[nfds].events = POLLIN;
		pfds[nfds++].revents = 0;
	}
	if (poll(pfds, (nfds_t)nfds, 200) <= 0)
		return 0;
	now_ms = mono_now_ms();
	if (mq_i >= 0 && pfds[mq_i].revents)
		mqtt_on_io(rt->mq, pfds[mq_i].revents, now_ms);
	if (ntp_i >= 0 && (pfds[ntp_i].revents & POLLIN))
		sntp_on_readable(rt->sntp, now_ms);
	return 0;
}

static int run_loop(struct cmd_runtime *rt)
{
	uint64_t next_pub = 0;

	while (!g_stop) {
		uint64_t now = mono_now_ms();

		if (rt->reboot_at_ms > 0 && now >= rt->reboot_at_ms) {
			trigger_system_restart();
			break;
		}
		mqtt_tick(rt->mq, now);
		sntp_tick(rt->sntp, now);

		if (rt->mq->just_connected) {
			on_mqtt_connected(rt, now);
			next_pub = now;
		}
		if (mqtt_is_ready(rt->mq) && (rt->request_pub_now || (!rt->cfg->paused && now >= next_pub))) {
			rt->request_pub_now = false;
			publish_periodic(rt, now);
			next_pub = now + rt->cfg->interval_ms;
		}
		(void)poll_step(rt, now);
	}
	return 0;
}

int main(int argc, char **argv)
{
	static struct telem_ctx ctx;
	static struct mqtt_client mq;
	struct sntp_client sntp;
	struct app_cfg cfg;
	struct cmd_runtime rt;
	char will_topic[TELEM_TOPIC_MAX];
	char line[TELEM_LINE_MAX];
	bool sntp_en;

	load_config_and_args(argc, argv, &cfg);
	memset(&ctx, 0, sizeof(ctx));
	ctx.root = cfg.root;
	ctx.sw_fd = -1;

	signal(SIGPIPE, SIG_IGN);
	signal(SIGINT, on_sig);
	signal(SIGTERM, on_sig);

	sntp_en = !cfg.oneshot && (cfg.time_mode == TIME_MODE_BOTH || cfg.time_mode == TIME_MODE_SNTP);
	sntp_init(&sntp, cfg.ntp_server, cfg.ntp_port, sntp_en, cfg.allow_setclock);

	if (cfg.oneshot) {
		struct telem_sample s;
		size_t n;

		mq.stats.interval_ms = cfg.interval_ms;
		sample_now(&ctx, &sntp, &mq, mono_now_ms(), &s);
		n = format_telem_jsonl(&s, line, sizeof(line));
		if (n > 0)
			(void)fwrite(line, 1, n, stdout);
		sntp_close(&sntp);
		if (ctx.sw_fd >= 0)
			close(ctx.sw_fd);
		return 0;
	}

	snprintf(will_topic, sizeof(will_topic), "%s/status", cfg.prefix);
	memset(&rt, 0, sizeof(rt));
	rt.cfg = &cfg;
	rt.ctx = &ctx;
	rt.mq = &mq;
	rt.sntp = &sntp;
	mqtt_init(&mq, &cfg, will_topic, "{\"online\":false}\n", on_mqtt_msg, &rt);
	mq.stats.interval_ms = cfg.interval_ms;
	mq.stats.paused = cfg.paused;

	run_loop(&rt);
	if (mqtt_is_ready(&mq)) {
		size_t n = format_status_jsonl(false, &ctx, line, sizeof(line));
		(void)mqtt_publish(&mq, will_topic, line, n, 1, true);
	}
	mqtt_close(&mq, mono_now_ms());
	sntp_close(&sntp);
	if (ctx.sw_fd >= 0)
		close(ctx.sw_fd);
	return 0;
}
