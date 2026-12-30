// Copyright 2026 Jan Claussen
// SPDX-License-Identifier: Apache-2.0

/*
 * Synthetic-signal checks for the DSP front end: the AGC must bring a quiet
 * voice-like tone up to the target level without amplifying silence, and
 * the AEC must attenuate a reference signal that leaks into the mics.
 */

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "voice_dsp.h"

#define FRAMES_PER_SEC	(1000 / VDSP_FRAME_MS)

static uint32_t rng_state = 12345;

static float noise(void)
{
	rng_state = rng_state * 1664525u + 1013904223u;

	return ((int32_t)rng_state / 2147483648.0f);
}

static float rms(const int16_t *x, int n)
{
	double acc = 0;

	for (int i = 0; i < n; i++)
		acc += (double)x[i] * x[i];

	return (float)sqrt(acc / n);
}

/* Fill a 3 channel frame: both mics get `mic`, the reference gets `ref`. */
static void make_frame(int16_t *buf, const float *mic, const float *ref)
{
	for (int i = 0; i < VDSP_FRAME_SAMPLES; i++) {
		buf[i * 3 + 0] = (int16_t)lrintf(mic[i]);
		buf[i * 3 + 1] = (int16_t)lrintf(mic[i]);
		buf[i * 3 + 2] = (int16_t)lrintf(ref[i]);
	}
}

static void test_agc_levels_quiet_speech(void)
{
	struct vdsp_config cfg;
	struct vdsp *d;
	int16_t in[VDSP_FRAME_SAMPLES * 3], out[VDSP_FRAME_SAMPLES];
	float mic[VDSP_FRAME_SAMPLES], ref[VDSP_FRAME_SAMPLES];
	float phase = 0, out_rms = 0;

	vdsp_config_default(&cfg);
	cfg.aec_enable = false;
	cfg.ns_enable = false;
	d = vdsp_create(&cfg);
	assert(d);

	/* 2 s of a quiet 300 Hz tone at about -40 dBFS (rms ~ 330). */
	for (int f = 0; f < 2 * FRAMES_PER_SEC; f++) {
		for (int i = 0; i < VDSP_FRAME_SAMPLES; i++) {
			phase += 2.0f * (float)M_PI * 300.0f / VDSP_SAMPLE_RATE;
			mic[i] = 466.0f * sinf(phase);
			ref[i] = 0;
		}

		make_frame(in, mic, ref);
		vdsp_process(d, in, out);
		out_rms = rms(out, VDSP_FRAME_SAMPLES);
	}

	printf("agc: quiet tone -> rms %.0f (gain %.1f dB)\n", out_rms, vdsp_agc_gain_db(d));
	/* Target is -18 dBFS = rms 4125; allow a generous window. */
	assert(out_rms > 2500 && out_rms < 6000);

	/* Silence afterwards must not be pumped up to the target. */
	for (int f = 0; f < FRAMES_PER_SEC; f++) {
		for (int i = 0; i < VDSP_FRAME_SAMPLES; i++) {
			mic[i] = 3.0f * noise();
			ref[i] = 0;
		}

		make_frame(in, mic, ref);
		vdsp_process(d, in, out);
		out_rms = rms(out, VDSP_FRAME_SAMPLES);
	}

	printf("agc: silence -> rms %.0f (gain %.1f dB)\n", out_rms, vdsp_agc_gain_db(d));
	assert(out_rms < 200);
	assert(vdsp_agc_gain_db(d) <= 30.01f);

	vdsp_destroy(d);
}

static void test_agc_does_not_clip_loud_input(void)
{
	struct vdsp_config cfg;
	struct vdsp *d;
	int16_t in[VDSP_FRAME_SAMPLES * 3], out[VDSP_FRAME_SAMPLES];
	float mic[VDSP_FRAME_SAMPLES], ref[VDSP_FRAME_SAMPLES] = { 0 };
	float phase = 0, out_rms = 0;

	vdsp_config_default(&cfg);
	cfg.aec_enable = false;
	cfg.ns_enable = false;
	d = vdsp_create(&cfg);

	for (int f = 0; f < FRAMES_PER_SEC; f++) {
		for (int i = 0; i < VDSP_FRAME_SAMPLES; i++) {
			phase += 2.0f * (float)M_PI * 440.0f / VDSP_SAMPLE_RATE;
			mic[i] = 20000.0f * sinf(phase);
		}

		make_frame(in, mic, ref);
		vdsp_process(d, in, out);
		out_rms = rms(out, VDSP_FRAME_SAMPLES);
	}

	printf("agc: loud tone -> rms %.0f (gain %.1f dB)\n", out_rms, vdsp_agc_gain_db(d));
	assert(out_rms < 8000);
	assert(vdsp_agc_gain_db(d) < 0.0f);

	vdsp_destroy(d);
}

