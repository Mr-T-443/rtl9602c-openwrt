/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _GNU_SOURCE
#include "telem.h"

#include <string.h>

struct jbuf {
	char *p;
	size_t cap;
	size_t len;
};

static void jb_ch(struct jbuf *b, char c)
{
	if (b->len + 1 < b->cap) {
		b->p[b->len++] = c;
		b->p[b->len] = '\0';
	}
}

static void jb_raw(struct jbuf *b, const char *s, size_t n)
{
	if (b->len + 1 >= b->cap)
		return;
	if (n > b->cap - 1 - b->len)
		n = b->cap - 1 - b->len;
	memcpy(b->p + b->len, s, n);
	b->len += n;
	b->p[b->len] = '\0';
}

#define JB_LIT(b, lit) jb_raw((b), (lit), sizeof(lit) - 1)

static void jb_u64(struct jbuf *b, uint64_t v)
{
	char tmp[24];
	size_t n = 0;

	do {
		tmp[n++] = (char)('0' + (v % 10ULL));
		v /= 10ULL;
	} while (v > 0);
	while (n > 0)
		jb_ch(b, tmp[--n]);
}

static void jb_i64(struct jbuf *b, int64_t v)
{
	if (v < 0) {
		jb_ch(b, '-');
		jb_u64(b, (uint64_t)(-(v + 1)) + 1ULL);
		return;
	}
	jb_u64(b, (uint64_t)v);
}

static void jb_b(struct jbuf *b, bool v)
{
	jb_ch(b, v ? '1' : '0');
}

static void jb_str(struct jbuf *b, const char *s)
{
	jb_ch(b, '"');
	while (s && *s && b->len + 3 < b->cap) {
		unsigned char c = (unsigned char)*s++;

		if (c == '"' || c == '\\') {
			jb_ch(b, '\\');
			jb_ch(b, (char)c);
		} else if (c == '\n') {
			JB_LIT(b, "\\n");
		} else if (c >= 0x20 && c < 0x7f) {
			jb_ch(b, (char)c);
		}
	}
	jb_ch(b, '"');
}

static void jb_fixed1(struct jbuf *b, uint32_t x10)
{
	jb_u64(b, x10 / 10U);
	jb_ch(b, '.');
	jb_ch(b, (char)('0' + (x10 % 10U)));
}

static void jb_fixed3(struct jbuf *b, int32_t milli)
{
	uint32_t v;
	uint32_t f;

	if (milli < 0) {
		jb_ch(b, '-');
		v = (uint32_t)(-(int64_t)milli);
	} else {
		v = (uint32_t)milli;
	}
	f = v % 1000U;
	jb_u64(b, v / 1000U);
	jb_ch(b, '.');
	jb_ch(b, (char)('0' + (f / 100U)));
	jb_ch(b, (char)('0' + ((f / 10U) % 10U)));
	jb_ch(b, (char)('0' + (f % 10U)));
}

static void fmt_sys(struct jbuf *b, const struct sys_telem *s)
{
	JB_LIT(b, "\"sys\":{\"ts\":"); jb_u64(b, s->epoch_s);
	JB_LIT(b, ",\"up\":"); jb_u64(b, s->uptime_s);
	JB_LIT(b, ",\"cpu\":[");
	jb_fixed1(b, s->cpu_total_x10); jb_ch(b, ',');
	jb_fixed1(b, s->cpu_user_x10); jb_ch(b, ',');
	jb_fixed1(b, s->cpu_sys_x10); jb_ch(b, ',');
	jb_fixed1(b, s->cpu_sirq_x10); jb_ch(b, ',');
	jb_fixed1(b, s->cpu_idle_x10);
	JB_LIT(b, "],\"mem\":[");
	jb_u64(b, s->mem_total_kb); jb_ch(b, ',');
	jb_u64(b, s->mem_avail_kb); jb_ch(b, ',');
	jb_u64(b, s->mem_free_kb); jb_ch(b, ',');
	jb_u64(b, s->mem_cached_kb); jb_ch(b, ',');
	jb_u64(b, s->mem_slab_kb); jb_ch(b, ',');
	jb_u64(b, s->rss_kb);
	JB_LIT(b, "],\"ld\":[");
	jb_str(b, s->load1); jb_ch(b, ',');
	jb_str(b, s->load5); jb_ch(b, ',');
	jb_str(b, s->load15);
	JB_LIT(b, "],\"sl\":[");
	jb_i64(b, s->slot_running); jb_ch(b, ',');
	jb_i64(b, s->slot_committed); jb_ch(b, ',');
	jb_i64(b, s->slot_next);
	JB_LIT(b, "],\"wdt\":[");
	jb_b(b, s->wdt.userland_ok); jb_ch(b, ',');
	jb_b(b, s->wdt.flag); jb_ch(b, ',');
	jb_u64(b, s->wdt.deadline_s); jb_ch(b, ',');
	jb_u64(b, s->wdt.clients);
	JB_LIT(b, "],\"rsp\":[");
	jb_u64(b, s->respawn_starts); jb_ch(b, ',');
	jb_u64(b, s->respawn_fast);
	JB_LIT(b, "]}");
}

