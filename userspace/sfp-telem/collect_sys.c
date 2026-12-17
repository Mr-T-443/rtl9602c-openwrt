/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _GNU_SOURCE
#include "telem.h"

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

static void load_static_meta(struct telem_ctx *ctx)
{
	char buf[1024];
	char *p, *nl;

	ctx->cached_slot_run = -1;
	ctx->cached_slot_com = -1;
	ctx->cached_slot_nxt = -1;
	copy_trimmed(ctx->cached_other_chk, sizeof(ctx->cached_other_chk), "unknown");
	copy_trimmed(ctx->cached_fw, sizeof(ctx->cached_fw), "unknown");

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
	ctx->meta_loaded = true;
}

void collect_sys(struct telem_ctx *ctx, struct sys_telem *out)
{
	struct timespec wall;

	memset(out, 0, sizeof(*out));
	if (clock_gettime(CLOCK_REALTIME, &wall) == 0 && wall.tv_sec > 0)
		out->epoch_s = (uint64_t)wall.tv_sec;
	if (!ctx->meta_loaded || ctx->cached_slot_run < 0 || (ctx->seq % 15ULL) == 0ULL)
		load_static_meta(ctx);
	update_cpu_pct(ctx, out);
	parse_meminfo(ctx->root, out);
	parse_load_uptime(ctx->root, out);
	out->slot_running = ctx->cached_slot_run;
	out->slot_committed = ctx->cached_slot_com;
	out->slot_next = ctx->cached_slot_nxt;
	copy_trimmed(out->other_slot_check, sizeof(out->other_slot_check), ctx->cached_other_chk);
	copy_trimmed(out->firmware, sizeof(out->firmware), ctx->cached_fw);
}
