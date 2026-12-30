// Copyright 2026 Jan Claussen
// SPDX-License-Identifier: Apache-2.0

#include <string.h>

#include "api_internal.h"

#define TAG "ea_va"

#define MAX_EVENT_DATA		8
#define MAX_ACTIVE_WAKE_WORDS	4

void ea_va_set_callbacks(const struct ea_va_callbacks *cb)
{
	if (cb)
		g_ea.va_cb = *cb;
	else
		memset(&g_ea.va_cb, 0, sizeof(g_ea.va_cb));
}

void ea_va_set_wake_words(const struct ea_va_wake_word *available, size_t n_available,
			  const char *const *active, size_t n_active, uint32_t max_active)
{
	g_ea.va_available = available;
	g_ea.va_n_available = n_available;
	g_ea.va_active = active;
	g_ea.va_n_active = n_active;
	g_ea.va_max_active = max_active;
}

bool ea_va_is_connected(void)
{
	for (int i = 0; i < EA_MAX_CLIENTS; i++) {
		if (g_ea.conns[i].state == CONN_CONNECTED && g_ea.conns[i].va_subscribed)
			return true;
	}

	return false;
}

void ea_va_conn_closed(struct ea_conn *c)
{
	(void)c;

	if (g_ea.va_cb.on_subscribed && !ea_va_is_connected())
		g_ea.va_cb.on_subscribed(false, 0);
}

/* ---------------------------------------------------------- incoming */

static void handle_subscribe(struct ea_conn *c, const uint8_t *payload, size_t len)
{
	struct pb_reader r;
	struct pb_field f;
	bool subscribe = false;
	uint32_t flags = 0;

	pb_reader_init(&r, payload, len);

	while (pb_next(&r, &f)) {
		if (f.number == 1)
			subscribe = f.varint != 0;
		else if (f.number == 2)
			flags = (uint32_t)f.varint;
	}

	c->va_subscribed = subscribe;
	c->va_flags = flags;
	EA_LOGI(TAG, "voice assistant %s (flags 0x%x)", subscribe ? "subscribed" : "unsubscribed", flags);

	if (g_ea.va_cb.on_subscribed)
		g_ea.va_cb.on_subscribed(subscribe, flags);
}

static void handle_response(const uint8_t *payload, size_t len)
{
	struct pb_reader r;
	struct pb_field f;
	uint32_t port = 0;
	bool error = false;

	pb_reader_init(&r, payload, len);

	while (pb_next(&r, &f)) {
		if (f.number == 1)
			port = (uint32_t)f.varint;
		else if (f.number == 2)
			error = f.varint != 0;
	}

	/* A non-zero port would ask for legacy UDP audio, which is not supported. */
	if (port)
		EA_LOGW(TAG, "HA requested UDP audio on port %u; only API audio is supported", port);

	if (g_ea.va_cb.on_response)
		g_ea.va_cb.on_response(error || port != 0);
}

static void handle_event(const uint8_t *payload, size_t len)
{
	struct pb_reader r;
	struct pb_field f;
	enum ea_va_event event = EA_VA_EVENT_ERROR;
	struct ea_va_event_data data[MAX_EVENT_DATA];
	char names[MAX_EVENT_DATA][32];
	char values[MAX_EVENT_DATA][256];
	size_t n = 0;

	pb_reader_init(&r, payload, len);

	while (pb_next(&r, &f)) {
		if (f.number == 1) {
			event = (enum ea_va_event)f.varint;
		} else if (f.number == 2 && n < MAX_EVENT_DATA) {
			struct pb_reader sub;
			struct pb_field sf;

			names[n][0] = values[n][0] = '\0';
			pb_reader_init(&sub, f.data, f.data_len);

			while (pb_next(&sub, &sf)) {
				if (sf.number == 1)
					pb_field_string(&sf, names[n], sizeof(names[n]));
				else if (sf.number == 2)
					pb_field_string(&sf, values[n], sizeof(values[n]));
			}

			data[n].name = names[n];
			data[n].value = values[n];
			n++;
		}
	}

	if (g_ea.va_cb.on_event)
		g_ea.va_cb.on_event(event, data, n);
}

