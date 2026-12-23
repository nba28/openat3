/*
 * openat3 — the contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * ATRAC3 algorithm 1 (132 kbps, 66 kbps mono): loudness, tonal components and
 * bit allocation of a 192-byte channel.
 */

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "atrac3_enc.h"

#define UNIT_BITS 1536

typedef struct {
	float *spec;              /* coded spectrum; tonal components come out */
	A3Unit *u;
	int N, Q;
	int budget;               /* bits for the subbands' scales and values */
	int total;                /* their bits now */
	int qP[256], qG[256];     /* group scales: plain and coded spectrum */
	float mean;               /* single precision on purpose */
	int SP[32], SG[32], KP[32], masked[32];
	double lev[32], tried[32];
	int sel[32], wanted[32], fixed[32], dz[32], bits[32];
} Alloc1;

static int width(int s)
{
	return atrac3_subband_tab[s + 1] - atrac3_subband_tab[s];
}

static float maxabs(const float *x, int n)
{
	float m = 0;

	for (int i = 0; i < n; i++)
		m = fmaxf(m, fabsf(x[i]));
	return m;
}

static int clampi(int v, int lo, int hi)
{
	return v < lo ? lo : v > hi ? hi : v;
}

static int group_scale(const float *spec, int g)
{
	return atrac3_scale_index(maxabs(spec + 4 * g, 4));
}

/* subband s at its selector and dead zone, scale SG_s; its bits. */
static int quantise(Alloc1 *a, int s)
{
	int sel = a->sel[s], L = atrac3_levels[sel], lo = atrac3_subband_tab[s], *m = a->u->mant + lo;
	float sf = atrac3_sf[a->SG[s]];
	float zero = a->dz[s] ? exp2f(a->dz[s] / 12.0f) / (2 * L + 1) : 0;

	for (int i = 0; i < width(s); i++) {
		float y = a->spec[lo + i] / sf;

		m[i] = fabsf(y) < zero ? 0 : clampi((int)floorf((L + 0.5f) * y + 0.5f), -L, L);
	}
	return 6 + atrac3_value_bits(sel, 0, m, width(s));
}

static void set(Alloc1 *a, int s, int sel, int dz)
{
	a->total -= a->bits[s];
	a->sel[s] = sel;
	a->dz[s] = dz;
	a->bits[s] = sel ? quantise(a, s) : 0;
	a->total += a->bits[s];
}

static int fits(const Alloc1 *a)
{
	return a->total <= a->budget;
}

/* A change kept only if the channel still fits. */
static int try_set(Alloc1 *a, int s, int sel, int dz)
{
	int old_sel = a->sel[s], old_dz = a->dz[s];

	set(a, s, sel, dz);
	if (fits(a))
		return 1;
	set(a, s, old_sel, old_dz);
	return 0;
}

/* --- tonal components --- */

/* A tonal group's flagged QMF bands and components per 64-line cell. */
typedef struct {
	int flagged[4], cells[16];
} Group;

/* Takes the 4 lines of group g as a component of tonal group tg; returns how
 * far the group's coded scale moved. */
static int take(Alloc1 *a, Group *grp, int g, int tg)
{
	A3Unit *u = a->u;
	A3Tone *t = &u->tone[u->ntones++];
	float *x = a->spec + 4 * g;
	int old = a->qG[g];

	memset(t, 0, sizeof(*t));
	t->pos = 4 * g;
	t->group = tg;
	t->sf = group_scale(a->spec, g);
	for (int j = 0; j < 4; j++) {
		t->m[j] = clampi((int)floorf(31.5f * x[j] / atrac3_sf[t->sf] + 0.5f), -31, 31);
		x[j] -= t->m[j] * (atrac3_sf[t->sf] * atrac3_inv_max_quant[7]);
	}
	grp->cells[g / 16]++;
	grp->flagged[g / 64] = 1;
	a->qG[g] = group_scale(a->spec, g);
	return a->qG[g] - old;
}

