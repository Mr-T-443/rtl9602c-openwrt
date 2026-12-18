/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _GNU_SOURCE
#include "telem.h"

#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

uint64_t mono_now_ms(void)
{
	struct timespec ts;

	if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
		return 0;
	return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)(ts.tv_nsec / 1000000L);
}

int read_file_buf(const char *root, const char *rel, char *buf, size_t sz)
{
	char path[256];
	int fd;
	ssize_t n;

	if (!buf || sz < 2)
		return -1;
	if (root && root[0])
		snprintf(path, sizeof(path), "%s%s", root, rel);
	else
		snprintf(path, sizeof(path), "%s", rel);
	fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return -1;
	n = read(fd, buf, sz - 1);
	close(fd);
	if (n < 0)
		return -1;
	buf[n] = '\0';
	return (int)n;
}

void copy_trimmed(char *dst, size_t dsz, const char *src)
{
	size_t n;

	if (!dst || dsz == 0)
		return;
	dst[0] = '\0';
	if (!src)
		return;
	while (*src == ' ' || *src == '\t')
		src++;
	n = strcspn(src, "\r\n");
	while (n > 0 && (src[n - 1] == ' ' || src[n - 1] == '\t'))
		n--;
	if (n >= dsz)
		n = dsz - 1;
	memcpy(dst, src, n);
	dst[n] = '\0';
}

static bool parse_cpu_stat(const char *root, struct cpu_raw *out)
{
	char buf[512];
	unsigned long long u = 0, ni = 0, sy = 0, id = 0, io = 0, ir = 0, si = 0;

	memset(out, 0, sizeof(*out));
	if (read_file_buf(root, "/proc/stat", buf, sizeof(buf)) <= 0)
		return false;
	if (sscanf(buf, "cpu %llu %llu %llu %llu %llu %llu %llu",
		   &u, &ni, &sy, &id, &io, &ir, &si) < 4)
		return false;
	out->user = u;
	out->nice = ni;
	out->sys = sy;
	out->idle = id;
	out->iowait = io;
	out->irq = ir;
	out->softirq = si;
	out->valid = true;
	return true;
}

static uint32_t scale_x10(uint64_t part, uint64_t total)
{
	if (total == 0)
		return 0;
	if (part >= total)
		return 1000;
	return (uint32_t)((part * 1000ULL + (total / 2ULL)) / total);
}

static void update_cpu_pct(struct telem_ctx *ctx, struct sys_telem *out)
{
	struct cpu_raw cur;
	uint64_t du, ds, di, dsi, dt;

	if (!parse_cpu_stat(ctx->root, &cur))
		return;
	if (!ctx->prev_cpu.valid) {
		ctx->prev_cpu = cur;
		out->cpu_idle_x10 = 1000;
		return;
	}
	du = (cur.user + cur.nice) - (ctx->prev_cpu.user + ctx->prev_cpu.nice);
	ds = cur.sys - ctx->prev_cpu.sys;
	dsi = (cur.irq + cur.softirq) - (ctx->prev_cpu.irq + ctx->prev_cpu.softirq);
	di = (cur.idle + cur.iowait) - (ctx->prev_cpu.idle + ctx->prev_cpu.iowait);
	dt = du + ds + dsi + di;
	ctx->prev_cpu = cur;
	if (dt == 0) {
		out->cpu_idle_x10 = 1000;
		return;
	}
	out->cpu_user_x10 = scale_x10(du, dt);
	out->cpu_sys_x10 = scale_x10(ds, dt);
	out->cpu_sirq_x10 = scale_x10(dsi, dt);
	out->cpu_idle_x10 = scale_x10(di, dt);
	out->cpu_total_x10 = scale_x10(dt - di, dt);
}

static void parse_mem_line(const char *p, struct sys_telem *out)
{
	unsigned long val = 0;

	if (sscanf(p, "MemTotal: %lu", &val) == 1)
		out->mem_total_kb = (uint32_t)val;
	else if (sscanf(p, "MemFree: %lu", &val) == 1)
		out->mem_free_kb = (uint32_t)val;
	else if (sscanf(p, "MemAvailable: %lu", &val) == 1)
		out->mem_avail_kb = (uint32_t)val;
	else if (sscanf(p, "Cached: %lu", &val) == 1)
		out->mem_cached_kb = (uint32_t)val;
	else if (sscanf(p, "Slab: %lu", &val) == 1)
		out->mem_slab_kb = (uint32_t)val;
}

