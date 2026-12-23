/*
 * openat3 — the contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include <math.h>
#include <stdlib.h>

#include "dsp.h"

int mdct_init(Mdct *m, int n)
{
	m->n = n;
	m->basis = malloc(sizeof(float) * 2 * n * n);
	if (!m->basis)
		return -1;
	for (int k = 0; k < n; k++)
		for (int j = 0; j < 2 * n; j++)
			m->basis[k * 2 * n + j] = (float)cos(M_PI / n * (j + 0.5 + n / 2.0) * (k + 0.5));
	return 0;
}

void mdct_free(Mdct *m)
{
	free(m->basis);
	m->basis = NULL;
}

void mdct_forward(const Mdct *m, const float *in, const float *win, double scale, float *out)
{
	int n2 = 2 * m->n;
	float x[2048];

	for (int j = 0; j < n2; j++)
		x[j] = in[j] * win[j];
	for (int k = 0; k < m->n; k++) {
		const float *b = m->basis + k * n2;
		double s = 0;

		for (int j = 0; j < n2; j++)
			s += x[j] * b[j];
		out[k] = (float)(s * scale);
	}
}

void mdct_inverse(const Mdct *m, const float *in, double scale, float *out)
{
	int n2 = 2 * m->n;

	for (int j = 0; j < n2; j++)
		out[j] = 0;
	for (int k = 0; k < m->n; k++) {
		const float *b = m->basis + k * n2;

		for (int j = 0; j < n2; j++)
			out[j] += in[k] * b[j];
	}
	for (int j = 0; j < n2; j++)
		out[j] = (float)(out[j] * scale);
}