/* What a component of group g costs, or -1 when its cell is full. */
static int cost(const Alloc1 *a, const Group *grp, int g)
{
	if (grp->cells[g / 16] >= 7 || a->u->ntones >= 64)
		return -1;
	return 36 + (grp->flagged[g / 64] ? 0 : 12);
}

/* The adjacent QMF band on the side a group's position is nearer to, or -1
 * outside the four (ignored then). */
static int mirror_band(int g)
{
	int b = g / 64 + (g % 64 < 32 ? -1 : 1);

	return b >= 0 && b < 4 ? b : -1;
}

/* The gain points' bits in the coded bands. */
static int gain_bits(const A3Gain gain[4], int Q)
{
	int bits = 0;

	for (int b = 0; b < Q; b++)
		bits += 3 + 9 * gain[b].n;
	return bits;
}

/* How many component groups an isolated peak asks for. Looks over all 256
 * groups. */
static int isolated_peak(const Alloc1 *a)
{
	int lam = 0, rest = 0, pos, b, mb;

	for (int g = 1; g < 256; g++)
		if (a->qG[g] > a->qG[lam])
			lam = g;
	pos = lam % 64;
	b = lam / 64;
	mb = mirror_band(lam);
	for (int g = 0; g < 256; g++) {
		if ((g / 64 == b && abs(g % 64 - pos) <= 2) || (g / 64 == mb && abs(g % 64 - (63 - pos)) <= 2))
			continue;
		rest = a->qG[g] > rest ? a->qG[g] : rest;
	}
	if (rest >= (a->qG[lam] - 17 > 9 ? a->qG[lam] - 17 : 9))
		return 0;
	return a->qG[lam] >= 36 ? 2 : a->qG[lam] >= 21 ? 1 : 0;
}

/* Components around the plain spectrum's loudest group and its mirror image. */
static void peak_tonals(Alloc1 *a, int groups, const A3Gain gain[4])
{
	/* "Radius 1 if the channel had 1200 bits or fewer": a channel's bits are
	 * 1536 at both of algorithm 1's rates. */
	const int radius = UNIT_BITS <= 1200 ? 1 : 2;
	Group grp[2] = { { { 0 }, { 0 } } };
	int lP = 0, list[10], n = 0, stop = 0;

	for (int g = 1; g < 256; g++)
		if (a->qP[g] > a->qP[lP])
			lP = g;
	if (lP >= 160) {
		a->N = 32;
		a->Q = 4;
	} else if (lP >= 96) {
		a->N = 30;
		a->Q = 3;
	}
	a->budget = UNIT_BITS - 3 * a->N - 8 - gain_bits(gain, a->Q) - 13 - groups * (a->Q + 6);

	/* The groups within the radius of lP's group, then of its mirror image's,
	 * in that order. The windows are clipped to groups 0..255 only, not to
	 * their band; where they overlap at a band edge a group is taken twice, the
	 * second time from the first's residual, and both are written. Neither
	 * window reaches an uncoded band: lP's band and a coded mirror band have
	 * coded neighbours on the sides the windows run over. */
	for (int side = 0; side < 2; side++) {
		int b = side ? mirror_band(lP) : lP / 64, at = 64 * b + (side ? 63 - lP % 64 : lP % 64);

		if (b < 0 || b >= a->Q)
			continue;
		for (int g = at - radius; g <= at + radius; g++)
			if (g >= 0 && g < 256)
				list[n++] = g;
	}
	for (int tg = 0; tg < groups && !stop; tg++)
		for (int i = 0; i < n; i++) {
			int c = cost(a, &grp[tg], list[i]);

			if (c < 0)
				continue;
			if (c > a->budget) {   /* skipped; later groups take nothing */
				stop = 1;
				continue;
			}
			a->budget -= c;
			take(a, &grp[tg], list[i], tg);
		}
	a->u->ngroups = groups;
}

/* Up to two passes over the groups far above the mean. Returns the bits taken.
 * A pass with a candidate and room for its header writes its group, even one
 * that then takes no component. A band flag is checked and charged before its
 * component, and kept when the component does not fit. A full cell, or 64
 * components in all, skips a candidate before its band flag is looked at. */
