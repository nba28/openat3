/*
 * openat3 — the contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include <string.h>

#include "bits.h"

void oa3_bw_init(BitWriter *bw, uint8_t *buf, size_t size)
{
	if (size)
		memset(buf, 0, size);
	bw->buf = buf;
	bw->size = size;
	bw->pos = 0;
	bw->overflow = 0;
}

void oa3_br_init(BitReader *br, const uint8_t *buf, size_t size)
{
	br->buf = buf;
	br->size = size;
	br->pos = 0;
	br->overrun = 0;
}

uint32_t oa3_br_get(BitReader *br, int n)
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

int32_t oa3_br_sget(BitReader *br, int n)
{
	return n ? sign_extend(oa3_br_get(br, n), n) : 0;
}

size_t oa3_br_left(const BitReader *br)
{
	return br->pos < br->size * 8 ? br->size * 8 - br->pos : 0;
}