static void fmt_opt(struct jbuf *b, const struct opt_telem *o)
{
	JB_LIT(b, "\"opt\":{\"ok\":"); jb_b(b, o->ddm_ok);
	JB_LIT(b, ",\"rx\":");
	if (o->rx_valid)
		jb_fixed3(b, o->rx_mdbm);
	else
		JB_LIT(b, "null");
	JB_LIT(b, ",\"tx\":");
	if (o->tx_valid)
		jb_fixed3(b, o->tx_mdbm);
	else
		JB_LIT(b, "null");
	JB_LIT(b, ",\"b\":"); jb_fixed3(b, o->bias_ua);
	JB_LIT(b, ",\"v\":"); jb_fixed3(b, o->volt_uv / 1000);
	JB_LIT(b, ",\"t\":"); jb_fixed3(b, o->temp_mc);
	JB_LIT(b, ",\"soc\":"); jb_fixed3(b, o->soc_temp_mc);
	JB_LIT(b, ",\"fl\":[");
	jb_u64(b, o->soc_alarm_bits); jb_ch(b, ',');
	jb_b(b, o->rx_los); jb_ch(b, ',');
	jb_b(b, o->tx_fault); jb_ch(b, ',');
	jb_b(b, o->tx_disable); jb_ch(b, ',');
	jb_u64(b, o->alarms); jb_ch(b, ',');
	jb_u64(b, o->warnings); jb_ch(b, ',');
	jb_u64(b, o->status_byte);
	JB_LIT(b, "]}");
}

static void fmt_epon_nums(struct jbuf *b, const struct epon_telem *e)
{
	JB_LIT(b, "\"epon\":{\"f\":[");
	jb_b(b, e->active); jb_ch(b, ','); jb_b(b, e->switch_init); jb_ch(b, ',');
	jb_b(b, e->laser); jb_ch(b, ','); jb_b(b, e->laser_held_off); jb_ch(b, ',');
	jb_b(b, e->dying_gasp); jb_ch(b, ','); jb_b(b, e->data_hold); jb_ch(b, ',');
	jb_b(b, e->signal); jb_ch(b, ','); jb_b(b, e->signal_detect); jb_ch(b, ',');
	jb_b(b, e->rx_sync); jb_ch(b, ','); jb_u64(b, e->rx_state);
	JB_LIT(b, "],\"fec\":[");
	jb_b(b, e->fec_us); jb_ch(b, ','); jb_b(b, e->fec_ds); jb_ch(b, ',');
	jb_u64(b, e->fec_corr); jb_ch(b, ','); jb_u64(b, e->fec_uncorr);
	JB_LIT(b, "],\"ll\":[");
	jb_b(b, e->llid_valid); jb_ch(b, ','); jb_u64(b, e->llid); jb_ch(b, ',');
	jb_u64(b, e->llid_flows);
	JB_LIT(b, "],\"mp\":[");
	jb_u64(b, e->disc_gates); jb_ch(b, ','); jb_u64(b, e->reg_req_tx); jb_ch(b, ',');
	jb_u64(b, e->reg_ack_tx); jb_ch(b, ','); jb_u64(b, e->other_llid); jb_ch(b, ',');
	jb_u64(b, e->crc8_err); jb_ch(b, ','); jb_u64(b, e->reports_tx); jb_ch(b, ',');
	jb_u64(b, e->gates_rx); jb_ch(b, ','); jb_u64(b, e->frames_rx); jb_ch(b, ',');
	jb_u64(b, e->frames_tx_q0); jb_ch(b, ','); jb_u64(b, e->mac_drift); jb_ch(b, ',');
	jb_u64(b, e->mac_errors);
	JB_LIT(b, "],\"ev\":[");
	jb_u64(b, e->los_cnt); jb_ch(b, ','); jb_u64(b, e->cdr_resets); jb_ch(b, ',');
	jb_u64(b, e->registrations); jb_ch(b, ','); jb_u64(b, e->reg_failed); jb_ch(b, ',');
	jb_u64(b, e->deregistered); jb_ch(b, ','); jb_u64(b, e->refused); jb_ch(b, ',');
	jb_u64(b, e->events_dropped); jb_ch(b, ','); jb_u64(b, e->q_drains_failed);
	JB_LIT(b, "]");
}

