/*
 * openat3 — the contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * ATRAC3 encoder: filter bank, gain control, joint stereo, transform and the
 * frame. The bit allocations and tonal components are in atrac3_alloc.c
 * (algorithm 0) and atrac3_alloc1.c (algorithm 1). The format is the one
 * FFmpeg's decoder, libavcodec/atrac3.c (LGPL-2.1-or-later), reads.
 */

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "atrac3_enc.h"

#ifndef M_SQRT2
#define M_SQRT2 1.41421356237309504880
#endif

/*
 * Algorithm 0 runs its analysis bank with gain r = K / K': the bank's own gain
 * K = 1 / h0^2 against the scale K' the MDCT and the thresholds assume. The
 * band-unit and spectral thresholds are for samples of this scale. Algorithm
 * 1's bank is unity.
 */
#define ALG0_SCALE 0.9998721f

static float qmf_h[48];

static float maxabs(const float *x, int n)
{
	float m = 0;

	for (int i = 0; i < n; i++)
		m = fmaxf(m, fabsf(x[i]));
	return m;
}

static float maxf(const float *x, int n)
{
	float m = x[0];

	for (int i = 1; i < n; i++)
		m = fmaxf(m, x[i]);
	return m;
}

/* --- filter bank (3) --- */

/* One split: n inputs after the 46 kept, n / 2 samples of each half. */
static void qmf_split(float *hist, const float *in, int n, float *lo, float *hi)
{
	float x[46 + 1024];

	memcpy(x, hist, 46 * sizeof(float));
	memcpy(x + 46, in, n * sizeof(float));
	for (int k = 0; k < n / 2; k++) {
		float even = 0, odd = 0;

		for (int j = 0; j < 48; j += 2) {
			even += qmf_h[j] * x[2 * k + j];
			odd += qmf_h[j + 1] * x[2 * k + j + 1];
		}
		lo[k] = even + odd;
		hi[k] = odd - even;
	}
	memcpy(hist, x + n, 46 * sizeof(float));
}

/* 1024 samples into four bands of 256, in frequency order. */
static void qmf_analysis(A3Chan *c, const float *in, float b[4][A3_BAND])
{
	float lo[512], hi[512];

	qmf_split(c->qmf[0], in, 1024, lo, hi);
	qmf_split(c->qmf[1], lo, 512, b[0], b[1]);
	qmf_split(c->qmf[2], hi, 512, b[3], b[2]);
}

/* --- gain control (6) --- */

/* The encoder's gain curve for a block: the inverse of the decoder's. */
static void gain_curve(const A3Gain *g, float *out)
{
	int t = 0;

	for (int p = 0; p < g->n; p++) {
		int l = g->lev[p], next = p + 1 < g->n ? g->lev[p + 1] : 4, at = 8 * g->loc[p];

		for (; t <= at; t++)
			out[t] = exp2f((float)(l - 4));
		for (int j = 1; j < 8; j++, t++)
			out[t] = (float)exp2(l - 4 + j * (next - l) / 8.0);
	}
	for (; t < A3_BAND; t++)
		out[t] = 1;
}

/*
 * Algorithm 0's detection for one band. p[0..63]: group peaks of blocks n - 1
 * and n; pp: of block n - 2. end: where the look-ahead stops; f: the rise
 * factor.
 */
