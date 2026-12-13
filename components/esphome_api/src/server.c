// Copyright 2026 Jan Claussen
// SPDX-License-Identifier: Apache-2.0

#include <stdlib.h>
#include <string.h>

#include <mbedtls/base64.h>

#include "api_internal.h"
#include "ea_socket.h"

#define TAG "ea_server"

#define DEFAULT_RX_BUF		8192
#define DEFAULT_TX_BUF		4096
#define API_VERSION_MAJOR	1
#define API_VERSION_MINOR	20
#define PING_INTERVAL_MS	60000
#define PING_TIMEOUT_MS		30000
#define HANDSHAKE_TIMEOUT_MS	10000

struct ea_server g_ea;

/* ------------------------------------------------------- connections */

static void conn_release(struct ea_conn *c)
{
	if (c->fd >= 0)
		close(c->fd);

	c->fd = -1;
	ea_noise_free(&c->noise);
	free(c->rx);
	free(c->tx);
	free(c->tx_enc);
	c->rx = c->tx = c->tx_enc = NULL;
	c->rx_len = 0;
	c->subscribed_states = false;
	c->va_subscribed = false;
	c->state = CONN_FREE;
}

void ea_conn_close(struct ea_conn *c)
{
	c->state = CONN_CLOSING;
}

static void conn_teardown(struct ea_conn *c)
{
	bool was_va = c->va_subscribed;

	EA_LOGI(TAG, "client disconnected");
	ea_port_mutex_lock(g_ea.lock);
	conn_release(c);
	ea_port_mutex_unlock(g_ea.lock);

	if (was_va)
		ea_va_conn_closed(c);
}

static struct ea_conn *conn_alloc(int fd)
{
	struct ea_conn *c = NULL;

	for (int i = 0; i < EA_MAX_CLIENTS; i++) {
		if (g_ea.conns[i].state == CONN_FREE) {
			c = &g_ea.conns[i];
			break;
		}
	}

	if (!c)
		return NULL;

	memset(c, 0, sizeof(*c));
	c->fd = fd;
	c->noise_mode = g_ea.noise_enabled;
	c->rx = malloc(g_ea.cfg.rx_buf_size);
	c->tx = malloc(EA_TX_HEADROOM + g_ea.cfg.tx_buf_size);
	c->tx_enc = c->noise_mode ? malloc(g_ea.cfg.tx_buf_size + EA_NOISE_TAG_LEN + 4) : NULL;

	if (!c->rx || !c->tx || (c->noise_mode && !c->tx_enc)) {
		conn_release(c);
		return NULL;
	}

	c->state = c->noise_mode ? CONN_HANDSHAKE : CONN_WAIT_HELLO;
	c->last_rx_ms = ea_port_now_ms();
	c->last_ping_ms = c->last_rx_ms;

	return c;
}

/* ------------------------------------------------------------ sending */

struct pb_writer *ea_msg_begin(struct ea_conn *c)
{
	static __thread struct pb_writer w;

	pb_writer_init(&w, c->tx + EA_TX_HEADROOM, g_ea.cfg.tx_buf_size);

	return &w;
}

int ea_msg_end(struct ea_conn *c, struct pb_writer *w, uint16_t type)
{
	int ret;

	if (w->overflow) {
		EA_LOGE(TAG, "message %u too large for tx buffer", type);
		return -1;
	}

	ea_port_mutex_lock(g_ea.lock);
	ret = ea_frame_send(c, type, w->buf, w->len);
	ea_port_mutex_unlock(g_ea.lock);

	if (ret)
		ea_conn_close(c);

	return ret;
}

void ea_broadcast(ea_conn_pred_t pred, uint16_t type, const uint8_t *payload, size_t len)
{
	ea_port_mutex_lock(g_ea.lock);

	for (int i = 0; i < EA_MAX_CLIENTS; i++) {
		struct ea_conn *c = &g_ea.conns[i];

		if (c->state != CONN_CONNECTED || !pred(c))
			continue;

		if (len > g_ea.cfg.tx_buf_size) {
			EA_LOGE(TAG, "broadcast %u too large", type);
			break;
		}

		memcpy(c->tx + EA_TX_HEADROOM, payload, len);

		if (ea_frame_send(c, type, c->tx + EA_TX_HEADROOM, len))
			ea_conn_close(c);
	}

	ea_port_mutex_unlock(g_ea.lock);
}

bool ea_pred_subscribed_states(const struct ea_conn *c)
{
	return c->subscribed_states;
}

bool ea_pred_va_subscribed(const struct ea_conn *c)
{
	return c->va_subscribed;
}

/* ----------------------------------------------------------- messages */

static void send_empty(struct ea_conn *c, uint16_t type)
{
	struct pb_writer *w = ea_msg_begin(c);

	ea_msg_end(c, w, type);
}

