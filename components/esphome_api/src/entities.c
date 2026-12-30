// Copyright 2026 Jan Claussen
// SPDX-License-Identifier: Apache-2.0

#include <string.h>

#include "api_internal.h"

#define TAG "ea_entity"

/* ColorMode enum values from api.proto */
#define COLOR_MODE_RGB		35

#define DEFAULT_MP_FEATURES (EA_MP_FEATURE_PAUSE | EA_MP_FEATURE_VOLUME_SET | \
			     EA_MP_FEATURE_VOLUME_MUTE | EA_MP_FEATURE_PLAY_MEDIA | \
			     EA_MP_FEATURE_VOLUME_STEP | EA_MP_FEATURE_STOP | \
			     EA_MP_FEATURE_PLAY | EA_MP_FEATURE_BROWSE_MEDIA | \
			     EA_MP_FEATURE_MEDIA_ANNOUNCE)

/* Same hash ESPHome uses for entity keys, so keys stay stable across firmwares. */
uint32_t ea_fnv1_hash(const char *s)
{
	uint32_t hash = 2166136261u;

	for (; *s; s++) {
		hash *= 16777619u;
		hash ^= (uint8_t)*s;
	}

	return hash;
}

int ea_entity_add(struct ea_entity *e)
{
	struct ea_entity **tail = &g_ea.entities;

	if (!e || !e->object_id || !e->name)
		return -1;

	e->key = ea_fnv1_hash(e->object_id);
	e->next = NULL;

	while (*tail) {
		if ((*tail)->key == e->key) {
			EA_LOGE(TAG, "duplicate entity key for '%s'", e->object_id);
			return -1;
		}

		tail = &(*tail)->next;
	}

	*tail = e;

	return 0;
}

static struct ea_entity *find_by_key(uint32_t key)
{
	struct ea_entity *e;

	for (e = g_ea.entities; e; e = e->next) {
		if (e->key == key)
			return e;
	}

	return NULL;
}

/* -------------------------------------------------------- list entities */

/* Fields common to every ListEntities*Response: object_id, key, name. */
static void put_common(struct pb_writer *w, const struct ea_entity *e)
{
	pb_put_string(w, 1, e->object_id);
	pb_put_fixed32_force(w, 2, e->key);
	pb_put_string_force(w, 3, e->name);
}