static void detect0(A3Gain *g, const float *p, const float *pp, int end, float f)
{
	float c[9], R, ref, thr, pprev;
	int fall_loc[2], fall_e[2], nf = 0, budget = 4;
	int rise_loc[7], rise_e[7], nr = 0, first, allowed;
	int loc[7], step[7], n = 0, lev = 4;

	c[0] = maxf(pp + 28, 4);
	for (int b = 1; b <= 8; b++)
		c[b] = maxf(p + 4 * b - 4, 4);
	pprev = fmaxf(4, maxf(pp, 32));
	R = c[8];
	for (int i = 32; i < end; i++)
		R = fmaxf(R, p[i]);
	R = fmaxf(R, 4);

	/* falls, from the end back */
	ref = R;
	thr = 1.85f * ref;
	for (int b = 8; b >= 0 && budget > 0 && nf < 2; b--) {
		if (c[b] < ref)
			continue;
		if (c[b] > 10 && c[b] > thr) {
			int at = 4 * b, e;

			if (b > 0 && p[4 * b] < thr && p[4 * b - 1] < thr)
				at = p[4 * b - 2] < thr ? 4 * b - 2 : 4 * b - 1;
			e = (int)floor(log2(M_SQRT2 * c[b] / ref));
			e = e < budget ? e : budget;
			fall_loc[nf] = at;
			fall_e[nf++] = e;
			budget -= e;
		}
		ref = c[b];
		thr = 1.85f * ref;
	}

	/* rises, forward, before the first fall */
	first = nf ? fall_loc[nf - 1] : 32;
	allowed = 4 - (int)floor(log2(pprev / (16384 * M_SQRT2)));
	allowed = (allowed < 15 ? allowed : 15) - budget;
	if (allowed > 0) {
		float r = fmaxf(pprev, p[0]), lim = f * r;

		for (int i = 0; i < first && nr + nf < 7 && allowed > 0; i++) {
			float v = p[i + 1];

			if (v < r)
				continue;
			if (v > 10 && v > lim) {
				int e = (int)floor(log2(M_SQRT2 * v / r));

				if (nr && rise_loc[nr - 1] == i - 1 && rise_e[nr - 1] <= e) {
					e += rise_e[nr - 1];
					allowed += rise_e[nr - 1];
					nr--;
				}
				e = e < allowed ? e : allowed;
				allowed -= e;
				rise_loc[nr] = i;
				rise_e[nr++] = e;
			}
			r = v;
			lim = f * v;
		}
	}

	/* levels, from the last point back */
	for (int i = 0; i < nr; i++, n++) {
		loc[n] = rise_loc[i];
		step[n] = rise_e[i];
	}
	for (int i = nf - 1; i >= 0; i--, n++) {
		loc[n] = fall_loc[i];
		step[n] = -fall_e[i];
	}
	g->n = n;
	for (int i = n - 1; i >= 0; i--) {
		lev += step[i];
		g->loc[i] = loc[i];
		g->lev[i] = lev < 0 ? 0 : lev > 15 ? 15 : lev;
	}
}

/* All bands of a channel, 3 down to 0 (band 0's last rule reads band 1). */
static void detect_channel0(Atrac3Enc *e, A3Chan *c, float pk0[4][32], int side)
{
	static const int end[4] = { 64, 56, 48, 40 };

	for (int b = 3; b >= 0; b--) {
		float p[64], f = 1.6f;
		int stop = end[b];

		memcpy(p, c->pk1[b], sizeof(c->pk1[b]));
		memcpy(p + 32, pk0[b], sizeof(pk0[b]));
		if (side) {   /* the band's mode of block n against the code written */
			int changed = e->mode[b] == -3 || abs(e->mode[b]) != e->code[b];

			stop = changed ? 32 : 64;
			if (!changed && e->mode[b] == 3)
				f = 2.0f;
		}
		detect0(&c->gain[b], p, c->pk2[b], stop, f);
	}
	if (!side && !c->gain[0].n && !c->gain_prev[0].n && c->gain[1].n &&
	    maxf(c->pk1[0], 32) <= 16384) {   /* the borrowed point */
		int lo = 4, hi = 4;

		for (int i = 0; i < c->gain[1].n; i++) {
			lo = c->gain[1].lev[i] < lo ? c->gain[1].lev[i] : lo;
			hi = c->gain[1].lev[i] > hi ? c->gain[1].lev[i] : hi;
		}
		if (hi - lo >= 2) {
			c->gain[0].n = 1;
			c->gain[0].loc[0] = c->gain[1].loc[0];
			c->gain[0].lev[0] = 5;
		}
	}
}

/*
 * Algorithm 1's detection for one band. p[0..63]: group peaks of blocks n - 1
 * and n; pp: of block n - 2; xprev: the largest level - 4 of the previous
 * frame's points; prev: whether it had any.
 */
