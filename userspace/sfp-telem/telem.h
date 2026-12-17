/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SFP_TELEM_H
#define SFP_TELEM_H

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

#define TELEM_RING_CAP      120
#define TELEM_LINE_MAX      2048
#define TELEM_STR_SHORT     32
#define TELEM_STR_MED       64

struct opt_telem {
	bool ddm_ok;
	bool rx_valid;
	bool tx_valid;
	int32_t temp_mc;       /* milli-degC */
	int32_t soc_temp_mc;   /* milli-degC */
	int32_t volt_uv;       /* micro-volts */
	int32_t bias_ua;       /* micro-amps */
	int32_t rx_mdbm;       /* milli-dBm */
	int32_t tx_mdbm;       /* milli-dBm */
	uint32_t rx_uw10;      /* 0.1 uW raw */
	uint32_t tx_uw10;      /* 0.1 uW raw */
	uint32_t alarms;       /* SFF-8472 A2h 112..113 */
	uint32_t warnings;     /* SFF-8472 A2h 116..117 */
	uint8_t status_byte;   /* SFF-8472 A2h 110 */
	bool rx_los;
	bool tx_fault;
	bool tx_disable;
};

struct epon_telem {
	bool present;
	bool active;
	bool laser;
	bool signal;
	bool signal_detect;
	bool rx_sync;
	uint32_t rx_state;
	bool fec_us;
	bool fec_ds;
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
	uint32_t los_cnt;
	uint32_t cdr_resets;
	uint32_t registrations;
	uint32_t deregistered;
	uint32_t refused;
	uint32_t oam_rx;
	uint32_t oam_tx;
	uint32_t oam_rx_drop;
	uint32_t oam_tx_drop;
	/* From /var/run/oamd.status (privacy-sanitized: never MAC) */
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
	uint64_t rx_bcast;
	uint64_t tx_bcast;
	uint64_t rx_mcast;
	uint64_t tx_mcast;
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

struct sw_telem {
	struct port_mib uni;   /* port 0 */
	struct port_mib pon;   /* port 2 */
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

struct sys_telem {
	uint64_t epoch_s;
	uint64_t uptime_s;
	uint32_t cpu_total_x10;   /* tenths of percent (0..1000) */
	uint32_t cpu_user_x10;
	uint32_t cpu_sys_x10;
	uint32_t cpu_sirq_x10;
	uint32_t cpu_idle_x10;
	uint32_t mem_total_kb;
	uint32_t mem_free_kb;
	uint32_t mem_avail_kb;
	uint32_t mem_cached_kb;
	uint32_t mem_slab_kb;
	char load1[12];
	char load5[12];
	char load15[12];
	int slot_running;
	int slot_committed;
	int slot_next;
	char other_slot_check[TELEM_STR_SHORT];
	char firmware[TELEM_STR_MED];
};

struct ntp_telem {
	bool enabled;
	bool synced;
	char server[TELEM_STR_MED];
	uint8_t stratum;
	int32_t offset_ms;
	uint32_t rtt_ms;
	uint64_t last_sync_mono_s;
	uint32_t sync_count;
	uint32_t err_count;
};

struct telem_sample {
	uint64_t seq;
	uint64_t mono_ms;
	struct sys_telem sys;
	struct opt_telem opt;
	struct epon_telem epon;
	struct sw_telem sw;
	struct ntp_telem ntp;
};

struct telem_ring {
	char lines[TELEM_RING_CAP][TELEM_LINE_MAX];
	uint16_t lens[TELEM_RING_CAP];
	uint32_t head;
	uint32_t count;
};

struct telem_ctx {
	const char *root;      /* "" on device, fixture dir in tests */
	int sw_fd;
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
	int cached_slot_run;
	int cached_slot_com;
	int cached_slot_nxt;
	char cached_other_chk[TELEM_STR_SHORT];
	char cached_fw[TELEM_STR_MED];
	uint64_t seq;
	struct telem_ring ring;
};

/* Helpers in collect_sys.c */
int read_file_buf(const char *root, const char *rel, char *buf, size_t sz);
void copy_trimmed(char *dst, size_t dsz, const char *src);
uint64_t mono_now_ms(void);
void collect_sys(struct telem_ctx *ctx, struct sys_telem *out);

/* Helpers in collect_pon.c */
int32_t ddm_raw_to_mdbm(uint32_t raw_uw10);
void collect_optics(struct telem_ctx *ctx, struct opt_telem *out);
void collect_epon(struct telem_ctx *ctx, struct epon_telem *out);
void collect_switch(struct telem_ctx *ctx, uint64_t now_ms, struct sw_telem *out);

/* Formatter in json_fmt.c */
size_t format_telem_jsonl(const struct telem_sample *s, char *buf, size_t cap);
void ring_push(struct telem_ring *r, const char *line, size_t len);
size_t ring_latest(const struct telem_ring *r, const char **out_ptr);

/* SNTP client in sntp.c */
struct sntp_client {
	int fd;
	uint32_t server_ip_be;
	uint16_t port;
	uint32_t orig_sec;
	uint32_t orig_frac;
	uint64_t tx_mono_ms;
	uint64_t next_tx_ms;
	bool waiting;
	bool allow_setclock;
	struct ntp_telem st;
};

void sntp_init(struct sntp_client *c, const char *server_ip, uint16_t port, bool allow_setclock);
void sntp_close(struct sntp_client *c);
void sntp_tick(struct sntp_client *c, uint64_t now_ms);
void sntp_on_readable(struct sntp_client *c, uint64_t now_ms);

/* HTTP server in http.c */
#define HTTP_MAX_CLIENTS 8

struct http_client {
	int fd;
	uint64_t last_ms;
	char rbuf[512];
	size_t rlen;
	const char *wptr;
	size_t wlen;
	size_t woff;
	char hdr[384];
	size_t hlen;
	size_t hoff;
	bool owned_body;
	char *dyn_body;
};

struct http_server {
	int listen_fd;
	struct http_client clients[HTTP_MAX_CLIENTS];
};

int http_init(struct http_server *srv, uint16_t port);
void http_close(struct http_server *srv);
int http_fill_pollfds(struct http_server *srv, void *pfds_void, int max_fds);
void http_service(struct http_server *srv, const struct telem_ring *ring, uint64_t now_ms);

#endif
