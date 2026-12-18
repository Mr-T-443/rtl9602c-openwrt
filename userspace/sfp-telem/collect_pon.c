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
	char buf[128];
	const char *p;

	if (read_file_buf(root, "/var/run/mock-ddm", buf, sizeof(buf)) <= 0)
		return;
	p = buf;
	out->ddm_ok = true;
	out->temp_mc = (int32_t)strtol(p, (char **)&p, 10);
	out->volt_uv = (int32_t)parse_u64_fast(p, &p);
	out->bias_ua = (int32_t)parse_u64_fast(p, &p);
	out->rx_uw10 = (uint32_t)parse_u64_fast(p, &p);
	out->tx_uw10 = (uint32_t)parse_u64_fast(p, &p);
	out->alarms = (uint32_t)parse_hex_fast(p, &p);
	out->warnings = (uint32_t)parse_hex_fast(p, &p);
	out->status_byte = (uint8_t)parse_hex_fast(p, &p);
	out->rx_valid = out->rx_uw10 > 0;
	out->tx_valid = out->tx_uw10 > 0;
	out->rx_mdbm = ddm_raw_to_mdbm(out->rx_uw10);
	out->tx_mdbm = ddm_raw_to_mdbm(out->tx_uw10);
	out->rx_los = (out->status_byte & 0x02) != 0;
	out->tx_fault = (out->status_byte & 0x04) != 0;
	out->tx_disable = (out->status_byte & 0x80) != 0;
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

static uint8_t read_soc_alarms(const char *root)
{
	char buf[16];
	uint8_t bits = 0;

	if (read_file_buf(root, "/sys/class/hwmon/hwmon0/temp1_max_alarm", buf, sizeof(buf)) > 0 && buf[0] > '0')
		bits |= 1U;
	if (read_file_buf(root, "/sys/class/hwmon/hwmon0/temp1_crit_alarm", buf, sizeof(buf)) > 0 && buf[0] > '0')
		bits |= 2U;
	return bits;
}

void collect_optics(struct telem_ctx *ctx, struct opt_telem *out)
{
	char buf[32];

	memset(out, 0, sizeof(*out));
	if (read_cached_fd(ctx, CFD_HWMON_TEMP, "/sys/class/hwmon/hwmon0/temp1_input", buf, sizeof(buf)) > 0)
		out->soc_temp_mc = (int32_t)parse_u64_fast(buf, NULL);
	if (!ctx->slow_loaded || (ctx->seq % 10ULL) == 0ULL)
		ctx->cached_soc_al = read_soc_alarms(ctx->root);
	out->soc_max_mc = ctx->cached_soc_max_mc;
	out->soc_crit_mc = ctx->cached_soc_crit_mc;
	out->soc_alarm_bits = ctx->cached_soc_al;

	if (ctx->root && ctx->root[0]) {
		parse_mock_ddm(ctx->root, out);
	} else {
		read_hw_ddm_basic(ctx, out);
		read_hw_ddm_power(ctx, out);
	}
}

static void parse_epon_mac_llid0(const char *s, struct epon_telem *out)
{
	const char *p = strstr(s, "reports_tx ");

	if (p)
		out->reports_tx = parse_u64_fast(p + 11, NULL);
	p = strstr(s, "gates_rx ");
	if (p)
		out->gates_rx = parse_u64_fast(p + 9, NULL);
	p = strstr(s, "frames_rx ");
	if (p)
		out->frames_rx = parse_u64_fast(p + 10, NULL);
}

static void parse_epon_mac_sync(const char *s, struct epon_telem *out)
{
	const char *p = strstr(s, "drift ");

	if (p)
		out->mac_drift = (uint32_t)parse_hex_fast(p + 6, NULL);
	p = strstr(s, "errors ");
	if (p)
		out->mac_errors = (uint32_t)parse_hex_fast(p + 7, NULL);
}

static void parse_epon_mac_line(const char *ln, struct epon_telem *out)
{
	const char *p;

	if (memcmp(ln, "mac_llid0 ", 10) == 0)
		parse_epon_mac_llid0(ln + 10, out);
	else if (memcmp(ln, "mac_llid0_frames_tx_by_queue ", 29) == 0)
		out->frames_tx_q0 = parse_u64_fast(ln + 29, NULL);
	else if (memcmp(ln, "mac_fec ", 8) == 0) {
		p = ln + 8;
		(void)parse_hex_fast(p, &p);
		out->fec_corr = parse_u64_fast(p, &p);
		(void)parse_hex_fast(p, &p);
		out->fec_uncorr = parse_u64_fast(p, NULL);
	} else if (memcmp(ln, "mac_discovery_gates_rx ", 23) == 0)
		out->disc_gates = parse_u64_fast(ln + 23, NULL);
	else if (memcmp(ln, "mac_register_req_tx ", 20) == 0)
		out->reg_req_tx = parse_u64_fast(ln + 20, NULL);
	else if (memcmp(ln, "mac_register_ack_tx ", 20) == 0)
		out->reg_ack_tx = parse_u64_fast(ln + 20, NULL);
	else if (memcmp(ln, "mac_filter other_llid ", 22) == 0) {
		out->other_llid = parse_u64_fast(ln + 22, &p);
		p = strstr(p, "crc8_errors ");
		if (p)
			out->crc8_err = parse_u64_fast(p + 12, NULL);
	} else if (memcmp(ln, "mac_sync_time ", 14) == 0)
		parse_epon_mac_sync(ln + 14, out);
}