static void detect1(A3Gain *g, const float *p, const float *pp, int xprev, int prev)
{
	float q[16], ratio[40], edge = maxf(pp + 28, 4), r;
	int loc[40], kept[40] = { 0 }, step[40] = { 0 }, nc = 0, nrise, total = xprev, F, sum = 0, rises = 0;
	int X[33];

	for (int i = 0; i < 16; i++)
		q[i] = maxf(p + 4 * i, 4);
	/* candidates: rises 0..31, then falls b = 0..7 (the tie order) */
	r = maxf(pp, 32);
	for (int i = 0; i < 32; i++) {
		r = fmaxf(r, p[i]);
		if (p[i + 1] > 10 && p[i + 1] > 1.5f * r) {
			ratio[nc] = p[i + 1] / (r <= 4 ? 4 : r);
			loc[nc++] = i;
		}
	}
	nrise = nc;
	for (int b = 0; b < 8; b++) {
		float v = b ? q[b - 1] : edge;

		r = maxf(q + b, 16 - b);   /* p[63] lies in q[15] */
		if (v > 10 && v > 1.85f * r) {
			ratio[nc] = v / (r <= 4 ? 4 : r);
			loc[nc++] = b ? 4 * b : 1;
		}
	}
	for (int k = 0; k < 7; k++) {   /* the 7 largest ratios, first on ties */
		int best = -1;

		for (int i = 0; i < nc; i++)
			if (!kept[i] && (best < 0 || ratio[i] > ratio[best]))
				best = i;
		if (best < 0)
			break;
		kept[best] = 1;
	}

	/* rise steps, in time order; the running total stays at most 10 */
	for (int i = 0; i < nrise; i++)
		if (kept[i]) {
			int e = (int)floor(log2(ratio[i]) + 0.5);

			e = e < 10 - total ? e : 10 - total;
			if (e > 0) {
				step[i] = e;
				total += e;
				rises++;
			}
		}
	F = total < 4 ? total : 4;
	/* fall steps, b = 7 down, their sum at most F */
	if (rises || prev)
		for (int i = nc - 1; i >= nrise; i--)
			if (kept[i]) {
				int e = (int)floor(log2(ratio[i]) + 0.5);

				e = e < F - sum ? e : F - sum;
				if (e > 0) {
					step[i] = -e;
					sum += e;
				}
			}

	/* the exponent per location, and a point where it changes */
	for (int t = 0; t <= 32; t++) {
		X[t] = 0;
		for (int i = 0; i < nc; i++)
			if (step[i] > 0 ? loc[i] >= t : loc[i] > t)
				X[t] += step[i];
	}
	g->n = 0;
	for (int t = 0; t < 32; t++)
		if (X[t] != X[t + 1]) {
			g->loc[g->n] = t;
			g->lev[g->n++] = 4 + X[t];
		}
	while (g->n && g->lev[g->n - 1] == 4)
		g->n--;
}

/* All bands of a channel, then band 0's borrowed point. */
static void detect_channel1(A3Chan *c, float pk0[4][32])
{
	A3Gain *g1 = &c->gain[1];
	int lo = 0, hi = 4;

	for (int b = 0; b < 4; b++) {
		float p[64];
		int xprev = 0;

		for (int i = 0; i < c->gain_prev[b].n; i++)
			xprev = i == 0 || c->gain_prev[b].lev[i] - 4 > xprev ? c->gain_prev[b].lev[i] - 4 : xprev;
		memcpy(p, c->pk1[b], sizeof(c->pk1[b]));
		memcpy(p + 32, pk0[b], sizeof(pk0[b]));
		detect1(&c->gain[b], p, c->pk2[b], xprev, c->gain_prev[b].n > 0);
	}
	if (c->gain[0].n || c->gain_prev[0].n || !g1->n)
		return;
	/* Band 1's span: from its lowest level (the final 4 included; the first of
	 * equals) back to the highest at or before it. */
	for (int i = 1; i <= g1->n; i++)
		if ((i < g1->n ? g1->lev[i] : 4) < (lo < g1->n ? g1->lev[lo] : 4))
			lo = i;
	hi = 0;
	for (int i = 0; i <= lo; i++)
		hi = (i < g1->n ? g1->lev[i] : 4) > hi ? (i < g1->n ? g1->lev[i] : 4) : hi;
	/* Groups 0 .. band 1's first location: the samples the raised level
	 * reaches. */
	if (hi - (lo < g1->n ? g1->lev[lo] : 4) >= 2 && maxf(c->pk2[0], 32) <= 16384 &&
	    maxf(c->pk1[0], g1->loc[0] + 1) <= 16384) {
		c->gain[0].n = 1;
		c->gain[0].loc[0] = g1->loc[0];
		c->gain[0].lev[0] = 5;
	}
}

