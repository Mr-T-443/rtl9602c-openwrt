/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _GNU_SOURCE
#include "telem.h"
#include "dashboard_gz.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#define HTTP_IDLE_TIMEOUT_MS 5000ULL

static void fd_nonblock_cloexec(int fd)
{
	int fl = fcntl(fd, F_GETFL, 0);

	if (fl >= 0)
		(void)fcntl(fd, F_SETFL, fl | O_NONBLOCK);
	(void)fcntl(fd, F_SETFD, FD_CLOEXEC);
}

static void client_reset(struct http_client *cl)
{
	if (cl->fd >= 0)
		close(cl->fd);
	if (cl->owned_body && cl->dyn_body)
		free(cl->dyn_body);
	memset(cl, 0, sizeof(*cl));
	cl->fd = -1;
}

int http_init(struct http_server *srv, uint16_t port)
{
	struct sockaddr_in sa;
	int fd, one = 1, i;

	memset(srv, 0, sizeof(*srv));
	srv->listen_fd = -1;
	for (i = 0; i < HTTP_MAX_CLIENTS; i++)
		srv->clients[i].fd = -1;

	fd = socket(AF_INET, SOCK_STREAM, 0);
	if (fd < 0)
		return -1;
	fd_nonblock_cloexec(fd);
	setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
	memset(&sa, 0, sizeof(sa));
	sa.sin_family = AF_INET;
	sa.sin_addr.s_addr = htonl(INADDR_ANY);
	sa.sin_port = htons(port);
	if (bind(fd, (struct sockaddr *)&sa, sizeof(sa)) != 0 || listen(fd, 8) != 0) {
		close(fd);
		return -1;
	}
	srv->listen_fd = fd;
	return 0;
}

void http_close(struct http_server *srv)
{
	int i;

	for (i = 0; i < HTTP_MAX_CLIENTS; i++)
		client_reset(&srv->clients[i]);
	if (srv->listen_fd >= 0) {
		close(srv->listen_fd);
		srv->listen_fd = -1;
	}
}

static void accept_clients(struct http_server *srv, uint64_t now_ms)
{
	for (;;) {
		int cfd, i, slot = -1;

		cfd = accept(srv->listen_fd, NULL, NULL);
		if (cfd >= 0)
			fd_nonblock_cloexec(cfd);
		if (cfd < 0)
			return;
		for (i = 0; i < HTTP_MAX_CLIENTS; i++) {
			if (srv->clients[i].fd < 0) {
				slot = i;
				break;
			}
		}
		if (slot < 0) {
			close(cfd);
			return;
		}
		srv->clients[slot].fd = cfd;
		srv->clients[slot].last_ms = now_ms;
	}
}

static void set_resp(struct http_client *cl, const char *status, const char *ctype,
		     const char *extra_hdr, const char *body, size_t blen, bool owned)
{
	int n;

	n = snprintf(cl->hdr, sizeof(cl->hdr),
		     "HTTP/1.1 %s\r\n"
		     "Content-Type: %s\r\n"
		     "Content-Length: %zu\r\n"
		     "Access-Control-Allow-Origin: *\r\n"
		     "Access-Control-Allow-Methods: GET, HEAD, OPTIONS\r\n"
		     "Cache-Control: no-store\r\n"
		     "%s"
		     "Connection: close\r\n\r\n",
		     status, ctype, blen, extra_hdr ? extra_hdr : "");
	cl->hlen = (n > 0 && (size_t)n < sizeof(cl->hdr)) ? (size_t)n : 0;
	cl->hoff = 0;
	cl->wptr = body;
	cl->wlen = blen;
	cl->woff = 0;
	cl->owned_body = owned;
	cl->dyn_body = owned ? (char *)body : NULL;
}

static void serve_history(struct http_client *cl, const struct telem_ring *ring, uint32_t want)
{
	uint32_t take, start, i;
	size_t total = 0, pos = 0;
	char *buf;

	if (ring->count == 0) {
		set_resp(cl, "200 OK", "application/x-ndjson", "", "", 0, false);
		return;
	}
	take = (want == 0 || want > ring->count) ? ring->count : want;
	if (take > TELEM_RING_CAP)
		take = TELEM_RING_CAP;
	start = (ring->head + TELEM_RING_CAP - take) % TELEM_RING_CAP;
	for (i = 0; i < take; i++)
		total += ring->lens[(start + i) % TELEM_RING_CAP];
	buf = malloc(total + 1);
	if (!buf) {
		set_resp(cl, "503 Service Unavailable", "text/plain", "", "oom\n", 4, false);
		return;
	}
	for (i = 0; i < take; i++) {
		uint32_t idx = (start + i) % TELEM_RING_CAP;
		size_t ln = ring->lens[idx];

		memcpy(buf + pos, ring->lines[idx], ln);
		pos += ln;
	}
	buf[pos] = '\0';
	set_resp(cl, "200 OK", "application/x-ndjson", "", buf, pos, true);
}

static uint32_t parse_history_param(const char *path)
{
	const char *q = strstr(path, "history=");
	unsigned int v = 0;

	if (!q)
		return 0;
	if (sscanf(q + 8, "%u", &v) != 1 || v == 0)
		return 60;
	return (v > TELEM_RING_CAP) ? TELEM_RING_CAP : v;
}

static void serve_telemetry(struct http_client *cl, const struct telem_ring *ring, const char *path)
{
	const char *latest = NULL;
	uint32_t hist = (strcmp(path, "/history.jsonl") == 0) ? 60U : parse_history_param(path);
	size_t len;

	if (hist > 0) {
		serve_history(cl, ring, hist);
		return;
	}
	len = ring_latest(ring, &latest);
	if (latest)
		set_resp(cl, "200 OK", "application/x-ndjson", "", latest, len, false);
	else
		set_resp(cl, "200 OK", "application/x-ndjson", "", "{}\n", 3, false);
}

