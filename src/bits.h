/*
 * openat3 — the contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * Bit writer and reader, most significant bit first.
 */

#ifndef OPENAT3_BITS_H
#define OPENAT3_BITS_H

#include <stddef.h>
#include <stdint.h>

typedef struct {
	uint8_t *buf;
	size_t size;     /* bytes */
	size_t pos;      /* bits written */
	int overflow;    /* set when a write did not fit */
} BitWriter;

typedef struct {
	const uint8_t *buf;
	size_t size;     /* bytes */
	size_t pos;      /* bits read */
	int overrun;     /* set when a read went past the end */
} BitReader;

/* Clears buf. A writer of size 0 only counts bits. */
void oa3_bw_init(BitWriter *bw, uint8_t *buf, size_t size);
/* Writes the low n bits of val, 0 <= n <= 32. */
static inline void bw_put(BitWriter *bw, uint32_t val, int n)
{
	if (bw->pos + n > bw->size * 8) {
		bw->overflow = 1;
		bw->pos += n;
		return;
	}
	while (n > 0) {
		int room = 8 - (int)(bw->pos & 7), k = n < room ? n : room;   /* bits for this byte */

		bw->buf[bw->pos >> 3] |= (val >> (n - k) & ((1u << k) - 1)) << (room - k);
		bw->pos += k;
		n -= k;
	}
}

void oa3_br_init(BitReader *br, const uint8_t *buf, size_t size);
/* Reads n bits, 0 <= n <= 32; reads past the end give 0 bits. */
uint32_t oa3_br_get(BitReader *br, int n);
/* Reads n bits as a two's complement number. */
int32_t oa3_br_sget(BitReader *br, int n);
size_t oa3_br_left(const BitReader *br);

static inline int32_t sign_extend(uint32_t val, int bits)
{
	uint32_t m = 1u << (bits - 1);
	val &= (m << 1) - 1;
	return (int32_t)(val ^ m) - (int32_t)m;
}

#endif
