// Copyright 2026 Jan Claussen
// SPDX-License-Identifier: Apache-2.0

#include <string.h>

#include <mbedtls/chachapoly.h>
#include <mbedtls/ecp.h>
#include <mbedtls/md.h>
#include <mbedtls/platform_util.h>
#include <mbedtls/sha256.h>

#include "esphome_api/noise.h"
#include "esphome_api/port.h"

#define TAG "noise"

static const char protocol_name[] = "Noise_NNpsk0_25519_ChaChaPoly_SHA256";

enum {
	ST_NONE,
	ST_INIT,	/* prologue + psk mixed, waiting for msg1 */
	ST_MSG1,	/* msg1 consumed, msg2 pending */
	ST_TRANSPORT,
};

/* ------------------------------------------------------------ primitives */

static int sha256(const uint8_t *a, size_t alen, const uint8_t *b, size_t blen,
		  uint8_t out[EA_NOISE_HASH_LEN])
{
	mbedtls_sha256_context ctx;
	int ret;

	mbedtls_sha256_init(&ctx);
	ret = mbedtls_sha256_starts_ret(&ctx, 0);

	if (!ret && alen)
		ret = mbedtls_sha256_update_ret(&ctx, a, alen);

	if (!ret && blen)
		ret = mbedtls_sha256_update_ret(&ctx, b, blen);

	if (!ret)
		ret = mbedtls_sha256_finish_ret(&ctx, out);

	mbedtls_sha256_free(&ctx);

	return ret ? EA_NOISE_ERR_CRYPTO : EA_NOISE_OK;
}

static int hmac(const uint8_t key[EA_NOISE_HASH_LEN], const uint8_t *a, size_t alen,
		const uint8_t *b, size_t blen, uint8_t out[EA_NOISE_HASH_LEN])
{
	const mbedtls_md_info_t *md = mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
	mbedtls_md_context_t ctx;
	int ret;

	mbedtls_md_init(&ctx);
	ret = mbedtls_md_setup(&ctx, md, 1);

	if (!ret)
		ret = mbedtls_md_hmac_starts(&ctx, key, EA_NOISE_HASH_LEN);

	if (!ret && alen)
		ret = mbedtls_md_hmac_update(&ctx, a, alen);

	if (!ret && blen)
		ret = mbedtls_md_hmac_update(&ctx, b, blen);

	if (!ret)
		ret = mbedtls_md_hmac_finish(&ctx, out);

	mbedtls_md_free(&ctx);

	return ret ? EA_NOISE_ERR_CRYPTO : EA_NOISE_OK;
}

/* Noise HKDF: up to three outputs derived from the chaining key. */
static int hkdf(const uint8_t ck[EA_NOISE_HASH_LEN], const uint8_t *ikm, size_t ikm_len,
		uint8_t *o1, uint8_t *o2, uint8_t *o3)
{
	uint8_t temp[EA_NOISE_HASH_LEN];
	uint8_t one = 1, two = 2, three = 3;
	int ret;

	ret = hmac(ck, ikm, ikm_len, NULL, 0, temp);

	if (!ret)
		ret = hmac(temp, &one, 1, NULL, 0, o1);

	if (!ret && o2)
		ret = hmac(temp, o1, EA_NOISE_HASH_LEN, &two, 1, o2);

	if (!ret && o3)
		ret = hmac(temp, o2, EA_NOISE_HASH_LEN, &three, 1, o3);

	mbedtls_platform_zeroize(temp, sizeof(temp));

	return ret;
}

static void cipher_init_key(struct ea_noise_cipher *c, const uint8_t k[EA_NOISE_KEY_LEN])
{
	memcpy(c->k, k, EA_NOISE_KEY_LEN);
	c->n = 0;
	c->has_key = 1;
}

/* Noise nonce for ChaChaPoly: 32 zero bits followed by the 64 bit counter, little-endian. */
static void nonce_for(uint64_t n, uint8_t nonce[12])
{
	memset(nonce, 0, 4);

	for (int i = 0; i < 8; i++)
		nonce[4 + i] = (uint8_t)(n >> (8 * i));
}