static void parse_epon_llid_or_l(const char *ln, struct epon_telem *out)
{
	const char *p;

	if (memcmp(ln, "llid 0 valid ", 13) == 0) {
		out->llid_valid = parse_u64_fast(ln + 13, &p) != 0;
		p = strstr(p, "llid ");
		if (p)
			out->llid = (uint32_t)parse_hex_fast(p + 5, &p);
		p = strstr(p, "flows ");
		if (p)
			out->llid_flows = (uint32_t)parse_u64_fast(p + 6, NULL);
	} else if (memcmp(ln, "laser ", 6) == 0) {
		out->laser = ln[6] == '1';
	} else if (memcmp(ln, "laser_held_off ", 15) == 0) {
		out->laser_held_off = ln[15] == '1';
	} else if (memcmp(ln, "los ", 4) == 0) {
		out->los_cnt = (uint32_t)parse_u64_fast(ln + 4, NULL);
	}
}

static void parse_epon_r_line(const char *ln, struct epon_telem *out)
{
	if (memcmp(ln, "rx_sync ", 8) == 0)
		out->rx_sync = ln[8] == '1';
	else if (memcmp(ln, "rx_state ", 9) == 0)
		out->rx_state = (uint32_t)parse_hex_fast(ln + 9, NULL);
	else if (memcmp(ln, "registrations ", 14) == 0)
		out->registrations = (uint32_t)parse_u64_fast(ln + 14, NULL);
	else if (memcmp(ln, "registrations_failed ", 21) == 0)
		out->reg_failed = (uint32_t)parse_u64_fast(ln + 21, NULL);
	else if (memcmp(ln, "refused ", 8) == 0)
		out->refused = (uint32_t)parse_u64_fast(ln + 8, NULL);
}

static void parse_epon_other(const char *ln, struct epon_telem *out)
{
	if (memcmp(ln, "active ", 7) == 0)
		out->active = ln[7] == '1';
	else if (memcmp(ln, "switch_init ", 12) == 0)
		out->switch_init = ln[12] == '1';
	else if (memcmp(ln, "signal ", 7) == 0)
		out->signal = ln[7] == '1';
	else if (memcmp(ln, "signal_detect ", 14) == 0)
		out->signal_detect = ln[14] == '1';
	else if (memcmp(ln, "dying_gasp ", 11) == 0)
		out->dying_gasp = ln[11] == '1';
	else if (memcmp(ln, "data_hold ", 10) == 0)
		out->data_hold = ln[10] == '1';
	else if (memcmp(ln, "deregistered ", 13) == 0)
		out->deregistered = (uint32_t)parse_u64_fast(ln + 13, NULL);
	else if (memcmp(ln, "fec_us ", 7) == 0)
		out->fec_us = ln[7] == '1';
	else if (memcmp(ln, "fec_ds ", 7) == 0)
		out->fec_ds = ln[7] == '1';
}

static void parse_epon_oam_misc(const char *ln, struct epon_telem *out)
{
	if (memcmp(ln, "oam_rx ", 7) == 0)
		out->oam_rx = (uint32_t)parse_u64_fast(ln + 7, NULL);
	else if (memcmp(ln, "oam_tx ", 7) == 0)
		out->oam_tx = (uint32_t)parse_u64_fast(ln + 7, NULL);
	else if (memcmp(ln, "oam_rx_dropped ", 15) == 0)
		out->oam_rx_drop = (uint32_t)parse_u64_fast(ln + 15, NULL);
	else if (memcmp(ln, "oam_tx_dropped ", 15) == 0)
		out->oam_tx_drop = (uint32_t)parse_u64_fast(ln + 15, NULL);
	else if (memcmp(ln, "cdr_resets ", 11) == 0)
		out->cdr_resets = (uint32_t)parse_u64_fast(ln + 11, NULL);
	else if (memcmp(ln, "events_dropped ", 15) == 0)
		out->events_dropped = (uint32_t)parse_u64_fast(ln + 15, NULL);
	else if (memcmp(ln, "queue_drains_failed ", 20) == 0)
		out->q_drains_failed = (uint32_t)parse_u64_fast(ln + 20, NULL);
}

