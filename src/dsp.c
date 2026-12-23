/*
 * openat3 — the contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include <math.h>
#include <string.h>

#include "dsp.h"

void oa3_mdct_init(Mdct *m, int n)
{
	memset(m, 0, sizeof(*m));
	m->n = n;
	for (int i = 0; i < n / 2; i++) {
		m->tw_re[i] = cos(M_PI * (8 * i + 1) / (8 * n));
		m->tw_im[i] = -sin(M_PI * (8 * i + 1) / (8 * n));
	}
	for (int i = 0; i < n / 4; i++) {
		m->fft_re[i] = cos(4 * M_PI * i / n);
		m->fft_im[i] = -sin(4 * M_PI * i / n);
	}
	for (int i = 0; i < n / 2; i++)
		for (int b = 1; b < n / 2; b <<= 1)
			m->rev[i] = (uint8_t)(m->rev[i] << 1 | !!(i & b));
}

/* X[k] = sum_i u[i] cos(pi/n (i + 1/2)(k + 1/2)), in place, by a complex FFT
 * of n / 2 points between two rotations. */
static void dct4(const Mdct *m, double *u)
{
	int n = m->n, h = n / 2;
	double re[MDCT_MAX / 2], im[MDCT_MAX / 2];

	for (int i = 0; i < h; i++) {
		double a = u[2 * i], b = u[n - 1 - 2 * i];
		int r = m->rev[i];

		re[r] = a * m->tw_re[i] - b * m->tw_im[i];
		im[r] = a * m->tw_im[i] + b * m->tw_re[i];
	}
	for (int len = 1; len < h; len <<= 1)
		for (int i = 0; i < h; i += 2 * len)
			for (int j = 0, w = 0; j < len; j++, w += h / (2 * len)) {
				int p = i + j, q = p + len;
				double tr = re[q] * m->fft_re[w] - im[q] * m->fft_im[w];
				double ti = re[q] * m->fft_im[w] + im[q] * m->fft_re[w];

				re[q] = re[p] - tr;
				im[q] = im[p] - ti;
				re[p] += tr;
				im[p] += ti;
			}
	for (int k = 0; k < h; k++) {
		u[2 * k] = re[k] * m->tw_re[k] - im[k] * m->tw_im[k];
		u[n - 1 - 2 * k] = -(re[k] * m->tw_im[k] + im[k] * m->tw_re[k]);
	}
}

/* The basis' symmetries fold 2n samples to the n a DCT-IV takes. */
void oa3_mdct_forward(const Mdct *m, const float *in, const float *win, double scale, float *out)
{
	int n = m->n, h = n / 2;
	double x[2 * MDCT_MAX], u[MDCT_MAX];

	for (int j = 0; j < 2 * n; j++)
		x[j] = (double)in[j] * win[j];
	for (int i = 0; i < h; i++) {
		u[i] = -x[3 * h - 1 - i] - x[3 * h + i];
		u[h + i] = x[i] - x[n - 1 - i];
	}
	dct4(m, u);
	for (int k = 0; k < n; k++)
		out[k] = (float)(u[k] * scale);
}

void oa3_mdct_inverse(const Mdct *m, const float *in, double scale, float *out)
{
	int n = m->n, h = n / 2;
	double u[MDCT_MAX];

	for (int k = 0; k < n; k++)
		u[k] = in[k] * scale;
	dct4(m, u);
	for (int i = 0; i < h; i++) {
		out[i] = (float)u[h + i];
		out[n - 1 - i] = (float)-u[h + i];
		out[3 * h - 1 - i] = out[3 * h + i] = (float)-u[i];
	}
}
