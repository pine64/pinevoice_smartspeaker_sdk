// Copyright 2026 Jan Claussen
// SPDX-License-Identifier: Apache-2.0

/*
 * Exercises the responder against an initiator written with the same
 * primitives. The real interoperability check is the aioesphomeapi
 * integration test; this catches state machine and buffer bugs quickly.
 */

#include <assert.h>
#include <stdio.h>
#include <string.h>

#include <mbedtls/chachapoly.h>
#include <mbedtls/ecp.h>
#include <mbedtls/md.h>
#include <mbedtls/sha256.h>

#include "esphome_api/noise.h"
#include "esphome_api/port.h"

static const uint8_t psk[32] = {
	0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f,
	0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17, 0x18, 0x19, 0x1a, 0x1b, 0x1c, 0x1d, 0x1e, 0x1f,
};
static const uint8_t prologue[] = "NoiseAPIInit\x00\x00";

/* --------------------------------------------------- minimal initiator */

struct init_state {
	uint8_t ck[32], h[32], k[32];
	uint64_t n;
	mbedtls_mpi d;
	uint8_t e_pub[32];
	uint8_t tx_k[32], rx_k[32];
	uint64_t tx_n, rx_n;
};

static void sha(const uint8_t *a, size_t al, const uint8_t *b, size_t bl, uint8_t out[32])
{
	mbedtls_sha256_context c;

	mbedtls_sha256_init(&c);
	mbedtls_sha256_starts_ret(&c, 0);

	if (al)
		mbedtls_sha256_update_ret(&c, a, al);

	if (bl)
		mbedtls_sha256_update_ret(&c, b, bl);

	mbedtls_sha256_finish_ret(&c, out);
	mbedtls_sha256_free(&c);
}

static void hmac(const uint8_t key[32], const uint8_t *a, size_t al, const uint8_t *b, size_t bl,
		 uint8_t out[32])
{
	mbedtls_md_context_t c;

	mbedtls_md_init(&c);
	mbedtls_md_setup(&c, mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), 1);
	mbedtls_md_hmac_starts(&c, key, 32);

	if (al)
		mbedtls_md_hmac_update(&c, a, al);

	if (bl)
		mbedtls_md_hmac_update(&c, b, bl);

	mbedtls_md_hmac_finish(&c, out);
	mbedtls_md_free(&c);
}

static void hkdf(const uint8_t ck[32], const uint8_t *ikm, size_t il, uint8_t *o1, uint8_t *o2,
		 uint8_t *o3)
{
	uint8_t t[32], one = 1, two = 2, three = 3;

	hmac(ck, ikm, il, NULL, 0, t);
	hmac(t, &one, 1, NULL, 0, o1);

	if (o2)
		hmac(t, o1, 32, &two, 1, o2);

	if (o3)
		hmac(t, o2, 32, &three, 1, o3);
}

static void mix_hash(struct init_state *s, const uint8_t *d, size_t l)
{
	sha(s->h, 32, d, l, s->h);
}

static void mix_key(struct init_state *s, const uint8_t *d, size_t l)
{
	uint8_t tk[32];

	hkdf(s->ck, d, l, s->ck, tk, NULL);
	memcpy(s->k, tk, 32);
	s->n = 0;
}

static void nonce(uint64_t n, uint8_t out[12])
{
	memset(out, 0, 4);

	for (int i = 0; i < 8; i++)
		out[4 + i] = (uint8_t)(n >> (8 * i));
}

static void aead_enc(const uint8_t k[32], uint64_t n, const uint8_t *ad, size_t adl,
		     const uint8_t *in, size_t il, uint8_t *out)
{
	mbedtls_chachapoly_context c;
	uint8_t nn[12];

	nonce(n, nn);
	mbedtls_chachapoly_init(&c);
	mbedtls_chachapoly_setkey(&c, k);
	assert(!mbedtls_chachapoly_encrypt_and_tag(&c, il, nn, ad, adl, in, out, out + il));
	mbedtls_chachapoly_free(&c);
}

static int aead_dec(const uint8_t k[32], uint64_t n, const uint8_t *ad, size_t adl,
		    const uint8_t *in, size_t il, uint8_t *out)
{
	mbedtls_chachapoly_context c;
	uint8_t nn[12];
	int ret;

	nonce(n, nn);
	mbedtls_chachapoly_init(&c);
	mbedtls_chachapoly_setkey(&c, k);
	ret = mbedtls_chachapoly_auth_decrypt(&c, il - 16, nn, ad, adl, in + il - 16, in, out);
	mbedtls_chachapoly_free(&c);

	return ret;
}

static int rng(void *a, unsigned char *b, size_t l)
{
	return ea_port_random(b, l);
}

static void initiator_msg1(struct init_state *s, const uint8_t *the_psk, uint8_t out[48])
{
	static const char name[] = "Noise_NNpsk0_25519_ChaChaPoly_SHA256";
	uint8_t th[32], tk[32];
	mbedtls_ecp_group g;
	mbedtls_ecp_point q;

	sha((const uint8_t *)name, strlen(name), NULL, 0, s->h);
	memcpy(s->ck, s->h, 32);
	mix_hash(s, prologue, sizeof(prologue) - 1);

	/* psk0 */
	hkdf(s->ck, the_psk, 32, s->ck, th, tk);
	mix_hash(s, th, 32);
	memcpy(s->k, tk, 32);
	s->n = 0;

	/* e */
	mbedtls_ecp_group_init(&g);
	mbedtls_ecp_point_init(&q);
	mbedtls_mpi_init(&s->d);
	assert(!mbedtls_ecp_group_load(&g, MBEDTLS_ECP_DP_CURVE25519));
	assert(!mbedtls_ecp_gen_keypair(&g, &s->d, &q, rng, NULL));
	assert(!mbedtls_mpi_write_binary_le(&q.X, s->e_pub, 32));
	mbedtls_ecp_point_free(&q);
	mbedtls_ecp_group_free(&g);

	memcpy(out, s->e_pub, 32);
	mix_hash(s, s->e_pub, 32);
	mix_key(s, s->e_pub, 32);

	aead_enc(s->k, s->n++, s->h, 32, NULL, 0, out + 32);
	mix_hash(s, out + 32, 16);
}

