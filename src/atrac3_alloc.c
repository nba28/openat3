/*
 * openat3 — the contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * ATRAC3 algorithm 0: bit allocation and tonal components, and the quantiser
 * and value codes both algorithms share.
 */

#include <math.h>
#include <string.h>

#include "atrac3_enc.h"
#include "once.h"

float atrac3_sf[64];
const int atrac3_levels[8] = { 0, 1, 2, 3, 4, 7, 15, 31 };
static int pair_symbol[3][3];   /* selector 1: (a, b) -> mantissa_vlc_tab index */
static int zero_bits[8];        /* code length of a 0 value (selector 1: a 0 pair) */

static void build_tables(void)
{
	atrac3_init_tables();
	for (int i = 0; i < 64; i++)
		atrac3_sf[i] = (float)pow(2.0, (i - 15) / 3.0);
	for (int s = 0; s < 9; s++)
		pair_symbol[atrac3_mantissa_vlc_tab[2 * s] + 1][atrac3_mantissa_vlc_tab[2 * s + 1] + 1] = s;
	for (int sel = 1; sel < 8; sel++)
		zero_bits[sel] = huff_len(&atrac3_huff[sel - 1], 31);
}

void atrac3_enc_init_tables(void)
{
	RUN_ONCE(build_tables);
}

/* the smallest i with sf(i) over max; 63 at most. */
int atrac3_scale_index(float max)
{
	int i;

	if (!(max >= atrac3_sf[0]))
		return 0;
	i = (int)floor(3 * log2(max)) + 16;
	i = i < 1 ? 1 : i > 63 ? 63 : i;
	while (i > 0 && atrac3_sf[i - 1] > max)
		i--;
	while (i < 63 && atrac3_sf[i] <= max)
		i++;
	return i;
}

static int clampi(int v, int lo, int hi)
{
	return v < lo ? lo : v > hi ? hi : v;
}

static int floor_div(int a, int b)   /* b > 0 */
{
	return a >= 0 ? a / b : -((-a + b - 1) / b);
}

/* algorithm 0: to nearest, ties to even; clamped to the selector's range. */
int atrac3_quant0(float x, int sel, int sf)
{
	int L = atrac3_levels[sel];

	return clampi((int)nearbyintf(x * (L + 0.5f) / atrac3_sf[sf]), -L, L);
}

static float dequant(int m, int sel, int sf)
{
	return m * (atrac3_sf[sf] * atrac3_inv_max_quant[sel]);
}

int atrac3_value_bits(int sel, int clc, const int *m, int n)
{
	int bits = 0;

	if (clc)
		return sel == 1 ? n / 2 * 4 : n * atrac3_clc_length_tab[sel];
	for (int i = 0; i < n; i++)
		if (sel == 1) {
			bits += huff_len(&atrac3_huff[0], pair_symbol[m[i] + 1][m[i + 1] + 1] + 31);
			i++;
		} else
			bits += huff_len(&atrac3_huff[sel - 1], m[i] + 31);
	return bits;
}

void atrac3_put_values(BitWriter *bw, int sel, int clc, const int *m, int n)
{
	for (int i = 0; i < n; i++) {
		if (sel == 1) {
			if (clc)   /* mantissa_clc_tab is { 0, 1, -2, -1 } */
				bw_put(bw, (m[i] & 3) << 2 | (m[i + 1] & 3), 4);
			else
				huff_put(bw, &atrac3_huff[0], pair_symbol[m[i] + 1][m[i + 1] + 1] + 31);
			i++;
		} else if (clc)
			bw_put(bw, (uint32_t)m[i], atrac3_clc_length_tab[sel]);
		else
			huff_put(bw, &atrac3_huff[sel - 1], m[i] + 31);
	}
}

/* --- allocation state --- */

typedef struct {
	float *spec;
	const A3AllocIn *in;
	A3Unit *u;
	int B, N, Q, h, beta;
	int lambda, T;            /* loud groups among the coded subbands; sum of scales */
	int q[256];               /* group scale indexes */
	int S[32], sum[32], A[32], sel[32];
	int affected[32], lines[32];
} Alloc;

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

