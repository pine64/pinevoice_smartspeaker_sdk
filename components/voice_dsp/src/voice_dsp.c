// Copyright 2026 Jan Claussen
// SPDX-License-Identifier: Apache-2.0

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include <speex/speex_echo.h>
#include <speex/speex_preprocess.h>

#include "voice_dsp.h"

#define DEFAULT_INPUT_GAIN	16
#define DEFAULT_AEC_TAIL_MS	128
#define DEFAULT_NS_SUPPRESS_DB	-20
#define DEFAULT_AGC_TARGET_DBFS	-18
#define DEFAULT_AGC_MAX_GAIN_DB	30

/*
 * AGC tuning. Attack reacts within a few frames so loud onsets do not clip;
 * release takes roughly half a second so the gain does not pump between
 * words. Frames quieter than the tracked noise floor times the gate ratio
 * are treated as silence and never raise the gain.
 */
#define AGC_ATTACK_ALPHA	0.5f
#define AGC_RELEASE_ALPHA	0.05f
#define AGC_FLOOR_RISE_ALPHA	0.002f
#define AGC_FLOOR_FALL_ALPHA	0.2f
#define AGC_GATE_RATIO		2.5f
#define AGC_MIN_RMS		20.0f

struct agc {
	float target_rms;
	float max_gain;
	float gain;
	float noise_floor;
	float last_rms;
};

struct vdsp {
	struct vdsp_config cfg;
	SpeexEchoState *echo;
	SpeexPreprocessState *pre;
	struct agc agc;

	int16_t mic[VDSP_FRAME_SAMPLES];
	int16_t ref[VDSP_FRAME_SAMPLES];
	int16_t work[VDSP_FRAME_SAMPLES];
	float channel_rms[VDSP_IN_CHANNELS];
};

void vdsp_config_default(struct vdsp_config *cfg)
{
	memset(cfg, 0, sizeof(*cfg));
	cfg->mic_mode = VDSP_MIC_AVERAGE;
	cfg->aec_enable = true;
	cfg->ns_enable = true;
	cfg->agc_enable = true;
}

static float dbfs_to_rms(int8_t dbfs)
{
	return 32767.0f * powf(10.0f, dbfs / 20.0f);
}

static float db_to_lin(uint8_t db)
{
	return powf(10.0f, db / 20.0f);
}

static void agc_init(struct agc *a, const struct vdsp_config *cfg)
{
	a->target_rms = dbfs_to_rms(cfg->agc_target_dbfs ? cfg->agc_target_dbfs : DEFAULT_AGC_TARGET_DBFS);
	a->max_gain = db_to_lin(cfg->agc_max_gain_db ? cfg->agc_max_gain_db : DEFAULT_AGC_MAX_GAIN_DB);
	a->gain = 1.0f;
	a->noise_floor = AGC_MIN_RMS;
	a->last_rms = 0.0f;
}

static float frame_rms(const int16_t *x, int n)
{
	float acc = 0.0f;

	for (int i = 0; i < n; i++)
		acc += (float)x[i] * (float)x[i];

	return sqrtf(acc / (float)n);
}

static void agc_process(struct agc *a, int16_t *x, int n)
{
	float rms = frame_rms(x, n);
	float desired, alpha;

	a->last_rms = rms;

	/* Track the noise floor: quick to fall, slow to rise. */
	if (rms < a->noise_floor)
		a->noise_floor += (rms - a->noise_floor) * AGC_FLOOR_FALL_ALPHA;
	else
		a->noise_floor += (rms - a->noise_floor) * AGC_FLOOR_RISE_ALPHA;

	if (a->noise_floor < AGC_MIN_RMS)
		a->noise_floor = AGC_MIN_RMS;

	if (rms > AGC_MIN_RMS) {
		desired = a->target_rms / rms;

		if (desired > a->max_gain)
			desired = a->max_gain;

		if (desired < a->gain) {
			alpha = AGC_ATTACK_ALPHA;
		} else if (rms > a->noise_floor * AGC_GATE_RATIO) {
			alpha = AGC_RELEASE_ALPHA;
		} else {
			/* Silence or stationary noise: hold the gain. */
			alpha = 0.0f;
		}

		a->gain += (desired - a->gain) * alpha;
	}

	for (int i = 0; i < n; i++) {
		float v = (float)x[i] * a->gain;

		if (v > 32767.0f)
			v = 32767.0f;
		else if (v < -32768.0f)
			v = -32768.0f;

		x[i] = (int16_t)lrintf(v);
	}
}

static void speex_free_states(struct vdsp *d)
{
	if (d->pre) {
		speex_preprocess_state_destroy(d->pre);
		d->pre = NULL;
	}

	if (d->echo) {
		speex_echo_state_destroy(d->echo);
		d->echo = NULL;
	}
}