static void handle_hello(struct ea_conn *c, const uint8_t *payload, size_t len)
{
	struct pb_reader r;
	struct pb_field f;
	char client[64] = "";
	uint32_t major = 0, minor = 0;
	struct pb_writer *w;

	pb_reader_init(&r, payload, len);

	while (pb_next(&r, &f)) {
		switch (f.number) {
		case 1:
			pb_field_string(&f, client, sizeof(client));
			break;
		case 2:
			major = (uint32_t)f.varint;
			break;
		case 3:
			minor = (uint32_t)f.varint;
			break;
		default:
			break;
		}
	}

	EA_LOGI(TAG, "hello from '%s' (api %u.%u)", client, major, minor);

	w = ea_msg_begin(c);
	pb_put_uint32(w, 1, API_VERSION_MAJOR);
	pb_put_uint32(w, 2, API_VERSION_MINOR);
	pb_put_string_force(w, 3, g_ea.cfg.esphome_version);
	pb_put_string_force(w, 4, g_ea.cfg.name);

	if (!ea_msg_end(c, w, MSG_HELLO_RESPONSE))
		c->state = CONN_CONNECTED;
}

static void handle_device_info(struct ea_conn *c)
{
	struct pb_writer *w = ea_msg_begin(c);
	const struct ea_config *cfg = &g_ea.cfg;

	pb_put_string_force(w, 2, cfg->name);
	pb_put_string_force(w, 3, cfg->mac);
	pb_put_string_force(w, 4, cfg->esphome_version);
	pb_put_string_force(w, 5, cfg->compilation_time);
	pb_put_string_force(w, 6, cfg->model);
	pb_put_string_force(w, 8, cfg->project_name);
	pb_put_string_force(w, 9, cfg->project_version);
	pb_put_string_force(w, 12, cfg->manufacturer);
	pb_put_string_force(w, 13, cfg->friendly_name);

	if (cfg->voice_assistant_feature_flags) {
		/* legacy_voice_assistant_version: 2 means "speaks the current protocol" */
		pb_put_uint32(w, 14, 2);
		pb_put_uint32(w, 17, cfg->voice_assistant_feature_flags);
	}

	/* api_encryption_supported: HA offers to provision a key when we are plaintext. */
	pb_put_bool(w, 19, cfg->on_noise_key_set != NULL || g_ea.noise_enabled);
	ea_msg_end(c, w, MSG_DEVICE_INFO_RESPONSE);
}

/*
 * Home Assistant sends the key base64 encoded like in an ESPHome YAML; raw
 * 32 byte keys are accepted too. Returns 0 and fills key on success.
 */
static int decode_psk(const struct pb_field *f, uint8_t key[EA_PSK_LEN])
{
	size_t olen = 0;

	if (f->data_len == EA_PSK_LEN) {
		memcpy(key, f->data, EA_PSK_LEN);
		return 0;
	}

	if (mbedtls_base64_decode(key, EA_PSK_LEN, &olen, f->data, f->data_len) || olen != EA_PSK_LEN)
		return -1;

	return 0;
}

static void handle_noise_set_key(struct ea_conn *c, const uint8_t *payload, size_t len)
{
	struct pb_reader r;
	struct pb_field f;
	uint8_t key[EA_PSK_LEN];
	bool have_key = false;
	struct pb_writer *w;
	bool ok = false;

	pb_reader_init(&r, payload, len);

	while (pb_next(&r, &f)) {
		if (f.number == 1 && f.wire == PB_WT_LEN)
			have_key = !decode_psk(&f, key);
	}

	if (have_key && g_ea.cfg.on_noise_key_set && !g_ea.cfg.on_noise_key_set(key)) {
		ea_port_mutex_lock(g_ea.lock);
		memcpy(g_ea.psk, key, EA_PSK_LEN);
		g_ea.cfg.psk = g_ea.psk;
		g_ea.noise_enabled = true;
		ea_port_mutex_unlock(g_ea.lock);
		ok = true;
		EA_LOGI(TAG, "encryption key provisioned, new connections require noise");
	} else {
		EA_LOGW(TAG, "encryption key rejected");
	}

	w = ea_msg_begin(c);
	pb_put_bool(w, 1, ok);
	ea_msg_end(c, w, MSG_NOISE_ENCRYPTION_SET_KEY_RESPONSE);
}

static void handle_device_capabilities(struct ea_conn *c)
{
	struct pb_writer *w = ea_msg_begin(c);

	if (g_ea.cfg.voice_assistant_feature_flags) {
		size_t mark = pb_begin_submsg(w, 2);

		pb_put_uint32(w, 1, g_ea.cfg.voice_assistant_feature_flags);
		pb_end_submsg(w, mark);
	}

	ea_msg_end(c, w, MSG_DEVICE_CAPABILITIES_RESPONSE);
}

