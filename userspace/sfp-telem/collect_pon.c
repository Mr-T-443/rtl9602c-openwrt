/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _GNU_SOURCE
#include "telem.h"
#include "odi_hw.h"

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

static int sw_open_fd(struct telem_ctx *ctx)
{
	if (ctx->root && ctx->root[0])
		return -1;
	if (ctx->sw_fd < 0)
		ctx->sw_fd = open(ODI_SW_DEV_PATH, O_RDWR | O_CLOEXEC);
	return ctx->sw_fd;
}

static int sw_ddm_read(struct telem_ctx *ctx, uint32_t sel, uint8_t raw[24])
{
	struct odi_sw_ddm req;
	int fd = sw_open_fd(ctx);

	if (fd < 0)
		return -1;
	memset(&req, 0, sizeof(req));
	req.type = sel;
	if (ioctl(fd, ODI_SW_IOC_DDM_GET, &req) != 0)
		return -1;
	memcpy(raw, req.raw, 24);
	return 0;
}

static int sw_mib_read(struct telem_ctx *ctx, uint32_t port, uint32_t ctr, uint64_t *val)
{
	struct odi_sw_mib req;
	int fd = sw_open_fd(ctx);

	if (fd < 0)
		return -1;
	req.port = port;
	req.counter = ctr;
	req.value = 0;
	if (ioctl(fd, ODI_SW_IOC_MIB_GET, &req) != 0)
		return -1;
	*val = req.value;
	return 0;
}