static void dispatch_epon_line(const char *ln, struct epon_telem *out)
{
	switch (ln[0]) {
	case 'm':
		parse_epon_mac_line(ln, out);
		break;
	case 'l':
		parse_epon_llid_or_l(ln, out);
		break;
	case 'r':
		parse_epon_r_line(ln, out);
		break;
	case 'o':
	case 'c':
	case 'e':
	case 'q':
		parse_epon_oam_misc(ln, out);
		break;
	default:
		parse_epon_other(ln, out);
		break;
	}
}

static void parse_oamd_ctc(const char *ln, struct epon_telem *out)
{
	if (memcmp(ln, "ctc_version ", 12) == 0)
		copy_trimmed(out->ctc_ver, sizeof(out->ctc_ver), ln + 12);
	else if (memcmp(ln, "ctc_get ", 8) == 0)
		out->ctc_get = (uint32_t)parse_u64_fast(ln + 8, NULL);
	else if (memcmp(ln, "ctc_set ", 8) == 0)
		out->ctc_set = (uint32_t)parse_u64_fast(ln + 8, NULL);
	else if (memcmp(ln, "ctc_get_unknown ", 16) == 0)
		out->ctc_get_unk = (uint32_t)parse_u64_fast(ln + 16, NULL);
	else if (memcmp(ln, "ctc_set_unknown ", 16) == 0)
		out->ctc_set_unk = (uint32_t)parse_u64_fast(ln + 16, NULL);
}

static void parse_oamd_line(const char *ln, struct epon_telem *out)
{
	if (ln[0] == 'c')
		parse_oamd_ctc(ln, out);
	else if (memcmp(ln, "oam_complete ", 13) == 0)
		out->oam_complete = ln[13] == '1';
	else if (memcmp(ln, "olt_oui ", 8) == 0)
		copy_trimmed(out->olt_oui, sizeof(out->olt_oui), ln + 8);
	else if (memcmp(ln, "olt_vlan_mode ", 14) == 0)
		copy_trimmed(out->vlan_mode, sizeof(out->vlan_mode), ln + 14);
	else if (memcmp(ln, "oam_unanswered ", 15) == 0)
		out->oam_unanswered = (uint32_t)parse_u64_fast(ln + 15, NULL);
	else if (memcmp(ln, "state ", 6) == 0)
		copy_trimmed(out->oam_state, sizeof(out->oam_state), ln + 6);
	else if (memcmp(ln, "auth ", 5) == 0)
		copy_trimmed(out->auth, sizeof(out->auth), ln + 5);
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

	if (read_cached_fd(ctx, CFD_EPON_STATUS, "/proc/odi_epon/status", buf, sizeof(buf)) > 0) {
		out->present = true;
		for (p = buf; *p; p = nl + 1) {
			nl = strchr(p, '\n');
			if (nl)
				*nl = '\0';
			dispatch_epon_line(p, out);
			if (!nl)
				break;
		}
	}
	if (read_file_buf(ctx->root, "/var/run/oamd.status", buf, sizeof(buf)) > 0) {
		for (p = buf; *p; p = nl + 1) {
			nl = strchr(p, '\n');
			if (nl)
				*nl = '\0';
			parse_oamd_line(p, out);
			if (!nl)
				break;
		}
	}
}

static void read_port_pkts_hw(struct telem_ctx *ctx, uint32_t port, struct port_mib *m)
{
	uint64_t v = 0;

	if (sw_mib_read(ctx, port, MIB_IF_IN_UCAST, &v) == 0)
		m->rx_pkts += v;
	if (sw_mib_read(ctx, port, MIB_IF_IN_MCAST, &v) == 0)
		m->rx_pkts += v;
	if (sw_mib_read(ctx, port, MIB_IF_IN_BCAST, &v) == 0)
		m->rx_pkts += v;
	if (sw_mib_read(ctx, port, MIB_IF_OUT_UCAST, &v) == 0)
		m->tx_pkts += v;
	if (sw_mib_read(ctx, port, MIB_IF_OUT_MCAST, &v) == 0)
		m->tx_pkts += v;
	if (sw_mib_read(ctx, port, MIB_IF_OUT_BCAST, &v) == 0)
		m->tx_pkts += v;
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
	if (memcmp(p, "ctr ", 4) != 0)
		return;
	p += 4;
	if (memcmp(p, "ifInOctets ", 11) == 0)
		m->rx_bytes = parse_u64_fast(p + 11, NULL);
	else if (memcmp(p, "etherStatsTxOctets ", 19) == 0)
		m->tx_bytes = parse_u64_fast(p + 19, NULL);
	else if (memcmp(p, "etherStatsDropEvents ", 21) == 0)
		m->drop_events = parse_u64_fast(p + 21, NULL);
	else if (memcmp(p, "etherStatsCRCAlignErrors ", 25) == 0)
		m->crc_err = parse_u64_fast(p + 25, NULL);
	else if (memcmp(p, "etherStatsRxOversizePkts ", 25) == 0)
		m->rx_oversize = parse_u64_fast(p + 25, NULL);
	else if (memcmp(p, "etherStatsTxOversizePkts ", 25) == 0)
		m->tx_oversize = parse_u64_fast(p + 25, NULL);
}

