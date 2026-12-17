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
	while (s && *s && b->len + 2 < b->cap) {
		unsigned char c = (unsigned char)*s++;

		if (c == '"' || c == '\\') {
			jb_printf(b, "\\%c", (char)c);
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
	jb_printf(b, "\"sys\":{\"epoch\":%llu,\"uptime_s\":%llu,\"cpu\":{\"total\":",
		  (unsigned long long)s->epoch_s, (unsigned long long)s->uptime_s);
	jb_fixed1(b, s->cpu_total_x10);
	jb_printf(b, ",\"user\":");
	jb_fixed1(b, s->cpu_user_x10);
	jb_printf(b, ",\"sys\":");
	jb_fixed1(b, s->cpu_sys_x10);
	jb_printf(b, ",\"softirq\":");
	jb_fixed1(b, s->cpu_sirq_x10);
	jb_printf(b, ",\"idle\":");
	jb_fixed1(b, s->cpu_idle_x10);
	jb_printf(b, "},\"mem\":{\"total_kb\":%u,\"avail_kb\":%u,\"free_kb\":%u,"
		     "\"cached_kb\":%u,\"slab_kb\":%u},\"load\":[",
		  s->mem_total_kb, s->mem_avail_kb, s->mem_free_kb,
		  s->mem_cached_kb, s->mem_slab_kb);
	jb_str(b, s->load1);
	jb_printf(b, ",");
	jb_str(b, s->load5);
	jb_printf(b, ",");
	jb_str(b, s->load15);
	jb_printf(b, "],\"slot\":{\"running\":%d,\"committed\":%d,\"next\":%d,\"other_check\":",
		  s->slot_running, s->slot_committed, s->slot_next);
	jb_str(b, s->other_slot_check);
	jb_printf(b, "},\"fw\":");
	jb_str(b, s->firmware);
	jb_printf(b, "}");
}

static void fmt_opt(struct jbuf *b, const struct opt_telem *o)
{
	jb_printf(b, "\"opt\":{\"ok\":%s,\"rx_dbm\":", o->ddm_ok ? "true" : "false");
	if (o->rx_valid)
		jb_fixed3(b, o->rx_mdbm);
	else
		jb_printf(b, "null");
	jb_printf(b, ",\"tx_dbm\":");
	if (o->tx_valid)
		jb_fixed3(b, o->tx_mdbm);
	else
		jb_printf(b, "null");
	jb_printf(b, ",\"bias_ma\":");
	jb_fixed3(b, o->bias_ua);
	jb_printf(b, ",\"volt_v\":");
	jb_fixed3(b, o->volt_uv / 1000);
	jb_printf(b, ",\"temp_c\":");
	jb_fixed3(b, o->temp_mc);
	jb_printf(b, ",\"soc_c\":");
	jb_fixed3(b, o->soc_temp_mc);
	jb_printf(b, ",\"rx_los\":%s,\"tx_fault\":%s,\"tx_dis\":%s,"
		     "\"alarms\":%u,\"warnings\":%u,\"st\":%u}",
		  o->rx_los ? "true" : "false",
		  o->tx_fault ? "true" : "false",
		  o->tx_disable ? "true" : "false",
		  o->alarms, o->warnings, (unsigned)o->status_byte);
}

static void fmt_epon(struct jbuf *b, const struct epon_telem *e)
{
	jb_printf(b, "\"epon\":{\"present\":%s,\"active\":%s,\"laser\":%s,"
		     "\"signal\":%s,\"sig_det\":%s,\"rx_sync\":%s,\"rx_state\":%u,"
		     "\"fec_us\":%s,\"fec_ds\":%s,\"llid_valid\":%s,\"llid\":%u,"
		     "\"flows\":%u,\"disc_gates\":%llu,\"reg_req\":%llu,\"reg_ack\":%llu,"
		     "\"other_llid\":%llu,\"crc8_err\":%llu,\"reports_tx\":%llu,"
		     "\"gates_rx\":%llu,\"frames_rx\":%llu,\"frames_tx\":%llu,"
		     "\"los\":%u,\"cdr_resets\":%u,\"regs\":%u,\"deregs\":%u,\"refused\":%u,"
		     "\"oam_rx\":%u,\"oam_tx\":%u,\"oam_rx_drop\":%u,\"oam_tx_drop\":%u,"
		     "\"oam_ok\":%s,\"ctc_get\":%u,\"ctc_set\":%u,\"ctc_get_unk\":%u,"
		     "\"ctc_set_unk\":%u,\"oam_unans\":%u,\"oam_state\":",
		  bstr(e->present), bstr(e->active),
		  bstr(e->laser), bstr(e->signal),
		  bstr(e->signal_detect), bstr(e->rx_sync),
		  e->rx_state, bstr(e->fec_us), bstr(e->fec_ds),
		  bstr(e->llid_valid), e->llid, e->llid_flows,
		  (unsigned long long)e->disc_gates, (unsigned long long)e->reg_req_tx,
		  (unsigned long long)e->reg_ack_tx, (unsigned long long)e->other_llid,
		  (unsigned long long)e->crc8_err, (unsigned long long)e->reports_tx,
		  (unsigned long long)e->gates_rx, (unsigned long long)e->frames_rx,
		  (unsigned long long)e->frames_tx_q0, e->los_cnt, e->cdr_resets,
		  e->registrations, e->deregistered, e->refused, e->oam_rx, e->oam_tx,
		  e->oam_rx_drop, e->oam_tx_drop, bstr(e->oam_complete),
		  e->ctc_get, e->ctc_set, e->ctc_get_unk, e->ctc_set_unk, e->oam_unanswered);
	jb_str(b, e->oam_state);
	jb_printf(b, ",\"olt_oui\":");
	jb_str(b, e->olt_oui);
	jb_printf(b, ",\"ctc_ver\":");
	jb_str(b, e->ctc_ver);
	jb_printf(b, ",\"auth\":");
	jb_str(b, e->auth);
	jb_printf(b, ",\"vlan_mode\":");
	jb_str(b, e->vlan_mode);
	jb_printf(b, "}");
}

static void fmt_port(struct jbuf *b, const char *name, const struct port_mib *m)
{
	jb_printf(b, "\"%s\":{\"ok\":%s,\"rx_b\":%llu,\"tx_b\":%llu,"
		     "\"rx_p\":%llu,\"tx_p\":%llu,\"rx_kbps\":%u,\"tx_kbps\":%u,"
		     "\"rx_pps\":%u,\"tx_pps\":%u,\"rx_disc\":%llu,\"tx_disc\":%llu,"
		     "\"drops\":%llu,\"crc_err\":%llu,\"sym_err\":%llu,"
		     "\"rx_pause\":%llu,\"tx_pause\":%llu,\"rx_over\":%llu,\"tx_over\":%llu}",
		  name, m->ok ? "true" : "false",
		  (unsigned long long)m->rx_bytes, (unsigned long long)m->tx_bytes,
		  (unsigned long long)m->rx_pkts, (unsigned long long)m->tx_pkts,
		  m->rx_kbps, m->tx_kbps, m->rx_pps, m->tx_pps,
		  (unsigned long long)m->rx_discards, (unsigned long long)m->tx_discards,
		  (unsigned long long)m->drop_events, (unsigned long long)m->crc_err,
		  (unsigned long long)m->sym_err, (unsigned long long)m->rx_pause,
		  (unsigned long long)m->tx_pause, (unsigned long long)m->rx_oversize,
		  (unsigned long long)m->tx_oversize);
}

static void fmt_sw(struct jbuf *b, const struct sw_telem *sw)
{
	jb_printf(b, "\"sw\":{\"host_link\":%s,\"pause\":%s,\"autoneg\":%s,\"forced\":%s,\"mode\":",
		  sw->host_link ? "true" : "false", sw->host_pause ? "true" : "false",
		  sw->host_autoneg ? "true" : "false", sw->host_forced ? "true" : "false");
	jb_str(b, sw->serdes_mode);
	jb_printf(b, ",\"phase\":");
	jb_str(b, sw->serdes_phase);
	jb_printf(b, ",\"mirror\":");
	jb_str(b, sw->sfp_mirror);
	jb_printf(b, ",");
	fmt_port(b, "uni", &sw->uni);
	jb_printf(b, ",");
	fmt_port(b, "pon", &sw->pon);
	jb_printf(b, "}");
}

static void fmt_ntp(struct jbuf *b, const struct ntp_telem *n, uint64_t now_ms)
{
	uint64_t age_s = 0;

	if (n->synced && now_ms / 1000ULL >= n->last_sync_mono_s)
		age_s = (now_ms / 1000ULL) - n->last_sync_mono_s;
	jb_printf(b, "\"ntp\":{\"en\":%s,\"synced\":%s,\"server\":",
		  n->enabled ? "true" : "false", n->synced ? "true" : "false");
	jb_str(b, n->server);
	jb_printf(b, ",\"stratum\":%u,\"off_ms\":%d,\"rtt_ms\":%u,\"age_s\":%llu,"
		     "\"syncs\":%u,\"errs\":%u}",
		  (unsigned)n->stratum, (int)n->offset_ms, n->rtt_ms,
		  (unsigned long long)age_s, n->sync_count, n->err_count);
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
	fmt_ntp(&b, &s->ntp, s->mono_ms);
	jb_printf(&b, "}\n");
	return b.len;
}

void ring_push(struct telem_ring *r, const char *line, size_t len)
{
	uint32_t idx;

	if (!r || !line || len == 0 || len >= TELEM_LINE_MAX)
		return;
	idx = r->head;
	memcpy(r->lines[idx], line, len);
	r->lines[idx][len] = '\0';
	r->lens[idx] = (uint16_t)len;
	r->head = (r->head + 1U) % TELEM_RING_CAP;
	if (r->count < TELEM_RING_CAP)
		r->count++;
}

size_t ring_latest(const struct telem_ring *r, const char **out_ptr)
{
	uint32_t idx;

	if (!r || r->count == 0)
		return 0;
	idx = (r->head + TELEM_RING_CAP - 1U) % TELEM_RING_CAP;
	*out_ptr = r->lines[idx];
	return r->lens[idx];
}
