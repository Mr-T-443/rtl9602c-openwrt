/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _GNU_SOURCE
#include "telem.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

enum mqtt_state {
	MQ_DOWN = 0,
	MQ_CONNECTING = 1,
	MQ_WAIT_CONNACK = 2,
	MQ_READY = 3
};

#define MQ_CONNECT_TIMEOUT_MS  5000ULL
#define MQ_BACKOFF_MIN_MS      1000U
#define MQ_BACKOFF_MAX_MS      30000U

static void set_fd_flags(int fd)
{
	int fl = fcntl(fd, F_GETFL, 0);
	int one = 1;

	if (fl >= 0)
		(void)fcntl(fd, F_SETFL, fl | O_NONBLOCK);
	(void)fcntl(fd, F_SETFD, FD_CLOEXEC);
	(void)setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
	(void)setsockopt(fd, SOL_SOCKET, SO_KEEPALIVE, &one, sizeof(one));
}

static size_t encode_remlen(uint8_t out[4], size_t len)
{
	size_t n = 0;

	do {
		uint8_t b = (uint8_t)(len & 0x7FU);

		len >>= 7;
		if (len > 0)
			b |= 0x80U;
		out[n++] = b;
	} while (len > 0 && n < 4);
	return n;
}

static int decode_remlen(const uint8_t *buf, size_t avail, size_t *val, size_t *hdr_len)
{
	size_t mult = 1, v = 0, i = 1;

	while (i < avail && i <= 4) {
		uint8_t b = buf[i++];

		v += (size_t)(b & 0x7FU) * mult;
		if ((b & 0x80U) == 0) {
			*val = v;
			*hdr_len = i;
			return 1;
		}
		mult <<= 7;
	}
	return (i > 4) ? -1 : 0;
}

static bool tx_append(struct mqtt_client *m, const void *data, size_t len)
{
	if (m->tx_off > 0 && m->tx_off == m->tx_len) {
		m->tx_off = 0;
		m->tx_len = 0;
	} else if (m->tx_off > 0 && m->tx_len + len > MQTT_TX_BUF_CAP) {
		size_t rem = m->tx_len - m->tx_off;

		memmove(m->tx, m->tx + m->tx_off, rem);
		m->tx_len = rem;
		m->tx_off = 0;
	}
	if (m->tx_len + len > MQTT_TX_BUF_CAP)
		return false;
	memcpy(m->tx + m->tx_len, data, len);
	m->tx_len += len;
	return true;
}

static void put_u16(uint8_t *p, uint16_t v)
{
	p[0] = (uint8_t)(v >> 8);
	p[1] = (uint8_t)(v & 0xFFU);
}

static size_t put_mqtt_str(uint8_t *dst, size_t cap, size_t off, const char *s)
{
	size_t n = s ? strlen(s) : 0;

	if (off + 2 + n > cap)
		return cap;
	put_u16(dst + off, (uint16_t)n);
	if (n > 0)
		memcpy(dst + off + 2, s, n);
	return off + 2 + n;
}

static bool send_packet(struct mqtt_client *m, uint8_t type_flags,
			const uint8_t *body, size_t blen)
{
	uint8_t hdr[5];
	size_t hlen;

	hdr[0] = type_flags;
	hlen = 1 + encode_remlen(hdr + 1, blen);
	if (m->tx_len - m->tx_off + hlen + blen > MQTT_TX_BUF_CAP)
		return false;
	if (!tx_append(m, hdr, hlen))
		return false;
	if (blen > 0 && !tx_append(m, body, blen))
		return false;
	return true;
}

static uint16_t alloc_pkt_id(struct mqtt_client *m)
{
	m->next_pkt_id++;
	if (m->next_pkt_id == 0)
		m->next_pkt_id = 1;
	return m->next_pkt_id;
}

void mqtt_init(struct mqtt_client *m, const struct app_cfg *cfg,
	       const char *will_topic, const char *will_msg,
	       mqtt_msg_cb on_msg, void *cb_user)
{
	memset(m, 0, sizeof(*m));
	m->fd = -1;
	m->state = MQ_DOWN;
	m->backoff_ms = MQ_BACKOFF_MIN_MS;
	m->cfg = cfg;
	copy_trimmed(m->will_topic, sizeof(m->will_topic), will_topic);
	copy_trimmed(m->will_msg, sizeof(m->will_msg), will_msg);
	m->on_msg = on_msg;
	m->cb_user = cb_user;
}

