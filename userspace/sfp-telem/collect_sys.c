/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _GNU_SOURCE
#include "telem.h"

#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

void ctx_init(struct telem_ctx *ctx, const char *root)
{
	int i;

	memset(ctx, 0, sizeof(*ctx));
	ctx->root = root ? root : "";
	ctx->sw_fd = -1;
	for (i = 0; i < CFD_COUNT; i++)
		ctx->fds[i] = -1;
	ctx->cached_slot_run = -1;
	ctx->cached_slot_com = -1;
	ctx->cached_slot_nxt = -1;
	ctx->cached_soc_max_mc = 95000;
	ctx->cached_soc_crit_mc = 110000;
	copy_trimmed(ctx->cached_other_chk, sizeof(ctx->cached_other_chk), "unknown");
	copy_trimmed(ctx->cached_fw, sizeof(ctx->cached_fw), "unknown");
	copy_trimmed(ctx->cached_profile, sizeof(ctx->cached_profile), "headless-epon");
	copy_trimmed(ctx->cached_serdes_mode, sizeof(ctx->cached_serdes_mode), "unknown");
	copy_trimmed(ctx->cached_serdes_phase, sizeof(ctx->cached_serdes_phase), "unknown");
	copy_trimmed(ctx->cached_sfp_mirror, sizeof(ctx->cached_sfp_mirror), "unknown");
}

void ctx_close(struct telem_ctx *ctx)
{
	int i;

	if (ctx->sw_fd >= 0) {
		close(ctx->sw_fd);
		ctx->sw_fd = -1;
	}
	for (i = 0; i < CFD_COUNT; i++) {
		if (ctx->fds[i] >= 0) {
			close(ctx->fds[i]);
			ctx->fds[i] = -1;
		}
	}
}

uint64_t mono_now_ms(void)
{
	struct timespec ts;

	if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
		return 0;
	return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)(ts.tv_nsec / 1000000L);
}

int64_t wall_now_ms(void)
{
	struct timeval tv;

	if (gettimeofday(&tv, NULL) != 0)
		return 0;
	return (int64_t)tv.tv_sec * 1000LL + (int64_t)(tv.tv_usec / 1000L);
}

static void build_path(char *dst, size_t cap, const char *root, const char *rel)
{
	if (root && root[0])
		snprintf(dst, cap, "%s%s", root, rel);
	else
		snprintf(dst, cap, "%s", rel);
}