static void parse_meminfo(const char *root, struct sys_telem *out)
{
	char buf[2048];
	char *p, *nl;

	if (read_file_buf(root, "/proc/meminfo", buf, sizeof(buf)) <= 0)
		return;
	p = buf;
	while (*p) {
		nl = strchr(p, '\n');
		if (nl)
			*nl = '\0';
		parse_mem_line(p, out);
		if (!nl)
			break;
		p = nl + 1;
	}
}

static uint32_t read_self_rss_kb(void)
{
	char buf[1024];
	char *hit;
	unsigned long val = 0;

	if (read_file_buf("", "/proc/self/status", buf, sizeof(buf)) <= 0)
		return 0;
	hit = strstr(buf, "VmRSS:");
	if (hit && sscanf(hit, "VmRSS: %lu", &val) == 1)
		return (uint32_t)val;
	return 0;
}

static void parse_load_uptime(const char *root, struct sys_telem *out)
{
	char buf[128];
	unsigned long up_s = 0;

	if (read_file_buf(root, "/proc/uptime", buf, sizeof(buf)) > 0) {
		if (sscanf(buf, "%lu", &up_s) == 1)
			out->uptime_s = (uint64_t)up_s;
	}
	copy_trimmed(out->load1, sizeof(out->load1), "0.00");
	copy_trimmed(out->load5, sizeof(out->load5), "0.00");
	copy_trimmed(out->load15, sizeof(out->load15), "0.00");
	if (read_file_buf(root, "/proc/loadavg", buf, sizeof(buf)) > 0)
		sscanf(buf, "%11s %11s %11s", out->load1, out->load5, out->load15);
}

static void collect_wdt(const char *root, struct wdt_telem *w)
{
	char buf[256];
	unsigned int ok = 0, dl = 0, fl = 0;
	const char *p;

	memset(w, 0, sizeof(*w));
	if (read_file_buf(root, "/proc/odi_wdt/userland_ok", buf, sizeof(buf)) > 0) {
		if (sscanf(buf, "userland_ok=%u deadline=%u", &ok, &dl) >= 1) {
			w->userland_ok = ok != 0;
			w->deadline_s = dl;
		}
	}
	if (read_file_buf(root, "/proc/odi_wdt/watchdog_flag", buf, sizeof(buf)) > 0) {
		if (sscanf(buf, "watchdog_flag=%u", &fl) == 1)
			w->flag = fl != 0;
	}
	if (read_file_buf(root, "/proc/odi_wdt/clients", buf, sizeof(buf)) > 0) {
		for (p = buf; *p; p++) {
			if (*p == '\n')
				w->clients++;
		}
	}
}

static void collect_respawns(const char *root, struct sys_telem *out)
{
	char dir_path[256], rel[160], buf[256];
	DIR *d;
	struct dirent *de;

	if (root && root[0])
		snprintf(dir_path, sizeof(dir_path), "%s/var/run/respawn", root);
	else
		snprintf(dir_path, sizeof(dir_path), "/var/run/respawn");
	d = opendir(dir_path);
	if (!d)
		return;
	while ((de = readdir(d)) != NULL) {
		unsigned int st = 0, fs = 0;

		if (de->d_name[0] == '.')
			continue;
		snprintf(rel, sizeof(rel), "/var/run/respawn/%.64s", de->d_name);
		if (read_file_buf(root, rel, buf, sizeof(buf)) <= 0)
			continue;
		if (strstr(buf, "starts="))
			(void)sscanf(strstr(buf, "starts="), "starts=%u", &st);
		if (strstr(buf, "fast="))
			(void)sscanf(strstr(buf, "fast="), "fast=%u", &fs);
		out->respawn_starts += st;
		out->respawn_fast += fs;
	}
	closedir(d);
}

static void parse_slot_kv(struct telem_ctx *ctx, const char *line)
{
	int v;

	if (sscanf(line, "running=%d", &v) == 1)
		ctx->cached_slot_run = v;
	else if (sscanf(line, "primary_sw_commit=%d", &v) == 1)
		ctx->cached_slot_com = v;
	else if (sscanf(line, "next_boot=%d", &v) == 1)
		ctx->cached_slot_nxt = v;
	else if (strncmp(line, "other_slot_check=", 17) == 0)
		copy_trimmed(ctx->cached_other_chk, sizeof(ctx->cached_other_chk), line + 17);
}