void mqtt_close(struct mqtt_client *m, uint64_t now_ms)
{
	if (m->fd >= 0) {
		close(m->fd);
		m->fd = -1;
	}
	if (m->state == MQ_READY)
		m->stats.reconnects++;
	m->state = MQ_DOWN;
	m->rx_len = 0;
	m->tx_len = 0;
	m->tx_off = 0;
	m->ping_pending = false;
	m->just_connected = false;
	m->next_retry_ms = now_ms + m->backoff_ms;
	if (m->backoff_ms < MQ_BACKOFF_MAX_MS) {
		m->backoff_ms *= 2U;
		if (m->backoff_ms > MQ_BACKOFF_MAX_MS)
			m->backoff_ms = MQ_BACKOFF_MAX_MS;
	}
}

bool mqtt_is_ready(const struct mqtt_client *m)
{
	return m->state == MQ_READY && m->fd >= 0;
}

short mqtt_poll_events(const struct mqtt_client *m)
{
	short ev = 0;

	if (m->fd < 0)
		return 0;
	if (m->state == MQ_CONNECTING)
		return POLLOUT;
	ev = POLLIN;
	if (m->tx_off < m->tx_len)
		ev |= POLLOUT;
	return ev;
}

static bool queue_connect_pkt(struct mqtt_client *m)
{
	uint8_t buf[512];
	size_t off = 0;
	uint8_t flags = 0x02U;
	bool has_will = m->will_topic[0] != '\0';
	bool has_user = m->cfg->user[0] != '\0';
	bool has_pass = has_user && m->cfg->pass[0] != '\0';

	if (has_will)
		flags |= 0x2CU;
	if (has_user)
		flags |= 0x80U;
	if (has_pass)
		flags |= 0x40U;

	off = put_mqtt_str(buf, sizeof(buf), off, "MQTT");
	buf[off++] = 4U;
	buf[off++] = flags;
	put_u16(buf + off, m->cfg->keepalive_s);
	off += 2;
	off = put_mqtt_str(buf, sizeof(buf), off, m->cfg->client_id);
	if (has_will) {
		off = put_mqtt_str(buf, sizeof(buf), off, m->will_topic);
		off = put_mqtt_str(buf, sizeof(buf), off, m->will_msg);
	}
	if (has_user)
		off = put_mqtt_str(buf, sizeof(buf), off, m->cfg->user);
	if (has_pass)
		off = put_mqtt_str(buf, sizeof(buf), off, m->cfg->pass);
	return send_packet(m, 0x10U, buf, off);
}

static bool resolve_broker_v4(const char *host, uint16_t port, struct sockaddr_in *sa)
{
	struct addrinfo hints, *res = NULL;

	memset(sa, 0, sizeof(*sa));
	sa->sin_family = AF_INET;
	sa->sin_port = htons(port);
	if (inet_pton(AF_INET, host, &sa->sin_addr) == 1)
		return true;
	memset(&hints, 0, sizeof(hints));
	hints.ai_family = AF_INET;
	hints.ai_socktype = SOCK_STREAM;
	if (getaddrinfo(host, NULL, &hints, &res) != 0 || !res)
		return false;
	*sa = *(struct sockaddr_in *)res->ai_addr;
	sa->sin_port = htons(port);
	freeaddrinfo(res);
	return true;
}

static void start_connect(struct mqtt_client *m, uint64_t now_ms)
{
	struct sockaddr_in sa;
	int fd, rc;

	if (!m->cfg->broker[0] || !resolve_broker_v4(m->cfg->broker, m->cfg->port, &sa)) {
		mqtt_close(m, now_ms);
		return;
	}
	fd = socket(AF_INET, SOCK_STREAM, 0);
	if (fd < 0) {
		mqtt_close(m, now_ms);
		return;
	}
	set_fd_flags(fd);
	m->fd = fd;
	m->state_ms = now_ms;
	rc = connect(fd, (struct sockaddr *)&sa, sizeof(sa));
	if (rc == 0) {
		m->state = MQ_WAIT_CONNACK;
		(void)queue_connect_pkt(m);
		return;
	}
	if (errno == EINPROGRESS) {
		m->state = MQ_CONNECTING;
		return;
	}
	mqtt_close(m, now_ms);
}