static void serve_health(struct http_client *cl, const struct telem_ring *ring)
{
	char *hb = malloc(64);
	int n = hb ? snprintf(hb, 64, "{\"ok\":true,\"samples\":%u}\n", ring->count) : 0;

	if (hb && n > 0)
		set_resp(cl, "200 OK", "application/json", "", hb, (size_t)n, true);
	else
		set_resp(cl, "200 OK", "application/json", "", "{\"ok\":true}\n", 12, false);
}

static void route_get(struct http_client *cl, const struct telem_ring *ring, const char *path)
{
	if (strcmp(path, "/") == 0 || strcmp(path, "/index.html") == 0) {
		set_resp(cl, "200 OK", "text/html; charset=utf-8",
			 "Content-Encoding: gzip\r\n",
			 (const char *)dashboard_html_gz, dashboard_html_gz_len, false);
		return;
	}
	if (strncmp(path, "/telemetry.jsonl", 16) == 0 || strcmp(path, "/history.jsonl") == 0) {
		serve_telemetry(cl, ring, path);
		return;
	}
	if (strcmp(path, "/health") == 0) {
		serve_health(cl, ring);
		return;
	}
	set_resp(cl, "404 Not Found", "text/plain", "", "not found\n", 10, false);
}

static void route_request(struct http_client *cl, const struct telem_ring *ring)
{
	char method[12] = "", path[128] = "";
	bool is_head;

	if (sscanf(cl->rbuf, "%11s %127s", method, path) != 2) {
		set_resp(cl, "400 Bad Request", "text/plain", "", "bad request\n", 12, false);
		return;
	}
	if (strcmp(method, "OPTIONS") == 0) {
		set_resp(cl, "204 No Content", "text/plain", "", "", 0, false);
		return;
	}
	is_head = (strcmp(method, "HEAD") == 0);
	if (!is_head && strcmp(method, "GET") != 0) {
		set_resp(cl, "405 Method Not Allowed", "text/plain", "", "method\n", 7, false);
		return;
	}
	route_get(cl, ring, path);
	if (is_head)
		cl->wlen = 0;
}

static void client_step_read(struct http_client *cl, const struct telem_ring *ring, uint64_t now_ms)
{
	ssize_t n;

	if (cl->hlen > 0)
		return;
	n = recv(cl->fd, cl->rbuf + cl->rlen, sizeof(cl->rbuf) - 1 - cl->rlen, 0);
	if (n < 0) {
		if (errno != EAGAIN && errno != EWOULDBLOCK)
			client_reset(cl);
		return;
	}
	if (n == 0) {
		client_reset(cl);
		return;
	}
	cl->rlen += (size_t)n;
	cl->rbuf[cl->rlen] = '\0';
	cl->last_ms = now_ms;
	if (strstr(cl->rbuf, "\r\n\r\n") || strstr(cl->rbuf, "\n\n") ||
	    cl->rlen >= sizeof(cl->rbuf) - 1)
		route_request(cl, ring);
}

static bool send_chunk(struct http_client *cl, const char *buf, size_t len, size_t *off, uint64_t now_ms)
{
	ssize_t n;

	if (*off >= len)
		return true;
	n = send(cl->fd, buf + *off, len - *off, MSG_NOSIGNAL);
	if (n < 0) {
		if (errno != EAGAIN && errno != EWOULDBLOCK)
			client_reset(cl);
		return false;
	}
	*off += (size_t)n;
	cl->last_ms = now_ms;
	return *off >= len;
}

static void client_step_write(struct http_client *cl, uint64_t now_ms)
{
	if (!send_chunk(cl, cl->hdr, cl->hlen, &cl->hoff, now_ms))
		return;
	if (!send_chunk(cl, cl->wptr, cl->wlen, &cl->woff, now_ms))
		return;
	client_reset(cl);
}

int http_fill_pollfds(struct http_server *srv, void *pfds_void, int max_fds)
{
	struct pollfd *pfds = (struct pollfd *)pfds_void;
	int nfds = 0, i;

	if (srv->listen_fd >= 0 && nfds < max_fds) {
		pfds[nfds].fd = srv->listen_fd;
		pfds[nfds].events = POLLIN;
		pfds[nfds].revents = 0;
		nfds++;
	}
	for (i = 0; i < HTTP_MAX_CLIENTS && nfds < max_fds; i++) {
		if (srv->clients[i].fd < 0)
			continue;
		pfds[nfds].fd = srv->clients[i].fd;
		pfds[nfds].events = (srv->clients[i].hlen > 0) ? POLLOUT : POLLIN;
		pfds[nfds].revents = 0;
		nfds++;
	}
	return nfds;
}

void http_service(struct http_server *srv, const struct telem_ring *ring, uint64_t now_ms)
{
	int i;

	if (srv->listen_fd >= 0)
		accept_clients(srv, now_ms);
	for (i = 0; i < HTTP_MAX_CLIENTS; i++) {
		struct http_client *cl = &srv->clients[i];

		if (cl->fd < 0)
			continue;
		if (now_ms > cl->last_ms + HTTP_IDLE_TIMEOUT_MS) {
			client_reset(cl);
			continue;
		}
		if (cl->hlen == 0)
			client_step_read(cl, ring, now_ms);
		if (cl->fd >= 0 && cl->hlen > 0)
			client_step_write(cl, now_ms);
	}
}
