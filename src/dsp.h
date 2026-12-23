/*
 * openat3 — the contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#ifndef OPENAT3_DSP_H
#define OPENAT3_DSP_H

#include <stdint.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define MDCT_MAX 256

/* MDCT of 2n samples to n coefficients, n a power of two from 4 to MDCT_MAX.
 * The basis is cos(pi/n (j + 1/2 + n/2)(k + 1/2)). */
typedef struct {
	int n;
	double tw_re[MDCT_MAX / 2], tw_im[MDCT_MAX / 2];     /* exp(-i pi (8k + 1) / 8n) */
	double fft_re[MDCT_MAX / 4], fft_im[MDCT_MAX / 4];   /* exp(-4 pi i k / n) */
	uint8_t rev[MDCT_MAX / 2];                           /* k's bits reversed */
} Mdct;

void oa3_mdct_init(Mdct *m, int n);
/* out[k] = scale * sum_j in[j] win[j] basis(j, k) */
void oa3_mdct_forward(const Mdct *m, const float *in, const float *win, double scale, float *out);
/* out[j] = scale * sum_k in[k] basis(j, k), j < 2n */
void oa3_mdct_inverse(const Mdct *m, const float *in, double scale, float *out);

#endif
