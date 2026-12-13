// Copyright 2026 Jan Claussen
// SPDX-License-Identifier: Apache-2.0

/*
 * Minimal protobuf wire-format codec. The ESPHome API only uses varint,
 * fixed32 (for keys and floats) and length-delimited fields, so a full
 * protobuf runtime would be wasted flash. Messages are encoded field by
 * field into a caller supplied buffer and decoded by iterating over the
 * (field, wire type) pairs.
 */

#ifndef ESPHOME_API_PB_H_
#define ESPHOME_API_PB_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum pb_wire_type {
	PB_WT_VARINT = 0,
	PB_WT_FIXED64 = 1,
	PB_WT_LEN = 2,
	PB_WT_FIXED32 = 5,
};

/* ---------------------------------------------------------------- writer */

struct pb_writer {
	uint8_t *buf;
	size_t cap;
	size_t len;
	bool overflow;
};

void pb_writer_init(struct pb_writer *w, uint8_t *buf, size_t cap);

/* Raw primitives. */
void pb_put_varint(struct pb_writer *w, uint64_t v);
void pb_put_bytes_raw(struct pb_writer *w, const void *data, size_t len);

/* Fields. Default values (0, false, "", empty) are skipped like protobuf does. */
void pb_put_uint32(struct pb_writer *w, uint32_t field, uint32_t v);
void pb_put_uint64(struct pb_writer *w, uint32_t field, uint64_t v);
void pb_put_int32(struct pb_writer *w, uint32_t field, int32_t v);
void pb_put_bool(struct pb_writer *w, uint32_t field, bool v);
void pb_put_fixed32(struct pb_writer *w, uint32_t field, uint32_t v);
void pb_put_float(struct pb_writer *w, uint32_t field, float v);
void pb_put_string(struct pb_writer *w, uint32_t field, const char *s);
void pb_put_bytes(struct pb_writer *w, uint32_t field, const void *data, size_t len);

/*
 * Variants that always emit the field, even for default values. ESPHome
 * marks a few fields with (force) = true; nothing breaks without it, but
 * matching the reference encoder keeps the wire identical.
 */
void pb_put_uint32_force(struct pb_writer *w, uint32_t field, uint32_t v);
void pb_put_fixed32_force(struct pb_writer *w, uint32_t field, uint32_t v);
void pb_put_string_force(struct pb_writer *w, uint32_t field, const char *s);

/*
 * Nested messages: pb_begin_submsg reserves room for the tag and a
 * 2-byte length, pb_end_submsg patches the length in. Sub messages are
 * therefore limited to 16383 bytes, plenty for the API.
 */
size_t pb_begin_submsg(struct pb_writer *w, uint32_t field);
void pb_end_submsg(struct pb_writer *w, size_t mark);

/* ---------------------------------------------------------------- reader */

struct pb_reader {
	const uint8_t *buf;
	size_t len;
	size_t pos;
	bool error;
};

struct pb_field {
	uint32_t number;
	enum pb_wire_type wire;
	uint64_t varint;      /* PB_WT_VARINT */
	uint32_t fixed32;     /* PB_WT_FIXED32 */
	uint64_t fixed64;     /* PB_WT_FIXED64 */
	const uint8_t *data;  /* PB_WT_LEN */
	size_t data_len;      /* PB_WT_LEN */
};

void pb_reader_init(struct pb_reader *r, const uint8_t *buf, size_t len);

/*
 * Advance to the next field. Returns false at the end of the buffer or on
 * a malformed input (check r->error to tell them apart).
 */
bool pb_next(struct pb_reader *r, struct pb_field *f);

float pb_field_float(const struct pb_field *f);

/*
 * Copy a length-delimited field into a NUL terminated buffer, truncating
 * if needed. Always terminates dst when cap > 0.
 */
void pb_field_string(const struct pb_field *f, char *dst, size_t cap);

/* Size of a varint on the wire. */
size_t pb_varint_size(uint64_t v);

#ifdef __cplusplus
}
#endif

#endif /* ESPHOME_API_PB_H_ */