static int more_tonals(Alloc1 *a)
{
	double thr = a->mean + 32;
	int ng = atrac3_subband_tab[a->N] / 4, header = a->Q + 6, before = a->budget, second = 1;

	for (int tg = 0; tg < 2 && (tg == 0 || second); tg++) {
		Group grp = { { 0 }, { 0 } };
		int any = 0;

		for (int g = 0; g < ng && !any; g++)
			any = a->qP[g] > thr;
		if (!any || header > a->budget)
			break;
		a->budget -= header;
		a->u->ngroups++;
		for (int g = 0; g < ng; g++) {
			if (!(a->qP[g] > thr) || cost(a, &grp, g) < 0)
				continue;
			if (!grp.flagged[g / 64]) {
				if (12 > a->budget) {   /* skipped; no second pass follows */
					second = 0;
					continue;
				}
				a->budget -= 12;
				grp.flagged[g / 64] = a->u->bandflag[tg][g / 64] = 1;
			}
			if (36 > a->budget) {
				second = 0;
				continue;
			}
			a->budget -= 36;
			a->qP[g] += take(a, &grp, g, tg);
		}
	}
	return before - a->budget;
}

/* --- selectors --- */

static double level_weight(int s)
{
	static const int top[7] = { 8, 12, 16, 18, 26, 28, 30 };
	int r = 0;

	while (r < 7 && s >= top[r])
		r++;
	return atrac3_t8_level_weight[r];
}

static double offset_damping(int s)
{
	return atrac3_t9_offset_damping[s == 0 ? 0 : s == 1 ? 1 : s < 8 ? 2 : s < 18 ? 3 : 4];
}

/* The selector rule at a level. */
static int rule(const Alloc1 *a, int s, double lev)
{
	return a->masked[s] ? 0 : clampi((int)floor(lev + 0.5), 1, 7);
}

/* The levels' gain span of a band: highest minus lowest, 4 included. */
static int span(const A3Gain *g)
{
	int lo = 4, hi = 4;

	for (int i = 0; i < g->n; i++) {
		lo = g->lev[i] < lo ? g->lev[i] : lo;
		hi = g->lev[i] > hi ? g->lev[i] : hi;
	}
	return hi - lo;
}

/* The order of a stable sort by key, largest first. */
static void sort_by_key(const int *key, int *order, int n)
{
	for (int i = 0; i < n; i++) {
		int j = i;

		for (; j > 0 && key[order[j - 1]] < key[i]; j--)
			order[j] = order[j - 1];
		order[j] = i;
	}
}