static void fmt_epon(struct jbuf *b, const struct epon_telem *e)
{
	fmt_epon_nums(b, e);
	JB_LIT(b, ",\"oam\":[");
	jb_b(b, e->oam_complete); jb_ch(b, ','); jb_u64(b, e->oam_rx); jb_ch(b, ',');
	jb_u64(b, e->oam_tx); jb_ch(b, ','); jb_u64(b, e->oam_rx_drop); jb_ch(b, ',');
	jb_u64(b, e->oam_tx_drop); jb_ch(b, ','); jb_u64(b, e->ctc_get); jb_ch(b, ',');
	jb_u64(b, e->ctc_set); jb_ch(b, ','); jb_u64(b, e->ctc_get_unk); jb_ch(b, ',');
	jb_u64(b, e->ctc_set_unk); jb_ch(b, ','); jb_u64(b, e->oam_unanswered);
	JB_LIT(b, "],\"s\":[");
	jb_str(b, e->oam_state); jb_ch(b, ',');
	jb_str(b, e->olt_oui); jb_ch(b, ',');
	jb_str(b, e->ctc_ver); jb_ch(b, ',');
	jb_str(b, e->auth); jb_ch(b, ',');
	jb_str(b, e->vlan_mode);
	JB_LIT(b, "]}");
}

static void fmt_port(struct jbuf *b, const char *name, const struct port_mib *m)
{
	jb_ch(b, '"'); jb_raw(b, name, strlen(name)); JB_LIT(b, "\":[");
	jb_b(b, m->ok); jb_ch(b, ',');
	jb_u64(b, m->rx_bytes); jb_ch(b, ','); jb_u64(b, m->tx_bytes); jb_ch(b, ',');
	jb_u64(b, m->rx_pkts); jb_ch(b, ','); jb_u64(b, m->tx_pkts); jb_ch(b, ',');
	jb_u64(b, m->rx_kbps); jb_ch(b, ','); jb_u64(b, m->tx_kbps); jb_ch(b, ',');
	jb_u64(b, m->rx_pps); jb_ch(b, ','); jb_u64(b, m->tx_pps); jb_ch(b, ',');
	jb_u64(b, m->rx_discards + m->tx_discards); jb_ch(b, ',');
	jb_u64(b, m->drop_events); jb_ch(b, ','); jb_u64(b, m->crc_err); jb_ch(b, ',');
	jb_u64(b, m->sym_err); jb_ch(b, ',');
	jb_u64(b, m->rx_oversize + m->tx_oversize); jb_ch(b, ',');
	jb_u64(b, m->rx_pause + m->tx_pause);
	jb_ch(b, ']');
}