static void send_list_entry(struct ea_conn *c, const struct ea_entity *e)
{
	struct pb_writer *w = ea_msg_begin(c);
	uint16_t type;

	put_common(w, e);

	switch (e->type) {
	case EA_ENTITY_BINARY_SENSOR:
		type = MSG_LIST_ENTITIES_BINARY_SENSOR;
		pb_put_string(w, 5, e->device_class);
		pb_put_bool(w, 7, e->disabled_by_default);
		pb_put_string(w, 8, e->icon);
		pb_put_uint32(w, 9, e->category);
		break;

	case EA_ENTITY_SWITCH:
		type = MSG_LIST_ENTITIES_SWITCH;
		pb_put_string(w, 5, e->icon);
		pb_put_bool(w, 6, e->sw.assumed_state);
		pb_put_bool(w, 7, e->disabled_by_default);
		pb_put_uint32(w, 8, e->category);
		pb_put_string(w, 9, e->device_class);
		break;

	case EA_ENTITY_LIGHT:
		type = MSG_LIST_ENTITIES_LIGHT;
		pb_put_uint32(w, 12, COLOR_MODE_RGB);

		for (size_t i = 0; i < e->light.n_effects; i++)
			pb_put_string(w, 11, e->light.effects[i]);

		pb_put_bool(w, 13, e->disabled_by_default);
		pb_put_string(w, 14, e->icon);
		pb_put_uint32(w, 15, e->category);
		break;

	case EA_ENTITY_SELECT:
		type = MSG_LIST_ENTITIES_SELECT;
		pb_put_string(w, 5, e->icon);

		for (size_t i = 0; i < e->select.n_options; i++)
			pb_put_string(w, 6, e->select.options[i]);

		pb_put_bool(w, 7, e->disabled_by_default);
		pb_put_uint32(w, 8, e->category);
		break;

	case EA_ENTITY_BUTTON:
		type = MSG_LIST_ENTITIES_BUTTON;
		pb_put_string(w, 5, e->icon);
		pb_put_bool(w, 6, e->disabled_by_default);
		pb_put_uint32(w, 7, e->category);
		pb_put_string(w, 8, e->device_class);
		break;

	case EA_ENTITY_MEDIA_PLAYER: {
		uint32_t flags = e->media_player.feature_flags ? e->media_player.feature_flags
							       : DEFAULT_MP_FEATURES;

		type = MSG_LIST_ENTITIES_MEDIA_PLAYER;
		pb_put_string(w, 5, e->icon);
		pb_put_bool(w, 6, e->disabled_by_default);
		pb_put_uint32(w, 7, e->category);
		pb_put_bool(w, 8, flags & EA_MP_FEATURE_PAUSE);

		for (size_t i = 0; i < e->media_player.n_formats; i++) {
			const struct ea_media_format *f = &e->media_player.formats[i];
			size_t mark = pb_begin_submsg(w, 9);

			pb_put_string(w, 1, f->format);
			pb_put_uint32(w, 2, f->sample_rate);
			pb_put_uint32(w, 3, f->num_channels);
			pb_put_uint32(w, 4, f->purpose);
			pb_put_uint32(w, 5, f->sample_bytes);
			pb_end_submsg(w, mark);
		}

		pb_put_uint32(w, 11, flags);
		break;
	}

	case EA_ENTITY_EVENT:
		type = MSG_LIST_ENTITIES_EVENT;
		pb_put_string(w, 5, e->icon);
		pb_put_bool(w, 6, e->disabled_by_default);
		pb_put_uint32(w, 7, e->category);
		pb_put_string(w, 8, e->device_class);

		for (size_t i = 0; i < e->event.n_event_types; i++)
			pb_put_string(w, 9, e->event.event_types[i]);

		break;

	case EA_ENTITY_NUMBER:
		type = MSG_LIST_ENTITIES_NUMBER;
		pb_put_string(w, 5, e->icon);
		pb_put_float(w, 6, e->number.min);
		pb_put_float(w, 7, e->number.max);
		pb_put_float(w, 8, e->number.step);
		pb_put_bool(w, 9, e->disabled_by_default);
		pb_put_uint32(w, 10, e->category);
		pb_put_string(w, 11, e->number.unit);
		pb_put_string(w, 13, e->device_class);
		break;

	default:
		return;
	}

	ea_msg_end(c, w, type);
}

void ea_entities_send_list(struct ea_conn *c)
{
	struct ea_entity *e;

	for (e = g_ea.entities; e && c->state == CONN_CONNECTED; e = e->next)
		send_list_entry(c, e);
}

/* --------------------------------------------------------------- state */

/* Encode the state message for e. Returns the type, or 0 if the entity has no state. */
static uint16_t encode_state(struct pb_writer *w, const struct ea_entity *e)
{
	pb_put_fixed32_force(w, 1, e->key);

	switch (e->type) {
	case EA_ENTITY_BINARY_SENSOR:
		pb_put_bool(w, 2, e->binary_sensor.state);
		return MSG_BINARY_SENSOR_STATE;

	case EA_ENTITY_SWITCH:
		pb_put_bool(w, 2, e->sw.state);
		return MSG_SWITCH_STATE;

	case EA_ENTITY_LIGHT:
		pb_put_bool(w, 2, e->light.state);
		pb_put_float(w, 3, e->light.brightness);
		pb_put_float(w, 4, e->light.red);
		pb_put_float(w, 5, e->light.green);
		pb_put_float(w, 6, e->light.blue);
		pb_put_string(w, 9, e->light.effect);
		pb_put_float(w, 10, 1.0f);
		pb_put_uint32(w, 11, COLOR_MODE_RGB);
		return MSG_LIGHT_STATE;

	case EA_ENTITY_SELECT:
		if (e->select.index < 0 || (size_t)e->select.index >= e->select.n_options)
			pb_put_bool(w, 3, true);
		else
			pb_put_string_force(w, 2, e->select.options[e->select.index]);

		return MSG_SELECT_STATE;

	case EA_ENTITY_MEDIA_PLAYER:
		pb_put_uint32(w, 2, e->media_player.state);
		pb_put_float(w, 3, e->media_player.volume);
		pb_put_bool(w, 4, e->media_player.muted);
		return MSG_MEDIA_PLAYER_STATE;

	case EA_ENTITY_NUMBER:
		pb_put_float(w, 2, e->number.state);
		return MSG_NUMBER_STATE;

	default:
		return 0;
	}
}