void ea_conn_handle_message(struct ea_conn *c, uint16_t type, const uint8_t *payload, size_t len)
{
	c->last_rx_ms = ea_port_now_ms();

	if (c->state == CONN_WAIT_HELLO) {
		if (type != MSG_HELLO_REQUEST) {
			EA_LOGW(TAG, "message %u before hello", type);
			ea_conn_close(c);
			return;
		}

		handle_hello(c, payload, len);

		return;
	}

	switch (type) {
	case MSG_HELLO_REQUEST:
		handle_hello(c, payload, len);
		break;

	case MSG_AUTHENTICATION_REQUEST:
		/* No password support: every password is accepted. */
		send_empty(c, MSG_AUTHENTICATION_RESPONSE);
		break;

	case MSG_DISCONNECT_REQUEST:
		send_empty(c, MSG_DISCONNECT_RESPONSE);
		ea_conn_close(c);
		break;

	case MSG_DISCONNECT_RESPONSE:
		ea_conn_close(c);
		break;

	case MSG_PING_REQUEST:
		send_empty(c, MSG_PING_RESPONSE);
		break;

	case MSG_PING_RESPONSE:
		c->ping_outstanding = false;
		break;

	case MSG_DEVICE_INFO_REQUEST:
		handle_device_info(c);
		break;

	case MSG_DEVICE_CAPABILITIES_REQUEST:
		handle_device_capabilities(c);
		break;

	case MSG_NOISE_ENCRYPTION_SET_KEY_REQUEST:
		handle_noise_set_key(c, payload, len);
		break;

	case MSG_LIST_ENTITIES_REQUEST:
		ea_entities_send_list(c);
		send_empty(c, MSG_LIST_ENTITIES_DONE);
		break;

	case MSG_SUBSCRIBE_STATES_REQUEST:
		c->subscribed_states = true;
		ea_entities_send_all_states(c);
		break;

	case MSG_SUBSCRIBE_LOGS_REQUEST:
	case MSG_SUBSCRIBE_HA_SERVICES_REQUEST:
	case MSG_SUBSCRIBE_HA_STATES_REQUEST:
	case MSG_GET_TIME_RESPONSE:
		/* Accepted, nothing to do. */
		break;

	default:
		if (ea_entities_handle_command(c, type, payload, len))
			break;

		if (ea_va_handle_message(c, type, payload, len))
			break;

		EA_LOGD(TAG, "unhandled message type %u (%u bytes)", type, (unsigned)len);
		break;
	}
}

/* ------------------------------------------------------------- socket */

static int listen_socket(uint16_t port)
{
	struct sockaddr_in addr;
	int fd, one = 1;

	fd = socket(AF_INET, SOCK_STREAM, 0);

	if (fd < 0)
		return -1;

	setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));

	memset(&addr, 0, sizeof(addr));
	addr.sin_family = AF_INET;
	addr.sin_addr.s_addr = htonl(INADDR_ANY);
	addr.sin_port = htons(port);

	if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) || listen(fd, 2)) {
		close(fd);
		return -1;
	}

	return fd;
}

static void accept_client(void)
{
	struct sockaddr_in peer;
	socklen_t plen = sizeof(peer);
	struct ea_conn *c;
	int fd, one = 1;

	fd = accept(g_ea.listen_fd, (struct sockaddr *)&peer, &plen);

	if (fd < 0)
		return;

	setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));

	ea_port_mutex_lock(g_ea.lock);
	c = conn_alloc(fd);
	ea_port_mutex_unlock(g_ea.lock);

	if (!c) {
		EA_LOGW(TAG, "too many clients, rejecting");
		close(fd);
		return;
	}

	EA_LOGI(TAG, "client connected");
}

static void conn_check_timeouts(struct ea_conn *c, uint32_t now)
{
	if (c->state != CONN_CONNECTED) {
		if (now - c->last_rx_ms > HANDSHAKE_TIMEOUT_MS) {
			EA_LOGW(TAG, "handshake timeout");
			ea_conn_close(c);
		}

		return;
	}

	if (c->ping_outstanding) {
		if (now - c->last_ping_ms > PING_TIMEOUT_MS) {
			EA_LOGW(TAG, "ping timeout");
			ea_conn_close(c);
		}

		return;
	}

	if (now - c->last_rx_ms > PING_INTERVAL_MS) {
		c->ping_outstanding = true;
		c->last_ping_ms = now;
		send_empty(c, MSG_PING_REQUEST);
	}
}

