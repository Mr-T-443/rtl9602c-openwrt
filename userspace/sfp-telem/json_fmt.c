/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _GNU_SOURCE
#include "telem.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

static const char *bstr(bool v) { return v ? "true" : "false"; }

struct jbuf {
	char *p;
	size_t cap;
	size_t len;
};

static void jb_printf(struct jbuf *b, const char *fmt, ...)
{
	va_list ap;
	int n;

	if (b->len + 1 >= b->cap)
		return;
	va_start(ap, fmt);
	n = vsnprintf(b->p + b->len, b->cap - b->len, fmt, ap);
	va_end(ap);
	if (n <= 0)
		return;
	if ((size_t)n >= b->cap - b->len)
		b->len = b->cap - 1;
	else
		b->len += (size_t)n;
}

static void jb_str(struct jbuf *b, const char *s)
{
	jb_printf(b, "\"");
	while (s && *s && b->len + 3 < b->cap) {
		unsigned char c = (unsigned char)*s++;

		if (c == '"' || c == '\\') {
			jb_printf(b, "\\%c", (char)c);
		} else if (c == '\n') {
			jb_printf(b, "\\n");
		} else if (c >= 0x20 && c < 0x7f) {
			b->p[b->len++] = (char)c;
			b->p[b->len] = '\0';
		}
	}
	jb_printf(b, "\"");
}

static void jb_fixed3(struct jbuf *b, int32_t milli)
{
	int32_t v = milli;

	if (v < 0) {
		jb_printf(b, "-");
		v = -v;
	}
	jb_printf(b, "%d.%03d", (int)(v / 1000), (int)(v % 1000));
}

static void jb_fixed1(struct jbuf *b, uint32_t x10)
{
	jb_printf(b, "%u.%u", (unsigned)(x10 / 10U), (unsigned)(x10 % 10U));
}

static void fmt_sys(struct jbuf *b, const struct sys_telem *s)
{
	jb_printf(b, "\"sys\":{\"ts\":%llu,\"up\":%llu,\"cpu\":{\"t\":",
		  (unsigned long long)s->epoch_s, (unsigned long long)s->uptime_s);
	jb_fixed1(b, s->cpu_total_x10);
	jb_printf(b, ",\"u\":");
	jb_fixed1(b, s->cpu_user_x10);
	jb_printf(b, ",\"s\":");
	jb_fixed1(b, s->cpu_sys_x10);
	jb_printf(b, ",\"si\":");
	jb_fixed1(b, s->cpu_sirq_x10);
	jb_printf(b, ",\"i\":");
	jb_fixed1(b, s->cpu_idle_x10);
	jb_printf(b, "},\"mem\":{\"tot\":%u,\"avail\":%u,\"free\":%u,\"cache\":%u,\"slab\":%u,\"rss\":%u},"
		     "\"load\":[",
		  s->mem_total_kb, s->mem_avail_kb, s->mem_free_kb,
		  s->mem_cached_kb, s->mem_slab_kb, s->rss_kb);
	jb_str(b, s->load1);
	jb_printf(b, ",");
	jb_str(b, s->load5);
	jb_printf(b, ",");
	jb_str(b, s->load15);
	jb_printf(b, "],\"slot\":{\"r\":%d,\"c\":%d,\"n\":%d},\"wdt\":{\"ok\":%s,\"fl\":%s,\"dl\":%u,\"cl\":%u},"
		     "\"rsp\":{\"st\":%u,\"fast\":%u}}",
		  s->slot_running, s->slot_committed, s->slot_next,
		  bstr(s->wdt.userland_ok), bstr(s->wdt.flag), s->wdt.deadline_s, s->wdt.clients,
		  s->respawn_starts, s->respawn_fast);
}

