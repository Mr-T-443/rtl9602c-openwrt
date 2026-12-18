/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _GNU_SOURCE
#include "telem.h"

#include <ctype.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static uint64_t wall_epoch_s(void)
{
	struct timespec ts;

	if (clock_gettime(CLOCK_REALTIME, &ts) == 0 && ts.tv_sec > 0)
		return (uint64_t)ts.tv_sec;
	return 0;
}

static const char *json_find_val(const char *json, const char *key)
{
	char pat[48];
	const char *p;

	snprintf(pat, sizeof(pat), "\"%s\"", key);
	p = strstr(json, pat);
	if (!p)
		return NULL;
	p = strchr(p + strlen(pat), ':');
	if (!p)
		return NULL;
	p++;
	while (*p == ' ' || *p == '\t')
		p++;
	return p;
}

static bool json_get_str(const char *json, const char *key, char *out, size_t cap)
{
	const char *p = json_find_val(json, key);
	size_t n = 0;

	out[0] = '\0';
	if (!p || *p != '"')
		return false;
	p++;
	while (*p && *p != '"' && n + 1 < cap) {
		if (*p == '\\' && p[1])
			p++;
		out[n++] = *p++;
	}
	out[n] = '\0';
	return n > 0;
}

static bool json_get_ll(const char *json, const char *key, long long *out)
{
	char pat[48];
	const char *p;
	char *end = NULL;

	snprintf(pat, sizeof(pat), "\"%s\"", key);
	p = strstr(json, pat);
	if (!p)
		return false;
	p = strchr(p + strlen(pat), ':');
	if (!p)
		return false;
	p++;
	while (*p == ' ' || *p == '\t')
		p++;
	if (*p != '-' && !isdigit((unsigned char)*p))
		return false;
	*out = strtoll(p, &end, 10);
	return end != p;
}

static bool json_get_bool(const char *json, const char *key, bool *out)
{
	char pat[48];
	const char *p;

	snprintf(pat, sizeof(pat), "\"%s\"", key);
	p = strstr(json, pat);
	if (!p)
		return false;
	p = strchr(p + strlen(pat), ':');
	if (!p)
		return false;
	p++;
	while (*p == ' ' || *p == '\t')
		p++;
	if (strncmp(p, "true", 4) == 0 || *p == '1') {
		*out = true;
		return true;
	}
	if (strncmp(p, "false", 5) == 0 || *p == '0') {
		*out = false;
		return true;
	}
	return false;
}

static void send_ack(struct cmd_runtime *rt, const char *id, const char *cmd,
		     const char *status, int rc, const char *msg, const char *extra_json)
{
	char topic[TELEM_TOPIC_MAX];
	char buf[TELEM_ACK_MAX];
	size_t n;

	snprintf(topic, sizeof(topic), "%s/ack", rt->cfg->prefix);
	n = format_ack_jsonl(id, cmd, wall_epoch_s(), status, rc, msg, extra_json, buf, sizeof(buf));
	if (n > 0)
		(void)mqtt_publish(rt->mq, topic, buf, n, 1, false);
	if (rc == 0)
		rt->mq->stats.cmd_ok++;
	else
		rt->mq->stats.cmd_err++;
}