/* Recomputes subband s's group scales; returns their largest, *sum their sum. */
static int group_scales(Alloc *a, int s, int *sum)
{
	int m = 0;

	*sum = 0;
	for (int g = atrac3_subband_tab[s] / 4; g < atrac3_subband_tab[s + 1] / 4; g++) {
		a->q[g] = atrac3_scale_index(maxabs(a->spec + 4 * g, 4));
		*sum += a->q[g];
		m = a->q[g] > m ? a->q[g] : m;
	}
	return m;
}

/* estimated bits, in tenths, of subband s at selector sel. */
static int estimate(const Alloc *a, int s, int sel)
{
	int quiet = 0;

	for (int g = atrac3_subband_tab[s] / 4; g < atrac3_subband_tab[s + 1] / 4; g++)
		quiet += a->q[g] < a->S[s] - atrac3_t4_quiet_margin[sel];
	return atrac3_t2_line_cost[sel] * width(s) + 60 - atrac3_t3_quiet_rebate[sel] * quiet;
}

/* Exact bits of subband s at a selector and scale (its scale index field
 * included); *nonzero tells whether any value is not 0. */
static int subband_bits(const Alloc *a, int s, int sel, int sf, int *nonzero)
{
	int m[128], w = width(s), any = 0;

	for (int i = 0; i < w; i++)
		any |= m[i] = atrac3_quant0(a->spec[atrac3_subband_tab[s] + i], sel, sf);
	if (nonzero)
		*nonzero = any != 0;
	return 6 + atrac3_value_bits(sel, 0, m, w);
}

/* The bits of subband s when all its values are 0. */
static int zero_cost(int s, int sel)
{
	return 6 + (sel == 1 ? width(s) / 2 : width(s)) * zero_bits[sel];
}

/* --- tonal components (9) --- */

static void tone_take(float *spec, const A3Tone *t, int sel, int sign)
{
	for (int i = 0; i < 4 && t->pos + i < 1024; i++)
		spec[t->pos + i] -= sign * dequant(t->m[i], sel, t->sf);
}

static int tone_zero(const A3Tone *t)
{
	return !(t->m[0] | t->m[1] | t->m[2] | t->m[3]);
}

/* the scale with the smallest worst error, then exact halvings. */
static void tone_quantise(const float *spec, A3Tone *t, int sel)
{
	int i0, best = -1;
	float best_err = 0;

	i0 = t->i0 = atrac3_scale_index(maxabs(spec + t->pos, 4));
	for (int i = i0 + 2 < 63 ? i0 + 2 : 63; i >= i0; i--) {
		float worst = 0;

		/* the error in spectral units: a line quantised to 0 errs by |x|
		 * at every scale, so such ties are exact */
		for (int j = 0; j < 4; j++) {
			float x = spec[t->pos + j];

			worst = fmaxf(worst, fabsf(x - dequant(atrac3_quant0(x, sel, i), sel, i)));
		}
		if (best < 0 || worst < best_err) {   /* ties keep the higher index */
			best = i;
			best_err = worst;
		}
	}
	t->sf = best;
	for (int j = 0; j < 4; j++)
		t->m[j] = atrac3_quant0(spec[t->pos + j], sel, best);
	while (!tone_zero(t) && t->sf < 61 &&
	       !((t->m[0] | t->m[1] | t->m[2] | t->m[3]) & 1)) {
		t->sf += 3;
		for (int j = 0; j < 4; j++)
			t->m[j] /= 2;
	}
}

/* split components into pairs where that is cheaper, then code fewer values a
 * component. Returns the values a component; *est_vlc and *est_clc get the
 * estimates the code choice compares. */