/* Band b's MDCT; odd bands are stored reversed. */
static void transform(Atrac3Enc *e, int b, float *y, float *x)
{
	mdct_forward(&e->mdct, y, e->window, 1.0 / 128, x);
	if (b & 1)
		for (int k = 0; k < A3_BAND / 2; k++) {
			float t = x[k];
			x[k] = x[A3_BAND - 1 - k];
			x[A3_BAND - 1 - k] = t;
		}
}

/* Peaks, gain control and the MDCT of a channel's block n (4, 5, 6). */
static void analyse_channel(Atrac3Enc *e, int ch, float blk[4][A3_BAND])
{
	A3Chan *c = &e->ch[ch];
	float pk0[4][32];

	for (int b = 0; b < 4; b++)
		for (int g = 0; g < 32; g++)
			pk0[b][g] = maxabs(blk[b] + 8 * g, 8);
	memcpy(c->gain_prev, c->gain, sizeof(c->gain));
	memset(c->gain, 0, sizeof(c->gain));
	if (e->alg == 0)
		detect_channel0(e, c, pk0, e->fmt.joint_stereo && ch == 1);
	else
		detect_channel1(c, pk0);

	for (int b = 0; b < 4; b++) {
		float g[A3_BAND], y[512], *x = c->spec + b * A3_BAND;
		float first = exp2f((float)((c->gain[b].n ? c->gain[b].lev[0] : 4) - 4));

		gain_curve(&c->gain[b], g);
		for (int t = 0; t < A3_BAND; t++) {
			y[t] = c->gp[b][t] * first;
			y[A3_BAND + t] = c->gp[b][t] = c->blk[b][t] * g[t];
		}
		transform(e, b, y, x);
		if (e->alg == 1) {   /* the plain MDCT, its own overlap of raw samples */
			memcpy(y, c->raw[b], sizeof(c->raw[b]));
			memcpy(y + A3_BAND, c->blk[b], sizeof(c->blk[b]));
			memcpy(c->raw[b], c->blk[b], sizeof(c->blk[b]));
			transform(e, b, y, c->pspec + b * A3_BAND);
		}
		memcpy(c->blk[b], blk[b], sizeof(c->blk[b]));
	}
	memcpy(c->pk2, c->pk1, sizeof(c->pk1));
	memcpy(c->pk1, pk0, sizeof(pk0));
}

/* --- joint stereo (7) --- */

static const float matrix_mu[4] = { 0, 2, 0, 1 }, matrix_nu[4] = { 2, 2, 0, 1 };

/* The decoder's channel weights for a weight code (FFmpeg get_channel_weights). */
static void weights(int code, float w[2])
{
	int index = code & 7;

	if (index == 7) {
		w[0] = w[1] = 1;
		return;
	}
	w[0] = index / 7.0f;
	w[1] = sqrtf(2 - w[0] * w[0]);
	if (code & 8) {
		float t = w[0];
		w[0] = w[1];
		w[1] = t;
	}
}

/* What the decoder gives back of channel 0 in a separate band. */
static float divisor(int code, int mode)
{
	float w[2];

	weights(code, w);
	return mode == 3 ? w[0] + w[1] : mode == 1 ? 2 * w[0] : 2 * w[1];
}

