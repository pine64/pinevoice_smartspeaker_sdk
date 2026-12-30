// Copyright 2026 Jan Claussen
// SPDX-License-Identifier: Apache-2.0

/*
 * Frame layer of the ESPHome API.
 *
 * Plaintext:  [0x00][varint size][varint type][payload]
 * Noise:      [0x01][u16 BE len][body]
 *   handshake body: 0x00 + Noise message, or 0x01 + reason on reject
 *   transport body: ChaChaPoly( [u16 BE type][u16 BE len][payload] )
 */

#include <string.h>

#include "api_internal.h"
#include "ea_socket.h"

#define TAG "ea_frame"

#define PLAINTEXT_INDICATOR	0x00
#define NOISE_INDICATOR		0x01
#define NOISE_HS_OK		0x00
#define NOISE_HS_REJECT		0x01
#define NOISE_MAX_HANDSHAKE	128

static const uint8_t noise_prologue_prefix[] = "NoiseAPIInit";

/* ---------------------------------------------------------------- send */

static int send_all(int fd, const uint8_t *buf, size_t len)
{
	while (len) {
		ssize_t n = send(fd, buf, len, 0);

		if (n < 0) {
			if (errno == EINTR)
				continue;

			return -1;
		}

		buf += n;
		len -= (size_t)n;
	}

	return 0;
}

static int send_noise_frame(struct ea_conn *c, const uint8_t *body, size_t len)
{
	uint8_t hdr[3] = { NOISE_INDICATOR, (uint8_t)(len >> 8), (uint8_t)len };

	if (len > 0xffff)
		return -1;

	if (send_all(c->fd, hdr, sizeof(hdr)))
		return -1;

	return send_all(c->fd, body, len);
}

/*
 * Transmit a message. For plaintext the header is written into the
 * headroom in front of payload, which must live inside c->tx. For noise
 * the payload is encrypted into c->tx_enc.
 */
int ea_frame_send(struct ea_conn *c, uint16_t type, const uint8_t *payload, size_t len)
{
	int ret;

	if (c->fd < 0 || c->state == CONN_FREE || c->state == CONN_CLOSING)
		return -1;

	if (!c->noise_mode) {
		uint8_t *hdr = (uint8_t *)payload;
		size_t hlen = 1 + pb_varint_size(len) + pb_varint_size(type);
		struct pb_writer w;

		hdr -= hlen;
		pb_writer_init(&w, hdr, hlen);
		pb_put_varint(&w, PLAINTEXT_INDICATOR);
		pb_put_varint(&w, len);
		pb_put_varint(&w, type);

		return send_all(c->fd, hdr, hlen + len);
	}

	if (c->state != CONN_WAIT_HELLO && c->state != CONN_CONNECTED)
		return -1;

	{
		/* Build [type][len][payload] in place using the headroom. */
		uint8_t *plain = (uint8_t *)payload - 4;
		size_t enc_len;

		plain[0] = (uint8_t)(type >> 8);
		plain[1] = (uint8_t)type;
		plain[2] = (uint8_t)(len >> 8);
		plain[3] = (uint8_t)len;

		ret = ea_noise_encrypt(&c->noise, plain, len + 4, c->tx_enc,
				       g_ea.cfg.tx_buf_size + EA_NOISE_TAG_LEN, &enc_len);

		if (ret) {
			EA_LOGE(TAG, "encrypt failed %d", ret);
			return -1;
		}

		return send_noise_frame(c, c->tx_enc, enc_len);
	}
}

/* ------------------------------------------------------------ receive */

static void consume(struct ea_conn *c, size_t n)
{
	memmove(c->rx, c->rx + n, c->rx_len - n);
	c->rx_len -= n;
}

static int process_plaintext(struct ea_conn *c)
{
	while (c->rx_len) {
		struct pb_reader r;
		uint64_t size, type;
		size_t hdr;

		if (c->rx[0] != PLAINTEXT_INDICATOR) {
			static const uint8_t err[] = "\0" "Bad indicator byte";

			EA_LOGW(TAG, "bad indicator 0x%02x", c->rx[0]);
			send_all(c->fd, err, sizeof(err) - 1);

			return -1;
		}

		pb_reader_init(&r, c->rx + 1, c->rx_len - 1);

		{
			/* Varints are parsed by hand because pb_next expects a tag. */
			unsigned shift = 0;
			size_t i = 0;

			size = 0;

			for (;; i++) {
				if (i >= r.len)
					return 0; /* need more */

				size |= (uint64_t)(r.buf[i] & 0x7f) << shift;
				shift += 7;

				if (!(r.buf[i] & 0x80))
					break;

				if (shift > 21)
					return -1;
			}

			i++;
			shift = 0;
			type = 0;

			for (;; i++) {
				if (i >= r.len)
					return 0;

				type |= (uint64_t)(r.buf[i] & 0x7f) << shift;
				shift += 7;

				if (!(r.buf[i] & 0x80))
					break;

				if (shift > 21)
					return -1;
			}

			hdr = 1 + i + 1;
		}

		if (size > g_ea.cfg.rx_buf_size - hdr || type > 0xffff) {
			EA_LOGW(TAG, "frame too large (%u)", (unsigned)size);
			return -1;
		}

		if (c->rx_len < hdr + size)
			return 0;

		ea_conn_handle_message(c, (uint16_t)type, c->rx + hdr, (size_t)size);

		if (c->state == CONN_CLOSING)
			return -1;

		consume(c, hdr + (size_t)size);
	}

	return 0;
}

