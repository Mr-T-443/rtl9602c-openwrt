/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SFP_TELEM_H
#define SFP_TELEM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define TELEM_LINE_MAX      1460
#define TELEM_META_MAX      1460
#define TELEM_ACK_MAX       1460
#define TELEM_STR_SHORT     32
#define TELEM_STR_MED       64
#define TIME_SYNC_HOURLY_MS 3600000ULL
#define META_REFRESH_MS     300000ULL

enum cached_fd_id {
	CFD_STAT = 0,
	CFD_MEMINFO,
	CFD_UPTIME,
	CFD_LOADAVG,
	CFD_SELF_STATUS,
	CFD_EPON_STATUS,
	CFD_ODI_NIC,
	CFD_NET_DEV,
	CFD_HWMON_TEMP,
	CFD_WDT_OK,
	CFD_WDT_FLAG,
	CFD_COUNT
};

struct app_cfg {
	char config_path[128];
	char router_ip[TELEM_STR_MED];
	uint16_t router_port;
	uint16_t local_port;
	char token[TELEM_STR_MED];
	uint32_t interval_ms;
	uint32_t time_sync_s;
	bool time_sync;
	bool paused;
	const char *root;
	bool oneshot;
	bool allow_setclock;
	bool dry_run_cmd;
};

struct ddm_limits {
	bool ok;
	char vendor[24];
	char part[24];
	uint8_t mon_type;
	int32_t temp_hi_al;
	int32_t temp_lo_al;
	int32_t temp_hi_wn;
	int32_t temp_lo_wn;
	int32_t volt_hi_al;
	int32_t volt_lo_al;
	int32_t bias_hi_al;
	int32_t tx_hi_al;
	int32_t tx_lo_al;
	int32_t rx_hi_al;
	int32_t rx_lo_al;
};

struct opt_telem {
	bool ddm_ok;
	bool rx_valid;
	bool tx_valid;
	int32_t temp_mc;
	int32_t soc_temp_mc;
	int32_t soc_max_mc;
	int32_t soc_crit_mc;
	uint8_t soc_alarm_bits;
	int32_t volt_uv;
	int32_t bias_ua;
	int32_t rx_mdbm;
	int32_t tx_mdbm;
	uint32_t rx_uw10;
	uint32_t tx_uw10;
	uint32_t alarms;
	uint32_t warnings;
	uint8_t status_byte;
	bool rx_los;
	bool tx_fault;
	bool tx_disable;
};

struct epon_telem {
	bool present;
	bool active;
	bool switch_init;
	bool laser;
	bool laser_held_off;
	bool dying_gasp;
	bool data_hold;
	bool signal;
	bool signal_detect;
	bool rx_sync;
	uint32_t rx_state;
	bool fec_us;
	bool fec_ds;
	uint64_t fec_corr;
	uint64_t fec_uncorr;
	bool llid_valid;
	uint32_t llid;
	uint32_t llid_flows;
	uint64_t disc_gates;
	uint64_t reg_req_tx;
	uint64_t reg_ack_tx;
	uint64_t other_llid;
	uint64_t crc8_err;
	uint64_t reports_tx;
	uint64_t gates_rx;
	uint64_t frames_rx;
	uint64_t frames_tx_q0;
	uint32_t mac_drift;
	uint32_t mac_errors;
	uint32_t los_cnt;
	uint32_t cdr_resets;
	uint32_t registrations;
	uint32_t reg_failed;
	uint32_t deregistered;
	uint32_t refused;
	uint32_t oam_rx;
	uint32_t oam_tx;
	uint32_t oam_rx_drop;
	uint32_t oam_tx_drop;
	uint32_t events_dropped;
	uint32_t q_drains_failed;
	char oam_state[TELEM_STR_SHORT];
	char olt_oui[TELEM_STR_SHORT];
	char ctc_ver[TELEM_STR_SHORT];
	char auth[TELEM_STR_SHORT];
	char vlan_mode[TELEM_STR_SHORT];
	bool oam_complete;
	uint32_t ctc_get;
	uint32_t ctc_set;
	uint32_t ctc_get_unk;
	uint32_t ctc_set_unk;
	uint32_t oam_unanswered;
};