static int initiator_msg2(struct init_state *s, const uint8_t in[48])
{
	mbedtls_ecp_group g;
	mbedtls_ecp_point p, z;
	uint8_t shared[32];
	uint8_t dummy[1];
	int ret;

	/* e */
	mix_hash(s, in, 32);
	mix_key(s, in, 32);

	/* ee */
	mbedtls_ecp_group_init(&g);
	mbedtls_ecp_point_init(&p);
	mbedtls_ecp_point_init(&z);
	assert(!mbedtls_ecp_group_load(&g, MBEDTLS_ECP_DP_CURVE25519));
	assert(!mbedtls_mpi_read_binary_le(&p.X, in, 32));
	assert(!mbedtls_mpi_lset(&p.Z, 1));
	assert(!mbedtls_ecp_mul(&g, &z, &s->d, &p, rng, NULL));
	assert(!mbedtls_mpi_write_binary_le(&z.X, shared, 32));
	mbedtls_ecp_point_free(&z);
	mbedtls_ecp_point_free(&p);
	mbedtls_ecp_group_free(&g);
	mix_key(s, shared, 32);

	ret = aead_dec(s->k, s->n++, s->h, 32, in + 32, 16, dummy);

	if (ret)
		return ret;

	mix_hash(s, in + 32, 16);
	hkdf(s->ck, NULL, 0, s->tx_k, s->rx_k, NULL);
	s->tx_n = s->rx_n = 0;

	return 0;
}

/* --------------------------------------------------------------- tests */

static void test_handshake_and_transport(void)
{
	struct ea_noise resp;
	struct init_state init;
	uint8_t msg1[48], msg2[64], ct[128], pt[128];
	size_t len, out_len;
	const char hello[] = "hello responder";
	const char reply[] = "hello initiator";

	assert(ea_noise_init(&resp, psk, prologue, sizeof(prologue) - 1) == EA_NOISE_OK);
	initiator_msg1(&init, psk, msg1);
	assert(ea_noise_read_msg1(&resp, msg1, sizeof(msg1)) == EA_NOISE_OK);
	assert(ea_noise_write_msg2(&resp, msg2, sizeof(msg2), &len) == EA_NOISE_OK);
	assert(len == 48);
	assert(initiator_msg2(&init, msg2) == 0);

	/* initiator -> responder */
	aead_enc(init.tx_k, init.tx_n++, NULL, 0, (const uint8_t *)hello, sizeof(hello), ct);
	assert(ea_noise_decrypt(&resp, ct, sizeof(hello) + 16, pt, sizeof(pt), &out_len) == EA_NOISE_OK);
	assert(out_len == sizeof(hello) && !memcmp(pt, hello, sizeof(hello)));

	/* responder -> initiator, twice to check the nonce advances */
	for (int i = 0; i < 2; i++) {
		assert(ea_noise_encrypt(&resp, (const uint8_t *)reply, sizeof(reply), ct, sizeof(ct),
					&out_len) == EA_NOISE_OK);
		assert(out_len == sizeof(reply) + 16);
		assert(aead_dec(init.rx_k, init.rx_n++, NULL, 0, ct, out_len, pt) == 0);
		assert(!memcmp(pt, reply, sizeof(reply)));
	}

	/* replayed frame must fail */
	assert(ea_noise_decrypt(&resp, ct, sizeof(hello) + 16, pt, sizeof(pt), &out_len) != EA_NOISE_OK);

	mbedtls_mpi_free(&init.d);
	ea_noise_free(&resp);
}

static void test_wrong_psk(void)
{
	struct ea_noise resp;
	struct init_state init;
	uint8_t wrong[32], msg1[48];

	memcpy(wrong, psk, 32);
	wrong[0] ^= 1;

	assert(ea_noise_init(&resp, psk, prologue, sizeof(prologue) - 1) == EA_NOISE_OK);
	initiator_msg1(&init, wrong, msg1);
	assert(ea_noise_read_msg1(&resp, msg1, sizeof(msg1)) == EA_NOISE_ERR_MAC);

	mbedtls_mpi_free(&init.d);
	ea_noise_free(&resp);
}

static void test_bad_lengths(void)
{
	struct ea_noise resp;
	uint8_t buf[48] = { 0 };
	size_t len;

	assert(ea_noise_init(&resp, psk, prologue, sizeof(prologue) - 1) == EA_NOISE_OK);
	assert(ea_noise_read_msg1(&resp, buf, 47) == EA_NOISE_ERR_INVALID);
	assert(ea_noise_write_msg2(&resp, buf, sizeof(buf), &len) == EA_NOISE_ERR_INVALID);
	ea_noise_free(&resp);
}

int main(void)
{
	test_handshake_and_transport();
	test_wrong_psk();
	test_bad_lengths();
	printf("noise: ok\n");

	return 0;
}