static void test_aec_removes_echo(void)
{
	struct vdsp_config cfg;
	struct vdsp *d;
	int16_t in[VDSP_FRAME_SAMPLES * 3], out[VDSP_FRAME_SAMPLES];
	float mic[VDSP_FRAME_SAMPLES], ref[VDSP_FRAME_SAMPLES];
	float hist[64] = { 0 };
	int hpos = 0;
	float in_rms = 0, out_rms = 0;

	vdsp_config_default(&cfg);
	cfg.mic_mode = VDSP_MIC_0;
	cfg.input_gain = 1;	/* test the canceller alone, no pre-gain */
	cfg.agc_enable = false;
	cfg.ns_enable = false;
	d = vdsp_create(&cfg);
	assert(d);

	/*
	 * Reference: white noise at -12 dBFS. Mic: the reference through a
	 * short echo path (3 taps, 2 ms delay) at about -18 dBFS and nothing
	 * else. A working AEC converges within a few seconds of noise.
	 */
	for (int f = 0; f < 6 * FRAMES_PER_SEC; f++) {
		for (int i = 0; i < VDSP_FRAME_SAMPLES; i++) {
			float r = 8000.0f * noise();

			hist[hpos] = r;
			ref[i] = r;
			mic[i] = 0.4f * hist[(hpos - 32) & 63] + 0.2f * hist[(hpos - 40) & 63] +
				 0.1f * hist[(hpos - 48) & 63];
			hpos = (hpos + 1) & 63;
		}

		make_frame(in, mic, ref);
		vdsp_process(d, in, out);

		if (f >= 5 * FRAMES_PER_SEC) {
			int16_t mic_i16[VDSP_FRAME_SAMPLES];

			for (int i = 0; i < VDSP_FRAME_SAMPLES; i++)
				mic_i16[i] = in[i * 3];

			in_rms += rms(mic_i16, VDSP_FRAME_SAMPLES);
			out_rms += rms(out, VDSP_FRAME_SAMPLES);
		}
	}

	in_rms /= FRAMES_PER_SEC;
	out_rms /= FRAMES_PER_SEC;
	printf("aec: echo rms %.0f -> residual rms %.0f (%.1f dB)\n", in_rms, out_rms,
	       20.0f * log10f(out_rms / in_rms));
	assert(out_rms < in_rms * 0.25f); /* at least 12 dB of echo attenuation */

	vdsp_destroy(d);
}

static void test_reconfigure(void)
{
	struct vdsp_config cfg;
	struct vdsp *d;
	int16_t in[VDSP_FRAME_SAMPLES * 3] = { 0 }, out[VDSP_FRAME_SAMPLES];

	vdsp_config_default(&cfg);
	d = vdsp_create(&cfg);
	assert(d);
	vdsp_process(d, in, out);

	cfg.aec_enable = false;
	cfg.ns_enable = false;
	cfg.agc_enable = false;
	cfg.input_gain = 1;
	cfg.mic_mode = VDSP_MIC_1;
	assert(vdsp_reconfigure(d, &cfg) == 0);

	for (int i = 0; i < VDSP_FRAME_SAMPLES; i++)
		in[i * 3 + 1] = (int16_t)(i * 10);

	vdsp_process(d, in, out);

	/* Everything off: mic 1 passes through untouched. */
	for (int i = 0; i < VDSP_FRAME_SAMPLES; i++)
		assert(out[i] == (int16_t)(i * 10));

	vdsp_destroy(d);
}

int main(void)
{
	test_agc_levels_quiet_speech();
	test_agc_does_not_clip_loud_input();
	test_aec_removes_echo();
	test_reconfigure();
	printf("dsp: ok\n");

	return 0;
}