/* Band modes and weight of block n, then its matrixing into mid and side. */
static void joint_stereo(Atrac3Enc *e, float l[4][A3_BAND], float r[4][A3_BAND])
{
	const int joint_bands = 1;            /* the side's 2,700 Hz reach band 0 only */
	double wl = 0.1 / 4.67968e9, wr = wl; /* 0.1, in band units */
	float a[4], c[4];
	int prev_w = e->wcode, flag, index;

	for (int b = 0; b < 4; b++) {
		float fl = 19.6977f, fr = 19.6977f;

		e->code[b] = abs(e->mode[b]);     /* block n - 1's, written this frame */
		a[b] = c[b] = 0;
		for (int t = 0; t < A3_BAND; t++) {
			a[b] += fabsf(l[b][t]);
			c[b] += fabsf(r[b][t]);
		}
		if (b < joint_bands) {
			fl = e->code[b] == 0 ? 96 : 2304;
			fr = e->code[b] == 1 ? 96 : 2304;
		}
		e->mode[b] = fl * a[b] < c[b] ? 0 : fr * c[b] < a[b] ? 1 : a[b] + c[b] >= 1024 ? 3 : -3;
		if (b >= joint_bands && abs(e->mode[b]) == 3) {
			wl = 16 * wl + a[b];
			wr = 16 * wr + c[b];
		}
	}
	e->wcode_written = e->wcode;
	flag = wl > wr;
	index = (int)nearbyint(14 * (flag ? wr : wl) / (wl + wr));
	e->wcode = 8 * flag + (index ? index : 1);

	for (int b = 0; b < 4; b++) {
		int now = abs(e->mode[b]), before = e->code[b];

		if (b < joint_bands) {
			float t = 1, prev_t = e->t[b];

			if (now == 3) {
				if (c[b] > 3.94f * a[b] && 256 * a[b] > c[b])
					t = 1.6802721f * (c[b] - a[b]) / (c[b] + a[b]);
				else if (a[b] > 3.94f * c[b] && 256 * c[b] > a[b])
					t = 1.6802721f * (a[b] - c[b]) / (a[b] + c[b]);
				else if (a[b] > 0 && c[b] > 0 && (a[b] >= 256 * c[b] || c[b] >= 256 * a[b]))
					t = 5.0f / 3;
			}
			t = fminf(fmaxf(t, prev_t - 0.05f), prev_t + 0.05f);
			e->t[b] = t;
			for (int k = 0; k < A3_BAND; k++) {
				float mu = matrix_mu[now], nu = matrix_nu[now] * t;
				float mid = (l[b][k] + r[b][k]) / 2;

				if (k < 8) {
					mu += (8 - k) / 8.0f * (matrix_mu[before] - mu);
					nu += (8 - k) / 8.0f * (matrix_nu[before] * prev_t - nu);
				}
				r[b][k] = (l[b][k] - mu * mid) / nu;
				l[b][k] = mid;
			}
		} else {
			/* Channel 1 keeps the right channel here. It is never coded, but
			 * its scales count in the side's allocation (its total loudness):
			 * the reference's side units agree with this on 99.9% of subbands,
			 * with zeros there on 75%. */
			float d = divisor(e->wcode, now), d0 = divisor(prev_w, now);

			for (int k = 0; k < A3_BAND; k++) {
				float dk = k < 8 ? d + (8 - k) / 8.0f * (d0 - d) : d;

				l[b][k] = (l[b][k] + r[b][k]) / dk;
			}
		}
	}
}

/* the mid unit's budget. */
static int mid_budget(const Atrac3Enc *e)
{
	const int whole = 1477, base = 1133;
	double M = 0, S = 0;
	int extra = whole - base;

	for (int s = 0; s < 19; s++) {
		int w = atrac3_subband_tab[s + 1] - atrac3_subband_tab[s];
		M += w * maxabs(e->ch[0].spec + atrac3_subband_tab[s], w);
	}
	for (int s = 0; s < 12; s++) {
		int w = atrac3_subband_tab[s + 1] - atrac3_subband_tab[s];
		S += w * maxabs(e->ch[1].spec + atrac3_subband_tab[s], w);
	}
	S *= e->code[0] != 3 ? 4 : 2;
	if (S < 1 || (e->code[0] != 3 && S < 4))
		return whole;
	if (!e->ch[1].gain[0].n && (e->code[0] == 3 ? 3 * S < M : 6 * S < M)) {
		if (12 * S > M) {
			if (10 * S < M)
				extra = (int)(extra * 1.5);
			else if (5 * S < M)
				extra = (int)(extra * 1.25);
			extra = (int)((M - S) / (2 * M) * extra);
		}
		return base + extra / 8 * 8;
	}
	if (S < M && e->code[0] == 3)
		return base + (int)((M - S) / (10 * M) * extra) / 8 * 8;
	return base;
}

/* --- the unit (2, 10) --- */