static void fmt_sw(struct jbuf *b, const struct sw_telem *sw)
{
	JB_LIT(b, "\"sw\":{\"f\":[");
	jb_b(b, sw->host_link); jb_ch(b, ','); jb_b(b, sw->host_pause); jb_ch(b, ',');
	jb_b(b, sw->host_autoneg); jb_ch(b, ','); jb_b(b, sw->host_forced);
	JB_LIT(b, "],\"s\":[");
	jb_str(b, sw->serdes_mode); jb_ch(b, ',');
	jb_str(b, sw->serdes_phase); jb_ch(b, ',');
	jb_str(b, sw->sfp_mirror);
	JB_LIT(b, "],");
	fmt_port(b, "uni", &sw->uni); jb_ch(b, ',');
	fmt_port(b, "pon", &sw->pon);
	JB_LIT(b, ",\"nic\":[");
	jb_u64(b, sw->nic.irq_entries); jb_ch(b, ',');
	jb_u64(b, sw->nic.napi_polls); jb_ch(b, ',');
	jb_u64(b, sw->nic.rx_taken); jb_ch(b, ',');
	jb_u64(b, sw->nic.rx_pon_drop); jb_ch(b, ',');
	jb_u64(b, sw->nic.rx_missed); jb_ch(b, ',');
	jb_u64(b, sw->nic.storm_tripped); jb_ch(b, ',');
	jb_u64(b, sw->nic.br_rx_bytes); jb_ch(b, ',');
	jb_u64(b, sw->nic.br_tx_bytes); jb_ch(b, ',');
	jb_u64(b, sw->nic.br_rx_err + sw->nic.br_tx_err);
	JB_LIT(b, "]}");
}

static void fmt_clk_udp(struct jbuf *b, const struct clk_telem *c,
			const struct udp_stats *u, uint64_t now_ms)
{
	uint64_t age_s = 0;

	if (c->synced && now_ms / 1000ULL >= c->last_sync_mono_s)
		age_s = (now_ms / 1000ULL) - c->last_sync_mono_s;
	JB_LIT(b, "\"clk\":[");
	jb_b(b, c->synced); jb_ch(b, ','); jb_str(b, c->src); jb_ch(b, ',');
	jb_u64(b, c->stratum); jb_ch(b, ','); jb_i64(b, c->offset_ms); jb_ch(b, ',');
	jb_u64(b, c->rtt_ms); jb_ch(b, ','); jb_u64(b, age_s); jb_ch(b, ',');
	jb_u64(b, c->sync_count); jb_ch(b, ','); jb_u64(b, c->err_count);
	JB_LIT(b, "],\"udp\":[");
	jb_u64(b, u->tx_ok); jb_ch(b, ','); jb_u64(b, u->tx_err); jb_ch(b, ',');
	jb_u64(b, u->rx_ok); jb_ch(b, ','); jb_u64(b, u->rx_bad); jb_ch(b, ',');
	jb_u64(b, u->cmd_ok); jb_ch(b, ','); jb_u64(b, u->cmd_err); jb_ch(b, ',');
	jb_u64(b, u->interval_ms); jb_ch(b, ','); jb_b(b, u->paused);
	jb_ch(b, ']');
}

size_t format_telem_jsonl(const struct telem_sample *s, char *buf, size_t cap)
{
	struct jbuf b = { buf, cap, 0 };

	if (!buf || cap < 32)
		return 0;
	buf[0] = '\0';
	JB_LIT(&b, "{\"t\":\"telem\",\"seq\":"); jb_u64(&b, s->seq); jb_ch(&b, ',');
	fmt_sys(&b, &s->sys); jb_ch(&b, ',');
	fmt_opt(&b, &s->opt); jb_ch(&b, ',');
	fmt_epon(&b, &s->epon); jb_ch(&b, ',');
	fmt_sw(&b, &s->sw); jb_ch(&b, ',');
	fmt_clk_udp(&b, &s->clk, &s->udp, s->mono_ms);
	JB_LIT(&b, "}\n");
	return b.len;
}

