// Copyright 2026 Jan Claussen
// SPDX-License-Identifier: Apache-2.0

/*
 * ESPHome native API server.
 *
 * Speaks the protocol Home Assistant's "esphome" integration expects, so
 * the device shows up and behaves like an ESPHome voice satellite (Voice
 * Preview Edition style) without running ESPHome. The subset implemented
 * is what a voice satellite needs: device info, a handful of entity types,
 * and the voice_assistant message family including timers, announcements
 * and wake word configuration.
 *
 * Threading: ea_server_start() spawns one thread that owns the sockets and
 * invokes all callbacks. Every ea_* "publish"/"send" function may be
 * called from any thread, including from inside a callback.
 */

#ifndef ESPHOME_API_API_H_
#define ESPHOME_API_API_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ----------------------------------------------------------- constants */

#define EA_DEFAULT_PORT		6053
#define EA_PSK_LEN		32

/* DeviceInfoResponse.voice_assistant_feature_flags */
#define EA_VA_FEATURE_VOICE_ASSISTANT	(1u << 0)
#define EA_VA_FEATURE_SPEAKER		(1u << 1)
#define EA_VA_FEATURE_API_AUDIO		(1u << 2)
#define EA_VA_FEATURE_TIMERS		(1u << 3)
#define EA_VA_FEATURE_ANNOUNCE		(1u << 4)
#define EA_VA_FEATURE_START_CONVERSATION (1u << 5)

/* VoiceAssistantRequest.flags */
#define EA_VA_REQUEST_USE_VAD		(1u << 0)
#define EA_VA_REQUEST_USE_WAKE_WORD	(1u << 1)

/* SubscribeVoiceAssistantRequest.flags */
#define EA_VA_SUBSCRIBE_API_AUDIO	(1u << 0)

enum ea_entity_category {
	EA_CATEGORY_NONE = 0,
	EA_CATEGORY_CONFIG = 1,
	EA_CATEGORY_DIAGNOSTIC = 2,
};

enum ea_media_player_state {
	EA_MP_STATE_NONE = 0,
	EA_MP_STATE_IDLE = 1,
	EA_MP_STATE_PLAYING = 2,
	EA_MP_STATE_PAUSED = 3,
	EA_MP_STATE_ANNOUNCING = 4,
};

enum ea_media_player_command {
	EA_MP_CMD_PLAY = 0,
	EA_MP_CMD_PAUSE = 1,
	EA_MP_CMD_STOP = 2,
	EA_MP_CMD_MUTE = 3,
	EA_MP_CMD_UNMUTE = 4,
	EA_MP_CMD_TOGGLE = 5,
	EA_MP_CMD_VOLUME_UP = 6,
	EA_MP_CMD_VOLUME_DOWN = 7,
	EA_MP_CMD_ENQUEUE = 8,
	EA_MP_CMD_REPEAT_ONE = 9,
	EA_MP_CMD_REPEAT_OFF = 10,
	EA_MP_CMD_CLEAR_PLAYLIST = 11,
};

/* MediaPlayerEntityFeature bits as Home Assistant defines them. */
#define EA_MP_FEATURE_PAUSE		(1u << 0)
#define EA_MP_FEATURE_VOLUME_SET	(1u << 2)
#define EA_MP_FEATURE_VOLUME_MUTE	(1u << 3)
#define EA_MP_FEATURE_PLAY_MEDIA	(1u << 9)
#define EA_MP_FEATURE_VOLUME_STEP	(1u << 10)
#define EA_MP_FEATURE_STOP		(1u << 12)
#define EA_MP_FEATURE_PLAY		(1u << 14)
#define EA_MP_FEATURE_BROWSE_MEDIA	(1u << 17)
#define EA_MP_FEATURE_MEDIA_ANNOUNCE	(1u << 20)

enum ea_media_format_purpose {
	EA_MP_FORMAT_DEFAULT = 0,
	EA_MP_FORMAT_ANNOUNCEMENT = 1,
};