static void fmt_opt(struct jbuf *b, const struct opt_telem *o)
{
	jb_printf(b, "\"opt\":{\"ok\":%s,\"rx\":", bstr(o->ddm_ok));
	if (o->rx_valid)
		jb_fixed3(b, o->rx_mdbm);
	else
		jb_printf(b, "null");
	jb_printf(b, ",\"tx\":");
	if (o->tx_valid)
		jb_fixed3(b, o->tx_mdbm);
	else
		jb_printf(b, "null");
	jb_printf(b, ",\"bias\":");
	jb_fixed3(b, o->bias_ua);
	jb_printf(b, ",\"v\":");
	jb_fixed3(b, o->volt_uv / 1000);
	jb_printf(b, ",\"t\":");
	jb_fixed3(b, o->temp_mc);
	jb_printf(b, ",\"soc\":");
	jb_fixed3(b, o->soc_temp_mc);
	jb_printf(b, ",\"soc_al\":%u,\"los\":%s,\"txf\":%s,\"txd\":%s,\"al\":%u,\"wn\":%u,\"st\":%u}",
		  (unsigned)o->soc_alarm_bits, bstr(o->rx_los), bstr(o->tx_fault),
		  bstr(o->tx_disable), o->alarms, o->warnings, (unsigned)o->status_byte);
}

static void fmt_epon(struct jbuf *b, const struct epon_telem *e)
{
	jb_printf(b, "\"epon\":{\"act\":%s,\"swi\":%s,\"las\":%s,\"lh\":%s,\"dg\":%s,\"dh\":%s,"
		     "\"sig\":%s,\"sd\":%s,\"sync\":%s,\"rxs\":%u,"
		     "\"fec\":{\"us\":%s,\"ds\":%s,\"cor\":%llu,\"unc\":%llu},"
		     "\"llid_ok\":%s,\"llid\":%u,\"flw\":%u,\"dgat\":%llu,\"rreq\":%llu,\"rack\":%llu,"
		     "\"ol\":%llu,\"crc8\":%llu,\"rep\":%llu,\"gat\":%llu,\"frx\":%llu,\"ftx\":%llu,"
		     "\"drift\":%u,\"merr\":%u,\"los\":%u,\"cdr\":%u,\"reg\":%u,\"rfail\":%u,"
		     "\"dereg\":%u,\"ref\":%u,\"orx\":%u,\"otx\":%u,\"orxd\":%u,\"otxd\":%u,"
		     "\"evd\":%u,\"qdf\":%u,\"oam_ok\":%s,\"cg\":%u,\"cs\":%u,\"cgu\":%u,\"csu\":%u,\"oun\":%u,"
		     "\"st\":",
		  bstr(e->active), bstr(e->switch_init), bstr(e->laser), bstr(e->laser_held_off),
		  bstr(e->dying_gasp), bstr(e->data_hold), bstr(e->signal), bstr(e->signal_detect),
		  bstr(e->rx_sync), e->rx_state, bstr(e->fec_us), bstr(e->fec_ds),
		  (unsigned long long)e->fec_corr, (unsigned long long)e->fec_uncorr,
		  bstr(e->llid_valid), e->llid, e->llid_flows,
		  (unsigned long long)e->disc_gates, (unsigned long long)e->reg_req_tx,
		  (unsigned long long)e->reg_ack_tx, (unsigned long long)e->other_llid,
		  (unsigned long long)e->crc8_err, (unsigned long long)e->reports_tx,
		  (unsigned long long)e->gates_rx, (unsigned long long)e->frames_rx,
		  (unsigned long long)e->frames_tx_q0, e->mac_drift, e->mac_errors,
		  e->los_cnt, e->cdr_resets, e->registrations, e->reg_failed,
		  e->deregistered, e->refused, e->oam_rx, e->oam_tx, e->oam_rx_drop, e->oam_tx_drop,
		  e->events_dropped, e->q_drains_failed, bstr(e->oam_complete),
		  e->ctc_get, e->ctc_set, e->ctc_get_unk, e->ctc_set_unk, e->oam_unanswered);
	jb_str(b, e->oam_state);
	jb_printf(b, ",\"oui\":");
	jb_str(b, e->olt_oui);
	jb_printf(b, ",\"ctc\":");
	jb_str(b, e->ctc_ver);
	jb_printf(b, ",\"auth\":");
	jb_str(b, e->auth);
	jb_printf(b, ",\"vlan\":");
	jb_str(b, e->vlan_mode);
	jb_printf(b, "}");
}