static int cipher_encrypt(struct ea_noise_cipher *c, const uint8_t *ad, size_t ad_len,
			  const uint8_t *in, size_t in_len, uint8_t *out, size_t cap,
			  size_t *out_len)
{
	mbedtls_chachapoly_context ctx;
	uint8_t nonce[12];
	int ret;

	if (!c->has_key || cap < in_len + EA_NOISE_TAG_LEN)
		return EA_NOISE_ERR_SPACE;

	if (c->n == UINT64_MAX)
		return EA_NOISE_ERR_INVALID;

	nonce_for(c->n, nonce);
	mbedtls_chachapoly_init(&ctx);
	ret = mbedtls_chachapoly_setkey(&ctx, c->k);

	if (!ret)
		ret = mbedtls_chachapoly_encrypt_and_tag(&ctx, in_len, nonce, ad, ad_len, in, out,
							 out + in_len);

	mbedtls_chachapoly_free(&ctx);

	if (ret)
		return EA_NOISE_ERR_CRYPTO;

	c->n++;
	*out_len = in_len + EA_NOISE_TAG_LEN;

	return EA_NOISE_OK;
}

static int cipher_decrypt(struct ea_noise_cipher *c, const uint8_t *ad, size_t ad_len,
			  const uint8_t *in, size_t in_len, uint8_t *out, size_t cap,
			  size_t *out_len)
{
	mbedtls_chachapoly_context ctx;
	uint8_t nonce[12];
	size_t plain_len;
	int ret;

	if (!c->has_key || in_len < EA_NOISE_TAG_LEN)
		return EA_NOISE_ERR_INVALID;

	plain_len = in_len - EA_NOISE_TAG_LEN;

	if (cap < plain_len)
		return EA_NOISE_ERR_SPACE;

	nonce_for(c->n, nonce);
	mbedtls_chachapoly_init(&ctx);
	ret = mbedtls_chachapoly_setkey(&ctx, c->k);

	if (!ret)
		ret = mbedtls_chachapoly_auth_decrypt(&ctx, plain_len, nonce, ad, ad_len,
						      in + plain_len, in, out);

	mbedtls_chachapoly_free(&ctx);

	if (ret == MBEDTLS_ERR_CHACHAPOLY_AUTH_FAILED)
		return EA_NOISE_ERR_MAC;

	if (ret)
		return EA_NOISE_ERR_CRYPTO;

	c->n++;
	*out_len = plain_len;

	return EA_NOISE_OK;
}

/* ------------------------------------------------------- SymmetricState */

static int mix_hash(struct ea_noise *ns, const uint8_t *data, size_t len)
{
	return sha256(ns->h, EA_NOISE_HASH_LEN, data, len, ns->h);
}

static int mix_key(struct ea_noise *ns, const uint8_t *ikm, size_t ikm_len)
{
	uint8_t temp_k[EA_NOISE_HASH_LEN];
	int ret;

	ret = hkdf(ns->ck, ikm, ikm_len, ns->ck, temp_k, NULL);

	if (!ret)
		cipher_init_key(&ns->hs, temp_k);

	mbedtls_platform_zeroize(temp_k, sizeof(temp_k));

	return ret;
}

static int mix_key_and_hash(struct ea_noise *ns, const uint8_t *ikm, size_t ikm_len)
{
	uint8_t temp_h[EA_NOISE_HASH_LEN];
	uint8_t temp_k[EA_NOISE_HASH_LEN];
	int ret;

	ret = hkdf(ns->ck, ikm, ikm_len, ns->ck, temp_h, temp_k);

	if (!ret)
		ret = mix_hash(ns, temp_h, EA_NOISE_HASH_LEN);

	if (!ret)
		cipher_init_key(&ns->hs, temp_k);

	mbedtls_platform_zeroize(temp_h, sizeof(temp_h));
	mbedtls_platform_zeroize(temp_k, sizeof(temp_k));

	return ret;
}

/* EncryptAndHash / DecryptAndHash with h as associated data. */
static int encrypt_and_hash(struct ea_noise *ns, const uint8_t *in, size_t in_len,
			    uint8_t *out, size_t cap, size_t *out_len)
{
	int ret = cipher_encrypt(&ns->hs, ns->h, EA_NOISE_HASH_LEN, in, in_len, out, cap, out_len);

	if (!ret)
		ret = mix_hash(ns, out, *out_len);

	return ret;
}

