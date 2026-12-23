/*
 * openat3 — the contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * ATRAC3plus encoder: the analysis (atrac3plus_analysis.c) hands each frame
 * over to the coding side (atrac3plus_alloc.c) through atrac3plus_handover.h.
 *
 * The decoder's PQF synthesis below is ported from FFmpeg's
 * libavcodec/atrac3plusdsp.c (LGPL-2.1-or-later).
 */

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "atrac3plus.h"
#include "atrac3plus_analysis.h"
#include "atrac3plus_tab.h"
#include "dsp.h"

#define SB_SAMPLES 128       /* samples a subband gets a frame */

/* --- the decoder's PQF synthesis (ff_atrac3p_ipqf) --- */

/* The 16-point inverse transform the PQF uses: FFmpeg's half-length inverse
 * MDCT of 16 coefficients, scale 32/32768. */
static void ipqf_dct(const float *in, float *out)
{
	const double phase = M_PI / 64, scale = 32.0 / 32768.0;

	for (int i = 0; i < 8; i++) {
		double d = 0, u = 0;

		for (int j = 0; j < 16; j++) {
			d += cos((2 * j + 1) * phase * (32 - 2 * i - 1)) * in[j];
			u += cos((2 * j + 1) * phase * (48 + 2 * i + 1)) * in[j];
		}
		out[i] = (float)(d * scale);
		out[i + 8] = (float)(-u * scale);
	}
}

/* in[sb * 128 + s] -> out[2048] */
void atrac3p_ipqf(Ipqf *h, const float *in, float *out)
{
	const int *mod23 = atrac3p_mod23_lut;

	memset(out, 0, ATRAC3P_FRAME * sizeof(float));
	for (int s = 0; s < SB_SAMPLES; s++) {
		float din[16], dout[16];
		int now, next;

		for (int sb = 0; sb < 16; sb++)
			din[sb] = in[sb * SB_SAMPLES + s];
		ipqf_dct(din, dout);
		for (int i = 0; i < 8; i++) {
			h->buf1[h->pos][i] = dout[i + 8];
			h->buf2[h->pos][i] = dout[7 - i];
		}
		now = h->pos;
		next = mod23[now + 2];
		for (int t = 0; t < 12; t++) {
			for (int i = 0; i < 8; i++) {
				out[s * 16 + i] += h->buf1[now][i] * atrac3p_ipqf_coeffs1[t][i] +
				                   h->buf2[next][i] * atrac3p_ipqf_coeffs2[t][i];
				out[s * 16 + i + 8] += h->buf1[now][7 - i] * atrac3p_ipqf_coeffs1[t][i + 8] +
				                       h->buf2[next][7 - i] * atrac3p_ipqf_coeffs2[t][i + 8];
			}
			now = mod23[next + 2];
			next = mod23[now + 2];
		}
		h->pos = mod23[h->pos];
	}
}
