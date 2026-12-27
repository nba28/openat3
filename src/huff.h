/*
 * openat3 — the contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * Canonical Huffman codes as the ATRAC formats define them: a list of
 * (symbol, length) pairs in order of non-decreasing length, codes counting up.
 */

#ifndef OPENAT3_HUFF_H
#define OPENAT3_HUFF_H

#include <stdint.h>

#include "bits.h"

typedef struct {
	int n;                 /* number of codes */
	uint8_t sym[256];      /* symbol of code i */
	uint8_t len[256];      /* length of code i */
	uint16_t code[256];    /* code i, right-aligned */
	int16_t index[256];    /* symbol -> code index, -1 if the symbol has no code */
	uint8_t len_of[256];   /* symbol -> code length, 0 if the symbol has no code */
	uint16_t first[17];    /* first code of each length */
	int16_t first_index[17];
	int16_t count[17];
} Huff;

/* From code lengths given per code. */
void oa3_huff_from_lens(Huff *h, int n, const uint8_t *lens, int lens_stride,
                    const uint8_t *syms, int syms_stride);
/* From the number of codes of each length 1..12 (FFmpeg's ATRAC3plus form). */
void oa3_huff_from_counts(Huff *h, const uint8_t counts[12], const uint8_t *syms);

/* Length of the code for sym, 0 if it has none. */
static inline int huff_len(const Huff *h, int sym)
{
	return sym < 0 || sym > 255 ? 0 : h->len_of[sym];
}
/* Writes the code for sym; returns its length or 0 if sym has no code. */
static inline int huff_put(BitWriter *bw, const Huff *h, int sym)
{
	int len = huff_len(h, sym);

	if (len)
		bw_put(bw, h->code[h->index[sym]], len);
	return len;
}
/* Reads one code; returns its symbol or -1 on an invalid code. */
int oa3_huff_get(BitReader *br, const Huff *h);

#endif
