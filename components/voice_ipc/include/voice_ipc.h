// Copyright 2026 Jan Claussen
// SPDX-License-Identifier: Apache-2.0

/*
 * Messages exchanged between the E907 application core and the C906
 * algorithm core on IPC service MIC_DATA_IPC_SERIVCE_ID (0xEE). The legacy
 * ids below 0x20 are kept as they are; the new ones carry the Voice PE
 * style wake word and DSP control that the application needs.
 *
 * Payloads are copied by the IPC layer, so plain structs can be passed.
 * Both cores are little-endian RISC-V; keep the structs free of implicit
 * padding so the 32 bit E907 and the 64 bit C906 agree on the layout.
 */

#ifndef VOICE_IPC_H_
#define VOICE_IPC_H_

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define VIPC_SERVICE_ID		0xEE

/* Legacy ids used by alg_pcm_input / epm. */
#define VIPC_CMD_PCM_START	0x01
#define VIPC_EVT_KWS_WAKEUP	0x02	/* C906 -> E907, no payload (legacy) */
#define VIPC_EVT_PCM_DATA	0x03	/* C906 -> E907, processed mono PCM */
#define VIPC_CMD_SESSION_STOP	0x04	/* E907 -> C906 */
#define VIPC_CMD_SESSION_START	0x05	/* E907 -> C906 */
#define VIPC_CMD_PCM_DATA_SEND	0x11	/* E907 -> C906, raw 3 channel PCM */

/* E907 -> C906 */
#define VIPC_CMD_SET_WAKE_WORDS	0x20	/* struct vipc_wake_words */
#define VIPC_CMD_SET_DSP	0x21	/* struct vipc_dsp_config */
#define VIPC_CMD_SET_MUTE	0x22	/* struct vipc_mute */
#define VIPC_CMD_GET_STATUS	0x23	/* no payload, answered by VIPC_EVT_STATUS */

/* C906 -> E907 */
#define VIPC_EVT_WAKE_DETECTED	0x30	/* struct vipc_wake_detected */
#define VIPC_EVT_STATUS		0x31	/* struct vipc_status */

#define VIPC_MAX_MODELS		4
#define VIPC_MODEL_NAME_LEN	24

/*
 * Model slots are fixed by the C906 firmware (see vipc_status.models). A
 * cutoff of 0 keeps the value from the model's JSON manifest.
 */
struct vipc_wake_words {
	uint32_t enabled_mask;			/* bit n enables model slot n */
	uint8_t probability_cutoff[VIPC_MAX_MODELS];	/* quantized 0..255 */
};

struct vipc_dsp_config {
	uint8_t mic_mode;	/* enum vdsp_mic_mode */
	uint8_t aec_enable;
	uint8_t ns_enable;
	uint8_t agc_enable;
	uint16_t aec_tail_ms;
	int8_t ns_suppress_db;
	int8_t agc_target_dbfs;
	uint8_t agc_max_gain_db;
	uint8_t input_gain;	/* linear microphone pre-gain, 0 = default */
	uint8_t reserved[2];
};

struct vipc_mute {
	uint8_t muted;		/* 1: discard microphone audio on the C906 */
	uint8_t reserved[3];
};

struct vipc_wake_detected {
	uint8_t slot;
	uint8_t max_probability;
	uint8_t average_probability;
	uint8_t probability_cutoff;
	char id[VIPC_MODEL_NAME_LEN];	/* model id, e.g. "okay_nabu" */
};

struct vipc_model_info {
	uint8_t loaded;
	uint8_t enabled;
	uint8_t probability_cutoff;
	uint8_t reserved;
	char id[VIPC_MODEL_NAME_LEN];
	char wake_word[VIPC_MODEL_NAME_LEN];
};

struct vipc_status {
	uint32_t frames_processed;
	uint8_t dsp_running;
	uint8_t muted;
	uint8_t reserved[2];
	struct vipc_model_info models[VIPC_MAX_MODELS];
};

#ifdef __cplusplus
}
#endif

#endif /* VOICE_IPC_H_ */