static int decrypt_and_hash(struct ea_noise *ns, const uint8_t *in, size_t in_len,
			    uint8_t *out, size_t cap, size_t *out_len)
{
	int ret = cipher_decrypt(&ns->hs, ns->h, EA_NOISE_HASH_LEN, in, in_len, out, cap, out_len);

	if (!ret)
		ret = mix_hash(ns, in, in_len);

	return ret;
}

/* ------------------------------------------------------------------- DH */

static int rng_cb(void *arg, unsigned char *buf, size_t len)
{
	(void)arg;

	return ea_port_random(buf, len) ? MBEDTLS_ERR_ECP_RANDOM_FAILED : 0;
}

/*
 * X25519 via the generic ECP code: public key is the little-endian X
 * coordinate, and the shared secret is X of the peer point multiplied by
 * our scalar.
 */
static int x25519(uint8_t pub[EA_NOISE_DH_LEN], uint8_t shared[EA_NOISE_DH_LEN],
		  const uint8_t peer[EA_NOISE_DH_LEN])
{
	mbedtls_ecp_group grp;
	mbedtls_ecp_point q, peer_pt, z;
	mbedtls_mpi d;
	int ret;

	mbedtls_ecp_group_init(&grp);
	mbedtls_ecp_point_init(&q);
	mbedtls_ecp_point_init(&peer_pt);
	mbedtls_ecp_point_init(&z);
	mbedtls_mpi_init(&d);

	ret = mbedtls_ecp_group_load(&grp, MBEDTLS_ECP_DP_CURVE25519);

	if (!ret)
		ret = mbedtls_ecp_gen_keypair(&grp, &d, &q, rng_cb, NULL);

	if (!ret)
		ret = mbedtls_mpi_write_binary_le(&q.X, pub, EA_NOISE_DH_LEN);

	if (!ret)
		ret = mbedtls_mpi_read_binary_le(&peer_pt.X, peer, EA_NOISE_DH_LEN);

	if (!ret)
		ret = mbedtls_mpi_lset(&peer_pt.Z, 1);

	if (!ret)
		ret = mbedtls_ecp_mul(&grp, &z, &d, &peer_pt, rng_cb, NULL);

	if (!ret)
		ret = mbedtls_mpi_write_binary_le(&z.X, shared, EA_NOISE_DH_LEN);

	mbedtls_mpi_free(&d);
	mbedtls_ecp_point_free(&z);
	mbedtls_ecp_point_free(&peer_pt);
	mbedtls_ecp_point_free(&q);
	mbedtls_ecp_group_free(&grp);

	if (ret) {
		EA_LOGE(TAG, "x25519 failed: -0x%04x", -ret);
		return EA_NOISE_ERR_CRYPTO;
	}

	return EA_NOISE_OK;
}

/* -------------------------------------------------------------- public */

int ea_noise_init(struct ea_noise *ns, const uint8_t psk[EA_NOISE_KEY_LEN],
		  const uint8_t *prologue, size_t prologue_len)
{
	int ret;

	if (!ns || !psk)
		return EA_NOISE_ERR_INVALID;

	memset(ns, 0, sizeof(*ns));

	/* The protocol name is longer than HASHLEN, so h = HASH(name). */
	ret = sha256((const uint8_t *)protocol_name, sizeof(protocol_name) - 1, NULL, 0, ns->h);

	if (ret)
		return ret;

	memcpy(ns->ck, ns->h, EA_NOISE_HASH_LEN);
	ret = mix_hash(ns, prologue, prologue_len);

	/* psk0: the PSK is mixed in before any token of the first message. */
	if (!ret)
		ret = mix_key_and_hash(ns, psk, EA_NOISE_KEY_LEN);

	if (ret) {
		ea_noise_free(ns);
		return ret;
	}

	ns->state = ST_INIT;

	return EA_NOISE_OK;
}