static int shorten(A3Unit *u, int cells[16], const int used[4], int *est_vlc, int *est_clc)
{
	int n = u->ntones, M = 0, vlc = 0, clc = 24 * n, zv = zero_bits[3], zc = 3, V = 4;
	int split_vlc, split_clc, do_shorten;

	for (int i = 0; i < n; i++) {
		M += u->tone[i].m[3] == 0;
		vlc += 12 + atrac3_value_bits(3, 0, u->tone[i].m, 4);
	}
	split_vlc = vlc + zv * (2 * n - 3 * M) + 12 * (n - M);
	split_clc = clc + zc * (2 * n - 3 * M) + 12 * (n - M);
	do_shorten = M == n;
	if (M < n && (vlc < clc ? vlc : clc) > (split_vlc < split_clc ? split_vlc : split_clc)) {
		A3Tone t[64];
		int k = 0, c[16], ok = 1;

		memcpy(c, cells, sizeof(c));
		for (int i = 0; i < n && ok; i++) {
			A3Tone hi = u->tone[i];

			t[k] = u->tone[i];
			if (t[k++].m[3] == 0)
				continue;
			t[k - 1].m[2] = t[k - 1].m[3] = 0;
			hi.pos += 2;
			hi.m[0] = hi.m[2];
			hi.m[1] = hi.m[3];
			hi.m[2] = hi.m[3] = 0;
			ok = c[hi.pos >> 6] < 7 && used[hi.pos >> 8] && k < 64 && hi.pos <= 1021;
			if (ok) {
				c[hi.pos >> 6]++;
				t[k++] = hi;
			}
		}
		if (ok) {
			memcpy(u->tone, t, k * sizeof(A3Tone));
			memcpy(cells, c, sizeof(c));
			u->ntones = n = k;
			vlc = zv * n + split_vlc;
			clc = zc * n + split_clc;
			do_shorten = 1;
		}
	}
	if (do_shorten) {
		for (; V > 1; V--) {   /* can every component fit in V - 1 values? */
			int fits = 1;

			for (int i = 0; i < n && fits; i++) {
				const A3Tone *t = &u->tone[i];
				int last = 3, lead = 0, slide;

				while (last >= 0 && !t->m[last])
					last--;
				while (lead < 4 && !t->m[lead])
					lead++;
				slide = last - (V - 2);
				fits = slide <= 0 || (slide <= lead && (t->pos + slide) >> 6 == t->pos >> 6);
			}
			if (!fits)
				break;
		}
		for (int i = 0; i < n; i++) {   /* slide over zero first values where needed */
			A3Tone *t = &u->tone[i];
			int last = 3;

			while (last >= 0 && !t->m[last])
				last--;
			for (int k = last - (V - 1); k > 0; k--) {
				t->pos++;
				memmove(t->m, t->m + 1, 3 * sizeof(int));
				t->m[3] = 0;
			}
		}
		vlc -= zv * (4 - V) * n;
		clc -= zc * (4 - V) * n;
	}
	*est_vlc = vlc;
	*est_clc = clc;
	return V;
}

