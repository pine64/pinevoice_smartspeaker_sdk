// Copyright 2026 Jan Claussen
// SPDX-License-Identifier: Apache-2.0

#ifndef ESPHOME_API_INTERNAL_H_
#define ESPHOME_API_INTERNAL_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esphome_api/api.h"
#include "esphome_api/noise.h"
#include "esphome_api/pb.h"
#include "esphome_api/port.h"

/* Message type ids from esphome/components/api/api.proto */
enum ea_msg_type {
	MSG_HELLO_REQUEST = 1,
	MSG_HELLO_RESPONSE = 2,
	MSG_AUTHENTICATION_REQUEST = 3,
	MSG_AUTHENTICATION_RESPONSE = 4,
	MSG_DISCONNECT_REQUEST = 5,
	MSG_DISCONNECT_RESPONSE = 6,
	MSG_PING_REQUEST = 7,
	MSG_PING_RESPONSE = 8,
	MSG_DEVICE_INFO_REQUEST = 9,
	MSG_DEVICE_INFO_RESPONSE = 10,
	MSG_LIST_ENTITIES_REQUEST = 11,
	MSG_LIST_ENTITIES_BINARY_SENSOR = 12,
	MSG_LIST_ENTITIES_LIGHT = 15,
	MSG_LIST_ENTITIES_SWITCH = 17,
	MSG_LIST_ENTITIES_DONE = 19,
	MSG_SUBSCRIBE_STATES_REQUEST = 20,
	MSG_BINARY_SENSOR_STATE = 21,
	MSG_LIGHT_STATE = 24,
	MSG_SWITCH_STATE = 26,
	MSG_SUBSCRIBE_LOGS_REQUEST = 28,
	MSG_SUBSCRIBE_LOGS_RESPONSE = 29,
	MSG_LIGHT_COMMAND = 32,
	MSG_SWITCH_COMMAND = 33,
	MSG_SUBSCRIBE_HA_SERVICES_REQUEST = 34,
	MSG_GET_TIME_REQUEST = 36,
	MSG_GET_TIME_RESPONSE = 37,
	MSG_SUBSCRIBE_HA_STATES_REQUEST = 38,
	MSG_LIST_ENTITIES_NUMBER = 49,
	MSG_NUMBER_STATE = 50,
	MSG_NUMBER_COMMAND = 51,
	MSG_LIST_ENTITIES_SELECT = 52,
	MSG_SELECT_STATE = 53,
	MSG_SELECT_COMMAND = 54,
	MSG_LIST_ENTITIES_BUTTON = 61,
	MSG_BUTTON_COMMAND = 62,
	MSG_LIST_ENTITIES_MEDIA_PLAYER = 63,
	MSG_MEDIA_PLAYER_STATE = 64,
	MSG_MEDIA_PLAYER_COMMAND = 65,
	MSG_SUBSCRIBE_VOICE_ASSISTANT_REQUEST = 89,
	MSG_VOICE_ASSISTANT_REQUEST = 90,
	MSG_VOICE_ASSISTANT_RESPONSE = 91,
	MSG_VOICE_ASSISTANT_EVENT = 92,
	MSG_VOICE_ASSISTANT_AUDIO = 106,
	MSG_LIST_ENTITIES_EVENT = 107,
	MSG_EVENT = 108,
	MSG_VOICE_ASSISTANT_TIMER_EVENT = 115,
	MSG_VOICE_ASSISTANT_ANNOUNCE_REQUEST = 119,
	MSG_VOICE_ASSISTANT_ANNOUNCE_FINISHED = 120,
	MSG_VOICE_ASSISTANT_CONFIGURATION_REQUEST = 121,
	MSG_VOICE_ASSISTANT_CONFIGURATION_RESPONSE = 122,
	MSG_VOICE_ASSISTANT_SET_CONFIGURATION = 123,
	MSG_NOISE_ENCRYPTION_SET_KEY_REQUEST = 124,
	MSG_NOISE_ENCRYPTION_SET_KEY_RESPONSE = 125,
	MSG_DEVICE_CAPABILITIES_REQUEST = 149,
	MSG_DEVICE_CAPABILITIES_RESPONSE = 150,
};

enum ea_conn_state {
	CONN_FREE,
	CONN_HANDSHAKE,		/* Noise handshake in progress */
	CONN_WAIT_HELLO,
	CONN_CONNECTED,		/* HelloRequest seen, API usable */
	CONN_CLOSING,
};

/* Room reserved in front of the payload for the frame header. */
#define EA_TX_HEADROOM		8

struct ea_conn {
	int fd;
	enum ea_conn_state state;
	bool noise_mode;	/* protocol chosen when the connection was accepted */
	int noise_step;		/* 0: expect client hello, 1: expect msg1 */
	struct ea_noise noise;

	uint8_t *rx;
	size_t rx_len;

	/* tx buffer: EA_TX_HEADROOM bytes header space, payload, then tag space */
	uint8_t *tx;
	uint8_t *tx_enc;	/* encrypted frame staging (noise only) */

	bool subscribed_states;
	bool va_subscribed;
	uint32_t va_flags;

	uint32_t last_rx_ms;
	uint32_t last_ping_ms;
	bool ping_outstanding;
};

struct ea_server {
	struct ea_config cfg;
	uint8_t psk[EA_PSK_LEN];	/* cfg.psk points here when encryption is on */
	bool noise_enabled;
	int listen_fd;
	bool running;
	bool stop_requested;
	ea_mutex_t *lock;

	struct ea_conn conns[3];
	struct ea_entity *entities;
	int next_entity_index;

	struct ea_va_callbacks va_cb;
	const struct ea_va_wake_word *va_available;
	size_t va_n_available;
	const char *const *va_active;
	size_t va_n_active;
	uint32_t va_max_active;
};

extern struct ea_server g_ea;

#define EA_MAX_CLIENTS	((int)(sizeof(g_ea.conns) / sizeof(g_ea.conns[0])))

/* frame.c */
int ea_frame_send(struct ea_conn *c, uint16_t type, const uint8_t *payload, size_t len);
/*
 * Feed received bytes; for every complete frame calls
 * ea_conn_handle_message(). Returns <0 when the connection must be closed.
 */
int ea_frame_process_rx(struct ea_conn *c);

/* server.c */
void ea_conn_handle_message(struct ea_conn *c, uint16_t type, const uint8_t *payload, size_t len);
void ea_conn_close(struct ea_conn *c);
/* Encode a message into c->tx (after headroom) and send it. */
struct pb_writer *ea_msg_begin(struct ea_conn *c);
int ea_msg_end(struct ea_conn *c, struct pb_writer *w, uint16_t type);
/* Send the same message to every connection matching the predicate. */
typedef bool (*ea_conn_pred_t)(const struct ea_conn *c);
void ea_broadcast(ea_conn_pred_t pred, uint16_t type, const uint8_t *payload, size_t len);
bool ea_pred_subscribed_states(const struct ea_conn *c);
bool ea_pred_va_subscribed(const struct ea_conn *c);

/* entities.c */
void ea_entities_send_list(struct ea_conn *c);
void ea_entities_send_all_states(struct ea_conn *c);
bool ea_entities_handle_command(struct ea_conn *c, uint16_t type, const uint8_t *payload, size_t len);
uint32_t ea_fnv1_hash(const char *s);

/* voice_assistant.c */
bool ea_va_handle_message(struct ea_conn *c, uint16_t type, const uint8_t *payload, size_t len);
void ea_va_conn_closed(struct ea_conn *c);

#endif /* ESPHOME_API_INTERNAL_H_ */