enum ea_va_event {
	EA_VA_EVENT_ERROR = 0,
	EA_VA_EVENT_RUN_START = 1,
	EA_VA_EVENT_RUN_END = 2,
	EA_VA_EVENT_STT_START = 3,
	EA_VA_EVENT_STT_END = 4,
	EA_VA_EVENT_INTENT_START = 5,
	EA_VA_EVENT_INTENT_END = 6,
	EA_VA_EVENT_TTS_START = 7,
	EA_VA_EVENT_TTS_END = 8,
	EA_VA_EVENT_WAKE_WORD_START = 9,
	EA_VA_EVENT_WAKE_WORD_END = 10,
	EA_VA_EVENT_STT_VAD_START = 11,
	EA_VA_EVENT_STT_VAD_END = 12,
	EA_VA_EVENT_WAKE_WORD_REJECTED = 13,
	EA_VA_EVENT_TTS_STREAM_START = 98,
	EA_VA_EVENT_TTS_STREAM_END = 99,
	EA_VA_EVENT_INTENT_PROGRESS = 100,
};

enum ea_va_timer_event {
	EA_VA_TIMER_STARTED = 0,
	EA_VA_TIMER_UPDATED = 1,
	EA_VA_TIMER_CANCELLED = 2,
	EA_VA_TIMER_FINISHED = 3,
};

/* ------------------------------------------------------------- config */

struct ea_config {
	const char *name;		/* host name, e.g. "pinevoice-a1b2c3" */
	const char *friendly_name;
	const char *mac;		/* "AA:BB:CC:DD:EE:FF" */
	const char *model;
	const char *manufacturer;
	const char *esphome_version;	/* version string reported to HA */
	const char *compilation_time;
	const char *project_name;	/* "vendor.product" */
	const char *project_version;

	/*
	 * Base64 decoded 32 byte Noise PSK. NULL disables encryption and the
	 * server speaks the plaintext protocol instead. The key is copied.
	 */
	const uint8_t *psk;

	/*
	 * Called when Home Assistant provisions an encryption key over a
	 * plaintext connection (NoiseEncryptionSetKeyRequest). Return 0 after
	 * persisting it; new connections then require encryption. NULL
	 * rejects key provisioning.
	 */
	int (*on_noise_key_set)(const uint8_t key[EA_PSK_LEN]);

	uint16_t port;			/* 0 selects EA_DEFAULT_PORT */
	uint32_t voice_assistant_feature_flags;

	/* 0 selects the defaults (8 KiB receive, 4 KiB transmit per client). */
	size_t rx_buf_size;
	size_t tx_buf_size;
};

/* ------------------------------------------------------------ entities */

enum ea_entity_type {
	EA_ENTITY_BINARY_SENSOR,
	EA_ENTITY_SWITCH,
	EA_ENTITY_LIGHT,
	EA_ENTITY_SELECT,
	EA_ENTITY_BUTTON,
	EA_ENTITY_MEDIA_PLAYER,
	EA_ENTITY_EVENT,
	EA_ENTITY_NUMBER,
};

struct ea_entity;

struct ea_light_command {
	bool has_state, state;
	bool has_brightness;
	float brightness;
	bool has_rgb;
	float red, green, blue;
	bool has_effect;
	char effect[32];
	bool has_transition_length;
	uint32_t transition_length_ms;
};

struct ea_media_player_cmd {
	bool has_command;
	enum ea_media_player_command command;
	bool has_volume;
	float volume;
	bool has_media_url;
	const char *media_url;	/* valid only during the callback */
	bool has_announcement, announcement;
};

struct ea_media_format {
	const char *format;	/* "flac", "mp3", "wav", ... */
	uint32_t sample_rate;
	uint32_t num_channels;
	enum ea_media_format_purpose purpose;
	uint32_t sample_bytes;
};

struct ea_entity {
	enum ea_entity_type type;
	const char *object_id;	/* unique per device, used to derive the key */
	const char *name;
	const char *icon;
	const char *device_class;
	enum ea_entity_category category;
	bool disabled_by_default;
	void *user;

	union {
		struct {
			bool state;
		} binary_sensor;

		struct {
			bool state;
			bool assumed_state;
			void (*on_command)(struct ea_entity *e, bool state);
		} sw;

		struct {
			bool state;
			float brightness;	/* 0..1 */
			float red, green, blue;	/* 0..1 */
			const char *const *effects;
			size_t n_effects;
			const char *effect;	/* current effect name or NULL */
			void (*on_command)(struct ea_entity *e, const struct ea_light_command *cmd);
		} light;

		struct {
			const char *const *options;
			size_t n_options;
			int index;		/* current option, -1 for none */
			void (*on_command)(struct ea_entity *e, int index);
		} select;