void atrac3_put_unit(BitWriter *bw, const A3Unit *u, int side)
{
	if (side)
		bw_put(bw, 3, 2);
	else
		bw_put(bw, 0x28, 6);
	bw_put(bw, u->bands - 1, 2);
	for (int b = 0; b < u->bands; b++) {
		bw_put(bw, u->gain[b].n, 3);
		for (int i = 0; i < u->gain[b].n; i++) {
			bw_put(bw, u->gain[b].lev[i], 4);
			bw_put(bw, u->gain[b].loc[i], 5);
		}
	}
	bw_put(bw, u->ngroups, 5);
	if (u->ngroups)
		bw_put(bw, u->tonal_clc, 2);
	for (int g = 0; g < u->ngroups; g++) {
		int flag[4];

		memcpy(flag, u->bandflag[g], sizeof(flag));
		for (int i = 0; i < u->ntones; i++)
			if (u->tone[i].group == g)
				flag[u->tone[i].pos >> 8] = 1;
		for (int b = 0; b < u->bands; b++)
			bw_put(bw, flag[b], 1);
		bw_put(bw, u->gvals[g] - 1, 3);
		bw_put(bw, u->gsel[g], 3);
		for (int cell = 0; cell < 4 * u->bands; cell++) {
			int count = 0;

			if (!flag[cell >> 2])
				continue;
			for (int i = 0; i < u->ntones; i++)
				count += u->tone[i].group == g && u->tone[i].pos >> 6 == cell;
			bw_put(bw, count, 3);
			for (int i = 0; i < u->ntones; i++) {
				const A3Tone *t = &u->tone[i];
				int n = 1024 - t->pos < u->gvals[g] ? 1024 - t->pos : u->gvals[g];

				if (t->group != g || t->pos >> 6 != cell)
					continue;
				bw_put(bw, t->sf, 6);
				bw_put(bw, t->pos & 63, 6);
				atrac3_put_values(bw, u->gsel[g], u->tonal_clc, t->m, n);
			}
		}
	}
	bw_put(bw, u->nsub - 1, 5);
	bw_put(bw, u->spec_clc, 1);
	for (int s = 0; s < u->nsub; s++)
		bw_put(bw, u->sel[s], 3);
	for (int s = 0; s < u->nsub; s++)
		if (u->sel[s])
			bw_put(bw, u->sf[s], 6);
	for (int s = 0; s < u->nsub; s++)
		if (u->sel[s])
			atrac3_put_values(bw, u->sel[s], u->spec_clc, u->mant + atrac3_subband_tab[s],
			                  atrac3_subband_tab[s + 1] - atrac3_subband_tab[s]);
}

int atrac3_unit_bits(const A3Unit *u, int side)
{
	BitWriter bw;

	bw_init(&bw, NULL, 0);
	atrac3_put_unit(&bw, u, side);
	return (int)bw.pos;
}

/* A safety net: the allocation keeps within its budget, but should it not,
 * the unit loses its top subbands, then its tonal components. */
static void fit_unit(A3Unit *u, int side, int bits)
{
	static int warned;
	int over = atrac3_unit_bits(u, side) > bits;

	if (over && !warned++)
		fprintf(stderr, "openat3: an ATRAC3 unit over its budget was cut\n");
	while (over && u->nsub > 1) {
		u->sel[--u->nsub] = 0;
		while (u->nsub > 1 && !u->sel[u->nsub - 1])
			u->nsub--;
		over = atrac3_unit_bits(u, side) > bits;
	}
	if (over)
		u->ngroups = u->ntones = 0;
}

/* --- the encoder --- */

Atrac3Enc *atrac3_enc_new(const At3Format *fmt)
{
	Atrac3Enc *e = calloc(1, sizeof(*e));

	if (!e)
		return NULL;
	atrac3_enc_init_tables();
	for (int i = 0; i < 24; i++)
		qmf_h[i] = qmf_h[47 - i] = atrac3_qmf_48tap_half[i];
	e->fmt = *fmt;
	e->nch = fmt->channels;
	e->alg = fmt->kbps == 132 || (fmt->kbps == 66 && fmt->channels == 1);
	e->unit_bytes = fmt->block_align / fmt->channels;
	for (int b = 0; b < 4; b++) {   /* as the decoder starts */
		e->mode[b] = e->code[b] = 3;
		e->t[b] = 1;
	}
	e->wcode = e->wcode_written = 7;
	for (int j = 0; j < 512; j++) {
		double s = sin(M_PI * (j + 0.5) / 512);
		e->window[j] = (float)(s * s);
	}
	if (mdct_init(&e->mdct, A3_BAND)) {
		free(e);
		return NULL;
	}
	return e;
}

