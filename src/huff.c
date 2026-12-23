/*
 * openat3 — the contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include <assert.h>
#include <string.h>

#include "huff.h"

void huff_from_lens(Huff *h, int n, const uint8_t *lens, int lens_stride,
                    const uint8_t *syms, int syms_stride)
{
	uint32_t code = 0;   /* left-aligned in 16 bits */

	assert(n > 0 && n <= 256);
	memset(h, 0, sizeof(*h));
	memset(h->index, -1, sizeof(h->index));
	h->n = n;
	for (int i = 0; i < n; i++) {
		int len = lens[i * lens_stride];

		assert(len >= 1 && len <= 16 && (i == 0 || len >= h->len[i - 1]));
		h->sym[i] = syms[i * syms_stride];
		h->len[i] = len;
		h->code[i] = code >> (16 - len);
		if (!h->count[len]) {
			h->first[len] = h->code[i];
			h->first_index[len] = i;
		}
		h->count[len]++;
		h->index[h->sym[i]] = i;
		code += 1u << (16 - len);
	}
}

void huff_from_counts(Huff *h, const uint8_t counts[12], const uint8_t *syms)
{
	uint8_t lens[256];
	int n = 0;

	for (int len = 1; len <= 12; len++)
		for (int i = 0; i < counts[len - 1]; i++)
			lens[n++] = len;
	huff_from_lens(h, n, lens, 1, syms, 1);
}

int huff_len(const Huff *h, int sym)
{
	if (sym < 0 || sym > 255 || h->index[sym] < 0)
		return 0;
	return h->len[h->index[sym]];
}

int huff_put(BitWriter *bw, const Huff *h, int sym)
{
	int len = huff_len(h, sym);

	if (len)
		bw_put(bw, h->code[h->index[sym]], len);
	return len;
}

int huff_get(BitReader *br, const Huff *h)
{
	uint32_t code = 0;

	for (int len = 1; len <= 16; len++) {
		code = code << 1 | br_get(br, 1);
		if (h->count[len] && code - h->first[len] < (uint32_t)h->count[len])
			return h->sym[h->first_index[len] + code - h->first[len]];
	}
	return -1;
}