		struct {
			void (*on_press)(struct ea_entity *e);
		} button;

		struct {
			enum ea_media_player_state state;
			float volume;		/* 0..1 */
			bool muted;
			uint32_t feature_flags;	/* 0 selects a sensible default */
			const struct ea_media_format *formats;
			size_t n_formats;
			void (*on_command)(struct ea_entity *e,
					   const struct ea_media_player_cmd *cmd);
		} media_player;

		struct {
			const char *const *event_types;
			size_t n_event_types;
		} event;

		struct {
			float min, max, step;
			float state;
			const char *unit;
			void (*on_command)(struct ea_entity *e, float value);
		} number;
	};

	/* internal */
	uint32_t key;
	struct ea_entity *next;
};

/*
 * Register an entity. The struct must stay valid for the lifetime of the
 * server; the library keeps a pointer, not a copy. Call before
 * ea_server_start().
 */
int ea_entity_add(struct ea_entity *e);

/* Push the entity's current state to every subscribed client. */
void ea_entity_publish(struct ea_entity *e);

/* Fire an event entity with one of its event_types. */
void ea_event_trigger(struct ea_entity *e, const char *event_type);

/* ------------------------------------------------------ voice assistant */

struct ea_va_audio_settings {
	uint32_t noise_suppression_level;
	uint32_t auto_gain;
	float volume_multiplier;
};

/*
 * Device -> HA pipeline start. audio_settings are applied by Home Assistant
 * on its side before STT; a device that processes audio itself sends zeros
 * (and volume_multiplier 1) like the Voice PE does.
 */
struct ea_va_start {
	const char *conversation_id;	/* NULL to let HA pick one */
	uint32_t flags;			/* EA_VA_REQUEST_* */
	struct ea_va_audio_settings audio_settings;
	const char *wake_word_phrase;	/* NULL for push-to-talk */
};

struct ea_va_event_data {
	const char *name;
	const char *value;
};

struct ea_va_timer {
	enum ea_va_timer_event event;
	const char *timer_id;
	const char *name;
	uint32_t total_seconds;
	uint32_t seconds_left;
	bool is_active;
};

struct ea_va_announce {
	const char *media_id;
	const char *text;
	const char *preannounce_media_id;
	bool start_conversation;
};

struct ea_va_wake_word {
	const char *id;
	const char *wake_word;
	const char *const *trained_languages;
	size_t n_trained_languages;
};

struct ea_va_callbacks {
	/* A client subscribed/unsubscribed as voice assistant server. */
	void (*on_subscribed)(bool subscribed, uint32_t flags);
	/* HA's answer to ea_va_request_start(): the run was accepted or not. */
	void (*on_response)(bool error);
	void (*on_event)(enum ea_va_event event, const struct ea_va_event_data *data, size_t n);
	/* TTS audio pushed over the API (only when FEATURE_SPEAKER is set). */
	void (*on_audio)(const uint8_t *data, size_t len, bool end);
	void (*on_timer)(const struct ea_va_timer *timer);
	void (*on_announce)(const struct ea_va_announce *announce);
	void (*on_set_configuration)(const char *const *active_wake_words, size_t n);
};

void ea_va_set_callbacks(const struct ea_va_callbacks *cb);

/*
 * Wake words reported in VoiceAssistantConfigurationResponse. Arrays must
 * stay valid until replaced.
 */
void ea_va_set_wake_words(const struct ea_va_wake_word *available, size_t n_available,
			  const char *const *active, size_t n_active,
			  uint32_t max_active);

/* True while a client has subscribed as voice assistant server. */
bool ea_va_is_connected(void);

/* Device -> HA: start a pipeline run. HA answers via on_response. */
int ea_va_request_start(const struct ea_va_start *start);
int ea_va_request_stop(void);

/* Device -> HA: microphone audio for the running pipeline. */
int ea_va_send_audio(const uint8_t *pcm, size_t len);
int ea_va_send_audio_end(void);

int ea_va_send_announce_finished(bool success);

/* -------------------------------------------------------------- server */

int ea_server_start(const struct ea_config *cfg);
void ea_server_stop(void);

/* Number of connected and authenticated API clients. */
int ea_server_client_count(void);

#ifdef __cplusplus
}
#endif

#endif /* ESPHOME_API_API_H_ */
