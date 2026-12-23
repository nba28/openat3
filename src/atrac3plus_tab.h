/*
 * openat3 — the contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * ATRAC3plus format tables (atrac3plus_data.c, from FFmpeg) and their
 * Huffman codes.
 */

#ifndef OPENAT3_ATRAC3PLUS_TAB_H
#define OPENAT3_ATRAC3PLUS_TAB_H

#include <stdint.h>

#include "huff.h"

typedef struct {
	uint8_t group_size;   /* coefficients grouped under one "coded" flag */
	uint8_t num_coeffs;   /* coefficients a symbol carries */
	uint8_t bits;         /* bits a coefficient takes in the symbol */
	uint8_t is_signed;    /* else magnitudes, with a sign bit for each nonzero one */
} Atrac3pSpecCodeTab;

extern const uint8_t atrac3p_wl_cbs[][12];
extern const uint8_t atrac3p_ct_cbs[][12];
extern const uint8_t atrac3p_wl_ct_xlats[];
extern const uint8_t atrac3p_sf_cbs[][12];
extern const uint8_t atrac3p_sf_xlats[];
extern const int8_t atrac3p_wl_weights[6][32];
extern const int8_t atrac3p_sf_weights[2][32];
extern const uint8_t atrac3p_qu_num_to_seg[32];
extern const uint8_t atrac3p_qu_to_subband[32];
extern const int atrac3p_subband_to_num_powgrps[16];
extern const int8_t atrac3p_wl_shapes[8][16][9];
extern const int8_t atrac3p_sf_shapes[64][9];
extern const uint8_t atrac3p_ct_restricted_to_full[2][7][4];
extern const int8_t atrac3p_spectra_cbs[][12];
extern const uint8_t atrac3p_spectra_xlats[];
extern const Atrac3pSpecCodeTab atrac3p_spectra_tabs[112];
extern const uint8_t atrac3p_gain_cbs[][12];
extern const uint8_t atrac3p_gain_xlats[];
extern const uint8_t atrac3p_tone_cbs[][12];
extern const uint8_t atrac3p_tone_xlats[];
extern const uint16_t atrac3p_qu_to_spec_pos[33];
extern const float atrac3p_sf_tab[64];
extern const float atrac3p_mant_tab[8];
extern const uint8_t atrac3p_subband_to_powgrp[16];
extern const int atrac3p_mod23_lut[26];
extern const float atrac3p_ipqf_coeffs1[12][16];
extern const float atrac3p_ipqf_coeffs2[12][16];
extern const float atrac3p_noise_tab[1024];
extern const float atrac3p_pwc_levs[16];
extern const uint8_t atrac3p_subband_to_qu[17];

/* Huffman codes, built by atrac3p_init_tables(). */
extern Huff atrac3p_wl_huff[4], atrac3p_ct_huff[4], atrac3p_sf_huff[8];
extern Huff atrac3p_spec_huff[112], atrac3p_gain_huff[11], atrac3p_tone_huff[7];

void atrac3p_init_tables(void);

#endif