struct port_mib {
	bool ok;
	uint64_t rx_bytes;
	uint64_t tx_bytes;
	uint64_t rx_pkts;
	uint64_t tx_pkts;
	uint64_t rx_discards;
	uint64_t tx_discards;
	uint64_t drop_events;
	uint64_t crc_err;
	uint64_t sym_err;
	uint64_t rx_pause;
	uint64_t tx_pause;
	uint64_t rx_oversize;
	uint64_t tx_oversize;
	uint32_t rx_kbps;
	uint32_t tx_kbps;
	uint32_t rx_pps;
	uint32_t tx_pps;
};

struct nic_telem {
	bool ok;
	uint64_t irq_entries;
	uint64_t napi_polls;
	uint64_t rx_taken;
	uint64_t rx_pon_drop;
	uint64_t rx_missed;
	uint32_t storm_tripped;
	uint64_t br_rx_bytes;
	uint64_t br_tx_bytes;
	uint64_t br_rx_err;
	uint64_t br_tx_err;
};

struct sw_telem {
	struct port_mib uni;
	struct port_mib pon;
	struct nic_telem nic;
	bool host_link;
	bool host_pause;
	bool host_autoneg;
	bool host_forced;
	char serdes_mode[TELEM_STR_SHORT];
	char serdes_phase[TELEM_STR_SHORT];
	char sfp_mirror[TELEM_STR_SHORT];
};

struct cpu_raw {
	uint64_t user;
	uint64_t nice;
	uint64_t sys;
	uint64_t idle;
	uint64_t iowait;
	uint64_t irq;
	uint64_t softirq;
	bool valid;
};

struct wdt_telem {
	bool userland_ok;
	bool flag;
	uint32_t deadline_s;
	uint32_t clients;
};

struct sys_telem {
	uint64_t epoch_s;
	uint64_t uptime_s;
	uint32_t cpu_total_x10;
	uint32_t cpu_user_x10;
	uint32_t cpu_sys_x10;
	uint32_t cpu_sirq_x10;
	uint32_t cpu_idle_x10;
	uint32_t mem_total_kb;
	uint32_t mem_free_kb;
	uint32_t mem_avail_kb;
	uint32_t mem_cached_kb;
	uint32_t mem_slab_kb;
	uint32_t rss_kb;
	char load1[12];
	char load5[12];
	char load15[12];
	int slot_running;
	int slot_committed;
	int slot_next;
	char other_slot_check[TELEM_STR_SHORT];
	char firmware[TELEM_STR_MED];
	char profile[TELEM_STR_SHORT];
	struct wdt_telem wdt;
	uint32_t respawn_starts;
	uint32_t respawn_fast;
};

struct clk_telem {
	bool synced;
	char src[12];
	uint8_t stratum;
	int32_t offset_ms;
	uint32_t rtt_ms;
	uint64_t last_sync_mono_s;
	uint32_t sync_count;
	uint32_t err_count;
};

struct udp_stats {
	uint32_t tx_ok;
	uint32_t tx_err;
	uint32_t rx_ok;
	uint32_t rx_bad;
	uint32_t cmd_ok;
	uint32_t cmd_err;
	uint32_t interval_ms;
	bool paused;
};

struct telem_sample {
	uint64_t seq;
	uint64_t mono_ms;
	struct sys_telem sys;
	struct opt_telem opt;
	struct epon_telem epon;
	struct sw_telem sw;
	struct clk_telem clk;
	struct udp_stats udp;
};

struct telem_ctx {
	const char *root;
	int sw_fd;
	int fds[CFD_COUNT];
	struct cpu_raw prev_cpu;
	uint64_t prev_mono_ms;
	uint64_t prev_uni_rx_b;
	uint64_t prev_uni_tx_b;
	uint64_t prev_uni_rx_p;
	uint64_t prev_uni_tx_p;
	uint64_t prev_pon_rx_b;
	uint64_t prev_pon_tx_b;
	uint64_t prev_pon_rx_p;
	uint64_t prev_pon_tx_p;
	bool prev_mib_ok;
	bool meta_loaded;
	bool slow_loaded;
	int cached_slot_run;
	int cached_slot_com;
	int cached_slot_nxt;
	char cached_other_chk[TELEM_STR_SHORT];
	char cached_fw[TELEM_STR_MED];
	char cached_profile[TELEM_STR_SHORT];
	int32_t cached_soc_max_mc;
	int32_t cached_soc_crit_mc;
	uint8_t cached_soc_al;
	uint32_t cached_rss_kb;
	struct wdt_telem cached_wdt;
	uint32_t cached_rsp_st;
	uint32_t cached_rsp_fast;
	bool cached_host_link;
	bool cached_host_pause;
	bool cached_host_autoneg;
	bool cached_host_forced;
	char cached_serdes_mode[TELEM_STR_SHORT];
	char cached_serdes_phase[TELEM_STR_SHORT];
	char cached_sfp_mirror[TELEM_STR_SHORT];
	struct ddm_limits ddm_lim;
	uint64_t seq;
};

