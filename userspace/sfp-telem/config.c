/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _GNU_SOURCE
#include "telem.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

const char *time_mode_name(enum time_sync_mode m)
{
	switch (m) {
	case TIME_MODE_SNTP:
		return "sntp";
	case TIME_MODE_MQTT:
		return "mqtt";
	case TIME_MODE_OFF:
		return "off";
	default:
		return "both";
	}
}

void cfg_defaults(struct app_cfg *cfg)
{
	memset(cfg, 0, sizeof(*cfg));
	copy_trimmed(cfg->config_path, sizeof(cfg->config_path), "/etc/config/sfp-telem.ini");
	copy_trimmed(cfg->broker, sizeof(cfg->broker), "192.168.0.2");
	cfg->port = 1883U;
	copy_trimmed(cfg->client_id, sizeof(cfg->client_id), "rtl9602c-sfp");
	copy_trimmed(cfg->prefix, sizeof(cfg->prefix), "sfp/onu");
	copy_trimmed(cfg->time_topic, sizeof(cfg->time_topic), "sfp/onu/time");
	copy_trimmed(cfg->ntp_server, sizeof(cfg->ntp_server), "192.168.0.2");
	cfg->ntp_port = 123U;
	cfg->interval_ms = 2000U;
	cfg->keepalive_s = 30U;
	cfg->time_mode = TIME_MODE_BOTH;
	cfg->paused = false;
	cfg->root = "";
	cfg->oneshot = false;
	cfg->allow_setclock = true;
	cfg->dry_run_cmd = false;
}

void cfg_parse_broker_spec(struct app_cfg *cfg, const char *spec)
{
	const char *p = spec;
	const char *colon;
	char host[TELEM_STR_MED];

	if (!spec || !spec[0])
		return;
	if (strncmp(p, "mqtt://", 7) == 0)
		p += 7;
	else if (strncmp(p, "tcp://", 6) == 0)
		p += 6;
	colon = strrchr(p, ':');
	if (colon && colon > p) {
		size_t hlen = (size_t)(colon - p);
		int port = atoi(colon + 1);

		if (hlen >= sizeof(host))
			hlen = sizeof(host) - 1;
		memcpy(host, p, hlen);
		host[hlen] = '\0';
		copy_trimmed(cfg->broker, sizeof(cfg->broker), host);
		if (port > 0 && port <= 65535)
			cfg->port = (uint16_t)port;
		return;
	}
	copy_trimmed(cfg->broker, sizeof(cfg->broker), p);
}

static enum time_sync_mode parse_time_mode(const char *v)
{
	if (strcmp(v, "sntp") == 0)
		return TIME_MODE_SNTP;
	if (strcmp(v, "mqtt") == 0)
		return TIME_MODE_MQTT;
	if (strcmp(v, "off") == 0 || strcmp(v, "none") == 0)
		return TIME_MODE_OFF;
	return TIME_MODE_BOTH;
}

static void strip_quotes(char *v)
{
	size_t n = strlen(v);

	if (n >= 2 && ((v[0] == '"' && v[n - 1] == '"') || (v[0] == '\'' && v[n - 1] == '\''))) {
		memmove(v, v + 1, n - 2);
		v[n - 2] = '\0';
	}
}

static void apply_kv_broker(struct app_cfg *cfg, const char *k, const char *v)
{
	if (strcmp(k, "broker") == 0 || strcmp(k, "host") == 0) {
		cfg_parse_broker_spec(cfg, v);
	} else if (strcmp(k, "port") == 0) {
		int p = atoi(v);
		if (p > 0 && p <= 65535)
			cfg->port = (uint16_t)p;
	} else if (strcmp(k, "client_id") == 0) {
		copy_trimmed(cfg->client_id, sizeof(cfg->client_id), v);
	} else if (strcmp(k, "prefix") == 0 || strcmp(k, "topic_prefix") == 0) {
		copy_trimmed(cfg->prefix, sizeof(cfg->prefix), v);
	}
}

static void apply_kv_auth(struct app_cfg *cfg, const char *k, const char *v)
{
	if (strcmp(k, "user") == 0 || strcmp(k, "username") == 0)
		copy_trimmed(cfg->user, sizeof(cfg->user), v);
	else if (strcmp(k, "pass") == 0 || strcmp(k, "password") == 0)
		copy_trimmed(cfg->pass, sizeof(cfg->pass), v);
}

static bool parse_truthy(const char *v)
{
	return v[0] == '1' || v[0] == 't' || v[0] == 'y';
}

static void apply_kv_timing(struct app_cfg *cfg, const char *k, const char *v)
{
	int num = atoi(v);

	if (strcmp(k, "interval_ms") == 0 && num >= 500 && num <= 60000)
		cfg->interval_ms = (uint32_t)num;
	else if (strcmp(k, "keepalive_s") == 0 && num >= 5 && num <= 300)
		cfg->keepalive_s = (uint16_t)num;
	else if (strcmp(k, "on_demand") == 0 || strcmp(k, "paused") == 0)
		cfg->paused = parse_truthy(v);
}

static void apply_kv_time(struct app_cfg *cfg, const char *k, const char *v)
{
	if (strcmp(k, "time_mode") == 0)
		cfg->time_mode = parse_time_mode(v);
	else if (strcmp(k, "ntp_server") == 0)
		copy_trimmed(cfg->ntp_server, sizeof(cfg->ntp_server), v);
	else if (strcmp(k, "time_topic") == 0)
		copy_trimmed(cfg->time_topic, sizeof(cfg->time_topic), v);
}

static char *find_kv_sep(char *ln)
{
	char *eq = strchr(ln, '=');
	char *col = strchr(ln, ':');

	if (eq && (!col || eq < col))
		return eq;
	return col;
}

static void parse_ini_line(struct app_cfg *cfg, char *ln)
{
	char *sep;
	char key[48], val[128];

	while (*ln == ' ' || *ln == '\t')
		ln++;
	if (*ln == '\0' || *ln == '#' || *ln == ';' || *ln == '[')
		return;
	sep = find_kv_sep(ln);
	if (!sep)
		return;
	*sep = '\0';
	copy_trimmed(key, sizeof(key), ln);
	copy_trimmed(val, sizeof(val), sep + 1);
	strip_quotes(val);
	apply_kv_broker(cfg, key, val);
	apply_kv_auth(cfg, key, val);
	apply_kv_timing(cfg, key, val);
	apply_kv_time(cfg, key, val);
}

bool cfg_load_ini(struct app_cfg *cfg, const char *path)
{
	char buf[2048];
	char *p, *nl;

	if (!path || !path[0])
		return false;
	if (read_file_buf("", path, buf, sizeof(buf)) <= 0)
		return false;
	p = buf;
	while (*p) {
		nl = strchr(p, '\n');
		if (nl)
			*nl = '\0';
		parse_ini_line(cfg, p);
		if (!nl)
			break;
		p = nl + 1;
	}
	return true;
}