static void fmt_port(struct jbuf *b, const char *name, const struct port_mib *m)
{
	jb_printf(b, "\"%s\":{\"ok\":%s,\"rb\":%llu,\"tb\":%llu,\"rp\":%llu,\"tp\":%llu,"
		     "\"rk\":%u,\"tk\":%u,\"rpps\":%u,\"tpps\":%u,\"disc\":%llu,"
		     "\"drop\":%llu,\"crc\":%llu,\"sym\":%llu,\"over\":%llu,\"pau\":%llu}",
		  name, bstr(m->ok),
		  (unsigned long long)m->rx_bytes, (unsigned long long)m->tx_bytes,
		  (unsigned long long)m->rx_pkts, (unsigned long long)m->tx_pkts,
		  m->rx_kbps, m->tx_kbps, m->rx_pps, m->tx_pps,
		  (unsigned long long)(m->rx_discards + m->tx_discards),
		  (unsigned long long)m->drop_events, (unsigned long long)m->crc_err,
		  (unsigned long long)m->sym_err,
		  (unsigned long long)(m->rx_oversize + m->tx_oversize),
		  (unsigned long long)(m->rx_pause + m->tx_pause));
}

static void fmt_sw(struct jbuf *b, const struct sw_telem *sw)
{
	jb_printf(b, "\"sw\":{\"hl\":%s,\"pau\":%s,\"an\":%s,\"frc\":%s,\"mode\":",
		  bstr(sw->host_link), bstr(sw->host_pause),
		  bstr(sw->host_autoneg), bstr(sw->host_forced));
	jb_str(b, sw->serdes_mode);
	jb_printf(b, ",\"ph\":");
	jb_str(b, sw->serdes_phase);
	jb_printf(b, ",\"mir\":");
	jb_str(b, sw->sfp_mirror);
	jb_printf(b, ",");
	fmt_port(b, "uni", &sw->uni);
	jb_printf(b, ",");
	fmt_port(b, "pon", &sw->pon);
	jb_printf(b, ",\"nic\":{\"irq\":%llu,\"napi\":%llu,\"rx\":%llu,\"pdrp\":%llu,\"miss\":%llu,"
		     "\"stm\":%u,\"br_rb\":%llu,\"br_tb\":%llu,\"br_err\":%llu}}",
		  (unsigned long long)sw->nic.irq_entries, (unsigned long long)sw->nic.napi_polls,
		  (unsigned long long)sw->nic.rx_taken, (unsigned long long)sw->nic.rx_pon_drop,
		  (unsigned long long)sw->nic.rx_missed, sw->nic.storm_tripped,
		  (unsigned long long)sw->nic.br_rx_bytes, (unsigned long long)sw->nic.br_tx_bytes,
		  (unsigned long long)(sw->nic.br_rx_err + sw->nic.br_tx_err));
}

static void fmt_clk_mq(struct jbuf *b, const struct clk_telem *c, const struct mqtt_stats *m, uint64_t now_ms)
{
	uint64_t age_s = 0;

	if (c->synced && now_ms / 1000ULL >= c->last_sync_mono_s)
		age_s = (now_ms / 1000ULL) - c->last_sync_mono_s;
	jb_printf(b, "\"clk\":{\"sync\":%s,\"src\":", bstr(c->synced));
	jb_str(b, c->src);
	jb_printf(b, ",\"str\":%u,\"off\":%d,\"rtt\":%u,\"age\":%llu,\"cnt\":%u,\"err\":%u},"
		     "\"mq\":{\"rec\":%u,\"pub\":%u,\"drp\":%u,\"cok\":%u,\"cerr\":%u,\"iv\":%u,\"pau\":%s}",
		  (unsigned)c->stratum, (int)c->offset_ms, c->rtt_ms,
		  (unsigned long long)age_s, c->sync_count, c->err_count,
		  m->reconnects, m->pub_ok, m->pub_drop, m->cmd_ok, m->cmd_err,
		  m->interval_ms, bstr(m->paused));
}