static uint16_t be16_at(const uint8_t *p)
{
	return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

static int highest_bit_u32(uint32_t x)
{
	int n = -1;

	while (x) {
		n++;
		x >>= 1;
	}
	return n;
}

static int64_t log2_q30(uint32_t x)
{
	int e = highest_bit_u32(x);
	uint32_t m = x << (31 - e);
	int64_t r = (int64_t)e << 30;
	int i;

	for (i = 0; i < 30; i++) {
		uint64_t sq = (uint64_t)m * (uint64_t)m;

		sq >>= 31;
		if (sq >> 32) {
			sq >>= 1;
			r += (uint32_t)1U << (29 - i);
		}
		m = (uint32_t)sq;
	}
	return r;
}

int32_t ddm_raw_to_mdbm(uint32_t raw_uw10)
{
	int64_t l2, l10_q30, milli;

	if (raw_uw10 == 0)
		return -99000;
	l2 = log2_q30(raw_uw10);
	l10_q30 = (l2 * 323228497LL + (1LL << 29)) >> 30;
	l10_q30 -= (int64_t)4 << 30;
	milli = (l10_q30 * 10000LL + (1LL << 29)) >> 30;
	return (int32_t)milli;
}

static void copy_ddm_ascii(char *dst, size_t dsz, const uint8_t raw[24])
{
	size_t n = 16;

	while (n > 0 && (raw[n - 1] == ' ' || raw[n - 1] == '\0'))
		n--;
	if (n >= dsz)
		n = dsz - 1;
	memcpy(dst, raw, n);
	dst[n] = '\0';
}

static int32_t raw_temp_mc(uint16_t w)
{
	return (int32_t)(((int64_t)(int16_t)w * 1000LL) / 256LL);
}

void collect_ddm_limits(struct telem_ctx *ctx, struct ddm_limits *lim)
{
	uint8_t raw[24], a[24], b[24];

	memset(lim, 0, sizeof(*lim));
	copy_trimmed(lim->vendor, sizeof(lim->vendor), "unknown");
	copy_trimmed(lim->part, sizeof(lim->part), "unknown");

	if (sw_ddm_read(ctx, DDM_VENDOR_NAME, raw) == 0)
		copy_ddm_ascii(lim->vendor, sizeof(lim->vendor), raw);
	if (sw_ddm_read(ctx, DDM_PART_NUMBER, raw) == 0)
		copy_ddm_ascii(lim->part, sizeof(lim->part), raw);
	if (sw_ddm_read(ctx, DDM_MONITOR_TYPE, raw) == 0)
		lim->mon_type = raw[0];
	if (sw_ddm_read(ctx, DDM_LIMITS_A, a) == 0 && sw_ddm_read(ctx, DDM_LIMITS_B, b) == 0) {
		lim->ok = true;
		lim->temp_hi_al = raw_temp_mc(be16_at(a + 0));
		lim->temp_lo_al = raw_temp_mc(be16_at(a + 2));
		lim->temp_hi_wn = raw_temp_mc(be16_at(a + 4));
		lim->temp_lo_wn = raw_temp_mc(be16_at(a + 6));
		lim->volt_hi_al = (int32_t)be16_at(a + 8) * 100;
		lim->volt_lo_al = (int32_t)be16_at(a + 10) * 100;
		lim->bias_hi_al = (int32_t)be16_at(a + 16) * 2000;
		lim->tx_hi_al = ddm_raw_to_mdbm(be16_at(b + 0));
		lim->tx_lo_al = ddm_raw_to_mdbm(be16_at(b + 2));
		lim->rx_hi_al = ddm_raw_to_mdbm(be16_at(b + 8));
		lim->rx_lo_al = ddm_raw_to_mdbm(be16_at(b + 10));
	}
}

static void parse_mock_ddm(const char *root, struct opt_telem *out)
{
	char buf[256];
	int t = 0, v = 0, b = 0, rx = 0, tx = 0, al = 0, wn = 0, sb = 0;

	if (read_file_buf(root, "/var/run/mock-ddm", buf, sizeof(buf)) <= 0)
		return;
	if (sscanf(buf, "%d %d %d %d %d %x %x %x",
		   &t, &v, &b, &rx, &tx, &al, &wn, &sb) >= 5) {
		out->ddm_ok = true;
		out->temp_mc = t;
		out->volt_uv = v;
		out->bias_ua = b;
		out->rx_uw10 = (uint32_t)rx;
		out->tx_uw10 = (uint32_t)tx;
		out->rx_valid = rx > 0;
		out->tx_valid = tx > 0;
		out->rx_mdbm = ddm_raw_to_mdbm(out->rx_uw10);
		out->tx_mdbm = ddm_raw_to_mdbm(out->tx_uw10);
		out->alarms = (uint32_t)al;
		out->warnings = (uint32_t)wn;
		out->status_byte = (uint8_t)sb;
		out->rx_los = (sb & 0x02) != 0;
		out->tx_fault = (sb & 0x04) != 0;
		out->tx_disable = (sb & 0x80) != 0;
	}
}

static void read_hw_ddm_basic(struct telem_ctx *ctx, struct opt_telem *out)
{
	uint8_t raw[24];

	if (sw_ddm_read(ctx, DDM_TEMPERATURE, raw) == 0) {
		out->temp_mc = raw_temp_mc(be16_at(raw));
		out->ddm_ok = true;
	}
	if (sw_ddm_read(ctx, DDM_VOLTAGE, raw) == 0)
		out->volt_uv = (int32_t)be16_at(raw) * 100;
	if (sw_ddm_read(ctx, DDM_BIAS_CURRENT, raw) == 0)
		out->bias_ua = (int32_t)be16_at(raw) * 2000;
}

static void read_hw_ddm_power(struct telem_ctx *ctx, struct opt_telem *out)
{
	uint8_t raw[24];

	if (sw_ddm_read(ctx, DDM_TX_POWER, raw) == 0) {
		out->tx_uw10 = be16_at(raw);
		out->tx_valid = out->tx_uw10 > 0;
		out->tx_mdbm = ddm_raw_to_mdbm(out->tx_uw10);
	}
	if (sw_ddm_read(ctx, DDM_RX_POWER, raw) == 0) {
		out->rx_uw10 = be16_at(raw);
		out->rx_valid = out->rx_uw10 > 0;
		out->rx_mdbm = ddm_raw_to_mdbm(out->rx_uw10);
	}
	if (sw_ddm_read(ctx, DDM_ALARM_STATUS, raw) == 0) {
		out->status_byte = raw[0];
		out->rx_los = (raw[0] & 0x02) != 0;
		out->tx_fault = (raw[0] & 0x04) != 0;
		out->tx_disable = (raw[0] & 0x80) != 0;
		out->alarms = ((uint32_t)raw[2] << 8) | raw[3];
		out->warnings = ((uint32_t)raw[6] << 8) | raw[7];
	}
}

static long read_sys_long(const char *root, const char *rel, long defv)
{
	char buf[64];
	long v = defv;

	if (read_file_buf(root, rel, buf, sizeof(buf)) > 0)
		(void)sscanf(buf, "%ld", &v);
	return v;
}

void collect_optics(struct telem_ctx *ctx, struct opt_telem *out)
{
	memset(out, 0, sizeof(*out));
	out->soc_temp_mc = (int32_t)read_sys_long(ctx->root, "/sys/class/hwmon/hwmon0/temp1_input", 0);
	out->soc_max_mc = (int32_t)read_sys_long(ctx->root, "/sys/class/hwmon/hwmon0/temp1_max", 95000);
	out->soc_crit_mc = (int32_t)read_sys_long(ctx->root, "/sys/class/hwmon/hwmon0/temp1_crit", 110000);
	if (read_sys_long(ctx->root, "/sys/class/hwmon/hwmon0/temp1_max_alarm", 0) > 0)
		out->soc_alarm_bits |= 1U;
	if (read_sys_long(ctx->root, "/sys/class/hwmon/hwmon0/temp1_crit_alarm", 0) > 0)
		out->soc_alarm_bits |= 2U;

	if (ctx->root && ctx->root[0]) {
		parse_mock_ddm(ctx->root, out);
	} else {
		read_hw_ddm_basic(ctx, out);
		read_hw_ddm_power(ctx, out);
	}
}

static void parse_epon_flags_a(const char *ln, struct epon_telem *out)
{
	unsigned int u1 = 0;

	if (sscanf(ln, "active %u", &u1) == 1)
		out->active = u1 != 0;
	else if (sscanf(ln, "switch_init %u", &u1) == 1)
		out->switch_init = u1 != 0;
	else if (sscanf(ln, "laser %u", &u1) == 1)
		out->laser = u1 != 0;
	else if (sscanf(ln, "laser_held_off %u", &u1) == 1)
		out->laser_held_off = u1 != 0;
	else if (sscanf(ln, "dying_gasp %u", &u1) == 1)
		out->dying_gasp = u1 != 0;
	else if (sscanf(ln, "data_hold %u", &u1) == 1)
		out->data_hold = u1 != 0;
}

static void parse_epon_flags_b(const char *ln, struct epon_telem *out)
{
	unsigned int u1 = 0;

	if (sscanf(ln, "signal %u", &u1) == 1)
		out->signal = u1 != 0;
	else if (sscanf(ln, "signal_detect %u", &u1) == 1)
		out->signal_detect = u1 != 0;
	else if (sscanf(ln, "rx_sync %u", &u1) == 1)
		out->rx_sync = u1 != 0;
	else if (sscanf(ln, "rx_state 0x%x", &u1) == 1)
		out->rx_state = u1;
	else if (sscanf(ln, "fec_us %u", &u1) == 1)
		out->fec_us = u1 != 0;
	else if (sscanf(ln, "fec_ds %u", &u1) == 1)
		out->fec_ds = u1 != 0;
}

static void parse_epon_mac(const char *ln, struct epon_telem *out)
{
	unsigned int u1 = 0, u2 = 0, u3 = 0;
	unsigned long long ll1 = 0, ll2 = 0, ll3 = 0, ll4 = 0;
	char mac_skip[32];

	if (sscanf(ln, "llid 0 valid %u llid 0x%x mac %31s flows %u",
		   &u1, &u2, mac_skip, &u3) == 4) {
		out->llid_valid = u1 != 0;
		out->llid = u2;
		out->llid_flows = u3;
	} else if (sscanf(ln, "mac_llid0 reports_tx %llu gates_rx %llu frames_rx %llu",
			  &ll1, &ll2, &ll3) == 3) {
		out->reports_tx = ll1;
		out->gates_rx = ll2;
		out->frames_rx = ll3;
	} else if (sscanf(ln, "mac_fec 0x%*x %llu 0x%*x %llu", &ll1, &ll2) == 2) {
		out->fec_corr = ll1;
		out->fec_uncorr = ll2;
	} else if (sscanf(ln, "mac_discovery_gates_rx %llu", &ll1) == 1) {
		out->disc_gates = ll1;
	} else if (sscanf(ln, "mac_register_req_tx %llu", &ll1) == 1) {
		out->reg_req_tx = ll1;
	} else if (sscanf(ln, "mac_register_ack_tx %llu", &ll1) == 1) {
		out->reg_ack_tx = ll1;
	} else if (sscanf(ln, "mac_filter other_llid %llu 0x%*x %llu 0x%*x %llu crc8_errors %llu",
			  &ll1, &ll2, &ll3, &ll4) == 4) {
		out->other_llid = ll1;
		out->crc8_err = ll4;
	} else if (sscanf(ln, "mac_llid0_frames_tx_by_queue %llu", &ll1) == 1) {
		out->frames_tx_q0 = ll1;
	} else if (sscanf(ln, "mac_sync_time 0x%*x laser_time 0x%*x drift 0x%x errors 0x%x",
			  &u1, &u2) == 2) {
		out->mac_drift = u1;
		out->mac_errors = u2;
	}
}

static void parse_epon_cnt_a(const char *ln, struct epon_telem *out)
{
	unsigned int u1 = 0;

	if (sscanf(ln, "los %u", &u1) == 1)
		out->los_cnt = u1;
	else if (sscanf(ln, "cdr_resets %u", &u1) == 1)
		out->cdr_resets = u1;
	else if (sscanf(ln, "registrations %u", &u1) == 1)
		out->registrations = u1;
	else if (sscanf(ln, "registrations_failed %u", &u1) == 1)
		out->reg_failed = u1;
	else if (sscanf(ln, "deregistered %u", &u1) == 1)
		out->deregistered = u1;
	else if (sscanf(ln, "refused %u", &u1) == 1)
		out->refused = u1;
}

static void parse_epon_cnt_b(const char *ln, struct epon_telem *out)
{
	unsigned int u1 = 0;

	if (sscanf(ln, "oam_rx %u", &u1) == 1)
		out->oam_rx = u1;
	else if (sscanf(ln, "oam_tx %u", &u1) == 1)
		out->oam_tx = u1;
	else if (sscanf(ln, "oam_rx_dropped %u", &u1) == 1)
		out->oam_rx_drop = u1;
	else if (sscanf(ln, "oam_tx_dropped %u", &u1) == 1)
		out->oam_tx_drop = u1;
	else if (sscanf(ln, "events_dropped %u", &u1) == 1)
		out->events_dropped = u1;
	else if (sscanf(ln, "queue_drains_failed %u", &u1) == 1)
		out->q_drains_failed = u1;
}

static void parse_oamd_str(const char *ln, struct epon_telem *out)
{
	if (strncmp(ln, "state ", 6) == 0)
		copy_trimmed(out->oam_state, sizeof(out->oam_state), ln + 6);
	else if (strncmp(ln, "olt_oui ", 8) == 0)
		copy_trimmed(out->olt_oui, sizeof(out->olt_oui), ln + 8);
	else if (strncmp(ln, "ctc_version ", 12) == 0)
		copy_trimmed(out->ctc_ver, sizeof(out->ctc_ver), ln + 12);
	else if (strncmp(ln, "auth ", 5) == 0)
		copy_trimmed(out->auth, sizeof(out->auth), ln + 5);
	else if (strncmp(ln, "olt_vlan_mode ", 14) == 0)
		copy_trimmed(out->vlan_mode, sizeof(out->vlan_mode), ln + 14);
}

static void parse_oamd_cnt(const char *ln, struct epon_telem *out)
{
	unsigned int u1 = 0;

	if (sscanf(ln, "oam_complete %u", &u1) == 1)
		out->oam_complete = u1 != 0;
	else if (sscanf(ln, "ctc_get %u", &u1) == 1)
		out->ctc_get = u1;
	else if (sscanf(ln, "ctc_set %u", &u1) == 1)
		out->ctc_set = u1;
	else if (sscanf(ln, "ctc_get_unknown %u", &u1) == 1)
		out->ctc_get_unk = u1;
	else if (sscanf(ln, "ctc_set_unknown %u", &u1) == 1)
		out->ctc_set_unk = u1;
	else if (sscanf(ln, "oam_unanswered %u", &u1) == 1)
		out->oam_unanswered = u1;
}

void collect_epon(struct telem_ctx *ctx, struct epon_telem *out)
{
	char buf[3072];
	char *p, *nl;

	memset(out, 0, sizeof(*out));
	copy_trimmed(out->oam_state, sizeof(out->oam_state), "unknown");
	copy_trimmed(out->olt_oui, sizeof(out->olt_oui), "none");
	copy_trimmed(out->ctc_ver, sizeof(out->ctc_ver), "none");
	copy_trimmed(out->auth, sizeof(out->auth), "none");
	copy_trimmed(out->vlan_mode, sizeof(out->vlan_mode), "transparent");

	if (read_file_buf(ctx->root, "/proc/odi_epon/status", buf, sizeof(buf)) > 0) {
		out->present = true;
		p = buf;
		while (*p) {
			nl = strchr(p, '\n');
			if (nl)
				*nl = '\0';
			parse_epon_flags_a(p, out);
			parse_epon_flags_b(p, out);
			parse_epon_mac(p, out);
			parse_epon_cnt_a(p, out);
			parse_epon_cnt_b(p, out);
			if (!nl)
				break;
			p = nl + 1;
		}
	}
	if (read_file_buf(ctx->root, "/var/run/oamd.status", buf, sizeof(buf)) > 0) {
		p = buf;
		while (*p) {
			nl = strchr(p, '\n');
			if (nl)
				*nl = '\0';
			parse_oamd_str(p, out);
			parse_oamd_cnt(p, out);
			if (!nl)
				break;
			p = nl + 1;
		}
	}
}

static void read_port_pkts_hw(struct telem_ctx *ctx, uint32_t port, struct port_mib *m)
{
	uint64_t v = 0;

	if (sw_mib_read(ctx, port, MIB_IF_IN_UCAST, &v) == 0)
		m->rx_pkts += v;
	if (sw_mib_read(ctx, port, MIB_IF_IN_MCAST, &v) == 0) {
		m->rx_mcast = v;
		m->rx_pkts += v;
	}
	if (sw_mib_read(ctx, port, MIB_IF_IN_BCAST, &v) == 0) {
		m->rx_bcast = v;
		m->rx_pkts += v;
	}
	if (sw_mib_read(ctx, port, MIB_IF_OUT_UCAST, &v) == 0)
		m->tx_pkts += v;
	if (sw_mib_read(ctx, port, MIB_IF_OUT_MCAST, &v) == 0) {
		m->tx_mcast = v;
		m->tx_pkts += v;
	}
	if (sw_mib_read(ctx, port, MIB_IF_OUT_BCAST, &v) == 0) {
		m->tx_bcast = v;
		m->tx_pkts += v;
	}
}

static void read_port_errs_hw(struct telem_ctx *ctx, uint32_t port, struct port_mib *m)
{
	uint64_t v = 0;

	if (sw_mib_read(ctx, port, MIB_TP_IN_DISCARDS, &v) == 0)
		m->rx_discards = v;
	if (sw_mib_read(ctx, port, MIB_IF_OUT_DISCARDS, &v) == 0)
		m->tx_discards = v;
	if (sw_mib_read(ctx, port, MIB_DROP_EVENTS, &v) == 0)
		m->drop_events = v;
	if (sw_mib_read(ctx, port, MIB_CRC_ALIGN_ERR, &v) == 0)
		m->crc_err = v;
	if (sw_mib_read(ctx, port, MIB_SYMBOL_ERR, &v) == 0)
		m->sym_err = v;
	if (sw_mib_read(ctx, port, MIB_IN_PAUSE, &v) == 0)
		m->rx_pause = v;
	if (sw_mib_read(ctx, port, MIB_OUT_PAUSE, &v) == 0)
		m->tx_pause = v;
	if (sw_mib_read(ctx, port, MIB_RX_OVERSIZE, &v) == 0)
		m->rx_oversize = v;
	if (sw_mib_read(ctx, port, MIB_TX_OVERSIZE, &v) == 0)
		m->tx_oversize = v;
}

static void read_port_mib_hw(struct telem_ctx *ctx, uint32_t port, struct port_mib *m)
{
	if (sw_mib_read(ctx, port, MIB_IF_IN_OCTETS, &m->rx_bytes) != 0)
		return;
	m->ok = true;
	sw_mib_read(ctx, port, MIB_IF_OUT_OCTETS, &m->tx_bytes);
	read_port_pkts_hw(ctx, port, m);
	read_port_errs_hw(ctx, port, m);
}

static void parse_proc_mib_line(const char *p, struct port_mib *m)
{
	unsigned long long v = 0;

	if (sscanf(p, "ctr ifInOctets %llu", &v) == 1)
		m->rx_bytes = v;
	else if (sscanf(p, "ctr etherStatsTxOctets %llu", &v) == 1)
		m->tx_bytes = v;
	else if (sscanf(p, "ctr etherStatsDropEvents %llu", &v) == 1)
		m->drop_events = v;
	else if (sscanf(p, "ctr etherStatsCRCAlignErrors %llu", &v) == 1)
		m->crc_err = v;
	else if (sscanf(p, "ctr ifInBroadcastPkts %llu", &v) == 1)
		m->rx_bcast = v;
	else if (sscanf(p, "ctr etherStatsTxBroadcastPkts %llu", &v) == 1)
		m->tx_bcast = v;
	else if (sscanf(p, "ctr etherStatsRxOversizePkts %llu", &v) == 1)
		m->rx_oversize = v;
	else if (sscanf(p, "ctr etherStatsTxOversizePkts %llu", &v) == 1)
		m->tx_oversize = v;
}

static void parse_proc_sw_mib(const char *root, struct port_mib *m)
{
	char buf[2048];
	char *p, *nl;

	if (read_file_buf(root, "/proc/odi_sw_mib", buf, sizeof(buf)) <= 0)
		return;
	m->ok = true;
	p = buf;
	while (*p) {
		nl = strchr(p, '\n');
		if (nl)
			*nl = '\0';
		parse_proc_mib_line(p, m);
		if (!nl)
			break;
		p = nl + 1;
	}
}

static uint32_t delta_kbps(uint64_t cur, uint64_t prev, uint64_t dt_ms)
{
	if (dt_ms == 0 || cur <= prev)
		return 0;
	return (uint32_t)(((cur - prev) * 8ULL) / dt_ms);
}

static uint32_t delta_pps(uint64_t cur, uint64_t prev, uint64_t dt_ms)
{
	if (dt_ms == 0 || cur <= prev)
		return 0;
	return (uint32_t)(((cur - prev) * 1000ULL) / dt_ms);
}

static bool read_sys_bool(const char *root, const char *rel)
{
	char buf[16];

	if (read_file_buf(root, rel, buf, sizeof(buf)) <= 0)
		return false;
	return buf[0] == '1' || buf[0] == 'Y' || buf[0] == 'y';
}

static void read_serdes_state(const char *root, struct sw_telem *out)
{
	char buf[512];
	char *p, *nl;

	copy_trimmed(out->serdes_mode, sizeof(out->serdes_mode), "unknown");
	copy_trimmed(out->serdes_phase, sizeof(out->serdes_phase), "unknown");
	copy_trimmed(out->sfp_mirror, sizeof(out->sfp_mirror), "unknown");

	out->host_link = read_sys_bool(root, "/sys/module/odi_switch/parameters/host_link");
	out->host_pause = read_sys_bool(root, "/sys/module/odi_switch/parameters/host_pause");
	out->host_autoneg = read_sys_bool(root, "/sys/module/odi_switch/parameters/host_autoneg");
	out->host_forced = read_sys_bool(root, "/sys/module/odi_switch/parameters/host_forced");
	if (read_file_buf(root, "/sys/module/odi_switch/parameters/sfp_mirror_state",
			  buf, sizeof(buf)) > 0)
		copy_trimmed(out->sfp_mirror, sizeof(out->sfp_mirror), buf);

	if (read_file_buf(root, "/var/run/host-serdes", buf, sizeof(buf)) <= 0)
		return;
	p = buf;
	while (*p) {
		nl = strchr(p, '\n');
		if (nl)
			*nl = '\0';
		if (strncmp(p, "running=", 8) == 0)
			copy_trimmed(out->serdes_mode, sizeof(out->serdes_mode), p + 8);
		else if (strncmp(p, "phase=", 6) == 0)
			copy_trimmed(out->serdes_phase, sizeof(out->serdes_phase), p + 6);
		if (!nl)
			break;
		p = nl + 1;
	}
}

void collect_switch(struct telem_ctx *ctx, uint64_t now_ms, struct sw_telem *out)
{
	uint64_t dt_ms = 0;

	memset(out, 0, sizeof(*out));
	read_serdes_state(ctx->root, out);
	collect_nic_mgmt(ctx->root, &out->nic);
	read_port_mib_hw(ctx, 0, &out->uni);
	read_port_mib_hw(ctx, 2, &out->pon);
	if (!out->uni.ok)
		parse_proc_sw_mib(ctx->root, &out->uni);

	if (ctx->prev_mib_ok && now_ms > ctx->prev_mono_ms) {
		dt_ms = now_ms - ctx->prev_mono_ms;
		out->uni.rx_kbps = delta_kbps(out->uni.rx_bytes, ctx->prev_uni_rx_b, dt_ms);
		out->uni.tx_kbps = delta_kbps(out->uni.tx_bytes, ctx->prev_uni_tx_b, dt_ms);
		out->uni.rx_pps = delta_pps(out->uni.rx_pkts, ctx->prev_uni_rx_p, dt_ms);
		out->uni.tx_pps = delta_pps(out->uni.tx_pkts, ctx->prev_uni_tx_p, dt_ms);
		out->pon.rx_kbps = delta_kbps(out->pon.rx_bytes, ctx->prev_pon_rx_b, dt_ms);
		out->pon.tx_kbps = delta_kbps(out->pon.tx_bytes, ctx->prev_pon_tx_b, dt_ms);
		out->pon.rx_pps = delta_pps(out->pon.rx_pkts, ctx->prev_pon_rx_p, dt_ms);
		out->pon.tx_pps = delta_pps(out->pon.tx_pkts, ctx->prev_pon_tx_p, dt_ms);
	}
	ctx->prev_mono_ms = now_ms;
	ctx->prev_uni_rx_b = out->uni.rx_bytes;
	ctx->prev_uni_tx_b = out->uni.tx_bytes;
	ctx->prev_uni_rx_p = out->uni.rx_pkts;
	ctx->prev_uni_tx_p = out->uni.tx_pkts;
	ctx->prev_pon_rx_b = out->pon.rx_bytes;
	ctx->prev_pon_tx_b = out->pon.tx_bytes;
	ctx->prev_pon_rx_p = out->pon.rx_pkts;
	ctx->prev_pon_tx_p = out->pon.tx_pkts;
	ctx->prev_mib_ok = true;
}