static int noise_reject(struct ea_conn *c, const char *reason)
{
	uint8_t body[64];
	size_t len = strlen(reason);

	if (len > sizeof(body) - 1)
		len = sizeof(body) - 1;

	body[0] = NOISE_HS_REJECT;
	memcpy(body + 1, reason, len);
	send_noise_frame(c, body, len + 1);

	return -1;
}

static int send_server_hello(struct ea_conn *c)
{
	uint8_t body[1 + 64 + 1 + 18];
	size_t n = 0;
	const char *name = g_ea.cfg.name ? g_ea.cfg.name : "";
	const char *mac = g_ea.cfg.mac ? g_ea.cfg.mac : "";
	size_t name_len = strlen(name), mac_len = strlen(mac);

	if (name_len > 64)
		name_len = 64;

	if (mac_len > 17)
		mac_len = 17;

	body[n++] = 0x01; /* chosen protocol: Noise_NNpsk0_25519_ChaChaPoly_SHA256 */
	memcpy(body + n, name, name_len);
	n += name_len;
	body[n++] = 0;
	memcpy(body + n, mac, mac_len);
	n += mac_len;
	body[n++] = 0;

	return send_noise_frame(c, body, n);
}

static int handle_handshake_frame(struct ea_conn *c, const uint8_t *body, size_t len)
{
	uint8_t prologue[sizeof(noise_prologue_prefix) - 1 + 2 + NOISE_MAX_HANDSHAKE];
	uint8_t msg2[EA_NOISE_MSG_LEN];
	size_t plen, out_len;
	int ret;

	if (c->noise_step == 0) {
		/*
		 * Client hello. Its length and body become part of the
		 * prologue; ESPHome clients send it empty.
		 */
		plen = sizeof(noise_prologue_prefix) - 1;
		memcpy(prologue, noise_prologue_prefix, plen);
		prologue[plen++] = (uint8_t)(len >> 8);
		prologue[plen++] = (uint8_t)len;
		memcpy(prologue + plen, body, len);
		plen += len;

		ret = ea_noise_init(&c->noise, g_ea.psk, prologue, plen);

		if (ret)
			return noise_reject(c, "Handshake init failed");

		if (send_server_hello(c))
			return -1;

		c->noise_step = 1;

		return 0;
	}

	/* Handshake message 1 */
	if (!len)
		return noise_reject(c, "Empty handshake message");

	if (body[0] != NOISE_HS_OK)
		return noise_reject(c, "Bad handshake error byte");

	ret = ea_noise_read_msg1(&c->noise, body + 1, len - 1);

	if (ret == EA_NOISE_ERR_MAC)
		return noise_reject(c, "Handshake MAC failure");

	if (ret)
		return noise_reject(c, "Handshake error");

	ret = ea_noise_write_msg2(&c->noise, msg2, sizeof(msg2), &out_len);

	if (ret)
		return noise_reject(c, "Handshake error");

	{
		uint8_t frame[1 + EA_NOISE_MSG_LEN];

		frame[0] = NOISE_HS_OK;
		memcpy(frame + 1, msg2, out_len);

		if (send_noise_frame(c, frame, out_len + 1))
			return -1;
	}

	c->state = CONN_WAIT_HELLO;
	EA_LOGD(TAG, "noise handshake complete");

	return 0;
}

static int process_noise(struct ea_conn *c)
{
	while (c->rx_len >= 3) {
		size_t len, dec_len;
		uint8_t *body;
		int ret;

		if (c->rx[0] != NOISE_INDICATOR) {
			EA_LOGW(TAG, "bad indicator 0x%02x", c->rx[0]);
			return noise_reject(c, "Bad indicator byte");
		}

		len = ((size_t)c->rx[1] << 8) | c->rx[2];

		if (c->state == CONN_HANDSHAKE && len > NOISE_MAX_HANDSHAKE)
			return noise_reject(c, "Bad handshake packet len");

		if (len > g_ea.cfg.rx_buf_size - 3)
			return -1;

		if (c->rx_len < 3 + len)
			return 0;

		body = c->rx + 3;

		if (c->state == CONN_HANDSHAKE) {
			ret = handle_handshake_frame(c, body, len);

			if (ret)
				return ret;

			consume(c, 3 + len);
			continue;
		}

		/* Transport: decrypt in place, body shrinks by the tag. */
		ret = ea_noise_decrypt(&c->noise, body, len, body, len, &dec_len);

		if (ret || dec_len < 4) {
			EA_LOGW(TAG, "decrypt failed %d", ret);
			return -1;
		}

		{
			uint16_t type = ((uint16_t)body[0] << 8) | body[1];
			size_t plen = ((size_t)body[2] << 8) | body[3];

			if (plen > dec_len - 4)
				return -1;

			ea_conn_handle_message(c, type, body + 4, plen);
		}

		if (c->state == CONN_CLOSING)
			return -1;

		consume(c, 3 + len);
	}

	return 0;
}

int ea_frame_process_rx(struct ea_conn *c)
{
	if (c->noise_mode)
		return process_noise(c);

	return process_plaintext(c);
}
