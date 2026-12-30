// Copyright 2026 Jan Claussen
// SPDX-License-Identifier: Apache-2.0

#include <string.h>

#include "esphome_api/pb.h"

/* ---------------------------------------------------------------- writer */

void pb_writer_init(struct pb_writer *w, uint8_t *buf, size_t cap)
{
	w->buf = buf;
	w->cap = cap;
	w->len = 0;
	w->overflow = false;
}

static void put_byte(struct pb_writer *w, uint8_t b)
{
	if (w->len >= w->cap) {
		w->overflow = true;
		return;
	}

	w->buf[w->len++] = b;
}

void pb_put_varint(struct pb_writer *w, uint64_t v)
{
	while (v >= 0x80) {
		put_byte(w, (uint8_t)(v | 0x80));
		v >>= 7;
	}

	put_byte(w, (uint8_t)v);
}

void pb_put_bytes_raw(struct pb_writer *w, const void *data, size_t len)
{
	if (w->len + len > w->cap) {
		w->overflow = true;
		return;
	}

	memcpy(w->buf + w->len, data, len);
	w->len += len;
}

static void put_tag(struct pb_writer *w, uint32_t field, enum pb_wire_type wt)
{
	pb_put_varint(w, ((uint64_t)field << 3) | wt);
}

void pb_put_uint32_force(struct pb_writer *w, uint32_t field, uint32_t v)
{
	put_tag(w, field, PB_WT_VARINT);
	pb_put_varint(w, v);
}

void pb_put_uint32(struct pb_writer *w, uint32_t field, uint32_t v)
{
	if (v)
		pb_put_uint32_force(w, field, v);
}

void pb_put_uint64(struct pb_writer *w, uint32_t field, uint64_t v)
{
	if (!v)
		return;

	put_tag(w, field, PB_WT_VARINT);
	pb_put_varint(w, v);
}

void pb_put_int32(struct pb_writer *w, uint32_t field, int32_t v)
{
	if (!v)
		return;

	put_tag(w, field, PB_WT_VARINT);
	/* Negative int32 is sign-extended to 10 bytes in protobuf. */
	pb_put_varint(w, (uint64_t)(int64_t)v);
}

void pb_put_bool(struct pb_writer *w, uint32_t field, bool v)
{
	if (v)
		pb_put_uint32_force(w, field, 1);
}

void pb_put_fixed32_force(struct pb_writer *w, uint32_t field, uint32_t v)
{
	uint8_t le[4] = { v & 0xff, (v >> 8) & 0xff, (v >> 16) & 0xff, (v >> 24) & 0xff };

	put_tag(w, field, PB_WT_FIXED32);
	pb_put_bytes_raw(w, le, sizeof(le));
}

void pb_put_fixed32(struct pb_writer *w, uint32_t field, uint32_t v)
{
	if (v)
		pb_put_fixed32_force(w, field, v);
}

void pb_put_float(struct pb_writer *w, uint32_t field, float v)
{
	uint32_t bits;

	memcpy(&bits, &v, sizeof(bits));
	pb_put_fixed32(w, field, bits);
}

void pb_put_bytes(struct pb_writer *w, uint32_t field, const void *data, size_t len)
{
	if (!len)
		return;

	put_tag(w, field, PB_WT_LEN);
	pb_put_varint(w, len);
	pb_put_bytes_raw(w, data, len);
}

void pb_put_string_force(struct pb_writer *w, uint32_t field, const char *s)
{
	size_t len = s ? strlen(s) : 0;

	put_tag(w, field, PB_WT_LEN);
	pb_put_varint(w, len);
	pb_put_bytes_raw(w, s, len);
}

void pb_put_string(struct pb_writer *w, uint32_t field, const char *s)
{
	if (s && *s)
		pb_put_string_force(w, field, s);
}

size_t pb_begin_submsg(struct pb_writer *w, uint32_t field)
{
	size_t mark;

	put_tag(w, field, PB_WT_LEN);
	mark = w->len;
	/* Two byte placeholder, patched by pb_end_submsg. */
	put_byte(w, 0x80);
	put_byte(w, 0x00);

	return mark;
}

void pb_end_submsg(struct pb_writer *w, size_t mark)
{
	size_t body;

	if (w->overflow || mark + 2 > w->len)
		return;

	body = w->len - mark - 2;

	if (body > 0x3fff) {
		w->overflow = true;
		return;
	}

	/* Always two bytes: low 7 bits with continuation, then the rest. */
	w->buf[mark] = (uint8_t)(0x80 | (body & 0x7f));
	w->buf[mark + 1] = (uint8_t)(body >> 7);
}

size_t pb_varint_size(uint64_t v)
{
	size_t n = 1;

	while (v >= 0x80) {
		v >>= 7;
		n++;
	}

	return n;
}

/* ---------------------------------------------------------------- reader */

void pb_reader_init(struct pb_reader *r, const uint8_t *buf, size_t len)
{
	r->buf = buf;
	r->len = len;
	r->pos = 0;
	r->error = false;
}

static bool get_varint(struct pb_reader *r, uint64_t *out)
{
	uint64_t v = 0;
	unsigned shift = 0;

	while (r->pos < r->len && shift < 64) {
		uint8_t b = r->buf[r->pos++];

		v |= (uint64_t)(b & 0x7f) << shift;

		if (!(b & 0x80)) {
			*out = v;
			return true;
		}

		shift += 7;
	}

	r->error = true;

	return false;
}

bool pb_next(struct pb_reader *r, struct pb_field *f)
{
	uint64_t key;

	if (r->error || r->pos >= r->len)
		return false;

	if (!get_varint(r, &key))
		return false;

	f->number = (uint32_t)(key >> 3);
	f->wire = (enum pb_wire_type)(key & 7);
	f->data = NULL;
	f->data_len = 0;

	switch (f->wire) {
	case PB_WT_VARINT:
		return get_varint(r, &f->varint);

	case PB_WT_FIXED32:
		if (r->pos + 4 > r->len)
			break;

		f->fixed32 = (uint32_t)r->buf[r->pos] | ((uint32_t)r->buf[r->pos + 1] << 8) |
			     ((uint32_t)r->buf[r->pos + 2] << 16) | ((uint32_t)r->buf[r->pos + 3] << 24);
		r->pos += 4;

		return true;

	case PB_WT_FIXED64:
		if (r->pos + 8 > r->len)
			break;

		f->fixed64 = 0;

		for (int i = 7; i >= 0; i--)
			f->fixed64 = (f->fixed64 << 8) | r->buf[r->pos + i];

		r->pos += 8;

		return true;

	case PB_WT_LEN: {
		uint64_t len;

		if (!get_varint(r, &len))
			return false;

		if (len > r->len - r->pos)
			break;

		f->data = r->buf + r->pos;
		f->data_len = (size_t)len;
		r->pos += (size_t)len;

		return true;
	}

	default:
		break;
	}

	r->error = true;

	return false;
}

float pb_field_float(const struct pb_field *f)
{
	float v;

	memcpy(&v, &f->fixed32, sizeof(v));

	return v;
}

void pb_field_string(const struct pb_field *f, char *dst, size_t cap)
{
	size_t n;

	if (!cap)
		return;

	n = f->data_len < cap - 1 ? f->data_len : cap - 1;

	if (n)
		memcpy(dst, f->data, n);

	dst[n] = '\0';
}