static void send_state(struct ea_conn *c, const struct ea_entity *e)
{
	struct pb_writer *w = ea_msg_begin(c);
	uint16_t type = encode_state(w, e);

	if (type)
		ea_msg_end(c, w, type);
}

void ea_entities_send_all_states(struct ea_conn *c)
{
	struct ea_entity *e;

	for (e = g_ea.entities; e && c->state == CONN_CONNECTED; e = e->next)
		send_state(c, e);
}

void ea_entity_publish(struct ea_entity *e)
{
	uint8_t buf[256];
	struct pb_writer w;
	uint16_t type;

	if (!e)
		return;

	pb_writer_init(&w, buf, sizeof(buf));
	type = encode_state(&w, e);

	if (!type || w.overflow)
		return;

	ea_broadcast(ea_pred_subscribed_states, type, buf, w.len);
}

void ea_event_trigger(struct ea_entity *e, const char *event_type)
{
	uint8_t buf[96];
	struct pb_writer w;

	if (!e || e->type != EA_ENTITY_EVENT || !event_type)
		return;

	pb_writer_init(&w, buf, sizeof(buf));
	pb_put_fixed32_force(&w, 1, e->key);
	pb_put_string_force(&w, 2, event_type);

	if (!w.overflow)
		ea_broadcast(ea_pred_subscribed_states, MSG_EVENT, buf, w.len);
}

/* ------------------------------------------------------------ commands */

static void handle_switch_command(struct ea_entity *e, const uint8_t *payload, size_t len)
{
	struct pb_reader r;
	struct pb_field f;
	bool state = false;

	pb_reader_init(&r, payload, len);

	while (pb_next(&r, &f)) {
		if (f.number == 2)
			state = f.varint != 0;
	}

	if (e->sw.on_command)
		e->sw.on_command(e, state);
}

static void handle_light_command(struct ea_entity *e, const uint8_t *payload, size_t len)
{
	struct pb_reader r;
	struct pb_field f;
	struct ea_light_command cmd;

	memset(&cmd, 0, sizeof(cmd));
	pb_reader_init(&r, payload, len);

	while (pb_next(&r, &f)) {
		switch (f.number) {
		case 2: cmd.has_state = f.varint; break;
		case 3: cmd.state = f.varint; break;
		case 4: cmd.has_brightness = f.varint; break;
		case 5: cmd.brightness = pb_field_float(&f); break;
		case 6: cmd.has_rgb = f.varint; break;
		case 7: cmd.red = pb_field_float(&f); break;
		case 8: cmd.green = pb_field_float(&f); break;
		case 9: cmd.blue = pb_field_float(&f); break;
		case 14: cmd.has_transition_length = f.varint; break;
		case 15: cmd.transition_length_ms = (uint32_t)f.varint; break;
		case 18: cmd.has_effect = f.varint; break;
		case 19: pb_field_string(&f, cmd.effect, sizeof(cmd.effect)); break;
		default: break;
		}
	}

	if (e->light.on_command)
		e->light.on_command(e, &cmd);
}