static int speex_setup(struct vdsp *d)
{
	const struct vdsp_config *cfg = &d->cfg;
	spx_int32_t v;

	if (cfg->aec_enable) {
		int tail_ms = cfg->aec_tail_ms ? cfg->aec_tail_ms : DEFAULT_AEC_TAIL_MS;
		int tail = tail_ms * VDSP_SAMPLE_RATE / 1000;

		d->echo = speex_echo_state_init(VDSP_FRAME_SAMPLES, tail);

		if (!d->echo)
			return -1;

		v = VDSP_SAMPLE_RATE;
		speex_echo_ctl(d->echo, SPEEX_ECHO_SET_SAMPLING_RATE, &v);
	}

	/*
	 * The preprocessor is needed for NS and for the residual echo
	 * suppression that completes the AEC, so it is created for either.
	 */
	if (cfg->ns_enable || cfg->aec_enable) {
		d->pre = speex_preprocess_state_init(VDSP_FRAME_SAMPLES, VDSP_SAMPLE_RATE);

		if (!d->pre) {
			speex_free_states(d);
			return -1;
		}

		v = cfg->ns_enable;
		speex_preprocess_ctl(d->pre, SPEEX_PREPROCESS_SET_DENOISE, &v);

		if (cfg->ns_enable) {
			v = cfg->ns_suppress_db ? cfg->ns_suppress_db : DEFAULT_NS_SUPPRESS_DB;
			speex_preprocess_ctl(d->pre, SPEEX_PREPROCESS_SET_NOISE_SUPPRESS, &v);
		}

		/* Speex' own AGC is float-only and off by default; it is not touched. */

		if (d->echo) {
			speex_preprocess_ctl(d->pre, SPEEX_PREPROCESS_SET_ECHO_STATE, d->echo);
			v = -40;
			speex_preprocess_ctl(d->pre, SPEEX_PREPROCESS_SET_ECHO_SUPPRESS, &v);
			v = -15;
			speex_preprocess_ctl(d->pre, SPEEX_PREPROCESS_SET_ECHO_SUPPRESS_ACTIVE, &v);
		}
	}

	return 0;
}

struct vdsp *vdsp_create(const struct vdsp_config *cfg)
{
	struct vdsp *d = calloc(1, sizeof(*d));

	if (!d)
		return NULL;

	if (cfg)
		d->cfg = *cfg;
	else
		vdsp_config_default(&d->cfg);

	agc_init(&d->agc, &d->cfg);

	if (speex_setup(d)) {
		free(d);
		return NULL;
	}

	return d;
}

int vdsp_reconfigure(struct vdsp *d, const struct vdsp_config *cfg)
{
	if (!d || !cfg)
		return -1;

	speex_free_states(d);
	d->cfg = *cfg;
	agc_init(&d->agc, &d->cfg);

	return speex_setup(d);
}

void vdsp_destroy(struct vdsp *d)
{
	if (!d)
		return;

	speex_free_states(d);
	free(d);
}

static int16_t sat16(int32_t v)
{
	if (v > 32767)
		return 32767;

	if (v < -32768)
		return -32768;

	return (int16_t)v;
}

static void deinterleave(struct vdsp *d, const int16_t *in)
{
	float acc[VDSP_IN_CHANNELS] = { 0 };
	int32_t gain = d->cfg.input_gain ? d->cfg.input_gain : DEFAULT_INPUT_GAIN;

	for (int i = 0; i < VDSP_FRAME_SAMPLES; i++) {
		const int16_t *s = in + i * VDSP_IN_CHANNELS;
		int32_t mic;

		for (int c = 0; c < VDSP_IN_CHANNELS; c++)
			acc[c] += (float)s[c] * (float)s[c];

		switch (d->cfg.mic_mode) {
		case VDSP_MIC_0:
			mic = s[0];
			break;
		case VDSP_MIC_1:
			mic = s[1];
			break;
		default:
			mic = ((int32_t)s[0] + s[1]) >> 1;
			break;
		}

		d->mic[i] = sat16(mic * gain);
		d->ref[i] = s[2];
	}

	for (int c = 0; c < VDSP_IN_CHANNELS; c++)
		d->channel_rms[c] = sqrtf(acc[c] / (float)VDSP_FRAME_SAMPLES);
}

void vdsp_process(struct vdsp *d, const int16_t *in, int16_t *out)
{
	int16_t *cur;

	deinterleave(d, in);
	cur = d->mic;

	if (d->echo) {
		speex_echo_cancellation(d->echo, d->mic, d->ref, d->work);
		cur = d->work;
	}

	if (d->pre)
		speex_preprocess_run(d->pre, cur);

	if (d->cfg.agc_enable)
		agc_process(&d->agc, cur, VDSP_FRAME_SAMPLES);
	else
		d->agc.last_rms = frame_rms(cur, VDSP_FRAME_SAMPLES);

	memcpy(out, cur, sizeof(int16_t) * VDSP_FRAME_SAMPLES);
}

float vdsp_agc_gain_db(const struct vdsp *d)
{
	return 20.0f * log10f(d->agc.gain);
}

float vdsp_input_rms(const struct vdsp *d)
{
	return d->agc.last_rms;
}

float vdsp_channel_rms(const struct vdsp *d, int channel)
{
	if (channel < 0 || channel >= VDSP_IN_CHANNELS)
		return 0.0f;

	return d->channel_rms[channel];
}