/* extraction, one group of selector 3. Returns its bits. */
static int extract(Alloc *a)
{
	A3Unit *u = a->u;
	float *spec = a->spec, saved[1024];
	int header = 8, used[4] = { 0 }, cells[16] = { 0 }, n = 0, bits, vlc, clc;

	memcpy(saved, spec, sizeof(saved));
	for (int s = a->beta < 1100 ? 8 : 0; s < a->N; s++) {
		int lo = atrac3_subband_tab[s], hi = atrac3_subband_tab[s + 1], w = hi - lo;
		int search = lo, cand[32], nc = 0, wclass, col;
		float thr;

		if (n == 64 || n > 64 - w / 16 || 24 * n + header > a->beta - 600)
			break;
		if (!a->sel[s])
			continue;
		wclass = w <= 16 ? 0 : w == 32 ? 1 : w == 64 ? 2 : 3;
		col = a->A[s] < 1280 ? 0 : a->sel[s];
		thr = atrac3_sf[clampi(a->S[s] - atrac3_t5_tonal_margin[wclass][col], 0, 63)];
		if (n && u->tone[n - 1].pos + 4 > lo) {   /* the previous component reaches in */
			int k = u->tone[n - 1].pos + 4 - lo;

			k = k < w ? k : w;
			a->lines[s] += k;
			a->affected[s] = 1;
			search = lo + k;
		}
		for (int j = search; j < hi; j++)
			if (fabsf(spec[j]) >= thr) {
				cand[nc++] = j;
				j += 3;
			}
		if (nc > (w + 8) / 16)
			continue;   /* noise-like */
		if (nc)
			a->affected[s] = 1;
		for (int i = 0; i < nc && n < 64; i++) {
			A3Tone t = { 0 };
			int slide = 0;

			t.pos = cand[i] < 1020 ? cand[i] : 1020;
			if (n && t.pos == u->tone[n - 1].pos + 4)
				while (slide < 3 && fabsf(spec[t.pos + 3]) <= fabsf(spec[t.pos - 1])) {
					t.pos--;
					slide++;
				}
			if (cells[t.pos >> 6] >= 7)
				continue;
			tone_quantise(spec, &t, 3);
			if (tone_zero(&t))
				continue;   /* fault F2: never code an all-zero component */
			tone_take(spec, &t, 3, 1);
			if (!t.m[0]) {   /* move up to its first value: the same lines' values */
				int k = 1;

				while (!t.m[k])
					k++;
				t.pos += k;
				memmove(t.m, t.m + k, (4 - k) * sizeof(int));
				memset(t.m + 4 - k, 0, k * sizeof(int));
				if (t.pos >= hi) {
					tone_take(spec, &t, 3, -1);
					break;
				}
				if (cells[t.pos >> 6] >= 7) {
					tone_take(spec, &t, 3, -1);
					continue;
				}
			}
			a->lines[s] += 4 - slide;
			if (!used[t.pos >> 8]++)
				header += 12;
			cells[t.pos >> 6]++;
			u->tone[n++] = t;
		}
	}
	/* A lone component low down (or short of bits) is put back. The marked
	 * subbands stay tonal-affected with their counted lines, as when no
	 * component survived. */
	if (n == 1 && (u->tone[0].pos < 128 || a->beta < 1100))
		n = 0;
	if (!n) {
		memcpy(spec, saved, sizeof(saved));
		return 0;
	}
	header += a->Q;   /* band flags */
	u->ntones = n;
	u->ngroups = 1;
	u->gsel[0] = 3;
	u->gvals[0] = shorten(u, cells, used, &vlc, &clc);
	u->tonal_clc = vlc > clc;   /* the code choice: the cheaper of the two */
	bits = header;
	for (int i = 0; i < u->ntones; i++)
		bits += 12 + atrac3_value_bits(3, u->tonal_clc, u->tone[i].m, u->gvals[0]);
	return bits;
}

/* the sweep, two groups of selectors 5 and 7, constant length codes. Returns
 * their bits. */