static void conn_read(struct ea_conn *c)
{
	ssize_t n;

	if (c->rx_len >= g_ea.cfg.rx_buf_size) {
		EA_LOGW(TAG, "rx buffer full");
		ea_conn_close(c);
		return;
	}

	n = recv(c->fd, c->rx + c->rx_len, g_ea.cfg.rx_buf_size - c->rx_len, 0);

	if (n <= 0) {
		if (n < 0 && (errno == EINTR || errno == EAGAIN))
			return;

		ea_conn_close(c);
		return;
	}

	c->rx_len += (size_t)n;

	if (ea_frame_process_rx(c) < 0)
		ea_conn_close(c);
}

static void server_thread(void *arg)
{
	(void)arg;

	while (!g_ea.stop_requested) {
		fd_set rfds;
		struct timeval tv = { .tv_sec = 1, .tv_usec = 0 };
		int maxfd = g_ea.listen_fd;
		uint32_t now;

		FD_ZERO(&rfds);
		FD_SET(g_ea.listen_fd, &rfds);

		for (int i = 0; i < EA_MAX_CLIENTS; i++) {
			struct ea_conn *c = &g_ea.conns[i];

			if (c->state == CONN_FREE)
				continue;

			if (c->state == CONN_CLOSING) {
				conn_teardown(c);
				continue;
			}

			FD_SET(c->fd, &rfds);

			if (c->fd > maxfd)
				maxfd = c->fd;
		}

		if (select(maxfd + 1, &rfds, NULL, NULL, &tv) < 0) {
			if (errno == EINTR)
				continue;

			EA_LOGE(TAG, "select failed: %d", errno);
			ea_port_msleep(100);
			continue;
		}

		if (FD_ISSET(g_ea.listen_fd, &rfds))
			accept_client();

		now = ea_port_now_ms();

		for (int i = 0; i < EA_MAX_CLIENTS; i++) {
			struct ea_conn *c = &g_ea.conns[i];

			if (c->state == CONN_FREE || c->state == CONN_CLOSING)
				continue;

			if (FD_ISSET(c->fd, &rfds))
				conn_read(c);

			if (c->state != CONN_CLOSING)
				conn_check_timeouts(c, now);
		}
	}

	for (int i = 0; i < EA_MAX_CLIENTS; i++) {
		if (g_ea.conns[i].state != CONN_FREE)
			conn_teardown(&g_ea.conns[i]);
	}

	close(g_ea.listen_fd);
	g_ea.listen_fd = -1;
	g_ea.running = false;
}

/* ------------------------------------------------------------- public */

int ea_server_start(const struct ea_config *cfg)
{
	if (g_ea.running || !cfg || !cfg->name || !cfg->mac)
		return -1;

	g_ea.cfg = *cfg;
	g_ea.noise_enabled = cfg->psk != NULL;

	if (cfg->psk) {
		memcpy(g_ea.psk, cfg->psk, EA_PSK_LEN);
		g_ea.cfg.psk = g_ea.psk;
	}

	if (!g_ea.cfg.port)
		g_ea.cfg.port = EA_DEFAULT_PORT;

	if (!g_ea.cfg.rx_buf_size)
		g_ea.cfg.rx_buf_size = DEFAULT_RX_BUF;

	if (!g_ea.cfg.tx_buf_size)
		g_ea.cfg.tx_buf_size = DEFAULT_TX_BUF;

	if (!g_ea.cfg.esphome_version)
		g_ea.cfg.esphome_version = "2026.9.0";

	if (!g_ea.cfg.compilation_time)
		g_ea.cfg.compilation_time = __DATE__ " " __TIME__;

	if (!g_ea.cfg.friendly_name)
		g_ea.cfg.friendly_name = g_ea.cfg.name;

	if (!g_ea.lock)
		g_ea.lock = ea_port_mutex_new();

	if (!g_ea.lock)
		return -1;

	for (int i = 0; i < EA_MAX_CLIENTS; i++) {
		g_ea.conns[i].fd = -1;
		g_ea.conns[i].state = CONN_FREE;
	}

	g_ea.listen_fd = listen_socket(g_ea.cfg.port);

	if (g_ea.listen_fd < 0) {
		EA_LOGE(TAG, "cannot listen on port %u", g_ea.cfg.port);
		return -1;
	}

	g_ea.stop_requested = false;
	g_ea.running = true;

	if (ea_port_thread_create("esphome_api", server_thread, NULL, 8192, 0)) {
		close(g_ea.listen_fd);
		g_ea.running = false;
		return -1;
	}

	EA_LOGI(TAG, "listening on port %u (%s)", g_ea.cfg.port,
		g_ea.noise_enabled ? "noise" : "plaintext");

	return 0;
}

void ea_server_stop(void)
{
	g_ea.stop_requested = true;

	while (g_ea.running)
		ea_port_msleep(10);
}

int ea_server_client_count(void)
{
	int n = 0;

	for (int i = 0; i < EA_MAX_CLIENTS; i++) {
		if (g_ea.conns[i].state == CONN_CONNECTED)
			n++;
	}

	return n;
}