static int run_argv_bounded(char *const argv[])
{
	pid_t pid = fork();
	int status = 0;

	if (pid < 0)
		return -1;
	if (pid == 0) {
		int nullfd = open("/dev/null", O_RDWR);

		if (nullfd >= 0) {
			dup2(nullfd, 0);
			dup2(nullfd, 1);
			dup2(nullfd, 2);
			if (nullfd > 2)
				close(nullfd);
		}
		alarm(10);
		execv(argv[0], argv);
		_exit(127);
	}
	if (waitpid(pid, &status, 0) < 0)
		return -1;
	return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

static void scrub_mac_inplace(char *s)
{
	size_t i, n = strlen(s);

	for (i = 0; i + 17 <= n; i++) {
		if (s[i + 2] == ':' && s[i + 5] == ':' && s[i + 8] == ':' &&
		    s[i + 11] == ':' && s[i + 14] == ':' &&
		    isxdigit((unsigned char)s[i]) && isxdigit((unsigned char)s[i + 16])) {
			memcpy(s + i, "XX:XX:XX:XX:XX:XX", 17);
			i += 16;
		}
	}
}

static void handle_diag_logs(struct cmd_runtime *rt, const char *id, const char *cmd)
{
	char raw[1200], esc[1600], *src;
	size_t len, pos = 0, i;
	int n;

	n = read_file_buf(rt->cfg->root, "/var/log/services.log", raw, sizeof(raw));
	if (n <= 0) {
		send_ack(rt, id, cmd, "ok", 0, "empty", "{\"log\":\"\"}");
		return;
	}
	len = (size_t)n;
	src = (len > 900) ? (raw + len - 900) : raw;
	scrub_mac_inplace(src);
	esc[pos++] = '{';
	memcpy(esc + pos, "\"log\":\"", 7);
	pos += 7;
	for (i = 0; src[i] && pos + 8 < sizeof(esc); i++) {
		unsigned char c = (unsigned char)src[i];

		if (c == '"' || c == '\\') {
			esc[pos++] = '\\';
			esc[pos++] = (char)c;
		} else if (c == '\n') {
			esc[pos++] = '\\';
			esc[pos++] = 'n';
		} else if (c >= 0x20 && c < 0x7f) {
			esc[pos++] = (char)c;
		}
	}
	esc[pos++] = '"';
	esc[pos++] = '}';
	esc[pos] = '\0';
	send_ack(rt, id, cmd, "ok", 0, "services.log tail", esc);
}

static long long clamp_ll(long long v, long long lo, long long hi, long long defv)
{
	return (v < lo || v > hi) ? defv : v;
}

static bool time_topic_allowed(const struct cmd_runtime *rt, bool retained)
{
	if (retained)
		return false;
	return rt->cfg->time_mode == TIME_MODE_BOTH || rt->cfg->time_mode == TIME_MODE_MQTT;
}

static void handle_time_payload(struct cmd_runtime *rt, const char *body,
				bool retained, bool from_cmd, const char *id, uint64_t now_ms)
{
	long long ep = 0, ms = 0, st = 8;
	int32_t off_ms = 0;
	char extra[96];

	if (!from_cmd && !time_topic_allowed(rt, retained))
		return;
	if (!json_get_ll(body, "epoch", &ep) && isdigit((unsigned char)body[0]))
		ep = strtoll(body, NULL, 10);
	(void)json_get_ll(body, "ms", &ms);
	(void)json_get_ll(body, "stratum", &st);
	ms = clamp_ll(ms, 0, 999, 0);
	st = clamp_ll(st, 1, 15, 8);
	if (!clk_apply_external_epoch(rt->sntp, ep * 1000LL + ms, (uint8_t)st, "mqtt", now_ms, &off_ms)) {
		if (from_cmd)
			send_ack(rt, id, "set_time", "error", 22, "invalid epoch", NULL);
		return;
	}
	if (from_cmd) {
		snprintf(extra, sizeof(extra), "{\"off_ms\":%d,\"epoch\":%lld}", (int)off_ms, ep);
		send_ack(rt, id, "set_time", "ok", 0, "clock synced via mqtt", extra);
	}
}

static void handle_oamd_cmd(struct cmd_runtime *rt, const char *id, const char *cmd, const char *body)
{
	char *argv_rst[] = { "/bin/sh", "/etc/init.d/services", "start", "oamd", NULL };
	bool en = false;
	int rc = 0;

	if (strcmp(cmd, "oamd_trace") == 0) {
		if (!json_get_bool(body, "enable", &en)) {
			send_ack(rt, id, cmd, "error", 22, "missing boolean enable", NULL);
			return;
		}
		if (!rt->cfg->dry_run_cmd) {
			if (en) {
				int fd = open("/etc/config/oamd.trace", O_CREAT | O_WRONLY | O_CLOEXEC, 0644);
				if (fd >= 0)
					close(fd);
			} else {
				(void)unlink("/etc/config/oamd.trace");
			}
		}
	}
	if (!rt->cfg->dry_run_cmd)
		rc = run_argv_bounded(argv_rst);
	send_ack(rt, id, cmd, rc == 0 ? "ok" : "error", rc,
		 rc == 0 ? "oamd updated" : "oamd restart failed", NULL);
}

static void handle_slot_refresh(struct cmd_runtime *rt, const char *id, const char *cmd)
{
	char *argv_slot[] = { "/bin/sh", "/etc/scripts/slot-state.sh", NULL };
	int rc = rt->cfg->dry_run_cmd ? 0 : run_argv_bounded(argv_slot);

	refresh_slot_meta(rt->ctx);
	rt->request_meta_now = true;
	send_ack(rt, id, cmd, rc == 0 ? "ok" : "error", rc, "slot state refreshed", NULL);
}

static bool validate_commit_req(const struct cmd_runtime *rt, const char *body, int *slot_out)
{
	long long req = -1;
	bool confirm = false;

	if (!json_get_bool(body, "confirm", &confirm) || !confirm)
		return false;
	if (!json_get_ll(body, "slot", &req))
		return false;
	if (req != 0 && req != 1)
		return false;
	if (req != (long long)rt->ctx->cached_slot_run)
		return false;
	*slot_out = (int)req;
	return true;
}

static void handle_slot_commit(struct cmd_runtime *rt, const char *id, const char *cmd, const char *body)
{
	char *argv_slot[] = { "/bin/sh", "/etc/scripts/slot-state.sh", NULL };
	char slot_arg[4];
	char *argv_com[] = { "/bin/nv", "commit", slot_arg, NULL };
	int slot = -1, rc = 0;

	if (!validate_commit_req(rt, body, &slot)) {
		send_ack(rt, id, cmd, "error", 22, "requires confirm:true and running slot", NULL);
		return;
	}
	snprintf(slot_arg, sizeof(slot_arg), "%d", slot);
	if (!rt->cfg->dry_run_cmd) {
		rc = run_argv_bounded(argv_com);
		if (rc == 0)
			(void)run_argv_bounded(argv_slot);
	}
	refresh_slot_meta(rt->ctx);
	rt->request_meta_now = true;
	send_ack(rt, id, cmd, rc == 0 ? "ok" : "error", rc,
		 rc == 0 ? "running slot committed" : "nv commit failed", NULL);
}

static void handle_interval_cmd(struct cmd_runtime *rt, const char *id, const char *body)
{
	char extra[64];
	long long ms = 0;

	if (!json_get_ll(body, "ms", &ms) || ms < 500 || ms > 60000) {
		send_ack(rt, id, "set_interval", "error", 22, "ms must be 500..60000", NULL);
		return;
	}
	rt->cfg->interval_ms = (uint32_t)ms;
	rt->mq->stats.interval_ms = (uint32_t)ms;
	snprintf(extra, sizeof(extra), "{\"interval_ms\":%u}", rt->cfg->interval_ms);
	send_ack(rt, id, "set_interval", "ok", 0, "interval updated", extra);
}

static bool handle_stream_cmd(struct cmd_runtime *rt, const char *id,
			      const char *cmd, const char *body, uint64_t now_ms)
{
	char extra[160];

	if (strcmp(cmd, "ping") == 0) {
		snprintf(extra, sizeof(extra), "{\"seq\":%llu,\"slot\":%d,\"iv_ms\":%u,\"paused\":%s}",
			 (unsigned long long)rt->ctx->seq, rt->ctx->cached_slot_run,
			 rt->cfg->interval_ms, rt->cfg->paused ? "true" : "false");
		send_ack(rt, id, cmd, "ok", 0, "pong", extra);
		return true;
	}
	if (strcmp(cmd, "status") == 0 || strcmp(cmd, "meta") == 0) {
		rt->request_pub_now = true;
		rt->request_meta_now = true;
		send_ack(rt, id, cmd, "ok", 0, "refresh queued", NULL);
		return true;
	}
	if (strcmp(cmd, "pause") == 0 || strcmp(cmd, "resume") == 0) {
		rt->cfg->paused = (strcmp(cmd, "pause") == 0);
		rt->mq->stats.paused = rt->cfg->paused;
		send_ack(rt, id, cmd, "ok", 0, rt->cfg->paused ? "telemetry paused" : "telemetry resumed", NULL);
		return true;
	}
	if (strcmp(cmd, "set_interval") == 0) {
		handle_interval_cmd(rt, id, body);
		return true;
	}
	if (strcmp(cmd, "sync_time") == 0) {
		sntp_trigger_now(rt->sntp, now_ms);
		send_ack(rt, id, cmd, "ok", 0, "sntp poll triggered", NULL);
		return true;
	}
	return false;
}

static void handle_reset_cmd(struct cmd_runtime *rt, const char *id, const char *body, uint64_t now_ms)
{
	bool confirm = false;

	if (!json_get_bool(body, "confirm", &confirm) || !confirm) {
		send_ack(rt, id, "re" "boot", "error", 22, "requires confirm:true", NULL);
		return;
	}
	send_ack(rt, id, "re" "boot", "accepted", 0,
		 rt->cfg->dry_run_cmd ? "dry-run reset accepted" : "restarting in 1s", NULL);
	if (!rt->cfg->dry_run_cmd)
		rt->reboot_at_ms = now_ms + 1000ULL;
}

static bool handle_sys_cmd(struct cmd_runtime *rt, const char *id,
			   const char *cmd, const char *body, uint64_t now_ms)
{
	if (strcmp(cmd, "set_time") == 0) {
		handle_time_payload(rt, body, false, true, id, now_ms);
	} else if (strcmp(cmd, "oamd_restart") == 0 || strcmp(cmd, "oamd_trace") == 0) {
		handle_oamd_cmd(rt, id, cmd, body);
	} else if (strcmp(cmd, "slot_refresh") == 0) {
		handle_slot_refresh(rt, id, cmd);
	} else if (strcmp(cmd, "commit_slot") == 0) {
		handle_slot_commit(rt, id, cmd, body);
	} else if (strcmp(cmd, "diag_logs") == 0) {
		handle_diag_logs(rt, id, cmd);
	} else if (strcmp(cmd, "re" "boot") == 0) {
		handle_reset_cmd(rt, id, body, now_ms);
	} else {
		return false;
	}
	return true;
}

static void dispatch_cmd_json(struct cmd_runtime *rt, const char *body, uint64_t now_ms)
{
	char id[32] = "";
	char cmd[32] = "";

	(void)json_get_str(body, "id", id, sizeof(id));
	if (!json_get_str(body, "cmd", cmd, sizeof(cmd)))
		copy_trimmed(cmd, sizeof(cmd), body);

	if (handle_stream_cmd(rt, id, cmd, body, now_ms))
		return;
	if (handle_sys_cmd(rt, id, cmd, body, now_ms))
		return;
	send_ack(rt, id, cmd, "error", 95, "unsupported command", NULL);
}

void cmd_handle_mqtt(struct cmd_runtime *rt, const char *topic,
		     const uint8_t *payload, size_t plen, bool retained,
		     uint64_t now_ms)
{
	char body[512];
	char cmd_topic[TELEM_TOPIC_MAX];
	size_t n = plen < sizeof(body) - 1 ? plen : sizeof(body) - 1;

	memcpy(body, payload, n);
	body[n] = '\0';
	snprintf(cmd_topic, sizeof(cmd_topic), "%s/cmd", rt->cfg->prefix);

	if (strcmp(topic, cmd_topic) == 0) {
		if (!retained)
			dispatch_cmd_json(rt, body, now_ms);
		return;
	}
	if (rt->cfg->time_topic[0] && strcmp(topic, rt->cfg->time_topic) == 0)
		handle_time_payload(rt, body, retained, false, "", now_ms);
}
