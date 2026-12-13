// Copyright 2026 Jan Claussen
// SPDX-License-Identifier: Apache-2.0

/*
 * Stand-alone test server for the integration test. Exposes the entity set
 * a Voice PE style satellite has and echoes voice assistant traffic to
 * stdout so the Python client can assert on it.
 *
 *   server_main <port> [base64 psk]
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "esphome_api/api.h"

static uint8_t psk[EA_PSK_LEN];

static int b64_val(char c)
{
	if (c >= 'A' && c <= 'Z') return c - 'A';
	if (c >= 'a' && c <= 'z') return c - 'a' + 26;
	if (c >= '0' && c <= '9') return c - '0' + 52;
	if (c == '+') return 62;
	if (c == '/') return 63;
	return -1;
}

static int b64_decode(const char *s, uint8_t *out, size_t cap)
{
	uint32_t acc = 0;
	int bits = 0;
	size_t n = 0;

	for (; *s && *s != '='; s++) {
		int v = b64_val(*s);

		if (v < 0)
			return -1;

		acc = (acc << 6) | (uint32_t)v;
		bits += 6;

		if (bits >= 8) {
			bits -= 8;

			if (n >= cap)
				return -1;

			out[n++] = (uint8_t)(acc >> bits);
		}
	}

	return (int)n;
}

/* ------------------------------------------------------------ entities */

static void on_switch(struct ea_entity *e, bool state)
{
	printf("EVENT switch %s %d\n", e->object_id, state);
	e->sw.state = state;
	ea_entity_publish(e);
	fflush(stdout);
}

static void on_light(struct ea_entity *e, const struct ea_light_command *cmd)
{
	printf("EVENT light %s state=%d/%d brightness=%d/%.2f rgb=%d/%.2f,%.2f,%.2f effect=%d/%s\n",
	       e->object_id, cmd->has_state, cmd->state, cmd->has_brightness, cmd->brightness,
	       cmd->has_rgb, cmd->red, cmd->green, cmd->blue, cmd->has_effect, cmd->effect);

	if (cmd->has_state)
		e->light.state = cmd->state;

	if (cmd->has_brightness)
		e->light.brightness = cmd->brightness;

	if (cmd->has_rgb) {
		e->light.red = cmd->red;
		e->light.green = cmd->green;
		e->light.blue = cmd->blue;
	}

	ea_entity_publish(e);
	fflush(stdout);
}

static void on_select(struct ea_entity *e, int index)
{
	printf("EVENT select %s %d\n", e->object_id, index);
	e->select.index = index;
	ea_entity_publish(e);
	fflush(stdout);
}

static void on_button(struct ea_entity *e)
{
	printf("EVENT button %s\n", e->object_id);
	fflush(stdout);
}

static void on_media(struct ea_entity *e, const struct ea_media_player_cmd *cmd)
{
	printf("EVENT media %s cmd=%d/%d vol=%d/%.2f url=%d/%s ann=%d/%d\n", e->object_id,
	       cmd->has_command, cmd->command, cmd->has_volume, cmd->volume, cmd->has_media_url,
	       cmd->media_url, cmd->has_announcement, cmd->announcement);

	if (cmd->has_volume) {
		e->media_player.volume = cmd->volume;
		ea_entity_publish(e);
	}

	if (cmd->has_media_url) {
		e->media_player.state = cmd->announcement ? EA_MP_STATE_ANNOUNCING : EA_MP_STATE_PLAYING;
		ea_entity_publish(e);
	}

	fflush(stdout);
}

static const char *const sensitivity_options[] = {
	"Slightly sensitive", "Moderately sensitive", "Very sensitive",
};
static const char *const event_types[] = { "double_press", "triple_press", "long_press" };
static const char *const light_effects[] = { "Rainbow", "Twinkle" };
static const struct ea_media_format formats[] = {
	{ "mp3", 48000, 2, EA_MP_FORMAT_DEFAULT, 0 },
	{ "mp3", 48000, 1, EA_MP_FORMAT_ANNOUNCEMENT, 0 },
};

