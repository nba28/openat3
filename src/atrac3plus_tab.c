/*
 * openat3 — the contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * Builds the ATRAC3plus Huffman codes in the order FFmpeg's
 * libavcodec/atrac3plus.c (LGPL-2.1-or-later, Copyright (c) 2010-2013 Maxim Poliakovski)
 * lays out their symbols.
 */

#include "atrac3plus_tab.h"
#include "once.h"

Huff atrac3p_wl_huff[4], atrac3p_ct_huff[4], atrac3p_sf_huff[8];
Huff atrac3p_spec_huff[112], atrac3p_gain_huff[11], atrac3p_tone_huff[7];

static const uint8_t *build(Huff *h, const uint8_t *counts, const uint8_t *syms)
{
	oa3_huff_from_counts(h, counts, syms);
	return syms + h->n;
}

static void build_tables(void)
{
	const uint8_t *x = atrac3p_wl_ct_xlats;
	for (int i = 0; i < 4; i++) {
		x = build(&atrac3p_wl_huff[i], atrac3p_wl_cbs[i], x);
		x = build(&atrac3p_ct_huff[i], atrac3p_ct_cbs[i], x);
	}
	x = atrac3p_sf_xlats;
	for (int i = 0; i < 8; i++)
		x = build(&atrac3p_sf_huff[i], atrac3p_sf_cbs[i], x);
	x = atrac3p_spectra_xlats;
	for (int i = 0; i < 112; i++) {
		if (atrac3p_spectra_cbs[i][0] >= 0)
			x = build(&atrac3p_spec_huff[i], (const uint8_t *)atrac3p_spectra_cbs[i], x);
		else    /* shares another table's code */
			atrac3p_spec_huff[i] = atrac3p_spec_huff[-atrac3p_spectra_cbs[i][0]];
	}
	x = atrac3p_gain_xlats;
	for (int i = 0; i < 11; i++)
		x = build(&atrac3p_gain_huff[i], atrac3p_gain_cbs[i], x);
	x = atrac3p_tone_xlats;
	for (int i = 0; i < 7; i++)
		x = build(&atrac3p_tone_huff[i], atrac3p_tone_cbs[i], x);
}

void atrac3p_init_tables(void)
{
	RUN_ONCE(build_tables);
}
