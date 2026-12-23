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

int atrac3plus_encode(const At3Format *fmt, const float *const *in, long frames, uint8_t *out)
{
	A3pConfig cfg;
	A3pAnalysis *a = malloc(sizeof(*a));
	A3pCoder *coder = atrac3plus_coder_new();
	uint8_t *swallowed = malloc(fmt->block_align);
	int err = 0;

	if (!a || !coder || !swallowed || atrac3plus_config(44100, fmt->channels, fmt->kbps, 0, &cfg)) {
		free(a);
		free(swallowed);
		atrac3plus_coder_free(coder);
		return -1;
	}
	atrac3plus_analysis_init(a, &cfg, 0);
	/* in[] starts ATRAC3P_DELAY samples early; the analysis takes the input
	 * from its first sample, and gives frame f's coded block A3P_ANALYSIS_DELAY
	 * frames later. The frames before are coded too, into nothing: the
	 * coding side's history starts from them. */
	for (long j = 0; j < frames + A3P_ANALYSIS_DELAY && !err; j++) {
		float x[2][ATRAC3P_FRAME];
		const float *xp[2] = { x[0], x[1] };

		for (int ch = 0; ch < fmt->channels; ch++)
			for (int i = 0; i < ATRAC3P_FRAME; i++)
				x[ch][i] = in[ch][ATRAC3P_DELAY + j * ATRAC3P_FRAME + i] * 32768;
		atrac3plus_analysis_frame(a, xp);
		err = atrac3plus_code_frame(coder, &a->out, 1,
		                            j >= A3P_ANALYSIS_DELAY ? out + (j - A3P_ANALYSIS_DELAY) * fmt->block_align
		                                                    : swallowed,
		                            fmt->block_align);
	}
	free(a);
	free(swallowed);
	atrac3plus_coder_free(coder);
	return err;
}