int read_file_buf(const char *root, const char *rel, char *buf, size_t sz)
{
	char path[256];
	int fd;
	ssize_t n;

	if (!buf || sz < 2)
		return -1;
	build_path(path, sizeof(path), root, rel);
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

int read_cached_fd(struct telem_ctx *ctx, enum cached_fd_id id, const char *rel, char *buf, size_t sz)
{
	char path[256];
	ssize_t n;

	if (!buf || sz < 2 || id >= CFD_COUNT)
		return -1;
	if (ctx->fds[id] < 0) {
		build_path(path, sizeof(path), ctx->root, rel);
		ctx->fds[id] = open(path, O_RDONLY | O_CLOEXEC);
		if (ctx->fds[id] < 0)
			return -1;
	}
	n = pread(ctx->fds[id], buf, sz - 1, 0);
	if (n < 0) {
		close(ctx->fds[id]);
		ctx->fds[id] = -1;
		return -1;
	}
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

uint64_t parse_u64_fast(const char *p, const char **endp)
{
	uint64_t v = 0;

	while (*p == ' ' || *p == '\t')
		p++;
	while ((unsigned)(*p - '0') < 10U) {
		v = v * 10ULL + (uint64_t)(*p - '0');
		p++;
	}
	if (endp)
		*endp = p;
	return v;
}

static int hex_nibble(unsigned c)
{
	if (c >= '0' && c <= '9')
		return (int)(c - '0');
	if (c >= 'a' && c <= 'f')
		return (int)(c - 'a' + 10U);
	if (c >= 'A' && c <= 'F')
		return (int)(c - 'A' + 10U);
	return -1;
}

uint64_t parse_hex_fast(const char *p, const char **endp)
{
	uint64_t v = 0;
	int d;

	while (*p == ' ' || *p == '\t')
		p++;
	if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X'))
		p += 2;
	while ((d = hex_nibble((unsigned char)*p)) >= 0) {
		v = (v << 4) | (uint64_t)d;
		p++;
	}
	if (endp)
		*endp = p;
	return v;
}

static bool parse_cpu_stat(struct telem_ctx *ctx, struct cpu_raw *out)
{
	char buf[256];
	const char *p;

	memset(out, 0, sizeof(*out));
	if (read_cached_fd(ctx, CFD_STAT, "/proc/stat", buf, sizeof(buf)) <= 0)
		return false;
	if (memcmp(buf, "cpu ", 4) != 0)
		return false;
	p = buf + 4;
	out->user = parse_u64_fast(p, &p);
	out->nice = parse_u64_fast(p, &p);
	out->sys = parse_u64_fast(p, &p);
	out->idle = parse_u64_fast(p, &p);
	out->iowait = parse_u64_fast(p, &p);
	out->irq = parse_u64_fast(p, &p);
	out->softirq = parse_u64_fast(p, &p);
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

	if (!parse_cpu_stat(ctx, &cur))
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
	if (p[0] == 'M') {
		if (memcmp(p, "MemTotal:", 9) == 0)
			out->mem_total_kb = (uint32_t)parse_u64_fast(p + 9, NULL);
		else if (memcmp(p, "MemFree:", 8) == 0)
			out->mem_free_kb = (uint32_t)parse_u64_fast(p + 8, NULL);
		else if (memcmp(p, "MemAvailable:", 13) == 0)
			out->mem_avail_kb = (uint32_t)parse_u64_fast(p + 13, NULL);
	} else if (p[0] == 'C' && memcmp(p, "Cached:", 7) == 0) {
		out->mem_cached_kb = (uint32_t)parse_u64_fast(p + 7, NULL);
	} else if (p[0] == 'S' && memcmp(p, "Slab:", 5) == 0) {
		out->mem_slab_kb = (uint32_t)parse_u64_fast(p + 5, NULL);
	}
}

static void parse_meminfo(struct telem_ctx *ctx, struct sys_telem *out)
{
	char buf[1536];
	char *p, *nl;

	if (read_cached_fd(ctx, CFD_MEMINFO, "/proc/meminfo", buf, sizeof(buf)) <= 0)
		return;
	for (p = buf; *p; p = nl + 1) {
		nl = strchr(p, '\n');
		if (nl)
			*nl = '\0';
		parse_mem_line(p, out);
		if (!nl)
			break;
	}
}

static uint32_t read_self_rss_kb(struct telem_ctx *ctx)
{
	char buf[1024];
	char *hit;

	if (read_cached_fd(ctx, CFD_SELF_STATUS, "/proc/self/status", buf, sizeof(buf)) <= 0)
		return 0;
	hit = strstr(buf, "VmRSS:");
	return hit ? (uint32_t)parse_u64_fast(hit + 6, NULL) : 0;
}

static void copy_tok(char *dst, size_t cap, const char **pp)
{
	const char *p = *pp;
	size_t n = 0;

	while (*p == ' ' || *p == '\t')
		p++;
	while (*p && *p != ' ' && *p != '\t' && *p != '\n' && n + 1 < cap)
		dst[n++] = *p++;
	dst[n] = '\0';
	*pp = p;
}

static void parse_load_uptime(struct telem_ctx *ctx, struct sys_telem *out)
{
	char buf[128];
	const char *p;

	if (read_cached_fd(ctx, CFD_UPTIME, "/proc/uptime", buf, sizeof(buf)) > 0)
		out->uptime_s = parse_u64_fast(buf, NULL);
	copy_trimmed(out->load1, sizeof(out->load1), "0.00");
	copy_trimmed(out->load5, sizeof(out->load5), "0.00");
	copy_trimmed(out->load15, sizeof(out->load15), "0.00");
	if (read_cached_fd(ctx, CFD_LOADAVG, "/proc/loadavg", buf, sizeof(buf)) > 0) {
		p = buf;
		copy_tok(out->load1, sizeof(out->load1), &p);
		copy_tok(out->load5, sizeof(out->load5), &p);
		copy_tok(out->load15, sizeof(out->load15), &p);
	}
}

static void collect_wdt(struct telem_ctx *ctx, struct wdt_telem *w)
{
	char buf[128];
	const char *p;

	memset(w, 0, sizeof(*w));
	if (read_cached_fd(ctx, CFD_WDT_OK, "/proc/odi_wdt/userland_ok", buf, sizeof(buf)) > 0) {
		p = strstr(buf, "userland_ok=");
		if (p)
			w->userland_ok = parse_u64_fast(p + 12, NULL) != 0;
		p = strstr(buf, "deadline=");
		if (p)
			w->deadline_s = (uint32_t)parse_u64_fast(p + 9, NULL);
	}
	if (read_cached_fd(ctx, CFD_WDT_FLAG, "/proc/odi_wdt/watchdog_flag", buf, sizeof(buf)) > 0) {
		p = strstr(buf, "watchdog_flag=");
		if (p)
			w->flag = parse_u64_fast(p + 14, NULL) != 0;
	}
	if (read_file_buf(ctx->root, "/proc/odi_wdt/clients", buf, sizeof(buf)) > 0) {
		for (p = buf; *p; p++) {
			if (*p == '\n')
				w->clients++;
		}
	}
}

static void collect_respawns(const char *root, uint32_t *starts, uint32_t *fast)
{
	char dir_path[256], rel[160], buf[256];
	DIR *d;
	struct dirent *de;

	*starts = 0;
	*fast = 0;
	build_path(dir_path, sizeof(dir_path), root, "/var/run/respawn");
	d = opendir(dir_path);
	if (!d)
		return;
	while ((de = readdir(d)) != NULL) {
		const char *p;

		if (de->d_name[0] == '.')
			continue;
		snprintf(rel, sizeof(rel), "/var/run/respawn/%.64s", de->d_name);
		if (read_file_buf(root, rel, buf, sizeof(buf)) <= 0)
			continue;
		p = strstr(buf, "starts=");
		if (p)
			*starts += (uint32_t)parse_u64_fast(p + 7, NULL);
		p = strstr(buf, "fast=");
		if (p)
			*fast += (uint32_t)parse_u64_fast(p + 5, NULL);
	}
	closedir(d);
}

static void parse_slot_kv(struct telem_ctx *ctx, const char *ln)
{
	if (memcmp(ln, "running=", 8) == 0)
		ctx->cached_slot_run = atoi(ln + 8);
	else if (memcmp(ln, "primary_sw_commit=", 18) == 0)
		ctx->cached_slot_com = atoi(ln + 18);
	else if (memcmp(ln, "next_boot=", 10) == 0)
		ctx->cached_slot_nxt = atoi(ln + 10);
	else if (memcmp(ln, "other_slot_check=", 17) == 0)
		copy_trimmed(ctx->cached_other_chk, sizeof(ctx->cached_other_chk), ln + 17);
}

static void read_static_build_info(struct telem_ctx *ctx)
{
	char buf[256];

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
	if (read_file_buf(ctx->root, "/sys/class/hwmon/hwmon0/temp1_max", buf, sizeof(buf)) > 0)
		ctx->cached_soc_max_mc = atoi(buf);
	if (read_file_buf(ctx->root, "/sys/class/hwmon/hwmon0/temp1_crit", buf, sizeof(buf)) > 0)
		ctx->cached_soc_crit_mc = atoi(buf);
}

void refresh_slot_meta(struct telem_ctx *ctx)
{
	char buf[1024];
	char *p, *nl;

	if (!ctx->meta_loaded)
		read_static_build_info(ctx);
	ctx->cached_slot_run = -1;
	ctx->cached_slot_com = -1;
	ctx->cached_slot_nxt = -1;
	copy_trimmed(ctx->cached_other_chk, sizeof(ctx->cached_other_chk), "unknown");
	if (read_file_buf(ctx->root, "/var/run/odi-slot", buf, sizeof(buf)) > 0) {
		for (p = buf; *p; p = nl + 1) {
			nl = strchr(p, '\n');
			if (nl)
				*nl = '\0';
			parse_slot_kv(ctx, p);
			if (!nl)
				break;
		}
	}
	ctx->meta_loaded = true;
}

void collect_sys(struct telem_ctx *ctx, struct sys_telem *out)
{
	struct timespec wall;
	bool do_slow = !ctx->slow_loaded || (ctx->seq % 10ULL) == 0ULL;

	memset(out, 0, sizeof(*out));
	if (clock_gettime(CLOCK_REALTIME, &wall) == 0 && wall.tv_sec > 0)
		out->epoch_s = (uint64_t)wall.tv_sec;
	if (!ctx->meta_loaded || ctx->cached_slot_run < 0 || (ctx->seq % 15ULL) == 0ULL)
		refresh_slot_meta(ctx);
	update_cpu_pct(ctx, out);
	parse_meminfo(ctx, out);
	parse_load_uptime(ctx, out);
	if (do_slow) {
		ctx->cached_rss_kb = read_self_rss_kb(ctx);
		collect_wdt(ctx, &ctx->cached_wdt);
		collect_respawns(ctx->root, &ctx->cached_rsp_st, &ctx->cached_rsp_fast);
	}
	out->rss_kb = ctx->cached_rss_kb;
	out->wdt = ctx->cached_wdt;
	out->respawn_starts = ctx->cached_rsp_st;
	out->respawn_fast = ctx->cached_rsp_fast;
	out->slot_running = ctx->cached_slot_run;
	out->slot_committed = ctx->cached_slot_com;
	out->slot_next = ctx->cached_slot_nxt;
	copy_trimmed(out->other_slot_check, sizeof(out->other_slot_check), ctx->cached_other_chk);
	copy_trimmed(out->firmware, sizeof(out->firmware), ctx->cached_fw);
	copy_trimmed(out->profile, sizeof(out->profile), ctx->cached_profile);
}

static void parse_nic_line(const char *ln, struct nic_telem *out)
{
	if (memcmp(ln, "irq_entries ", 12) == 0)
		out->irq_entries = parse_u64_fast(ln + 12, NULL);
	else if (memcmp(ln, "napi_polls ", 11) == 0)
		out->napi_polls = parse_u64_fast(ln + 11, NULL);
	else if (memcmp(ln, "storm_tripped ", 14) == 0)
		out->storm_tripped = (uint32_t)parse_u64_fast(ln + 14, NULL);
	else if (memcmp(ln, "rx_taken ", 9) == 0)
		out->rx_taken = parse_u64_fast(ln + 9, NULL);
	else if (memcmp(ln, "rx_pon_dropped ", 15) == 0)
		out->rx_pon_drop = parse_u64_fast(ln + 15, NULL);
	else if (memcmp(ln, "rx_missed ", 10) == 0)
		out->rx_missed = parse_u64_fast(ln + 10, NULL);
}

static void parse_br0_dev(struct telem_ctx *ctx, struct nic_telem *out)
{
	char buf[1536];
	char *hit;
	const char *p;
	uint64_t rb, re, rd, tb, te, td;

	if (read_cached_fd(ctx, CFD_NET_DEV, "/proc/net/dev", buf, sizeof(buf)) <= 0)
		return;
	hit = strstr(buf, "br0:");
	if (!hit)
		return;
	p = hit + 4;
	rb = parse_u64_fast(p, &p);
	(void)parse_u64_fast(p, &p); /* rx pkts */
	re = parse_u64_fast(p, &p);
	rd = parse_u64_fast(p, &p);
	(void)parse_u64_fast(p, &p); /* fifo */
	(void)parse_u64_fast(p, &p); /* frame */
	(void)parse_u64_fast(p, &p); /* comp */
	(void)parse_u64_fast(p, &p); /* mcast */
	tb = parse_u64_fast(p, &p);
	(void)parse_u64_fast(p, &p); /* tx pkts */
	te = parse_u64_fast(p, &p);
	td = parse_u64_fast(p, &p);
	out->br_rx_bytes = rb;
	out->br_tx_bytes = tb;
	out->br_rx_err = re + rd;
	out->br_tx_err = te + td;
}

void collect_nic_mgmt(struct telem_ctx *ctx, struct nic_telem *out)
{
	char buf[768];
	char *p, *nl;

	memset(out, 0, sizeof(*out));
	if (read_cached_fd(ctx, CFD_ODI_NIC, "/proc/odi_nic", buf, sizeof(buf)) > 0) {
		out->ok = true;
		for (p = buf; *p; p = nl + 1) {
			nl = strchr(p, '\n');
			if (nl)
				*nl = '\0';
			parse_nic_line(p, out);
			if (!nl)
				break;
		}
	}
	parse_br0_dev(ctx, out);
}
