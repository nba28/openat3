/*
 * openat3 — the contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#ifndef OPENAT3_DSP_H
#define OPENAT3_DSP_H

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

/* MDCT of 2n samples to n coefficients, computed directly from its
 * definition. The basis is cos(pi/n (j + 1/2 + n/2)(k + 1/2)). */
typedef struct {
	int n;
	float *basis;    /* [k * 2n + j] */
} Mdct;

int mdct_init(Mdct *m, int n);
void mdct_free(Mdct *m);
/* out[k] = scale * sum_j in[j] win[j] basis(j, k) */
void mdct_forward(const Mdct *m, const float *in, const float *win, double scale, float *out);
/* out[j] = scale * sum_k in[k] basis(j, k), j < 2n */
void mdct_inverse(const Mdct *m, const float *in, double scale, float *out);

#endif