static void handle_audio(const uint8_t *payload, size_t len)
{
	struct pb_reader r;
	struct pb_field f;
	const uint8_t *data = NULL;
	size_t data_len = 0;
	bool end = false;

	pb_reader_init(&r, payload, len);

	while (pb_next(&r, &f)) {
		if (f.number == 1) {
			data = f.data;
			data_len = f.data_len;
		} else if (f.number == 2) {
			end = f.varint != 0;
		}
	}

	if (g_ea.va_cb.on_audio)
		g_ea.va_cb.on_audio(data, data_len, end);
}

static void handle_timer(const uint8_t *payload, size_t len)
{
	struct pb_reader r;
	struct pb_field f;
	struct ea_va_timer t;
	char id[64] = "", name[64] = "";

	memset(&t, 0, sizeof(t));
	pb_reader_init(&r, payload, len);

	while (pb_next(&r, &f)) {
		switch (f.number) {
		case 1: t.event = (enum ea_va_timer_event)f.varint; break;
		case 2: pb_field_string(&f, id, sizeof(id)); break;
		case 3: pb_field_string(&f, name, sizeof(name)); break;
		case 4: t.total_seconds = (uint32_t)f.varint; break;
		case 5: t.seconds_left = (uint32_t)f.varint; break;
		case 6: t.is_active = f.varint != 0; break;
		default: break;
		}
	}

	t.timer_id = id;
	t.name = name;

	if (g_ea.va_cb.on_timer)
		g_ea.va_cb.on_timer(&t);
}

static void handle_announce(const uint8_t *payload, size_t len)
{
	struct pb_reader r;
	struct pb_field f;
	struct ea_va_announce a;
	char media_id[512] = "", text[512] = "", pre[512] = "";

	memset(&a, 0, sizeof(a));
	pb_reader_init(&r, payload, len);

	while (pb_next(&r, &f)) {
		switch (f.number) {
		case 1: pb_field_string(&f, media_id, sizeof(media_id)); break;
		case 2: pb_field_string(&f, text, sizeof(text)); break;
		case 3: pb_field_string(&f, pre, sizeof(pre)); break;
		case 4: a.start_conversation = f.varint != 0; break;
		default: break;
		}
	}

	a.media_id = media_id;
	a.text = text;
	a.preannounce_media_id = pre;

	if (g_ea.va_cb.on_announce)
		g_ea.va_cb.on_announce(&a);
	else
		ea_va_send_announce_finished(false);
}

static void send_configuration(struct ea_conn *c)
{
	struct pb_writer *w = ea_msg_begin(c);

	for (size_t i = 0; i < g_ea.va_n_available; i++) {
		const struct ea_va_wake_word *ww = &g_ea.va_available[i];
		size_t mark = pb_begin_submsg(w, 1);

		pb_put_string(w, 1, ww->id);
		pb_put_string(w, 2, ww->wake_word);

		for (size_t j = 0; j < ww->n_trained_languages; j++)
			pb_put_string(w, 3, ww->trained_languages[j]);

		pb_end_submsg(w, mark);
	}

	for (size_t i = 0; i < g_ea.va_n_active; i++)
		pb_put_string(w, 2, g_ea.va_active[i]);

	pb_put_uint32(w, 3, g_ea.va_max_active);
	ea_msg_end(c, w, MSG_VOICE_ASSISTANT_CONFIGURATION_RESPONSE);
}

static void handle_set_configuration(const uint8_t *payload, size_t len)
{
	struct pb_reader r;
	struct pb_field f;
	char ids[MAX_ACTIVE_WAKE_WORDS][32];
	const char *active[MAX_ACTIVE_WAKE_WORDS];
	size_t n = 0;

	pb_reader_init(&r, payload, len);

	while (pb_next(&r, &f) && n < MAX_ACTIVE_WAKE_WORDS) {
		if (f.number == 1) {
			pb_field_string(&f, ids[n], sizeof(ids[n]));
			active[n] = ids[n];
			n++;
		}
	}

	if (g_ea.va_cb.on_set_configuration)
		g_ea.va_cb.on_set_configuration(active, n);
}