static void parse_proc_sw_mib(const char *root, struct port_mib *m)
{
	char buf[1536];
	char *p, *nl;

	if (read_file_buf(root, "/proc/odi_sw_mib", buf, sizeof(buf)) <= 0)
		return;
	m->ok = true;
	for (p = buf; *p; p = nl + 1) {
		nl = strchr(p, '\n');
		if (nl)
			*nl = '\0';
		parse_proc_mib_line(p, m);
		if (!nl)
			break;
	}
}

static uint32_t delta_kbps(uint64_t cur, uint64_t prev, uint64_t dt_ms)
{
	return (dt_ms == 0 || cur <= prev) ? 0 : (uint32_t)(((cur - prev) * 8ULL) / dt_ms);
}

static uint32_t delta_pps(uint64_t cur, uint64_t prev, uint64_t dt_ms)
{
	return (dt_ms == 0 || cur <= prev) ? 0 : (uint32_t)(((cur - prev) * 1000ULL) / dt_ms);
}

static bool read_sys_bool(const char *root, const char *rel)
{
	char buf[16];

	return read_file_buf(root, rel, buf, sizeof(buf)) > 0 &&
	       (buf[0] == '1' || buf[0] == 'Y' || buf[0] == 'y');
}

static void refresh_serdes_cache(struct telem_ctx *ctx)
{
	char buf[512];
	char *p, *nl;

	ctx->cached_host_link = read_sys_bool(ctx->root, "/sys/module/odi_switch/parameters/host_link");
	ctx->cached_host_pause = read_sys_bool(ctx->root, "/sys/module/odi_switch/parameters/host_pause");
	ctx->cached_host_autoneg = read_sys_bool(ctx->root, "/sys/module/odi_switch/parameters/host_autoneg");
	ctx->cached_host_forced = read_sys_bool(ctx->root, "/sys/module/odi_switch/parameters/host_forced");
	if (read_file_buf(ctx->root, "/sys/module/odi_switch/parameters/sfp_mirror_state",
			  buf, sizeof(buf)) > 0)
		copy_trimmed(ctx->cached_sfp_mirror, sizeof(ctx->cached_sfp_mirror), buf);

	if (read_file_buf(ctx->root, "/var/run/host-serdes", buf, sizeof(buf)) <= 0)
		return;
	for (p = buf; *p; p = nl + 1) {
		nl = strchr(p, '\n');
		if (nl)
			*nl = '\0';
		if (memcmp(p, "running=", 8) == 0)
			copy_trimmed(ctx->cached_serdes_mode, sizeof(ctx->cached_serdes_mode), p + 8);
		else if (memcmp(p, "phase=", 6) == 0)
			copy_trimmed(ctx->cached_serdes_phase, sizeof(ctx->cached_serdes_phase), p + 6);
		if (!nl)
			break;
	}
}

void collect_switch(struct telem_ctx *ctx, uint64_t now_ms, struct sw_telem *out)
{
	uint64_t dt_ms = 0;

	memset(out, 0, sizeof(*out));
	if (!ctx->slow_loaded || (ctx->seq % 10ULL) == 0ULL)
		refresh_serdes_cache(ctx);
	ctx->slow_loaded = true;

	out->host_link = ctx->cached_host_link;
	out->host_pause = ctx->cached_host_pause;
	out->host_autoneg = ctx->cached_host_autoneg;
	out->host_forced = ctx->cached_host_forced;
	copy_trimmed(out->serdes_mode, sizeof(out->serdes_mode), ctx->cached_serdes_mode);
	copy_trimmed(out->serdes_phase, sizeof(out->serdes_phase), ctx->cached_serdes_phase);
	copy_trimmed(out->sfp_mirror, sizeof(out->sfp_mirror), ctx->cached_sfp_mirror);

	collect_nic_mgmt(ctx, &out->nic);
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