static bool flush_tx(struct mqtt_client *m, uint64_t now_ms)
{
	while (m->tx_off < m->tx_len) {
		ssize_t n = send(m->fd, m->tx + m->tx_off, m->tx_len - m->tx_off, MSG_NOSIGNAL);

		if (n < 0) {
			if (errno == EAGAIN || errno == EWOULDBLOCK)
				return true;
			return false;
		}
		if (n == 0)
			return false;
		m->tx_off += (size_t)n;
		m->last_tx_ms = now_ms;
	}
	m->tx_off = 0;
	m->tx_len = 0;
	return true;
}

static void handle_publish_rx(struct mqtt_client *m, uint8_t hdr0,
			      const uint8_t *body, size_t blen)
{
	uint8_t qos = (hdr0 >> 1) & 0x03U;
	bool retained = (hdr0 & 0x01U) != 0;
	uint16_t tlen, pkt_id = 0;
	size_t off;
	char topic[TELEM_TOPIC_MAX];

	if (blen < 2)
		return;
	tlen = (uint16_t)(((uint16_t)body[0] << 8) | body[1]);
	off = 2U + (size_t)tlen;
	if (off > blen)
		return;
	if (tlen >= sizeof(topic))
		tlen = sizeof(topic) - 1;
	memcpy(topic, body + 2, tlen);
	topic[tlen] = '\0';

	if (qos > 0) {
		if (off + 2 > blen)
			return;
		pkt_id = (uint16_t)(((uint16_t)body[off] << 8) | body[off + 1]);
		off += 2;
		if (qos == 1) {
			uint8_t ack[2];

			put_u16(ack, pkt_id);
			(void)send_packet(m, 0x40U, ack, 2);
		}
	}
	if (m->on_msg)
		m->on_msg(m->cb_user, topic, body + off, blen - off, retained);
}

static bool dispatch_rx_pkt(struct mqtt_client *m, uint8_t hdr0,
			    const uint8_t *body, size_t blen, uint64_t now_ms)
{
	uint8_t ptype = hdr0 >> 4;

	m->last_rx_ms = now_ms;
	if (ptype == 2U) {
		if (blen < 2 || body[1] != 0)
			return false;
		m->state = MQ_READY;
		m->backoff_ms = MQ_BACKOFF_MIN_MS;
		m->just_connected = true;
		return true;
	}
	if (ptype == 3U) {
		handle_publish_rx(m, hdr0, body, blen);
		return true;
	}
	if (ptype == 13U) {
		m->ping_pending = false;
		return true;
	}
	return true;
}

static bool recv_into_rx(struct mqtt_client *m)
{
	ssize_t n;

	if (m->rx_len >= MQTT_RX_BUF_CAP)
		return true;
	n = recv(m->fd, m->rx + m->rx_len, MQTT_RX_BUF_CAP - m->rx_len, 0);
	if (n == 0)
		return false;
	if (n < 0)
		return (errno == EAGAIN || errno == EWOULDBLOCK);
	m->rx_len += (size_t)n;
	return true;
}

static bool drain_rx(struct mqtt_client *m, uint64_t now_ms)
{
	if (!recv_into_rx(m))
		return false;
	while (m->rx_len >= 2) {
		size_t rem = 0, hlen = 0, total;
		int r = decode_remlen(m->rx, m->rx_len, &rem, &hlen);

		if (r < 0 || hlen + rem > MQTT_RX_BUF_CAP)
			return false;
		if (r == 0 || m->rx_len < hlen + rem)
			break;
		total = hlen + rem;
		if (!dispatch_rx_pkt(m, m->rx[0], m->rx + hlen, rem, now_ms))
			return false;
		if (m->rx_len > total)
			memmove(m->rx, m->rx + total, m->rx_len - total);
		m->rx_len -= total;
	}
	return true;
}