static struct ea_entity ent_mute = {
	.type = EA_ENTITY_SWITCH, .object_id = "mute", .name = "Mute",
	.icon = "mdi:microphone-off", .category = EA_CATEGORY_CONFIG,
	.sw = { .on_command = on_switch },
};
static struct ea_entity ent_wake_sound = {
	.type = EA_ENTITY_SWITCH, .object_id = "wake_sound", .name = "Wake sound",
	.icon = "mdi:bullhorn", .category = EA_CATEGORY_CONFIG,
	.sw = { .state = true, .on_command = on_switch },
};
static struct ea_entity ent_led = {
	.type = EA_ENTITY_LIGHT, .object_id = "led_ring", .name = "LED Ring",
	.category = EA_CATEGORY_CONFIG,
	.light = { .state = false, .brightness = 0.66f, .red = 0.094f, .green = 0.733f, .blue = 0.949f,
		   .effects = light_effects, .n_effects = 2, .on_command = on_light },
};
static struct ea_entity ent_sens = {
	.type = EA_ENTITY_SELECT, .object_id = "wake_word_sensitivity", .name = "Wake word sensitivity",
	.category = EA_CATEGORY_CONFIG,
	.select = { .options = sensitivity_options, .n_options = 3, .index = 0, .on_command = on_select },
};
static struct ea_entity ent_restart = {
	.type = EA_ENTITY_BUTTON, .object_id = "restart", .name = "Restart", .icon = "mdi:restart",
	.device_class = "restart", .category = EA_CATEGORY_CONFIG, .disabled_by_default = true,
	.button = { .on_press = on_button },
};
static struct ea_entity ent_media = {
	.type = EA_ENTITY_MEDIA_PLAYER, .object_id = "media_player", .name = "Media Player",
	.media_player = { .state = EA_MP_STATE_IDLE, .volume = 0.5f, .formats = formats, .n_formats = 2,
			  .on_command = on_media },
};
static struct ea_entity ent_event = {
	.type = EA_ENTITY_EVENT, .object_id = "button_press_event", .name = "Button press",
	.device_class = "button", .event = { .event_types = event_types, .n_event_types = 3 },
};
static struct ea_entity ent_center = {
	.type = EA_ENTITY_BINARY_SENSOR, .object_id = "center_button", .name = "Center button",
	.binary_sensor = { .state = false },
};

/* ------------------------------------------------------ voice assistant */

static void va_subscribed(bool subscribed, uint32_t flags)
{
	printf("VA subscribed=%d flags=%u\n", subscribed, flags);
	fflush(stdout);
}

static void va_response(bool error)
{
	printf("VA response error=%d\n", error);
	fflush(stdout);

	if (!error) {
		uint8_t pcm[1024];

		memset(pcm, 0x11, sizeof(pcm));
		ea_va_send_audio(pcm, sizeof(pcm));
		ea_va_send_audio(pcm, sizeof(pcm));
		ea_va_send_audio_end();
	}
}

static void va_event(enum ea_va_event event, const struct ea_va_event_data *data, size_t n)
{
	printf("VA event %d", event);

	for (size_t i = 0; i < n; i++)
		printf(" %s=%s", data[i].name, data[i].value);

	printf("\n");
	fflush(stdout);
}

static void va_timer(const struct ea_va_timer *t)
{
	printf("VA timer event=%d id=%s name=%s total=%u left=%u active=%d\n", t->event, t->timer_id,
	       t->name, t->total_seconds, t->seconds_left, t->is_active);
	fflush(stdout);
}

static void va_announce(const struct ea_va_announce *a)
{
	printf("VA announce media=%s text=%s pre=%s conv=%d\n", a->media_id, a->text,
	       a->preannounce_media_id, a->start_conversation);
	fflush(stdout);
	ea_va_send_announce_finished(true);
}

static void va_set_config(const char *const *active, size_t n)
{
	printf("VA set_config");

	for (size_t i = 0; i < n; i++)
		printf(" %s", active[i]);

	printf("\n");
	fflush(stdout);
}