static int sweep(Alloc *a)
{
	static const int gsel[2] = { 5, 7 };
	A3Unit *u = a->u;
	float *spec = a->spec;
	int bits = 22, n = 0, cells[2][16] = { { 0 } }, used[2][4] = { { 0 } }, added;
	int top = atrac3_subband_tab[a->N] - 1;

	do {
		added = 0;
		for (int j = 0; j <= top && n < 64 && bits <= a->beta - 200; j++) {
			A3Tone t = { 0 };
			int g, cell;

			if (fabsf(spec[j]) < 2.0f)
				continue;
			t.pos = j < 1020 ? j : 1020;
			j += 3;
			g = atrac3_scale_index(maxabs(spec + t.pos, 4)) > 30;
			cell = t.pos >> 6;
			if (cells[g][cell] == 7 && cells[!g][cell] < 7)
				g = !g;
			t.group = g;
			if (cells[g][cell] == 7) {
				/* Fault F4 fixed: the new component takes the weakest one's
				 * place; bits unchanged. The weakest has the lowest coded
				 * scale index among those under the new lines' scale index,
				 * the first on ties. */
				int weak = -1;

				t.i0 = atrac3_scale_index(maxabs(spec + t.pos, 4));
				for (int k = 0; k < n; k++)
					if (u->tone[k].group == g && u->tone[k].pos >> 6 == cell &&
					    u->tone[k].sf < t.i0 && (weak < 0 || u->tone[k].sf < u->tone[weak].sf))
						weak = k;
				if (weak < 0)
					continue;
				tone_take(spec, &u->tone[weak], gsel[g], -1);
				tone_quantise(spec, &t, gsel[g]);
				tone_take(spec, &t, gsel[g], 1);
				u->tone[weak] = t;
				continue;
			}
			tone_quantise(spec, &t, gsel[g]);
			if (tone_zero(&t))
				continue;
			tone_take(spec, &t, gsel[g], 1);
			bits += g ? 36 : 28;
			if (!used[g][t.pos >> 8]++)
				bits += 12;
			cells[g][cell]++;
			u->tone[n++] = t;
			added++;
		}
	} while (added && n < 64 && bits <= a->beta - 200);
	/* the two groups are written even when they hold no component */
	u->ntones = n;
	u->ngroups = 2;
	u->tonal_clc = 1;
	for (int g = 0; g < 2; g++) {
		u->gsel[g] = gsel[g];
		u->gvals[g] = 4;
	}
	return bits;
}

/* --- allocation (8) --- */

static int tonal_in_band(const A3Unit *u, int b)
{
	for (int i = 0; i < u->ntones; i++)
		if (u->tone[i].pos >> 8 == b)
			return 1;
	return 0;
}

/* one QMF band, no gain points, no tonal components, one empty subband. */
static void minimum_unit(A3Unit *u)
{
	memset(u, 0, sizeof(*u));
	u->bands = 1;
	u->nsub = 1;
}

/* loudness survey */
static void survey(Alloc *a)
{
	const A3AllocIn *in = a->in;
	int mx = 0, lambda = 0, lam[32], T = 0, gp = 0;

	a->N = in->nsub0;
	for (int s = 0; s < 32; s++) {
		int lo = atrac3_subband_tab[s] / 4, hi = atrac3_subband_tab[s + 1] / 4, sum = 0, m = 0;

		for (int g = lo; g < hi; g++) {
			a->q[g] = atrac3_scale_index(maxabs(a->spec + 4 * g, 4));
			sum += a->q[g];
			m = a->q[g] > m ? a->q[g] : m;
			lambda += a->q[g] > 7;
		}
		lam[s] = lambda;
		if (m > mx) {
			mx = m;
			if (!in->side && (s >= 12 && s <= 17 ? lambda * 16 < a->B : lambda * 8 < a->B)) {
				int to = s <= 26 ? 28 : s + 2 < 32 ? s + 2 : 32;
				a->N = a->N > to ? a->N : to;
			}
		} else if (sum < atrac3_t1_quiet[s] || m < 3)
			sum = m = 0;
		a->S[s] = m;
		a->sum[s] = sum;
		T += sum;
	}
	a->lambda = lam[a->N - 1];
	a->T = T;
	a->h = a->B < 6 * a->lambda ? 11 : 10;
	a->Q = (atrac3_subband_tab[a->N] + 255) / 256;
	for (int b = 0; b < a->Q; b++)
		gp += in->gain[b].n;
	a->beta = a->B - 3 * a->N - 3 * a->Q - 9 * gp;
}

