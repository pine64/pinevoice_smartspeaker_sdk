// Copyright 2026 Jan Claussen
// SPDX-License-Identifier: Apache-2.0

/*
 * Front-end audio processing for the wake word engine and the voice
 * pipeline, running on the C906 core. Replaces what the XMOS chip does on
 * the Home Assistant Voice PE in software:
 *
 *   2 mics + playback reference  ->  mic mix  ->  AEC  ->  NS  ->  AGC  ->  mono
 *
 * AEC and NS come from SpeexDSP (fixed point build on the C906); the AGC is
 * a simple RMS tracker because Speex' AGC is only available in float builds.
 */

#ifndef VOICE_DSP_H_
#define VOICE_DSP_H_

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define VDSP_SAMPLE_RATE	16000
#define VDSP_FRAME_MS		10
#define VDSP_FRAME_SAMPLES	(VDSP_SAMPLE_RATE / 1000 * VDSP_FRAME_MS)	/* 160 */
#define VDSP_IN_CHANNELS	3		/* mic0, mic1, reference */

enum vdsp_mic_mode {
	VDSP_MIC_0 = 0,
	VDSP_MIC_1 = 1,
	VDSP_MIC_AVERAGE = 2,
};

struct vdsp_config {
	enum vdsp_mic_mode mic_mode;

	/*
	 * Linear gain applied to the microphones before any processing. The
	 * PDM mics are quiet at the codec's default gain; 0 selects 16 (24 dB),
	 * the factor the Voice PE applies to its voice assistant tap.
	 */
	uint8_t input_gain;

	bool aec_enable;
	uint16_t aec_tail_ms;		/* echo tail length, 0 selects 128 ms */

	bool ns_enable;
	int8_t ns_suppress_db;		/* negative, 0 selects -20 dB */

	bool agc_enable;
	int8_t agc_target_dbfs;		/* negative, 0 selects -18 dBFS */
	uint8_t agc_max_gain_db;	/* 0 selects 30 dB */
};

struct vdsp;

/* Sensible defaults: average mics, AEC/NS/AGC enabled. */
void vdsp_config_default(struct vdsp_config *cfg);

struct vdsp *vdsp_create(const struct vdsp_config *cfg);
void vdsp_destroy(struct vdsp *d);

/* Reconfigure at run time; takes effect from the next frame. */
int vdsp_reconfigure(struct vdsp *d, const struct vdsp_config *cfg);

/*
 * Process one 10 ms frame of interleaved 3 channel 16 bit audio
 * (VDSP_FRAME_SAMPLES * VDSP_IN_CHANNELS samples) into VDSP_FRAME_SAMPLES
 * mono samples.
 */
void vdsp_process(struct vdsp *d, const int16_t *in, int16_t *out);

/* Diagnostics: current AGC gain in dB and the last frame's processed RMS. */
float vdsp_agc_gain_db(const struct vdsp *d);
float vdsp_input_rms(const struct vdsp *d);

/* Diagnostics: RMS of raw input channel 0..2 of the last frame, before any processing. */
float vdsp_channel_rms(const struct vdsp *d, int channel);

#ifdef __cplusplus
}
#endif

#endif /* VOICE_DSP_H_ */