void refresh_slot_meta(struct telem_ctx *ctx)
{
	char buf[1024];
	char *p, *nl;

	ctx->cached_slot_run = -1;
	ctx->cached_slot_com = -1;
	ctx->cached_slot_nxt = -1;
	copy_trimmed(ctx->cached_other_chk, sizeof(ctx->cached_other_chk), "unknown");
	copy_trimmed(ctx->cached_fw, sizeof(ctx->cached_fw), "unknown");
	copy_trimmed(ctx->cached_profile, sizeof(ctx->cached_profile), "headless-epon");

	if (read_file_buf(ctx->root, "/var/run/odi-slot", buf, sizeof(buf)) > 0) {
		p = buf;
		while (*p) {
			nl = strchr(p, '\n');
			if (nl)
				*nl = '\0';
			parse_slot_kv(ctx, p);
			if (!nl)
				break;
			p = nl + 1;
		}
	}
	if (read_file_buf(ctx->root, "/etc/version", buf, sizeof(buf)) > 0) {
		char *sp = strstr(buf, " -- ");

		if (sp)
			*sp = '\0';
		copy_trimmed(ctx->cached_fw, sizeof(ctx->cached_fw), buf);
	}
	if (read_file_buf(ctx->root, "/etc/odi-build", buf, sizeof(buf)) > 0) {
		char *pr = strstr(buf, "profile=");

		if (pr)
			copy_trimmed(ctx->cached_profile, sizeof(ctx->cached_profile), pr + 8);
	}
	ctx->meta_loaded = true;
}

void collect_sys(struct telem_ctx *ctx, struct sys_telem *out)
{
	struct timespec wall;

	memset(out, 0, sizeof(*out));
	if (clock_gettime(CLOCK_REALTIME, &wall) == 0 && wall.tv_sec > 0)
		out->epoch_s = (uint64_t)wall.tv_sec;
	if (!ctx->meta_loaded || ctx->cached_slot_run < 0 || (ctx->seq % 30ULL) == 0ULL)
		refresh_slot_meta(ctx);
	update_cpu_pct(ctx, out);
	parse_meminfo(ctx->root, out);
	out->rss_kb = read_self_rss_kb();
	parse_load_uptime(ctx->root, out);
	collect_wdt(ctx->root, &out->wdt);
	collect_respawns(ctx->root, out);
	out->slot_running = ctx->cached_slot_run;
	out->slot_committed = ctx->cached_slot_com;
	out->slot_next = ctx->cached_slot_nxt;
	copy_trimmed(out->other_slot_check, sizeof(out->other_slot_check), ctx->cached_other_chk);
	copy_trimmed(out->firmware, sizeof(out->firmware), ctx->cached_fw);
	copy_trimmed(out->profile, sizeof(out->profile), ctx->cached_profile);
}

static void parse_nic_line(const char *ln, struct nic_telem *out)
{
	unsigned long long v = 0;

	if (sscanf(ln, "irq_entries %llu", &v) == 1)
		out->irq_entries = v;
	else if (sscanf(ln, "napi_polls %llu", &v) == 1)
		out->napi_polls = v;
	else if (sscanf(ln, "rx_taken %llu", &v) == 1)
		out->rx_taken = v;
	else if (sscanf(ln, "rx_pon_dropped %llu", &v) == 1)
		out->rx_pon_drop = v;
	else if (sscanf(ln, "rx_missed %llu", &v) == 1)
		out->rx_missed = v;
	else if (sscanf(ln, "storm_tripped %llu", &v) == 1)
		out->storm_tripped = (uint32_t)v;
}

static void parse_br0_dev(const char *root, struct nic_telem *out)
{
	char buf[2048];
	char *p, *nl;

	if (read_file_buf(root, "/proc/net/dev", buf, sizeof(buf)) <= 0)
		return;
	p = buf;
	while (*p) {
		unsigned long long rb = 0, rp = 0, re = 0, rd = 0;
		unsigned long long tb = 0, tp = 0, te = 0, td = 0;

		nl = strchr(p, '\n');
		if (nl)
			*nl = '\0';
		while (*p == ' ')
			p++;
		if (strncmp(p, "br0:", 4) == 0 &&
		    sscanf(p + 4, "%llu %llu %llu %llu %*u %*u %*u %*u %llu %llu %llu %llu",
			   &rb, &rp, &re, &rd, &tb, &tp, &te, &td) == 8) {
			out->br_rx_bytes = rb;
			out->br_tx_bytes = tb;
			out->br_rx_err = re + rd;
			out->br_tx_err = te + td;
			break;
		}
		if (!nl)
			break;
		p = nl + 1;
	}
}

void collect_nic_mgmt(const char *root, struct nic_telem *out)
{
	char buf[1024];
	char *p, *nl;

	memset(out, 0, sizeof(*out));
	if (read_file_buf(root, "/proc/odi_nic", buf, sizeof(buf)) > 0) {
		out->ok = true;
		p = buf;
		while (*p) {
			nl = strchr(p, '\n');
			if (nl)
				*nl = '\0';
			parse_nic_line(p, out);
			if (!nl)
				break;
			p = nl + 1;
		}
	}
	parse_br0_dev(root, out);
}