/* the normal case */
static void normal(Alloc *a)
{
	int T = a->T;

	for (int s = 0; s < 32; s++) {
		if (a->S[s] >= 3) {
			a->A[s] = 256 * a->S[s] - T;
			a->sel[s] = clampi(floor_div(a->A[s], 1 << a->h), 1, 7);
		} else {
			a->A[s] = a->S[s];
			a->sel[s] = 0;
		}
	}
	if (!a->in->side)
		a->beta -= extract(a);
	for (int s = 0; s < a->N; s++) {
		int w = width(s);

		if (a->affected[s]) {
			int sum, S = group_scales(a, s, &sum);

			if (!a->lines[s])
				a->A[s] += 256;
			else {
				int r = (a->lines[s] - 1) / 2;
				int cut = -atrac3_t6_tonal_cut[r < 4 ? r : 4] * (a->S[s] - S);

				if (a->B < 1100)
					cut *= 2;
				else if (w <= 16 && a->A[s] > 6144)
					cut = 2 * cut < a->A[s] - 1024 ? 2 * cut : a->A[s] - 1024;
				if (s >= 2)
					a->A[s - 1] -= floor_div(cut, 8);
				if (s <= 30)
					a->A[s + 1] -= floor_div(cut, 4);
				a->A[s] -= cut;
			}
			a->S[s] = S;
			a->sel[s] = S > 7 && sum > atrac3_t1_quiet[s] && (a->A[s] >= 1024 || a->B > 1800)
			          ? clampi(floor_div(a->A[s], 1 << a->h), 1, 7) : 0;
		} else if (a->h == 10) {
			if (w * a->S[s] > 8 * a->sum[s])
				a->A[s] += 256;
		} else if (a->S[s] < 62) {
			a->S[s] += w * a->S[s] < 5 * a->sum[s] ? 2 : 1;
			a->S[s] = a->S[s] < 62 ? a->S[s] : 62;
		}
	}
}

/* plenty of bits */
static void plenty(Alloc *a)
{
	a->beta -= sweep(a);
	for (int s = 0; s < 32; s++) {
		int sum;

		if (s < a->N)
			a->S[s] = group_scales(a, s, &sum);
		a->sel[s] = a->S[s] > 0;
		a->A[s] = 341 * a->S[s];
	}
}