size_t format_telem_jsonl(const struct telem_sample *s, char *buf, size_t cap)
{
	struct jbuf b = { buf, cap, 0 };

	if (!buf || cap < 16)
		return 0;
	buf[0] = '\0';
	jb_printf(&b, "{\"seq\":%llu,", (unsigned long long)s->seq);
	fmt_sys(&b, &s->sys);
	jb_printf(&b, ",");
	fmt_opt(&b, &s->opt);
	jb_printf(&b, ",");
	fmt_epon(&b, &s->epon);
	jb_printf(&b, ",");
	fmt_sw(&b, &s->sw);
	jb_printf(&b, ",");
	fmt_clk_mq(&b, &s->clk, &s->mq, s->mono_ms);
	jb_printf(&b, "}\n");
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
	jb_printf(&b, "{\"fw\":");
	jb_str(&b, ctx->cached_fw);
	jb_printf(&b, ",\"profile\":");
	jb_str(&b, ctx->cached_profile);
	jb_printf(&b, ",\"slot\":{\"r\":%d,\"c\":%d,\"n\":%d,\"other\":",
		  ctx->cached_slot_run, ctx->cached_slot_com, ctx->cached_slot_nxt);
	jb_str(&b, ctx->cached_other_chk);
	jb_printf(&b, "},\"mem_tot\":%u,\"iv_ms\":%u,\"tmode\":",
		  s->sys.mem_total_kb, cfg->interval_ms);
	jb_str(&b, time_mode_name(cfg->time_mode));
	jb_printf(&b, ",\"soc_lim\":{\"max\":");
	jb_fixed3(&b, s->opt.soc_max_mc);
	jb_printf(&b, ",\"crit\":");
	jb_fixed3(&b, s->opt.soc_crit_mc);
	jb_printf(&b, "},\"ddm\":{\"vendor\":");
	jb_str(&b, l->vendor);
	jb_printf(&b, ",\"part\":");
	jb_str(&b, l->part);
	jb_printf(&b, ",\"mon\":%u,\"lim_ok\":%s,\"t_hi\":", (unsigned)l->mon_type, bstr(l->ok));
	jb_fixed3(&b, l->temp_hi_al);
	jb_printf(&b, ",\"t_lo\":");
	jb_fixed3(&b, l->temp_lo_al);
	jb_printf(&b, ",\"v_hi\":");
	jb_fixed3(&b, l->volt_hi_al / 1000);
	jb_printf(&b, ",\"v_lo\":");
	jb_fixed3(&b, l->volt_lo_al / 1000);
	jb_printf(&b, ",\"b_hi\":");
	jb_fixed3(&b, l->bias_hi_al);
	jb_printf(&b, ",\"tx_hi\":");
	jb_fixed3(&b, l->tx_hi_al);
	jb_printf(&b, ",\"tx_lo\":");
	jb_fixed3(&b, l->tx_lo_al);
	jb_printf(&b, ",\"rx_hi\":");
	jb_fixed3(&b, l->rx_hi_al);
	jb_printf(&b, ",\"rx_lo\":");
	jb_fixed3(&b, l->rx_lo_al);
	jb_printf(&b, "}}\n");
	return b.len;
}

size_t format_status_jsonl(bool online, const struct telem_ctx *ctx, char *buf, size_t cap)
{
	struct jbuf b = { buf, cap, 0 };

	if (!buf || cap < 24)
		return 0;
	buf[0] = '\0';
	jb_printf(&b, "{\"online\":%s,\"fw\":", bstr(online));
	jb_str(&b, ctx ? ctx->cached_fw : "unknown");
	jb_printf(&b, ",\"slot\":%d}\n", ctx ? ctx->cached_slot_run : -1);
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
	jb_printf(&b, "{\"id\":");
	jb_str(&b, id ? id : "");
	jb_printf(&b, ",\"cmd\":");
	jb_str(&b, cmd ? cmd : "");
	jb_printf(&b, ",\"ts\":%llu,\"status\":", (unsigned long long)epoch_s);
	jb_str(&b, status ? status : "ok");
	jb_printf(&b, ",\"rc\":%d,\"msg\":", rc);
	jb_str(&b, msg ? msg : "");
	if (extra_json && extra_json[0])
		jb_printf(&b, ",\"data\":%s", extra_json);
	jb_printf(&b, "}\n");
	return b.len;
}