struct udp_peer {
	int fd;
	uint32_t peer_ip_be;
	uint16_t peer_port;
	uint16_t local_port;
	bool allow_setclock;
	uint32_t time_req_id;
	uint64_t time_tx_mono_ms;
	int64_t time_t1_ms;
	uint64_t next_time_ms;
	bool time_waiting;
	bool time_enabled;
	uint32_t time_period_s;
	struct clk_telem clk;
	struct udp_stats stats;
};

struct cmd_runtime {
	struct app_cfg *cfg;
	struct telem_ctx *ctx;
	struct udp_peer *peer;
	bool request_pub_now;
	bool request_meta_now;
	int pub_slot_run;
	int pub_slot_com;
	int pub_slot_nxt;
	uint64_t reboot_at_ms;
};

/* config.c */
void cfg_defaults(struct app_cfg *cfg);
bool cfg_load_ini(struct app_cfg *cfg, const char *path);
void cfg_parse_dest(struct app_cfg *cfg, const char *spec);

/* collect_sys.c */
void ctx_init(struct telem_ctx *ctx, const char *root);
void ctx_close(struct telem_ctx *ctx);
int read_file_buf(const char *root, const char *rel, char *buf, size_t sz);
int read_cached_fd(struct telem_ctx *ctx, enum cached_fd_id id, const char *rel, char *buf, size_t sz);
void copy_trimmed(char *dst, size_t dsz, const char *src);
uint64_t parse_u64_fast(const char *p, const char **endp);
uint64_t parse_hex_fast(const char *p, const char **endp);
uint64_t mono_now_ms(void);
int64_t wall_now_ms(void);
void refresh_slot_meta(struct telem_ctx *ctx);
void collect_sys(struct telem_ctx *ctx, struct sys_telem *out);
void collect_nic_mgmt(struct telem_ctx *ctx, struct nic_telem *out);

/* collect_pon.c */
int32_t ddm_raw_to_mdbm(uint32_t raw_uw10);
void collect_ddm_limits(struct telem_ctx *ctx, struct ddm_limits *lim);
void collect_optics(struct telem_ctx *ctx, struct opt_telem *out);
void collect_epon(struct telem_ctx *ctx, struct epon_telem *out);
void collect_switch(struct telem_ctx *ctx, uint64_t now_ms, struct sw_telem *out);

/* json_fmt.c */
size_t format_telem_jsonl(const struct telem_sample *s, char *buf, size_t cap);
size_t format_meta_jsonl(const struct telem_ctx *ctx, const struct app_cfg *cfg,
			 const struct telem_sample *s, char *buf, size_t cap);
size_t format_ack_jsonl(const char *id, const char *cmd, uint64_t epoch_s,
			const char *status, int rc, const char *msg,
			const char *extra_json, char *buf, size_t cap);
size_t format_time_req_jsonl(uint32_t id, int64_t t1_ms, const char *reason,
			     char *buf, size_t cap);

/* udp.c */
bool udp_peer_init(struct udp_peer *u, const struct app_cfg *cfg);
void udp_peer_close(struct udp_peer *u);
bool udp_send_jsonl(struct udp_peer *u, const char *buf, size_t len);
void udp_time_trigger(struct udp_peer *u, uint64_t now_ms, const char *reason);
void udp_time_tick(struct udp_peer *u, uint64_t now_ms);
bool udp_apply_time_rsp(struct udp_peer *u, uint32_t id, int64_t t1_ms,
			int64_t t2_ms, int64_t t3_ms, uint8_t stratum, uint64_t now_ms);
bool udp_apply_external_epoch(struct udp_peer *u, int64_t target_ms,
			      uint8_t stratum, const char *src, uint64_t now_ms,
			      int32_t *out_off_ms);

/* cmd.c */
void cmd_handle_datagram(struct cmd_runtime *rt, const char *body, uint64_t now_ms);

#endif