size_t format_meta_jsonl(const struct telem_ctx *ctx, const struct app_cfg *cfg,
			 const struct telem_sample *s, char *buf, size_t cap)
{
	struct jbuf b = { buf, cap, 0 };
	const struct ddm_limits *l = &ctx->ddm_lim;

	if (!buf || cap < 32)
		return 0;
	buf[0] = '\0';
	JB_LIT(&b, "{\"t\":\"meta\",\"fw\":"); jb_str(&b, ctx->cached_fw);
	JB_LIT(&b, ",\"profile\":"); jb_str(&b, ctx->cached_profile);
	JB_LIT(&b, ",\"slot\":{\"r\":"); jb_i64(&b, ctx->cached_slot_run);
	JB_LIT(&b, ",\"c\":"); jb_i64(&b, ctx->cached_slot_com);
	JB_LIT(&b, ",\"n\":"); jb_i64(&b, ctx->cached_slot_nxt);
	JB_LIT(&b, ",\"other\":"); jb_str(&b, ctx->cached_other_chk);
	JB_LIT(&b, "},\"mem_tot\":"); jb_u64(&b, s->sys.mem_total_kb);
	JB_LIT(&b, ",\"iv_ms\":"); jb_u64(&b, cfg->interval_ms);
	JB_LIT(&b, ",\"tsync_s\":"); jb_u64(&b, cfg->time_sync ? cfg->time_sync_s : 0U);
	JB_LIT(&b, ",\"soc_lim\":{\"max\":"); jb_fixed3(&b, s->opt.soc_max_mc);
	JB_LIT(&b, ",\"crit\":"); jb_fixed3(&b, s->opt.soc_crit_mc);
	JB_LIT(&b, "},\"ddm\":{\"vendor\":"); jb_str(&b, l->vendor);
	JB_LIT(&b, ",\"part\":"); jb_str(&b, l->part);
	JB_LIT(&b, ",\"mon\":"); jb_u64(&b, l->mon_type);
	JB_LIT(&b, ",\"lim_ok\":"); jb_b(&b, l->ok);
	JB_LIT(&b, ",\"t_hi\":"); jb_fixed3(&b, l->temp_hi_al);
	JB_LIT(&b, ",\"t_lo\":"); jb_fixed3(&b, l->temp_lo_al);
	JB_LIT(&b, ",\"v_hi\":"); jb_fixed3(&b, l->volt_hi_al / 1000);
	JB_LIT(&b, ",\"v_lo\":"); jb_fixed3(&b, l->volt_lo_al / 1000);
	JB_LIT(&b, ",\"b_hi\":"); jb_fixed3(&b, l->bias_hi_al);
	JB_LIT(&b, ",\"tx_hi\":"); jb_fixed3(&b, l->tx_hi_al);
	JB_LIT(&b, ",\"tx_lo\":"); jb_fixed3(&b, l->tx_lo_al);
	JB_LIT(&b, ",\"rx_hi\":"); jb_fixed3(&b, l->rx_hi_al);
	JB_LIT(&b, ",\"rx_lo\":"); jb_fixed3(&b, l->rx_lo_al);
	JB_LIT(&b, "}}\n");
	return b.len;
}

size_t format_ack_jsonl(const char *id, const char *cmd, uint64_t epoch_s,
			const char *status, int rc, const char *msg,
			const char *extra_json, char *buf, size_t cap)
{
	struct jbuf b = { buf, cap, 0 };

	if (!buf || cap < 32)
		return 0;
	buf[0] = '\0';
	JB_LIT(&b, "{\"t\":\"ack\",\"id\":"); jb_str(&b, id ? id : "");
	JB_LIT(&b, ",\"cmd\":"); jb_str(&b, cmd ? cmd : "");
	JB_LIT(&b, ",\"ts\":"); jb_u64(&b, epoch_s);
	JB_LIT(&b, ",\"status\":"); jb_str(&b, status ? status : "ok");
	JB_LIT(&b, ",\"rc\":"); jb_i64(&b, rc);
	JB_LIT(&b, ",\"msg\":"); jb_str(&b, msg ? msg : "");
	if (extra_json && extra_json[0]) {
		JB_LIT(&b, ",\"data\":");
		jb_raw(&b, extra_json, strlen(extra_json));
	}
	JB_LIT(&b, "}\n");
	return b.len;
}

size_t format_time_req_jsonl(uint32_t id, int64_t t1_ms, const char *reason,
			     char *buf, size_t cap)
{
	struct jbuf b = { buf, cap, 0 };

	if (!buf || cap < 32)
		return 0;
	buf[0] = '\0';
	JB_LIT(&b, "{\"t\":\"time_req\",\"id\":"); jb_u64(&b, id);
	JB_LIT(&b, ",\"t1_ms\":"); jb_i64(&b, t1_ms);
	JB_LIT(&b, ",\"reason\":"); jb_str(&b, reason ? reason : "periodic");
	JB_LIT(&b, "}\n");
	return b.len;
}