void atrac3_alloc0(A3Unit *u, float *spec, const A3AllocIn *in)
{
	Alloc a;
	int W = 0, W7 = 0, E = 0, delta = 0, R, Rs[32] = { 0 }, U = 0, spare, used = 0;
	int bits[32] = { 0 }, prio[32] = { 0 }, taken[32] = { 0 };

	memset(u, 0, sizeof(*u));
	if (in->budget < 40) {
		minimum_unit(u);
		return;
	}
	memset(&a, 0, sizeof(a));
	a.spec = spec;
	a.in = in;
	a.u = u;
	a.B = in->budget;
	survey(&a);
	if (a.beta > 32 * a.lambda)
		plenty(&a);
	else
		normal(&a);

	/* drop isolated subbands */
	for (int s = 0; s < a.N; s++) {
		if (!a.sel[s])
			continue;
		if ((s >= 2 && a.A[s] < a.A[s - 1] - 3840) || (s < a.N - 1 && a.A[s] < a.A[s + 1] - 5120)) {
			a.sel[s] = 0;
			continue;
		}
		W += width(s);
		W7 += a.sel[s] == 7 ? width(s) : 0;
		E += estimate(&a, s, a.sel[s]);
	}
	/* trim the top (one subband always stays, the format's minimum) */
	while (a.N > 1 && !a.sel[a.N - 1]) {
		a.N--;
		a.beta += 3;
	}
	/* trim QMF bands without gain points or tonal components */
	if (in->trim_bands)
		while (a.Q > 1 && !in->gain[a.Q - 1].n && !tonal_in_band(u, a.Q - 1)) {
			a.Q--;
			a.beta += 3 + u->ngroups;
		}
	/* the global shift */
	{
		int Wp = 10 * a.beta > E ? W - W7 : W;

		if (Wp) {
			int room = (a.beta < 600 ? 10 * a.beta : 9 * a.beta) - E;

			delta = 1024 * room / (10 * Wp);
			if (room < 0 && a.h == 10) {   /* protect the low subbands */
				delta += floor_div(delta, 8);
				a.A[0] -= delta;
				a.A[1] -= floor_div(188 * delta, 256);
				for (int s = 2; s < 8; s++)
					a.A[s] -= floor_div(97 * delta, 256);
				for (int s = 8; s < 18; s++)
					a.A[s] -= floor_div(74 * delta, 256);
				for (int s = 0; s < a.N; s++) {
					if (s <= 17 && a.A[s] + delta < 0 && a.S[s] < 63)
						a.S[s]++;
					else if (s >= 18 && a.A[s] + delta < 1024) {
						int up = (1024 - a.A[s] - delta + 1023) / 1024;
						a.S[s] = a.S[s] + up < 63 ? a.S[s] + up : 63;
					}
				}
			}
		}
		/* else delta = 0; with no subband left (beta <= 0) that is
		 * fault F1's fix: nothing is coded */
	}
	/* final selectors, top down */
	R = 10 * a.beta;
	for (int s = a.N - 1; s >= 0; s--)
		if (a.sel[s]) {
			a.sel[s] = clampi(floor_div(a.A[s] + delta, 1 << a.h), 1, 7);
			R -= estimate(&a, s, a.sel[s]);
			Rs[s] = R;
		}

	/* exact bits */
	for (int s = 0; s < a.N; s++) {
		int slack, nonzero;

		if (!a.sel[s])
			continue;
		if (width(s) > 2 * (a.beta - U) - 16) {
			a.sel[s] = 0;
			continue;
		}
		slack = Rs[s] - 10 * U;
		if (a.sel[s] < 7 && slack > 4000)
			a.sel[s]++;
		else if (s != 0 && slack < 300) {
			if (a.sel[s] > 1)
				a.sel[s]--;
			else if (a.S[s] < 63)
				a.S[s]++;
		}
		bits[s] = subband_bits(&a, s, a.sel[s], a.S[s], &nonzero);
		if (!nonzero) {
			a.sel[s] = 0;
			continue;
		}
		U += bits[s];
		prio[s] = a.S[s];
	}
	while (a.N > 1 && !a.sel[a.N - 1]) {
		a.N--;
		a.beta += 3;
	}
	spare = a.beta - U;
	if (!in->side && (in->gain[0].n || in->band0_gain_prev))
		for (int s = 0; s < 5 && s < a.N; s++)
			if (a.sel[s])
				prio[s] = 64;

	/* greedy fit, highest priority first */
	for (;;) {
		int s = -1, b;

		for (int k = 0; k < a.N; k++)
			if (a.sel[k] && !taken[k] && (s < 0 || prio[k] > prio[s]))
				s = k;
		if (s < 0)
			break;
		taken[s] = 1;
		b = bits[s];
		if (used + b > a.beta) {
			while (a.N - 1 > s && !taken[a.N - 1]) {
				a.sel[--a.N] = 0;
				a.beta += 3;
			}
			while (used + b > a.beta && a.S[s] < 63 && b > zero_cost(s, a.sel[s]))
				b = subband_bits(&a, s, a.sel[s], ++a.S[s], NULL);
		} else if (a.sel[s] < 7 && zero_cost(s, a.sel[s] + 1) < a.beta - used - 7) {
			/* + 2 only when selector + 1 is under 7 */
			int to = spare > 4 * width(s) && a.sel[s] + 2 <= 7 ? a.sel[s] + 2 : a.sel[s] + 1;
			int nb = subband_bits(&a, s, to, a.S[s], NULL);

			if (nb - b <= (spare > 0 ? spare : 0)) {   /* spare pays only when kept */
				spare -= nb - b;
				a.sel[s] = to;
				b = nb;
			}
		}
		used += b;
		if (used > a.beta) {
			used -= b;
			a.sel[s] = 0;
			spare += b;
		}
	}

	/* the unit */
	u->bands = a.Q;
	memcpy(u->gain, in->gain, a.Q * sizeof(A3Gain));
	u->nsub = 1;
	for (int s = 0; s < a.N; s++)
		if (a.sel[s]) {
			int w = width(s), lo = atrac3_subband_tab[s];

			u->nsub = s + 1;
			u->sel[s] = a.sel[s];
			u->sf[s] = a.S[s];
			for (int i = 0; i < w; i++)
				u->mant[lo + i] = atrac3_quant0(spec[lo + i], a.sel[s], a.S[s]);
		}
}