bool ea_va_handle_message(struct ea_conn *c, uint16_t type, const uint8_t *payload, size_t len)
{
	switch (type) {
	case MSG_SUBSCRIBE_VOICE_ASSISTANT_REQUEST:
		handle_subscribe(c, payload, len);
		return true;
	case MSG_VOICE_ASSISTANT_RESPONSE:
		handle_response(payload, len);
		return true;
	case MSG_VOICE_ASSISTANT_EVENT:
		handle_event(payload, len);
		return true;
	case MSG_VOICE_ASSISTANT_AUDIO:
		handle_audio(payload, len);
		return true;
	case MSG_VOICE_ASSISTANT_TIMER_EVENT:
		handle_timer(payload, len);
		return true;
	case MSG_VOICE_ASSISTANT_ANNOUNCE_REQUEST:
		handle_announce(payload, len);
		return true;
	case MSG_VOICE_ASSISTANT_CONFIGURATION_REQUEST:
		send_configuration(c);
		return true;
	case MSG_VOICE_ASSISTANT_SET_CONFIGURATION:
		handle_set_configuration(payload, len);
		return true;
	default:
		return false;
	}
}

/* ---------------------------------------------------------- outgoing */

int ea_va_request_start(const struct ea_va_start *start)
{
	uint8_t buf[192];
	struct pb_writer w;
	size_t mark;

	if (!start || !ea_va_is_connected())
		return -1;

	pb_writer_init(&w, buf, sizeof(buf));
	pb_put_bool(&w, 1, true);
	pb_put_string(&w, 2, start->conversation_id);
	pb_put_uint32(&w, 3, start->flags);
	mark = pb_begin_submsg(&w, 4);
	pb_put_uint32(&w, 1, start->audio_settings.noise_suppression_level);
	pb_put_uint32(&w, 2, start->audio_settings.auto_gain);
	pb_put_float(&w, 3, start->audio_settings.volume_multiplier);
	pb_end_submsg(&w, mark);
	pb_put_string(&w, 5, start->wake_word_phrase);

	if (w.overflow)
		return -1;

	ea_broadcast(ea_pred_va_subscribed, MSG_VOICE_ASSISTANT_REQUEST, buf, w.len);

	return 0;
}

int ea_va_request_stop(void)
{
	/* start = false is the default, so the message is empty. */
	if (!ea_va_is_connected())
		return -1;

	ea_broadcast(ea_pred_va_subscribed, MSG_VOICE_ASSISTANT_REQUEST, NULL, 0);

	return 0;
}

int ea_va_send_audio(const uint8_t *pcm, size_t len)
{
	uint8_t hdr[8];
	struct pb_writer w;

	if (!ea_va_is_connected())
		return -1;

	if (!len || len + 8 > g_ea.cfg.tx_buf_size)
		return -1;

	/*
	 * Build the frame directly in each connection's tx buffer to avoid
	 * a second copy of the audio: tag + length, then the samples.
	 */
	pb_writer_init(&w, hdr, sizeof(hdr));
	pb_put_varint(&w, (1 << 3) | PB_WT_LEN);
	pb_put_varint(&w, len);

	ea_port_mutex_lock(g_ea.lock);

	for (int i = 0; i < EA_MAX_CLIENTS; i++) {
		struct ea_conn *c = &g_ea.conns[i];
		uint8_t *p;

		if (c->state != CONN_CONNECTED || !c->va_subscribed)
			continue;

		p = c->tx + EA_TX_HEADROOM;
		memcpy(p, hdr, w.len);
		memcpy(p + w.len, pcm, len);

		if (ea_frame_send(c, MSG_VOICE_ASSISTANT_AUDIO, p, w.len + len))
			ea_conn_close(c);
	}

	ea_port_mutex_unlock(g_ea.lock);

	return 0;
}

int ea_va_send_audio_end(void)
{
	uint8_t buf[4];
	struct pb_writer w;

	if (!ea_va_is_connected())
		return -1;

	pb_writer_init(&w, buf, sizeof(buf));
	pb_put_bool(&w, 2, true);
	ea_broadcast(ea_pred_va_subscribed, MSG_VOICE_ASSISTANT_AUDIO, buf, w.len);

	return 0;
}

int ea_va_send_announce_finished(bool success)
{
	uint8_t buf[4];
	struct pb_writer w;

	if (!ea_va_is_connected())
		return -1;

	pb_writer_init(&w, buf, sizeof(buf));
	pb_put_bool(&w, 1, success);
	ea_broadcast(ea_pred_va_subscribed, MSG_VOICE_ASSISTANT_ANNOUNCE_FINISHED, buf, w.len);

	return 0;
}
