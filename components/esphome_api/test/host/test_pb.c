// Copyright 2026 Jan Claussen
// SPDX-License-Identifier: Apache-2.0

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "esphome_api/pb.h"

static void test_roundtrip(void)
{
	uint8_t buf[256];
	struct pb_writer w;
	struct pb_reader r;
	struct pb_field f;
	char s[32];
	size_t mark;
	int seen = 0;

	pb_writer_init(&w, buf, sizeof(buf));
	pb_put_uint32(&w, 1, 300);
	pb_put_bool(&w, 2, true);
	pb_put_fixed32(&w, 3, 0xdeadbeef);
	pb_put_float(&w, 4, 0.5f);
	pb_put_string(&w, 5, "hello");
	pb_put_int32(&w, 6, -2);
	/* Defaults must not be emitted. */
	pb_put_uint32(&w, 7, 0);
	pb_put_bool(&w, 8, false);
	pb_put_string(&w, 9, "");
	mark = pb_begin_submsg(&w, 10);
	pb_put_uint32(&w, 1, 7);
	pb_put_string(&w, 2, "sub");
	pb_end_submsg(&w, mark);
	assert(!w.overflow);

	pb_reader_init(&r, buf, w.len);

	while (pb_next(&r, &f)) {
		switch (f.number) {
		case 1:
			assert(f.wire == PB_WT_VARINT && f.varint == 300);
			break;
		case 2:
			assert(f.varint == 1);
			break;
		case 3:
			assert(f.wire == PB_WT_FIXED32 && f.fixed32 == 0xdeadbeef);
			break;
		case 4:
			assert(fabsf(pb_field_float(&f) - 0.5f) < 1e-6f);
			break;
		case 5:
			pb_field_string(&f, s, sizeof(s));
			assert(!strcmp(s, "hello"));
			break;
		case 6:
			assert((int32_t)f.varint == -2);
			break;
		case 10: {
			struct pb_reader sub;
			struct pb_field sf;
			int n = 0;

			pb_reader_init(&sub, f.data, f.data_len);

			while (pb_next(&sub, &sf))
				n++;

			assert(n == 2 && !sub.error);
			break;
		}
		default:
			assert(0 && "unexpected field");
		}

		seen++;
	}

	assert(!r.error);
	assert(seen == 7);
}

static void test_submsg_two_byte_length(void)
{
	uint8_t buf[16];
	struct pb_writer w;
	size_t mark;

	pb_writer_init(&w, buf, sizeof(buf));
	mark = pb_begin_submsg(&w, 1);
	pb_put_uint32(&w, 1, 1);
	pb_end_submsg(&w, mark);

	/* tag, 2-byte len (0x82 0x00), then 2 bytes of body */
	assert(w.len == 5);
	assert(buf[0] == 0x0a && buf[1] == 0x82 && buf[2] == 0x00);
}

static void test_truncated_input(void)
{
	const uint8_t bad[] = { 0x0a, 0x10, 0x01 }; /* length 16 but only 1 byte */
	struct pb_reader r;
	struct pb_field f;

	pb_reader_init(&r, bad, sizeof(bad));
	assert(!pb_next(&r, &f));
	assert(r.error);
}

static void test_overflow(void)
{
	uint8_t buf[4];
	struct pb_writer w;

	pb_writer_init(&w, buf, sizeof(buf));
	pb_put_string(&w, 1, "too long for the buffer");
	assert(w.overflow);
}

int main(void)
{
	test_roundtrip();
	test_submsg_two_byte_length();
	test_truncated_input();
	test_overflow();
	printf("pb: ok\n");

	return 0;
}
