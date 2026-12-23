/*
 * openat3 — the contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * ATRAC3: 1024 samples a frame per channel, split by a QMF tree into four
 * bands of 256 samples, each transformed by a 512-point MDCT.
 */

#ifndef OPENAT3_ATRAC3_H
#define OPENAT3_ATRAC3_H

#include <stdint.h>

#include "dsp.h"
#include "huff.h"
#include "params.h"
#include "riff.h"

#define ATRAC3_FRAME 1024
/* FFmpeg's decoder outputs input sample i at lead-in + ATRAC3_OFFSET + i,
 * negated; without a loop that is ATRAC3_DELAY + i. */
#define ATRAC3_OFFSET 69
#define ATRAC3_DELAY 1093

/* atrac3_data.c, from FFmpeg */
extern const uint8_t atrac3_hufftabs[][2];
extern const uint8_t atrac3_huff_tab_sizes[7];
extern const uint8_t atrac3_clc_length_tab[8];
extern const int8_t atrac3_mantissa_clc_tab[4];
extern const int8_t atrac3_mantissa_vlc_tab[18];
extern const float atrac3_inv_max_quant[8];
extern const uint16_t atrac3_subband_tab[33];
extern const float atrac3_qmf_48tap_half[24];

/* Spectral coefficient codes for selectors 1..7 (index 0..6). */
extern Huff atrac3_huff[7];
void atrac3_init_tables(void);

/* Parses one frame (fmt->frame_bytes bytes) into ps. Returns 0, or -1 if
 * the frame is invalid. */
int atrac3_parse_frame(const uint8_t *frame, const At3Format *fmt, Params *ps);

/* The encoder takes 1024 samples a channel at a time (16-bit full scale is
 * 32768) and gives a frame for every block but the first. */
typedef struct Atrac3Enc Atrac3Enc;

Atrac3Enc *atrac3_enc_new(const At3Format *fmt);
/* Returns 1 with frame_bytes bytes in out, or 0 when no frame comes out. */
int atrac3_enc_block(Atrac3Enc *e, const float *const *in, uint8_t *out);
void atrac3_enc_free(Atrac3Enc *e);

#endif
