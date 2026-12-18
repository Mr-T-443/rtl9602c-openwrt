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

	return (clock_gettime(CLOCK_REALTIME, &ts) == 0 && ts.tv_sec > 0) ? (uint64_t)ts.tv_sec : 0;
}

static const char *json_find_val(const char *json, const char *key)
{
	char pat[48];
	size_t plen;
	const char *p = json;

	plen = (size_t)snprintf(pat, sizeof(pat), "\"%s\"", key);
	while ((p = strstr(p, pat)) != NULL) {
		const char *q = p + plen;

		while (*q == ' ' || *q == '\t')
			q++;
		if (*q == ':') {
			q++;
			while (*q == ' ' || *q == '\t')
				q++;
			return q;
		}
		p += plen;
	}
	return NULL;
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
	const char *p = json_find_val(json, key);
	char *end = NULL;

	if (!p || (*p != '-' && !isdigit((unsigned char)*p)))
		return false;
	*out = strtoll(p, &end, 10);
	return end != p;
}

static bool json_get_bool(const char *json, const char *key, bool *out)
{
	const char *p = json_find_val(json, key);

	if (!p)
		return false;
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
	char buf[TELEM_ACK_MAX];
	size_t n = format_ack_jsonl(id, cmd, wall_epoch_s(), status, rc, msg, extra_json, buf, sizeof(buf));

	if (n > 0)
		(void)udp_send_jsonl(rt->peer, buf, n);
	if (rc == 0)
		rt->peer->stats.cmd_ok++;
	else
		rt->peer->stats.cmd_err++;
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
	char raw[1100], esc[1250], *src;
	size_t len, pos = 0, i;
	int n = read_file_buf(rt->cfg->root, "/var/log/services.log", raw, sizeof(raw));

	if (n <= 0) {
		send_ack(rt, id, cmd, "ok", 0, "empty", "{\"log\":\"\"}");
		return;
	}
	len = (size_t)n;
	src = (len > 820) ? (raw + len - 820) : raw;
	scrub_mac_inplace(src);
	memcpy(esc, "{\"log\":\"", 8);
	pos = 8;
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

static void handle_set_time(struct cmd_runtime *rt, const char *id, const char *body, uint64_t now_ms)
{
	long long ep = 0, ms = 0, st = 6;
	int32_t off_ms = 0;
	char extra[96];

	(void)json_get_ll(body, "epoch", &ep);
	(void)json_get_ll(body, "ms", &ms);
	(void)json_get_ll(body, "stratum", &st);
	if (ms < 0 || ms > 999)
		ms = 0;
	if (!udp_apply_external_epoch(rt->peer, ep * 1000LL + ms, (uint8_t)st, "udp-push", now_ms, &off_ms)) {
		send_ack(rt, id, "set_time", "error", 22, "invalid epoch", NULL);
		return;
	}
	snprintf(extra, sizeof(extra), "{\"off_ms\":%d,\"epoch\":%lld}", (int)off_ms, ep);
	send_ack(rt, id, "set_time", "ok", 0, "clock synced via udp", extra);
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

static bool validate_commit_req(const struct cmd_runtime *rt, const char *body, int *slot_out)
{
	long long req = -1;
	bool confirm = false;

	if (!json_get_bool(body, "confirm", &confirm) || !confirm)
		return false;
	if (!json_get_ll(body, "slot", &req) || (req != 0 && req != 1))
		return false;
	if (req != (long long)rt->ctx->cached_slot_run)
		return false;
	*slot_out = (int)req;
	return true;
}

static void handle_slot_cmd(struct cmd_runtime *rt, const char *id, const char *cmd, const char *body)
{
	char *argv_slot[] = { "/bin/sh", "/etc/scripts/slot-state.sh", NULL };
	char slot_arg[4];
	char *argv_com[] = { "/bin/nv", "commit", slot_arg, NULL };
	int slot = -1, rc = 0;

	if (strcmp(cmd, "slot_refresh") == 0) {
		if (!rt->cfg->dry_run_cmd)
			rc = run_argv_bounded(argv_slot);
		refresh_slot_meta(rt->ctx);
		rt->request_meta_now = true;
		send_ack(rt, id, cmd, rc == 0 ? "ok" : "error", rc, "slot state refreshed", NULL);
		return;
	}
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
	rt->peer->stats.interval_ms = (uint32_t)ms;
	rt->request_meta_now = true;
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
		rt->peer->stats.paused = rt->cfg->paused;
		send_ack(rt, id, cmd, "ok", 0, rt->cfg->paused ? "telemetry paused" : "telemetry resumed", NULL);
		return true;
	}
	if (strcmp(cmd, "set_interval") == 0) {
		handle_interval_cmd(rt, id, body);
		return true;
	}
	if (strcmp(cmd, "sync_time") == 0) {
		udp_time_trigger(rt->peer, now_ms, "cmd");
		send_ack(rt, id, cmd, "ok", 0, "udp time sync requested", NULL);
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
	if (strcmp(cmd, "set_time") == 0)
		handle_set_time(rt, id, body, now_ms);
	else if (strcmp(cmd, "oamd_restart") == 0 || strcmp(cmd, "oamd_trace") == 0)
		handle_oamd_cmd(rt, id, cmd, body);
	else if (strcmp(cmd, "slot_refresh") == 0 || strcmp(cmd, "commit_slot") == 0)
		handle_slot_cmd(rt, id, cmd, body);
	else if (strcmp(cmd, "diag_logs") == 0)
		handle_diag_logs(rt, id, cmd);
	else if (strcmp(cmd, "re" "boot") == 0)
		handle_reset_cmd(rt, id, body, now_ms);
	else
		return false;
	return true;
}

static void handle_time_rsp(struct cmd_runtime *rt, const char *body, uint64_t now_ms)
{
	long long id = 0, t1 = 0, t2 = 0, t3 = 0, st = 4;

	if (!json_get_ll(body, "id", &id) || !json_get_ll(body, "t1_ms", &t1) ||
	    !json_get_ll(body, "t2_ms", &t2) || !json_get_ll(body, "t3_ms", &t3))
		return;
	(void)json_get_ll(body, "stratum", &st);
	(void)udp_apply_time_rsp(rt->peer, (uint32_t)id, t1, t2, t3, (uint8_t)st, now_ms);
}

static bool token_ok(const struct app_cfg *cfg, const char *body)
{
	char tok[TELEM_STR_MED];

	if (!cfg->token[0])
		return true;
	return json_get_str(body, "tok", tok, sizeof(tok)) && strcmp(tok, cfg->token) == 0;
}

static void handle_time_set_pkt(struct cmd_runtime *rt, const char *body, uint64_t now_ms)
{
	long long ep = 0, ms = 0, st = 6;

	if (!token_ok(rt->cfg, body) || !json_get_ll(body, "epoch", &ep))
		return;
	(void)json_get_ll(body, "ms", &ms);
	(void)json_get_ll(body, "stratum", &st);
	if (ms < 0 || ms > 999)
		ms = 0;
	(void)udp_apply_external_epoch(rt->peer, ep * 1000LL + ms, (uint8_t)st, "udp-push", now_ms, NULL);
}

void cmd_handle_datagram(struct cmd_runtime *rt, const char *body, uint64_t now_ms)
{
	char ptype[24] = "", id[32] = "", cmd[32] = "";

	(void)json_get_str(body, "t", ptype, sizeof(ptype));
	if (strcmp(ptype, "time_rsp") == 0) {
		handle_time_rsp(rt, body, now_ms);
		return;
	}
	if (strcmp(ptype, "time_set") == 0) {
		handle_time_set_pkt(rt, body, now_ms);
		return;
	}
	if (!token_ok(rt->cfg, body)) {
		rt->peer->stats.rx_bad++;
		send_ack(rt, "", "auth", "error", 13, "invalid token", NULL);
		return;
	}
	(void)json_get_str(body, "id", id, sizeof(id));
	if (!json_get_str(body, "cmd", cmd, sizeof(cmd)))
		copy_trimmed(cmd, sizeof(cmd), body);
	if (handle_stream_cmd(rt, id, cmd, body, now_ms) || handle_sys_cmd(rt, id, cmd, body, now_ms))
		return;
	send_ack(rt, id, cmd, "error", 95, "unsupported command", NULL);
}