void atrac3_enc_free(Atrac3Enc *e)
{
	if (e)
		mdct_free(&e->mdct);
	free(e);
}

int atrac3_enc_block(Atrac3Enc *e, const float *const *in, uint8_t *out)
{
	float blk[2][4][A3_BAND], spec[1024];
	A3Unit u;
	BitWriter bw;

	for (int ch = 0; ch < e->nch; ch++) {
		qmf_analysis(&e->ch[ch], in[ch], blk[ch]);
		if (e->alg == 0)
			for (int b = 0; b < 4; b++)
				for (int t = 0; t < A3_BAND; t++)
					blk[ch][b][t] *= ALG0_SCALE;
	}
	if (e->fmt.joint_stereo)
		joint_stereo(e, blk[0], blk[1]);
	for (int ch = 0; ch < e->nch; ch++)
		analyse_channel(e, ch, blk[ch]);
	if (!e->frame++)
		return 0;

	memset(out, 0, e->fmt.block_align);
	if (e->alg == 1) {
		for (int ch = 0; ch < e->nch; ch++) {
			memcpy(spec, e->ch[ch].spec, sizeof(spec));
			atrac3_alloc1(&u, spec, e->ch[ch].pspec, e->ch[ch].gain, e->ch[ch].gain_prev);
			fit_unit(&u, 0, e->unit_bytes * 8);
			bw_init(&bw, out + ch * e->unit_bytes, e->unit_bytes);
			atrac3_put_unit(&bw, &u, 0);
		}
	} else if (!e->fmt.joint_stereo) {
		for (int ch = 0; ch < e->nch; ch++) {
			A3AllocIn a = { e->unit_bytes * 8 - 19, 28, 0, 1, e->ch[ch].gain_prev[0].n > 0, { { 0 } } };

			memcpy(a.gain, e->ch[ch].gain, sizeof(a.gain));
			memcpy(spec, e->ch[ch].spec, sizeof(spec));
			atrac3_alloc0(&u, spec, &a);
			fit_unit(&u, 0, e->unit_bytes * 8);
			bw_init(&bw, out + ch * e->unit_bytes, e->unit_bytes);
			atrac3_put_unit(&bw, &u, 0);
		}
	} else {
		int size = e->fmt.block_align, mid_bytes, side_bits;
		uint8_t side[4096];
		A3AllocIn a = { mid_budget(e), 27, 0, 1, e->ch[0].gain_prev[0].n > 0, { { 0 } } };

		memcpy(a.gain, e->ch[0].gain, sizeof(a.gain));
		memcpy(spec, e->ch[0].spec, sizeof(spec));
		atrac3_alloc0(&u, spec, &a);
		fit_unit(&u, 0, a.budget + 19);
		bw_init(&bw, out, size);
		atrac3_put_unit(&bw, &u, 0);
		mid_bytes = (int)(bw.pos + 7) / 8;

		a.budget = (size - mid_bytes) * 8 - 27;
		a.nsub0 = 12;
		a.side = 1;
		a.trim_bands = (e->wcode_written & 7) == 7;
		a.band0_gain_prev = e->ch[1].gain_prev[0].n > 0;
		memcpy(a.gain, e->ch[1].gain, sizeof(a.gain));
		memcpy(spec, e->ch[1].spec, sizeof(spec));
		atrac3_alloc0(&u, spec, &a);
		side_bits = (size - mid_bytes) * 8 - 12;
		fit_unit(&u, 1, side_bits);
		bw_init(&bw, side, size - mid_bytes);
		bw_put(&bw, e->wcode_written, 4);
		for (int b = 0; b < 4; b++)
			bw_put(&bw, e->code[b], 2);
		atrac3_put_unit(&bw, &u, 1);
		/* the side unit runs backwards from the frame's last byte */
		for (int i = 0; i < size - mid_bytes; i++)
			out[size - 1 - i] = side[i];
	}
	return 1;
}