static const char *const langs[] = { "en" };
static const struct ea_va_wake_word wake_words[] = {
	{ "okay_nabu", "Okay Nabu", langs, 1 },
	{ "hey_jarvis", "Hey Jarvis", langs, 1 },
	{ "hey_mycroft", "Hey Mycroft", langs, 1 },
};
static const char *const active_words[] = { "okay_nabu" };

/* Trigger device-side actions from stdin so the client can drive the test. */
static void stdin_loop(void)
{
	char line[128];

	while (fgets(line, sizeof(line), stdin)) {
		line[strcspn(line, "\n")] = '\0';

		if (!strcmp(line, "wake")) {
			struct ea_va_start s = {
				.flags = EA_VA_REQUEST_USE_VAD,
				.audio_settings = { 0, 0, 1.0f },
				.wake_word_phrase = "okay_nabu",
			};

			printf("CMD wake -> %d\n", ea_va_request_start(&s));
		} else if (!strcmp(line, "stop")) {
			printf("CMD stop -> %d\n", ea_va_request_stop());
		} else if (!strcmp(line, "event")) {
			ea_event_trigger(&ent_event, "double_press");
			printf("CMD event\n");
		} else if (!strcmp(line, "press")) {
			ent_center.binary_sensor.state = !ent_center.binary_sensor.state;
			ea_entity_publish(&ent_center);
			printf("CMD press %d\n", ent_center.binary_sensor.state);
		} else if (!strcmp(line, "quit")) {
			break;
		}

		fflush(stdout);
	}
}

static int on_noise_key_set(const uint8_t key[EA_PSK_LEN])
{
	printf("KEY");

	for (int i = 0; i < EA_PSK_LEN; i++)
		printf("%02x", key[i]);

	printf("\n");
	fflush(stdout);

	return 0;
}

int main(int argc, char **argv)
{
	struct ea_config cfg = {
		.name = "pinevoice-test",
		.friendly_name = "PineVoice Test",
		.mac = "02:11:22:33:44:55",
		.model = "PineVoice",
		.manufacturer = "Pine64",
		.esphome_version = "2026.9.0",
		.project_name = "pine64.pinevoice",
		.project_version = "0.1.0",
		.port = argc > 1 ? (uint16_t)atoi(argv[1]) : 6053,
		.on_noise_key_set = on_noise_key_set,
		.voice_assistant_feature_flags = EA_VA_FEATURE_VOICE_ASSISTANT | EA_VA_FEATURE_API_AUDIO |
						 EA_VA_FEATURE_TIMERS | EA_VA_FEATURE_ANNOUNCE |
						 EA_VA_FEATURE_START_CONVERSATION,
	};
	struct ea_va_callbacks cb = {
		.on_subscribed = va_subscribed,
		.on_response = va_response,
		.on_event = va_event,
		.on_timer = va_timer,
		.on_announce = va_announce,
		.on_set_configuration = va_set_config,
	};

	if (argc > 2) {
		if (b64_decode(argv[2], psk, sizeof(psk)) != EA_PSK_LEN) {
			fprintf(stderr, "bad psk\n");
			return 1;
		}

		cfg.psk = psk;
	}

	ea_entity_add(&ent_mute);
	ea_entity_add(&ent_wake_sound);
	ea_entity_add(&ent_led);
	ea_entity_add(&ent_sens);
	ea_entity_add(&ent_restart);
	ea_entity_add(&ent_media);
	ea_entity_add(&ent_event);
	ea_entity_add(&ent_center);

	ea_va_set_callbacks(&cb);
	ea_va_set_wake_words(wake_words, 3, active_words, 1, 2);

	if (ea_server_start(&cfg)) {
		fprintf(stderr, "server start failed\n");
		return 1;
	}

	printf("READY %u\n", cfg.port);
	fflush(stdout);
	stdin_loop();
	ea_server_stop();

	return 0;
}