static void handle_select_command(struct ea_entity *e, const uint8_t *payload, size_t len)
{
	struct pb_reader r;
	struct pb_field f;
	char option[64] = "";

	pb_reader_init(&r, payload, len);

	while (pb_next(&r, &f)) {
		if (f.number == 2)
			pb_field_string(&f, option, sizeof(option));
	}

	for (size_t i = 0; i < e->select.n_options; i++) {
		if (!strcmp(option, e->select.options[i])) {
			if (e->select.on_command)
				e->select.on_command(e, (int)i);

			return;
		}
	}

	EA_LOGW(TAG, "unknown option '%s' for %s", option, e->object_id);
}

static void handle_number_command(struct ea_entity *e, const uint8_t *payload, size_t len)
{
	struct pb_reader r;
	struct pb_field f;
	float value = 0;

	pb_reader_init(&r, payload, len);

	while (pb_next(&r, &f)) {
		if (f.number == 2)
			value = pb_field_float(&f);
	}

	if (e->number.on_command)
		e->number.on_command(e, value);
}

static void handle_media_player_command(struct ea_entity *e, const uint8_t *payload, size_t len)
{
	struct pb_reader r;
	struct pb_field f;
	struct ea_media_player_cmd cmd;
	char url[512] = "";

	memset(&cmd, 0, sizeof(cmd));
	pb_reader_init(&r, payload, len);

	while (pb_next(&r, &f)) {
		switch (f.number) {
		case 2: cmd.has_command = f.varint; break;
		case 3: cmd.command = (enum ea_media_player_command)f.varint; break;
		case 4: cmd.has_volume = f.varint; break;
		case 5: cmd.volume = pb_field_float(&f); break;
		case 6: cmd.has_media_url = f.varint; break;
		case 7: pb_field_string(&f, url, sizeof(url)); break;
		case 8: cmd.has_announcement = f.varint; break;
		case 9: cmd.announcement = f.varint; break;
		default: break;
		}
	}

	cmd.media_url = url;

	if (e->media_player.on_command)
		e->media_player.on_command(e, &cmd);
}

bool ea_entities_handle_command(struct ea_conn *c, uint16_t type, const uint8_t *payload, size_t len)
{
	struct pb_reader r;
	struct pb_field f;
	struct ea_entity *e = NULL;

	(void)c;

	switch (type) {
	case MSG_SWITCH_COMMAND:
	case MSG_LIGHT_COMMAND:
	case MSG_SELECT_COMMAND:
	case MSG_BUTTON_COMMAND:
	case MSG_MEDIA_PLAYER_COMMAND:
	case MSG_NUMBER_COMMAND:
		break;
	default:
		return false;
	}

	/* Every command carries the key as fixed32 field 1. */
	pb_reader_init(&r, payload, len);

	while (pb_next(&r, &f)) {
		if (f.number == 1 && f.wire == PB_WT_FIXED32) {
			e = find_by_key(f.fixed32);
			break;
		}
	}

	if (!e) {
		EA_LOGW(TAG, "command %u for unknown entity", type);
		return true;
	}

	switch (type) {
	case MSG_SWITCH_COMMAND:
		if (e->type == EA_ENTITY_SWITCH)
			handle_switch_command(e, payload, len);
		break;
	case MSG_LIGHT_COMMAND:
		if (e->type == EA_ENTITY_LIGHT)
			handle_light_command(e, payload, len);
		break;
	case MSG_SELECT_COMMAND:
		if (e->type == EA_ENTITY_SELECT)
			handle_select_command(e, payload, len);
		break;
	case MSG_BUTTON_COMMAND:
		if (e->type == EA_ENTITY_BUTTON && e->button.on_press)
			e->button.on_press(e);
		break;
	case MSG_MEDIA_PLAYER_COMMAND:
		if (e->type == EA_ENTITY_MEDIA_PLAYER)
			handle_media_player_command(e, payload, len);
		break;
	case MSG_NUMBER_COMMAND:
		if (e->type == EA_ENTITY_NUMBER)
			handle_number_command(e, payload, len);
		break;
	default:
		break;
	}

	return true;
}
