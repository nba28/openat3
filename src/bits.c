/*
 * openat3 — the contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include <string.h>

#include "bits.h"

void bw_init(BitWriter *bw, uint8_t *buf, size_t size)
{
	if (size)
		memset(buf, 0, size);
	bw->buf = buf;
	bw->size = size;
	bw->pos = 0;
	bw->overflow = 0;
}

void bw_put(BitWriter *bw, uint32_t val, int n)
{
	if (bw->pos + n > bw->size * 8) {
		bw->overflow = 1;
		bw->pos += n;
		return;
	}
	for (int i = n - 1; i >= 0; i--, bw->pos++)
		if (val >> i & 1)
			bw->buf[bw->pos >> 3] |= 0x80 >> (bw->pos & 7);
}

void br_init(BitReader *br, const uint8_t *buf, size_t size)
{
	br->buf = buf;
	br->size = size;
	br->pos = 0;
	br->overrun = 0;
}

uint32_t br_get(BitReader *br, int n)
{
	uint32_t v = 0;

	for (int i = 0; i < n; i++, br->pos++) {
		v <<= 1;
		if (br->pos < br->size * 8)
			v |= br->buf[br->pos >> 3] >> (7 - (br->pos & 7)) & 1;
		else
			br->overrun = 1;
	}
	return v;
}

int32_t br_sget(BitReader *br, int n)
{
	return n ? sign_extend(br_get(br, n), n) : 0;
}

size_t br_left(const BitReader *br)
{
	return br->pos < br->size * 8 ? br->size * 8 - br->pos : 0;
}
