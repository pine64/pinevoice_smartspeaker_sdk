// Copyright 2026 Jan Claussen
// SPDX-License-Identifier: Apache-2.0

/*
 * Responder side of Noise_NNpsk0_25519_ChaChaPoly_SHA256, the handshake
 * the ESPHome native API uses for its encrypted transport. Only the pieces
 * of the Noise framework this single pattern needs are implemented.
 */

#ifndef ESPHOME_API_NOISE_H_
#define ESPHOME_API_NOISE_H_

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define EA_NOISE_KEY_LEN	32
#define EA_NOISE_HASH_LEN	32
#define EA_NOISE_TAG_LEN	16
#define EA_NOISE_DH_LEN		32

/* Both handshake messages are "e" plus an empty encrypted payload. */
#define EA_NOISE_MSG_LEN	(EA_NOISE_DH_LEN + EA_NOISE_TAG_LEN)

enum ea_noise_err {
	EA_NOISE_OK = 0,
	EA_NOISE_ERR_INVALID = -1,	/* bad argument / wrong state */
	EA_NOISE_ERR_MAC = -2,		/* authentication failed, i.e. wrong PSK */
	EA_NOISE_ERR_CRYPTO = -3,	/* mbedtls failure */
	EA_NOISE_ERR_SPACE = -4,	/* output buffer too small */
};

struct ea_noise_cipher {
	uint8_t k[EA_NOISE_KEY_LEN];
	uint64_t n;
	int has_key;
};

struct ea_noise {
	/* SymmetricState */
	uint8_t ck[EA_NOISE_HASH_LEN];
	uint8_t h[EA_NOISE_HASH_LEN];
	struct ea_noise_cipher hs;

	/* Transport cipher states after split(). */
	struct ea_noise_cipher rx;	/* initiator -> responder */
	struct ea_noise_cipher tx;	/* responder -> initiator */

	int state;
};

/*
 * Start a handshake as responder. psk is the raw 32 byte pre-shared key,
 * prologue the bytes both sides agreed on out of band (ESPHome uses
 * "NoiseAPIInit" followed by the client hello).
 */
int ea_noise_init(struct ea_noise *ns, const uint8_t psk[EA_NOISE_KEY_LEN],
		  const uint8_t *prologue, size_t prologue_len);

/* Consume the initiator's first message ("e", encrypted empty payload). */
int ea_noise_read_msg1(struct ea_noise *ns, const uint8_t *msg, size_t len);

/*
 * Produce the responder's message ("e, ee", encrypted empty payload) and
 * derive the transport keys. out must hold EA_NOISE_MSG_LEN bytes.
 */
int ea_noise_write_msg2(struct ea_noise *ns, uint8_t *out, size_t cap, size_t *out_len);

/* Transport phase. Output needs EA_NOISE_TAG_LEN bytes more than input. */
int ea_noise_encrypt(struct ea_noise *ns, const uint8_t *in, size_t in_len,
		     uint8_t *out, size_t cap, size_t *out_len);
int ea_noise_decrypt(struct ea_noise *ns, const uint8_t *in, size_t in_len,
		     uint8_t *out, size_t cap, size_t *out_len);

/* Wipe all key material. */
void ea_noise_free(struct ea_noise *ns);

#ifdef __cplusplus
}
#endif

#endif /* ESPHOME_API_NOISE_H_ */
