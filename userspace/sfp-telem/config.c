/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _GNU_SOURCE
#include "telem.h"

#include <stdlib.h>
#include <string.h>

void cfg_defaults(struct app_cfg *cfg)
{
	memset(cfg, 0, sizeof(*cfg));
	copy_trimmed(cfg->config_path, sizeof(cfg->config_path), "/etc/config/sfp-telem.ini");
	copy_trimmed(cfg->router_ip, sizeof(cfg->router_ip), "192.168.0.2");
	cfg->router_port = 4177U;
	cfg->local_port = 4178U;
	cfg->interval_ms = 2000U;
	cfg->time_sync = true;
	cfg->time_sync_s = 3600U;
	cfg->paused = false;
	cfg->root = "";
	cfg->oneshot = false;
	cfg->allow_setclock = true;
	cfg->dry_run_cmd = false;
}

void cfg_parse_dest(struct app_cfg *cfg, const char *spec)
{
	const char *p = spec;
	const char *colon;
	char host[TELEM_STR_MED];

	if (!spec || !spec[0])
		return;
	if (strncmp(p, "udp://", 6) == 0)
		p += 6;
	colon = strrchr(p, ':');
	if (colon && colon > p) {
		size_t hlen = (size_t)(colon - p);
		int port = atoi(colon + 1);

		if (hlen >= sizeof(host))
			hlen = sizeof(host) - 1;
		memcpy(host, p, hlen);
		host[hlen] = '\0';
		copy_trimmed(cfg->router_ip, sizeof(cfg->router_ip), host);
		if (port > 0 && port <= 65535)
			cfg->router_port = (uint16_t)port;
		return;
	}
	copy_trimmed(cfg->router_ip, sizeof(cfg->router_ip), p);
}

static void strip_quotes(char *v)
{
	size_t n = strlen(v);

	if (n >= 2 && ((v[0] == '"' && v[n - 1] == '"') || (v[0] == '\'' && v[n - 1] == '\''))) {
		memmove(v, v + 1, n - 2);
		v[n - 2] = '\0';
	}
}

static bool parse_truthy(const char *v)
{
	return v[0] == '1' || v[0] == 't' || v[0] == 'y';
}

static bool valid_port(int p) { return p > 0 && p <= 65535; }

static void apply_kv_net(struct app_cfg *cfg, const char *k, const char *v)
{
	int num = atoi(v);

	if (strcmp(k, "router") == 0 || strcmp(k, "dest") == 0 || strcmp(k, "peer") == 0)
		cfg_parse_dest(cfg, v);
	else if (strcmp(k, "router_port") == 0 && valid_port(num))
		cfg->router_port = (uint16_t)num;
	else if (strcmp(k, "local_port") == 0 && valid_port(num))
		cfg->local_port = (uint16_t)num;
	else if (strcmp(k, "token") == 0)
		copy_trimmed(cfg->token, sizeof(cfg->token), v);
}

static void apply_kv_sched(struct app_cfg *cfg, const char *k, const char *v)
{
	int num = atoi(v);

	if (strcmp(k, "interval_ms") == 0 && num >= 500 && num <= 60000)
		cfg->interval_ms = (uint32_t)num;
	else if (strcmp(k, "time_sync_s") == 0 && num >= 60 && num <= 86400)
		cfg->time_sync_s = (uint32_t)num;
	else if (strcmp(k, "time_sync") == 0)
		cfg->time_sync = parse_truthy(v);
	else if (strcmp(k, "on_demand") == 0 || strcmp(k, "paused") == 0)
		cfg->paused = parse_truthy(v);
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
	apply_kv_net(cfg, key, val);
	apply_kv_sched(cfg, key, val);
}

bool cfg_load_ini(struct app_cfg *cfg, const char *path)
{
	char buf[2048];
	char *p, *nl;

	if (!path || !path[0])
		return false;
	if (read_file_buf("", path, buf, sizeof(buf)) <= 0)
		return false;
	for (p = buf; *p; p = nl + 1) {
		nl = strchr(p, '\n');
		if (nl)
			*nl = '\0';
		parse_ini_line(cfg, p);
		if (!nl)
			break;
	}
	return true;
}