int ea_noise_read_msg1(struct ea_noise *ns, const uint8_t *msg, size_t len)
{
	uint8_t payload[1];
	size_t payload_len;
	int ret;

	if (!ns || ns->state != ST_INIT)
		return EA_NOISE_ERR_INVALID;

	if (len != EA_NOISE_MSG_LEN)
		return EA_NOISE_ERR_INVALID;

	/* "e": remote ephemeral. In PSK handshakes "e" also mixes the key. */
	ret = mix_hash(ns, msg, EA_NOISE_DH_LEN);

	if (!ret)
		ret = mix_key(ns, msg, EA_NOISE_DH_LEN);

	if (!ret)
		ret = decrypt_and_hash(ns, msg + EA_NOISE_DH_LEN, len - EA_NOISE_DH_LEN, payload,
				       sizeof(payload), &payload_len);

	if (ret)
		return ret;

	if (payload_len)
		return EA_NOISE_ERR_INVALID;

	/* Keep the remote ephemeral for the "ee" token; reuse ck slot-free storage in tx.k. */
	memcpy(ns->tx.k, msg, EA_NOISE_DH_LEN);
	ns->state = ST_MSG1;

	return EA_NOISE_OK;
}

int ea_noise_write_msg2(struct ea_noise *ns, uint8_t *out, size_t cap, size_t *out_len)
{
	uint8_t shared[EA_NOISE_DH_LEN];
	uint8_t k1[EA_NOISE_HASH_LEN], k2[EA_NOISE_HASH_LEN];
	size_t enc_len;
	int ret;

	if (!ns || ns->state != ST_MSG1 || !out || !out_len)
		return EA_NOISE_ERR_INVALID;

	if (cap < EA_NOISE_MSG_LEN)
		return EA_NOISE_ERR_SPACE;

	/* "e": our ephemeral, written in the clear, then hashed and keyed. */
	ret = x25519(out, shared, ns->tx.k);

	if (!ret)
		ret = mix_hash(ns, out, EA_NOISE_DH_LEN);

	if (!ret)
		ret = mix_key(ns, out, EA_NOISE_DH_LEN);

	/* "ee" */
	if (!ret)
		ret = mix_key(ns, shared, EA_NOISE_DH_LEN);

	if (!ret)
		ret = encrypt_and_hash(ns, NULL, 0, out + EA_NOISE_DH_LEN, cap - EA_NOISE_DH_LEN,
				       &enc_len);

	/* Split(): k1 protects initiator->responder, k2 the other direction. */
	if (!ret)
		ret = hkdf(ns->ck, NULL, 0, k1, k2, NULL);

	if (!ret) {
		cipher_init_key(&ns->rx, k1);
		cipher_init_key(&ns->tx, k2);
		ns->state = ST_TRANSPORT;
		*out_len = EA_NOISE_DH_LEN + enc_len;
	}

	mbedtls_platform_zeroize(shared, sizeof(shared));
	mbedtls_platform_zeroize(k1, sizeof(k1));
	mbedtls_platform_zeroize(k2, sizeof(k2));
	mbedtls_platform_zeroize(&ns->hs, sizeof(ns->hs));
	mbedtls_platform_zeroize(ns->ck, sizeof(ns->ck));

	return ret;
}

int ea_noise_encrypt(struct ea_noise *ns, const uint8_t *in, size_t in_len,
		     uint8_t *out, size_t cap, size_t *out_len)
{
	if (!ns || ns->state != ST_TRANSPORT)
		return EA_NOISE_ERR_INVALID;

	return cipher_encrypt(&ns->tx, NULL, 0, in, in_len, out, cap, out_len);
}

int ea_noise_decrypt(struct ea_noise *ns, const uint8_t *in, size_t in_len,
		     uint8_t *out, size_t cap, size_t *out_len)
{
	if (!ns || ns->state != ST_TRANSPORT)
		return EA_NOISE_ERR_INVALID;

	return cipher_decrypt(&ns->rx, NULL, 0, in, in_len, out, cap, out_len);
}

void ea_noise_free(struct ea_noise *ns)
{
	if (ns)
		mbedtls_platform_zeroize(ns, sizeof(*ns));
}