static void tick_keepalive(struct mqtt_client *m, uint64_t now_ms)
{
	uint64_t ka_ms = (uint64_t)m->cfg->keepalive_s * 1000ULL;

	if (m->ping_pending) {
		if (now_ms >= m->last_tx_ms + MQ_CONNECT_TIMEOUT_MS)
			mqtt_close(m, now_ms);
		return;
	}
	if (ka_ms > 0 && now_ms >= m->last_tx_ms + ka_ms && send_packet(m, 0xC0U, NULL, 0)) {
		m->ping_pending = true;
		m->last_tx_ms = now_ms;
	}
}

void mqtt_tick(struct mqtt_client *m, uint64_t now_ms)
{
	if (m->state == MQ_DOWN) {
		if (now_ms >= m->next_retry_ms)
			start_connect(m, now_ms);
		return;
	}
	if (m->state != MQ_READY) {
		if (now_ms >= m->state_ms + MQ_CONNECT_TIMEOUT_MS)
			mqtt_close(m, now_ms);
		return;
	}
	tick_keepalive(m, now_ms);
}

static bool finish_connect(struct mqtt_client *m, uint64_t now_ms)
{
	int err = 0;
	socklen_t len = sizeof(err);

	if (getsockopt(m->fd, SOL_SOCKET, SO_ERROR, &err, &len) != 0 || err != 0)
		return false;
	m->state = MQ_WAIT_CONNACK;
	m->state_ms = now_ms;
	return queue_connect_pkt(m);
}

void mqtt_on_io(struct mqtt_client *m, short revents, uint64_t now_ms)
{
	if (m->fd < 0)
		return;
	if (revents & (POLLERR | POLLHUP | POLLNVAL)) {
		mqtt_close(m, now_ms);
		return;
	}
	if (m->state == MQ_CONNECTING) {
		if ((revents & POLLOUT) && !finish_connect(m, now_ms))
			mqtt_close(m, now_ms);
		return;
	}
	if ((revents & POLLIN) && !drain_rx(m, now_ms)) {
		mqtt_close(m, now_ms);
		return;
	}
	if ((revents & POLLOUT) && !flush_tx(m, now_ms))
		mqtt_close(m, now_ms);
}

bool mqtt_publish(struct mqtt_client *m, const char *topic,
		  const void *payload, size_t plen, uint8_t qos, bool retain)
{
	uint8_t body[TELEM_LINE_MAX + TELEM_TOPIC_MAX + 8];
	size_t off = 0;
	uint8_t hdr0 = (uint8_t)(0x30U | ((qos & 0x03U) << 1) | (retain ? 1U : 0U));

	if (!mqtt_is_ready(m) || !topic || plen > TELEM_LINE_MAX) {
		m->stats.pub_drop++;
		return false;
	}
	off = put_mqtt_str(body, sizeof(body), off, topic);
	if (qos > 0) {
		put_u16(body + off, alloc_pkt_id(m));
		off += 2;
	}
	if (off + plen > sizeof(body)) {
		m->stats.pub_drop++;
		return false;
	}
	if (plen > 0)
		memcpy(body + off, payload, plen);
	off += plen;
	if (!send_packet(m, hdr0, body, off)) {
		m->stats.pub_drop++;
		return false;
	}
	m->stats.pub_ok++;
	(void)flush_tx(m, mono_now_ms());
	return true;
}

bool mqtt_subscribe(struct mqtt_client *m, const char *topic, uint8_t qos)
{
	uint8_t body[TELEM_TOPIC_MAX + 8];
	size_t off = 0;

	if (!mqtt_is_ready(m) || !topic || !topic[0])
		return false;
	put_u16(body, alloc_pkt_id(m));
	off = 2;
	off = put_mqtt_str(body, sizeof(body), off, topic);
	if (off + 1 > sizeof(body))
		return false;
	body[off++] = qos & 0x03U;
	if (!send_packet(m, 0x82U, body, off))
		return false;
	(void)flush_tx(m, mono_now_ms());
	return true;
}