int atrac3_alloc1(A3Unit *u, float *spec, const float *pspec, const A3Gain gain[4],
                  const A3Gain gain_prev[4])
{
	Alloc1 a;
	int groups, more_bits = 0, swing = 0, peak, F, maxSP = 0, dist;
	int ceiling, key[32] = { 0 }, order[32], n;
	double ratio, off = 2, step = 4;

	memset(u, 0, sizeof(*u));
	memset(&a, 0, sizeof(a));
	a.spec = spec;
	a.u = u;
	a.N = 29;   /* 15,100 Hz */
	a.Q = 3;

	/* loudness */
	for (int g = 0; g < 256; g++) {
		a.qP[g] = group_scale(pspec, g);
		a.qG[g] = group_scale(spec, g);
	}
	groups = isolated_peak(&a);
	peak = groups > 0;   /* N > 25 always holds at N0 = 29 */
	if (peak)
		peak_tonals(&a, groups, gain);
	else
		a.budget = UNIT_BITS - 3 * a.N - 8 - gain_bits(gain, a.Q) - 13;
	n = atrac3_subband_tab[a.N] / 4;
	for (int g = 0; g < n; g++)
		a.mean += a.qP[g];
	a.mean /= n;
	/* Swing: gain points in either this frame or the previous one, in the coded
	 * bands; it agrees best with the reference (selectors 99.8% against 99.2%
	 * for this frame only and 99.7% for the previous frame only when this one
	 * has no points). */
	for (int b = 0; b < a.Q; b++)
		swing |= span(&gain[b]) > 2 || span(&gain_prev[b]) > 2;
	if (!peak)
		more_bits = more_tonals(&a);
	if (!u->ngroups)
		a.budget += 2;   /* no coding-mode field */

	/* selectors */
	for (int s = 0; s < a.N; s++) {
		for (int g = atrac3_subband_tab[s] / 4; g < atrac3_subband_tab[s + 1] / 4; g++) {
			a.SP[s] = a.qP[g] > a.SP[s] ? a.qP[g] : a.SP[s];
			a.SG[s] = a.qG[g] > a.SG[s] ? a.qG[g] : a.SG[s];
		}
		a.KP[s] = a.SP[s];
		if (s >= 1)
			maxSP = a.SP[s] > maxSP ? a.SP[s] : maxSP;
	}
	F = maxSP >= 30 ? 6 : maxSP / 6 > 1 ? maxSP / 6 : 1;
	dist = peak ? 60 : 30;
	for (int s = 0; s < a.N; s++) {
		a.masked[s] = a.SP[s] < F;
		for (int j = s - 8 > 0 ? s - 8 : 0; j < s; j++)
			a.masked[s] |= a.SP[j] - a.SP[s] > dist;
		a.lev[s] = (a.SP[s] - a.mean) * level_weight(s);
		if (swing)
			a.lev[s] += s < 8 ? 0.7 : s < 18 ? 0.5 : 0;
		else if (s >= 1 && s <= 3 && a.lev[s] < 3)
			a.lev[s] = 3;
		if (s == 0 && a.lev[0] < 6)
			a.lev[0] = 6;
	}
	/* Fixed subbands are skipped only by the first round of spare bits (4) and
	 * the first raising loop (6). */
	for (int s = 0; s < a.N; s++) {
		int sel = rule(&a, s, a.lev[s]);

		if (a.SG[s] < F) {
			a.fixed[s] = 1;
			sel = 0;
		} else if (!more_bits && (sel == 0 || a.SG[s] < a.mean))
			a.fixed[s] = 1;
		a.wanted[s] = sel;
		set(&a, s, sel, 0);
	}

	/* the dead-zone ceiling */
	ratio = (double)a.budget / (atrac3_subband_tab[a.N] + 256);
	ceiling = ratio > 1.15 ? 0 : ratio > 1.10 ? 3 : ratio > 1.05 ? 5 : ratio > 1.00 ? 7 :
	          ratio > 0.95 ? 9 : ratio > 0.90 ? 11 : 12;

	/* the offset search */
	for (int k = 1; k <= 15; k++) {
		for (int s = 0; s < a.N; s++) {
			int sel;

			a.tried[s] = a.lev[s] + (off < 0 ? off * offset_damping(s) : off);
			sel = a.wanted[s] ? rule(&a, s, a.tried[s]) : 0;
			if (sel != a.sel[s])
				set(&a, s, sel, 0);
		}
		if (a.total > a.budget)
			off -= step;
		else if (k >= 7)
			break;
		else if (a.total == a.budget)
			off -= step;
		else
			off += step;
		step = k <= 7 ? step / 2 : step * 1.5;
	}

	/* fitting. 1: dead zones first */
	for (int pass = 0; pass < 4 && !fits(&a); pass++)
		for (int s = a.N - 1; s >= 0 && !fits(&a); s--)
			if (a.sel[s] && a.dz[s] < ceiling)
				set(&a, s, a.sel[s], a.dz[s] + 1);
	/* 2: selectors down, the smallest key first */
	if (!fits(&a)) {
		for (int s = 0; s < a.N; s++)
			key[s] = peak ? 32 * (a.SP[s] + 1) - s : a.SP[s] - s / 2;
		sort_by_key(key, order, a.N);
		for (int i = a.N - 1; i >= 0 && !fits(&a); i--)
			while (a.sel[order[i]] && !fits(&a))
				set(&a, order[i], a.sel[order[i]] - 1, a.dz[order[i]]);
	}
	/* 3: the coded subbands */
	n = a.N;
	while (a.N > 1 && !a.sel[a.N - 1])
		a.N--;
	a.budget += 3 * (n - a.N);
	/* 4: spare bits, first round, by slack */
	{
		double slack[32], top = -1e30, bottom = 1e30;
		int picked[32] = { 0 }, list[32], m = 0;

		for (int s = 0; s < a.N; s++) {
			slack[s] = a.sel[s] ? a.tried[s] - a.sel[s] : -9.99;
			top = slack[s] > top ? slack[s] : top;
			bottom = slack[s] < bottom ? slack[s] : bottom;
		}
		for (int k = 1; k <= 10; k++)
			for (int s = a.N - 1; s >= 0; s--)
				if (!picked[s] && (k == 10 || slack[s] >= top - k * (top - bottom) / 10)) {
					picked[s] = 1;
					list[m++] = s;
				}
		for (int i = 0; i < m; i++) {
			int s = list[i];

			if (!a.fixed[s] && a.sel[s] > 0 && a.sel[s] < 7 &&
			    (a.sel[s] < a.wanted[s] || a.dz[s] > 0)) {
				int ok = a.sel[s] < a.wanted[s] ? try_set(&a, s, a.sel[s] + 1, a.dz[s])
				                                 : try_set(&a, s, a.sel[s], a.dz[s] - 1);
				if (!ok)
					continue;   /* reverted: the walk goes on */
			}
			if (a.budget - a.total < 8)
				break;
		}
	}
	/* 5: dead zones off where they fit */
	for (int s = 0; s < a.N; s++)
		if (a.sel[s] && a.dz[s])
			try_set(&a, s, a.sel[s], 0);
	/* 6: selectors up while at least 2 bits are left, only subbands that have
	 * one. The first loop, toward wanted, skips and makes fixed subbands; the
	 * other two raise them too. */
	for (int pass = 0; pass < 7 && a.budget - a.total >= 2; pass++)
		for (int s = 0; s < a.N && a.budget - a.total >= 2; s++)
			if (!a.fixed[s] && a.sel[s] && a.sel[s] < a.wanted[s] && !try_set(&a, s, a.sel[s] + 1, a.dz[s]))
				a.fixed[s] = 1;
	for (int s = 0; s < a.N; s++)
		key[s] = 32 * (a.KP[s] + 1) - s;
	sort_by_key(key, order, a.N);
	for (int p = 0; p < 4 && a.budget - a.total >= 2; p++)
		for (int i = 0; i < a.N && a.budget - a.total >= 2; i++) {
			int s = order[i];

			if (a.sel[s] && a.sel[s] < p + 3)
				try_set(&a, s, a.sel[s] + 1, a.dz[s]);
		}
	for (int pass = 0; pass < 7 && a.budget - a.total >= 2; pass++)
		for (int s = 0; s < a.N && a.budget - a.total >= 2; s++)
			if (a.sel[s] && a.sel[s] < 7)
				try_set(&a, s, a.sel[s] + 1, a.dz[s]);

	/* the unit; 7: a scale one lower where the values overshoot */
	u->bands = a.Q;
	memcpy(u->gain, gain, a.Q * sizeof(A3Gain));
	u->tonal_clc = 1;
	for (int g = 0; g < u->ngroups; g++) {
		u->gsel[g] = 7;
		u->gvals[g] = 4;
	}
	u->nsub = a.N;
	for (int s = 0; s < a.N; s++)
		if (a.sel[s]) {
			int L = atrac3_levels[a.sel[s]], lo = atrac3_subband_tab[s];
			double eq = 0, ey = 0;

			for (int i = 0; i < width(s); i++) {
				double v = u->mant[lo + i] / (L + 0.5), y = spec[lo + i] / atrac3_sf[a.SG[s]];

				eq += v * v;
				ey += y * y;
			}
			u->sel[s] = a.sel[s];
			u->sf[s] = eq > 1.25 * ey && a.SG[s] > 0 ? a.SG[s] - 1 : a.SG[s];
		}
	return UNIT_BITS - (a.budget - a.total);
}
