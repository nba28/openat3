/*
 * openat3 — the contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * ATRAC3plus bit allocation: from the analysis' spectra to a block's word
 * lengths, scale factors, code tables, quantised lines and power levels, fitted
 * to the block's bits.
 */

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "atrac3plus_code.h"
#include "atrac3plus_tuning.h"

#define MAX_BLOCKS 5
#define NO_BITS (1 << 24)     /* a table that cannot code the unit */

static const int max_q[8] = { 0, 1, 2, 3, 5, 7, 15, 31 };

typedef struct {
	int sY[32];
	float crest[32];
} History;


typedef struct {
	float x[2048], y[2048];   /* X and Y, adjusted */
	float xn[2048];           /* normalised lines, as quantised */
	int s[32];                /* the quantiser's scale index */
	float r[32];              /* normalised peak */
	int sY[32];
	float c[32], C[32], cbar;
	int M[32], Wmax[32], wlow, omega;
	float E[32];
	int lam[32];
	int cost[32][16];         /* spectrum bits by [set * 8 + table] */
	int allowed[32];
} Chan;

typedef struct {
	const A3pBlockAnalysis *in;
	History *hist;
	A3pBlockCode code;
	Chan c[2];
	int nch, stereo, joint, lfe, k, U, nsb, I, r48, phi, psi, set;
	int sD[32], marked[32];
	float S;
	int fixed;                /* bits of the sections the fit leaves alone */
	int wl_bits, ct_bits;
	int wl_ch[2];             /* wl_bits by channel, once the fit has priced them */
	int sets_chosen;          /* levels raised: each channel's table set */
	int tables_fixed;
	int sigma, spec;          /* the estimate: side and spectrum bits */
	int order[64], norder, pair[32], npair;
} Block;

struct A3pCoder {
	History h[MAX_BLOCKS][2];
	Block blk[MAX_BLOCKS];   /* the frame at hand */
};

static float sf(int s)
{
	return atrac3p_sf_tab[s];
}

static int unit_lines(int u)
{
	return atrac3p_qu_to_spec_pos[u + 1] - atrac3p_qu_to_spec_pos[u];
}

static int sb_of(int u)
{
	return atrac3p_qu_to_subband[u];
}

/* 48 kHz: units 18..30 take the next unit's tuning values. */
static int tune_unit(const Block *b, int u)
{
	return b->r48 && u >= 18 && u <= 30 ? u + 1 : u;
}

/* x + 0.5 truncated toward zero */
static int round_half(double x)
{
	return (int)(x + 0.5);
}

/* --- spectrum pricing --- */

static int ntables(const Block *b)
{
	return b->code.full_table ? 8 : 4;
}

static int table_index(const Block *b, int set, int t, int w)
{
	if (!b->code.full_table)
		t = atrac3p_ct_restricted_to_full[set][w - 1][t];
	return (set * 8 + t) * 7 + w - 1;
}

/* A unit's bits in every table of a set. */
static void price_set(Block *b, int ch, int u, int set)
{
	int w = b->code.ch[ch].wl[u];
	A3pUnitValues v;

	a3p_unit_values(&v, b->code.ch[ch].q + atrac3p_qu_to_spec_pos[u], unit_lines(u));
	for (int t = 0; t < ntables(b); t++) {
		int bits = a3p_unit_spectrum_bits(&v, table_index(b, set, t, w));

		b->c[ch].cost[u][set * 8 + t] = bits < 0 ? NO_BITS : bits;
	}
}

/* The table set whose prices are read: set 0 until choose_sets, which prices
 * set 1 as well; then the channel's own. */
static int set_of(const Block *b, int ch)
{
	return b->sets_chosen ? b->code.ch[ch].table_set : 0;
}

/* Quantises a unit and prices it in every table of that set. */
static void price_unit(Block *b, int ch, int u)
{
	Chan *c = &b->c[ch];
	int w = b->code.ch[ch].wl[u], first = atrac3p_qu_to_spec_pos[u], n = unit_lines(u);
	int *q = b->code.ch[ch].q + first;

	for (int t = 0; t < 16; t++)
		c->cost[u][t] = 0;
	if (!w) {
		memset(q, 0, n * sizeof(int));
		return;
	}
	{
		float m = atrac3p_mant_tab[w], z = c->r[u] * m * exp2f(c->lam[u] / 10.0f) / 2;

		for (int i = 0; i < n; i++) {
			float x = c->xn[first + i];
			int v = fabsf(x) < z ? 0 : (int)rintf(x / m);

			q[i] = v > max_q[w] ? max_q[w] : v < -max_q[w] ? -max_q[w] : v;
		}
	}
	price_set(b, ch, u, set_of(b, ch));
}

/* The cheapest table of a set for a unit (the first on a tie). */
static int best_table(const Block *b, int ch, int u, int set)
{
	int best = 0;

	for (int t = 1; t < ntables(b); t++)
		if (b->c[ch].cost[u][set * 8 + t] < b->c[ch].cost[u][set * 8 + best])
			best = t;
	return best;
}

static int unit_bits(const Block *b, int ch, int u)
{
	int set = set_of(b, ch);

	if (!b->code.ch[ch].wl[u])
		return 0;
	return b->c[ch].cost[u][set * 8 + (b->tables_fixed ? b->code.ch[ch].ct[u] : best_table(b, ch, u, set))];
}

static int spectrum_bits(const Block *b, int ch)
{
	int sum = 0;

	for (int u = 0; u < b->code.nq; u++)
		sum += unit_bits(b, ch, u);
	return sum;
}

static int total(const Block *b)
{
	int t = b->fixed + b->wl_bits + b->ct_bits;

	for (int ch = 0; ch < b->nch; ch++)
		t += spectrum_bits(b, ch);
	return t;
}

/* Prices the word lengths after a change in channel from: channel 1's coding
 * leans on channel 0's word lengths, channel 0's only on its own. */
static void price_wordlens(Block *b, int from)
{
	for (int ch = from; ch < b->nch; ch++) {
		BitWriter cnt = a3p_counter();

		a3p_put_wordlens(&cnt, &b->code, ch);
		b->wl_ch[ch] = (int)cnt.pos;
	}
	b->wl_bits = b->wl_ch[0] + (b->stereo ? b->wl_ch[1] : 0);
}

static int ct_section(const Block *b)
{
	BitWriter cnt = a3p_counter();

	a3p_put_codetables(&cnt, &b->code);
	return (int)cnt.pos;
}

/* the code tables in mode 0, all 0. */
static int ct_estimate(const Block *b)
{
	int bits = 1;

	for (int ch = 0; ch < b->nch; ch++) {
		bits += 4;
		for (int u = 0; u < b->code.used; u++)
			if (b->code.ch[ch].wl[u])
				bits += 2 + b->code.full_table;
			else if (ch && b->code.ch[0].wl[u])
				bits++;
	}
	return b->code.used ? bits : 0;
}

/* --- 3. per-unit measurements --- */

static int scale_index(float peak)
{
	int s = 0;

	while (s < 63 && !(sf(s) > 0.891265869f * peak))
		s++;
	return s;
}

static int gain_wide(const A3pGain *g)
{
	int lo = 6, hi = 6;

	for (int i = 0; i < g->num_points; i++) {
		lo = g->lev[i] < lo ? g->lev[i] : lo;
		hi = g->lev[i] > hi ? g->lev[i] : hi;
	}
	return hi - lo >= 4;
}

/* Channel ch's own gain points, as coded for it, also in a swapped subband
 * (where the reader applies them to the other channel's lines). The floors and
 * the estimate use these; the reference encodes agree better than with the
 * swapped channel's. */
static const A3pGain *gain_of(const Block *b, int ch, int sb)
{
	return &b->in->ch[ch].gain[sb];
}

static double mean_abs(const float *v, int from, int to)
{
	double s = 0;

	for (int i = from; i < to; i++)
		s += fabsf(v[i]);
	return s / (to - from);
}

static void prepare(Block *b)
{
	const A3pBlockAnalysis *in = b->in;
	A3pBlockCode *code = &b->code;
	unsigned t = in->tone_history;
	int units_I;

	b->nch = in->channels;
	b->stereo = b->nch == 2;
	b->joint = in->mode == A3P_MODE_JOINT;
	b->lfe = in->mode == A3P_MODE_LFE;
	b->k = in->rate_class;
	b->U = in->units;
	b->nsb = a3p_subbands(b->U);
	b->I = b->joint ? in->intensity_start : 16;
	b->r48 = in->sample_rate == 48000;
	b->set = b->stereo;
	b->phi = (t >> 2 & 0x1F) != 0;
	b->psi = ((t >> 2 & 1) && !(t >> 3 & 1)) || ((t >> 3 & 1) != (t >> 4 & 1)) ||
	         ((t >> 4 & 1) != (t >> 5 & 1)) || ((t >> 6 & 1) && !(t >> 5 & 1));
	memset(code, 0, sizeof(*code));
	code->nch = b->nch;
	code->nq = b->U >= 29 && b->U <= 31 ? 32 : b->U;
	code->full_table = !in->reduced;
	code->profile_r = in->reduced;
	code->tonal = b->phi;
	units_I = atrac3p_subband_to_qu[b->I];

	/* spectrum adjustments */
	for (int ch = 0; ch < b->nch; ch++) {
		Chan *c = &b->c[ch];
		float g = 1;

		if ((b->stereo && b->k <= 11) || (!b->stereo && b->k == 9))
			g *= 0.891265869f;
		if (b->psi)
			g *= 0.94f;
		for (int i = 0; i < 2048; i++) {
			/* non-finite input is 0 */
			c->x[i] = isfinite(in->ch[ch].spec[i]) ? in->ch[ch].spec[i] * g : 0;
			c->y[i] = isfinite(in->ch[ch].plain[i]) ? in->ch[ch].plain[i] * g : 0;
		}
		if (!b->r48 && b->k <= 15 && b->U >= 24 && b->U <= 31) {
			int q = atrac3p_qu_to_spec_pos[b->U];
			int L = 16 * ((int)((int)(q * 0.010766) * 1000 * 0.09288501) / 16);

			memset(c->x + L, 0, (2048 - L) * sizeof(float));
			memset(c->y + L, 0, (2048 - L) * sizeof(float));
		}
	}
	if (b->stereo)
		for (int sb = 0; sb < 16; sb++)
			if (in->swap[sb])
				for (int i = sb * 128; i < sb * 128 + 128; i++) {
					float v = b->c[0].x[i];

					b->c[0].x[i] = b->c[1].x[i];
					b->c[1].x[i] = v;
					v = b->c[0].y[i];
					b->c[0].y[i] = b->c[1].y[i];
					b->c[1].y[i] = v;
				}

	for (int ch = 0; ch < b->nch; ch++) {
		Chan *c = &b->c[ch];
		History *h = &b->hist[ch];
		double sum = 0, a, bb, den;
		int n = 0, W0 = b->lfe ? 7 : a3p_tune_wl_floor[b->set][b->k], wide;

		/* peaks, scale factor indexes, crest */
		for (int u = 0; u < 32; u++) {
			int first = atrac3p_qu_to_spec_pos[u], nl = unit_lines(u);
			float P = 0, PY = 0;
			double abs_sum = 0;

			for (int i = first; i < first + nl; i++) {
				P = fmaxf(P, fabsf(c->x[i]));
				PY = fmaxf(PY, fabsf(c->y[i]));
				abs_sum += fabsf(c->x[i]);
			}
			c->s[u] = scale_index(P);
			c->r[u] = P / sf(c->s[u]);
			c->sY[u] = scale_index(PY);
			c->c[u] = P > 0 && abs_sum > 0 ? (float)(nl * P / abs_sum) : 1;
			c->M[u] = (h->sY[u] + c->sY[u] + 1) / 2;
			c->C[u] = (h->crest[u] + c->c[u]) / 2;
			if (u < b->U && u < units_I) {
				sum += c->C[u];
				n++;
			}
		}
		c->cbar = n ? (float)(sum / n) : 0;

		/* low-frequency floor */
		den = mean_abs(c->y, 16, 128);
		a = den > 0 ? mean_abs(c->y, 0, 16) / den : 1;
		den = mean_abs(c->y, 128, 256);
		bb = den > 0 ? mean_abs(c->y, 0, 16) / den : 1;
		wide = gain_wide(gain_of(b, ch, 0)) || gain_wide(gain_of(b, ch, 1));
		c->wlow = (a > 4 ? 2 : 1) + wide + (bb > 8 ? 2 : bb > 4 ? 1 : 0);
		if (bb > 1 && c->wlow < 2)
			c->wlow = 2;

		/* word-length floor and ceilings */
		c->omega = 0;
		for (int u = 0; u < 32; u++)
			c->Wmax[u] = W0 + (c->C[u] >= 6 ? 2 : c->C[u] >= 3.5f ? 1 : 0);
		if ((b->stereo && b->k >= 11 && b->k <= 19) || (!b->stereo && b->k == 9)) {
			const A3pGain *g = gain_of(b, ch, 0);

			for (int i = 0; i < g->num_points; i++)
				if (g->lev[i] <= 4 || g->lev[i] >= 8) {
					c->omega = 1;
					for (int u = 0; u < 8; u++)
						c->Wmax[u]++;
				}
		}
		for (int u = 0; u < 32; u++) {
			if (u < 8 && c->Wmax[u] < c->wlow)
				c->Wmax[u] = c->wlow;
			if (c->Wmax[u] > 7)
				c->Wmax[u] = 7;
		}
	}
	if (b->stereo && abs(b->c[0].wlow - b->c[1].wlow) == 1)
		b->c[0].wlow = b->c[1].wlow = b->c[0].wlow > b->c[1].wlow ? b->c[0].wlow : b->c[1].wlow;

	/* joint stereo: the difference's scale index */
	if (b->joint)
		for (int u = 0; u < 32; u++) {
			float P = 0;

			for (int i = atrac3p_qu_to_spec_pos[u]; i < atrac3p_qu_to_spec_pos[u + 1]; i++)
				P = fmaxf(P, fabsf(b->c[0].x[i] - b->c[1].x[i]));
			b->sD[u] = scale_index(P);
		}
}

/* normalised lines and the word-length scale (from the largest mean scale index
 * maxM). */
static void normalise(Block *b, int maxM)
{
	int W0 = b->lfe ? 7 : a3p_tune_wl_floor[b->set][b->k];

	for (int ch = 0; ch < b->nch; ch++) {
		Chan *c = &b->c[ch];

		for (int u = 0; u < 32; u++)
			for (int i = atrac3p_qu_to_spec_pos[u]; i < atrac3p_qu_to_spec_pos[u + 1]; i++) {
				float v = c->x[i] / sf(c->s[u]);

				if (c->s[u] == 63)
					v = fminf(fmaxf(v, -1.12200928f), 1.12200928f);
				c->xn[i] = v;
			}
	}
	b->S = 10.0f * W0 / (maxM > 1 ? maxM : 1);
}

static int largest_mean(const Block *b)
{
	int m = 0;

	for (int ch = 0; ch < b->nch; ch++)
		for (int u = 0; u < b->U; u++)
			m = b->c[ch].M[u] > m ? b->c[ch].M[u] : m;
	return m;
}

/* --- 4. stereo decisions --- */

static void stereo_decisions(Block *b)
{
	const A3pBlockAnalysis *in = b->in;
	int rho = a3p_tune_js_row[b->k], *s0 = b->c[0].s, *s1 = b->c[1].s;
	int m[32];

	for (int sb = 0; sb < b->nsb; sb++) {
		int u0 = atrac3p_subband_to_qu[sb], u1 = atrac3p_subband_to_qu[sb + 1];
		float D = in->side[sb];

		if (u1 > b->U)
			u1 = b->U;
		if (sb < b->I) {
			/* 1 */
			if (sb >= 1 && D > a3p_tune_js_threshold[rho][sb])
				for (int u = u0; u < u1; u++)
					if (s0[u] == s1[u] && b->sD[u] <= s0[u])
						b->marked[u] = 1;
			/* budget and measurements */
			for (int u = u0; u < u1; u++) {
				float C = fmaxf(b->c[0].C[u], b->c[1].C[u]);

				m[u] = a3p_tune_js_margin[rho][u] + (int)(C / 3) - (int)(D / 8);
				if (m[u] < 3)
					m[u] = 3;
				if (in->gain_shared[sb] && (s0[u] > s1[u] ? s0[u] : s1[u]) - b->sD[u] >= m[u])
					b->marked[u] = 1;
			}
			/* 4 */
			if (D < 40)
				for (int u = u0; u < u1; u++)
					if ((int)fmaxf(b->c[0].C[u], b->c[1].C[u]) > 6)
						b->marked[u] = 0;
		}
	}
	for (int sb = 0; sb < b->nsb; sb++) {
		int u0 = atrac3p_subband_to_qu[sb], u1 = atrac3p_subband_to_qu[sb + 1];
		float D = in->side[sb], Dn = in->side_newer[sb];
		int dmin = 64, dmax = -1;

		if (u1 > b->U)
			u1 = b->U;
		/* 5 */
		for (int u = u0; u < u1; u++) {
			int d = abs(s0[u] - s1[u]);

			dmin = d < dmin ? d : dmin;
			dmax = d > dmax ? d : dmax;
		}
		b->code.negate[sb] = u1 > u0 && D < -11 && dmax <= 1 && (Dn < -11 || dmin == dmax);
		if (b->code.negate[sb]) {
			for (int u = u0; u < u1; u++)
				if (fabsf(b->c[0].c[u] - b->c[1].c[u]) < 1)
					b->marked[u] = 1;
			for (int i = sb * 128; i < sb * 128 + 128; i++)
				b->c[1].xn[i] = -b->c[1].xn[i];
		}
		/* 6 */
		if (b->code.negate[sb] || D >= 60)
			for (int u = u0; u < u1; u++)
				if (b->marked[u] && abs(s0[u] - s1[u]) == 1)
					/* only the coded index: the lines and r keep their first
					 * normalisation */
					s0[u] = s1[u] = s0[u] < s1[u] ? s0[u] : s1[u];
		/* 7 */
		if (sb >= b->I && Dn > -11)
			for (int u = u0; u < u1; u++)
				b->marked[u] = 1;
	}
}

/* --- 5. the first estimate --- */

static void estimate_wordlens(Block *b)
{
	int k = b->k, row = b->stereo ? a3p_tune_est_row_stereo[k] : a3p_tune_est_row_mono[k];

	for (int ch = 0; ch < b->nch; ch++) {
		Chan *c = &b->c[ch];
		float *E = c->E;
		int lacks = 0, top = b->nsb < 8 ? b->nsb : 8;

		for (int u = 0; u < 32; u++)
			E[u] = b->phi ? 0.1f * b->S * c->M[u]
			              : b->S * c->M[u] * (1.0f / a3p_tune_wl_div[row][tune_unit(b, u)]);
		for (int sb = 0; sb < top; sb++)
			lacks |= !gain_of(b, ch, sb)->num_points;
		if (!b->phi && ((!b->r48 && k < 25) || (b->r48 && k <= 25))) {
			float r0 = c->wlow == 1 ? 0.25f : c->wlow == 2 ? 0.5f : c->wlow / 8.0f + 0.75f;
			float g = 0;

			for (int u = 0; u < 8; u++)
				E[u] += r0;
			if (b->stereo) {
				float add = k <= 13 ? 0.7f : k <= 15 ? 1.0f : !b->r48 ? 0.5f : k <= 23 ? 0.75f : 0;

				for (int u = 0; u < 8; u++)
					E[u] += add;
			} else if (!b->r48) {
				for (int u = 0; u < 14; u++)
					E[u] += k <= 11 ? (u < 8 ? 0.5f : 0.25f) : k <= 13 ? (u < 12 ? 0.5f : 0)
					                                                    : (u < 8 ? 0.5f : 0);
			} else {
				for (int u = 0; u < 14; u++)
					E[u] += k <= 11 ? (u < 8 ? 0.7f : 0.25f)
					      : k <= 13 ? (u < 8 ? 0.7f : u < 12 ? 0.5f : 0)
					      : k <= 15 ? (u < 8 ? 0.75f : 0) : (u < 8 ? 0.5f : 0);
			}
			if (lacks && ((b->stereo && k >= 13) || (!b->stereo && k >= 11))) {
				g = c->cbar > 3.3f ? 0.5f : c->cbar > 3.2f ? 0.25f : c->cbar > 3.1f ? 0
				  : c->cbar > 3.0f ? -0.25f : c->cbar > 2.9f ? -0.5f : -0.75f;
				for (int u = 0; u < 8; u++)
					E[u] += g;
			}
		}
		for (int u = 0; u < 32; u++) {
			E[u] += c->C[u] >= 10 ? 2 : c->C[u] >= 6 ? 1 : c->C[u] >= 3.5f ? 0.5f : 0;
			if (c->omega && u < 8)
				E[u] += 0.5f + (c->C[u] >= 3 ? 0.75f : 0);
		}
	}
}

static void round_wordlens(Block *b)
{
	/* B measures subband energies in stereo blocks only: mono has no exception */
	int top = b->stereo && b->k >= 27 && b->code.full_table;
	const float (*E)[16] = b->in->energy;
	for (int ch = 0; ch < b->nch; ch++) {
		Chan *c = &b->c[ch];

		for (int u = 0; u < 32; u++) {
			int w = round_half(c->E[u]), sb = sb_of(u);

			w = w < 1 ? 1 : w > c->Wmax[u] ? c->Wmax[u] : w;
			if (c->M[u] == 0 && (!top || E[0][sb] == 0 || E[1][sb] == 0))
				w = 0;
			if (u >= b->U)
				w = 0;
			b->code.ch[ch].wl[u] = w;
		}
	}
	/* channel 1 against channel 0 */
	if (b->stereo)
		for (int u = 0; u < 32; u++) {
			int *w0 = &b->code.ch[0].wl[u], *w1 = &b->code.ch[1].wl[u];

			if (!*w1 && *w0) {
				b->marked[u] = 0;
				b->code.ch[1].ct[u] = 1;   /* silent */
			} else if (*w1 && !*w0)
				b->marked[u] = 0;
			else if (*w1 && *w0 && b->marked[u]) {
				*w1 = 0;
				b->code.ch[1].ct[u] = 0;   /* copies channel 0 */
			}
		}
	for (int ch = 0; ch < b->nch; ch++)
		for (int u = 0; u < 32; u++)
			b->c[ch].allowed[u] = b->code.ch[ch].wl[u] != 0;
}

/* Gain control, tones, flags: chosen once, priced here. */
static void side_sections(Block *b)
{
	const A3pBlockAnalysis *in = b->in;
	A3pBlockCode *code = &b->code;
	A3pToneSet *t = &code->tones;

	for (int ch = 0; ch < b->nch; ch++) {
		memcpy(code->ch[ch].gain, in->ch[ch].gain, sizeof(code->ch[ch].gain));
		memcpy(code->ch[ch].wnd, in->ch[ch].wnd_shape, sizeof(code->ch[ch].wnd));
	}
	if (b->stereo)
		memcpy(code->swap, in->swap, sizeof(code->swap));
	*t = in->tones;
	if (b->lfe)
		t->present = 0;
	if (!t->present)
		return;
	if (!t->amp_mode)    /* never coded: requantise each wave to mode 1 */
		for (int ch = 0; ch < b->nch; ch++)
			for (int sb = 0; sb < t->num_bands; sb++)
				for (int i = 0; i < t->band[ch][sb].num_wavs; i++) {
					A3pWave *w = &t->band[ch][sb].wav[i];
					int a = (int)lrint(w->amp_sf + 4 * log2((w->amp_index + 1) / 15.13));

					w->amp_sf = a < 0 ? 0 : a > 63 ? 63 : a;
				}
	t->amp_mode = 1;
}

/* Bits of everything but word lengths, code tables and the spectrum. */
static void price_fixed(Block *b)
{
	A3pBlockCode *code = &b->code;
	BitWriter cnt = a3p_counter();
	int ncs = a3p_subbands(code->used);

	b->fixed = 6 + 1;    /* unit header, noise flag */
	for (int ch = 0; ch < b->nch; ch++) {
		a3p_put_scalefactors(&cnt, code, ch);
		a3p_put_flags(&cnt, code->ch[ch].wnd, a3p_subbands(code->nq));
		a3p_put_gain(&cnt, code, ch);
		if (code->used > 2)
			b->fixed += 4 * atrac3p_subband_to_num_powgrps[ncs - 1];
	}
	if (b->stereo) {
		a3p_put_flags(&cnt, code->swap, ncs);
		a3p_put_flags(&cnt, code->negate, ncs);
	}
	a3p_put_tones(&cnt, code);
	b->fixed += (int)cnt.pos;
}

static void estimate(Block *b, int frame_bits)
{
	A3pBlockCode *code = &b->code;
	int t;

	estimate_wordlens(b);
	round_wordlens(b);
	a3p_block_set_used(code);
	for (int ch = 0; ch < b->nch; ch++)
		for (int u = 0; u < 32; u++) {
			/* units past U: 0, as the shape coding's group means count them */
			code->ch[ch].sf[u] = u < b->U ? b->c[ch].s[u] : 0;
			b->c[ch].lam[u] = 0;
			price_unit(b, ch, u);
		}
	side_sections(b);
	price_fixed(b);
	b->wl_bits = b->nch * (3 * code->nq + 2);
	b->ct_bits = ct_estimate(b);
	t = total(b);
	b->spec = t - b->fixed - b->wl_bits - b->ct_bits;
	b->sigma = t - b->spec;
	if (!b->lfe && t < 0.9 * frame_bits)
		for (int ch = 0; ch < b->nch; ch++)
			for (int u = 0; u < 32; u++)
				b->c[ch].Wmax[u] = 7;
}

/* --- 7. the fit --- */

static void set_wordlen(Block *b, int ch, int u, int w)
{
	if (b->code.ch[ch].wl[u] != w) {
		b->code.ch[ch].wl[u] = w;
		price_unit(b, ch, u);
	}
}

static void start_levels(Block *b)
{
	int set = b->set, k = b->k, F = a3p_tune_raise_from[set][k];

	for (int ch = 0; ch < b->nch; ch++) {
		Chan *c = &b->c[ch];

		for (int u = 0; u < 32; u++) {
			int lam = a3p_tune_deadzone[set][k][tune_unit(b, u)], M = c->M[u];

			if (k <= 15 && b->code.ch[ch].wl[u] == 1) {
				int bits = unit_bits(b, ch, u);

				/* +5 where M <= 6 and +4 / +3 / +2 / +1 where M <= 9 / 12 / 15
				 * / 18 add up: M <= 6 gets 9 (the reference encodes' zeroed
				 * lines show it) */
				if (u >= F)
					lam += (M <= 6 ? 5 : 0) + (M <= 9 ? 4 : M <= 12 ? 3 : M <= 15 ? 2 : M <= 18 ? 1 : 0);
				/* two independent raises; the bits are the estimate's */
				if (u >= 18 && M <= 18 && bits > (M <= 12 ? 60 : M <= 15 ? 70 : 80))
					lam++;
				if (u >= 18 && (M <= 12 || (M <= 15 && u >= 22) || (M <= 18 && u >= 24)))
					lam++;
			}
			lam = lam > 15 ? 15 : lam;
			if (lam != c->lam[u]) {    /* else the estimate's lines and prices stand */
				c->lam[u] = lam;
				price_unit(b, ch, u);
			}
		}
	}
}

static void shift_wordlens(Block *b, int B)
{
	int row = (b->stereo ? b->k >= 27 : b->k >= 23) ? 1 : 0;
	float sigma, step = 1;
	int dir;

	sigma = total(b) < B ? 1 : -1;
	dir = (int)sigma;
	for (int tr = 0; tr < 8; tr++) {
		int t, d;

		for (int ch = 0; ch < b->nch; ch++)
			for (int u = 0; u < 32; u++) {
				Chan *c = &b->c[ch];
				float a = sigma > 0 ? (b->phi ? 1 : a3p_tune_shift_up[tune_unit(b, u)])
				                    : a3p_tune_shift_down[row][tune_unit(b, u)];
				int w = round_half(c->E[u] + sigma * a);

				w = w < 1 ? 1 : w > c->Wmax[u] ? c->Wmax[u] : w;
				set_wordlen(b, ch, u, c->allowed[u] ? w : 0);
			}
		t = total(b);
		/* the bound truncated, its factor single precision */
		if (t <= B && t > (int)((b->phi ? 0.5f : 0.95f) * B))
			break;
		if ((sigma >= 5 && t <= B) || sigma <= -6)
			break;
		d = t < B ? 1 : -1;
		if (d != dir)
			step /= 2;
		dir = d;
		if (tr < 7)
			sigma += d * step;
	}
	price_wordlens(b, 0);
}

/* A unit that may have its level raised when over budget. */
static int raisable(const Block *b, int ch, int u)
{
	return b->code.ch[ch].wl[u] && !(u < 8 && b->k >= 9 && b->c[ch].lam[u] >= 3);
}

static void raise_levels(Block *b, int B)
{
	int R = a3p_tune_raise_most[b->set][b->k], F = a3p_tune_raise_from[b->set][b->k];

	for (int p = 1; p <= R && total(b) > B; p++)
		for (int u = b->code.nq - 1; u >= F; u--)
			for (int ch = 0; ch < b->nch; ch++) {
				Chan *c = &b->c[ch];

				if (total(b) <= B)
					return;
				if (raisable(b, ch, u) && c->lam[u] < R && c->lam[u] < 15) {
					c->lam[u]++;
					price_unit(b, ch, u);
				}
			}
}

static void choose_sets(Block *b)
{
	for (int ch = 0; ch < b->nch; ch++) {
		int sum[2] = { 0, 0 };

		for (int u = 0; u < b->code.nq; u++)
			if (b->code.ch[ch].wl[u]) {
				price_set(b, ch, u, 1);
				for (int set = 0; set < 2; set++)
					sum[set] += b->c[ch].cost[u][set * 8 + best_table(b, ch, u, set)];
			}
		b->code.ch[ch].table_set = sum[1] < sum[0];
	}
	b->sets_chosen = 1;
}

/* Unit u of channel 1 copies channel 0's lines. */
static int copied(const Block *b, int u)
{
	return b->stereo && b->code.ch[0].wl[u] && !b->code.ch[1].wl[u] && !b->code.ch[1].ct[u];
}

static void clear_units(Block *b, int B)
{
	for (int u = b->code.nq - 1; u >= 0; u--)
		for (int ch = 0; ch < b->nch; ch++) {
			int first = atrac3p_qu_to_spec_pos[u], n = unit_lines(u);

			if (total(b) <= B)
				return;
			if (!b->code.ch[ch].wl[u])
				continue;
			b->c[ch].lam[u] = 15;
			memset(b->c[ch].xn + first, 0, n * sizeof(float));
			if (!ch && copied(b, u))
				memset(b->c[1].xn + first, 0, n * sizeof(float));
			price_unit(b, ch, u);
		}
}

static void fix_tables(Block *b)
{
	for (int ch = 0; ch < b->nch; ch++)
		for (int u = 0; u < 32; u++) {
			int *ct = &b->code.ch[ch].ct[u];

			if (b->code.ch[ch].wl[u])
				*ct = best_table(b, ch, u, b->code.ch[ch].table_set);
			else if (!(ch && b->code.ch[0].wl[u]))
				*ct = 0;
		}
	b->tables_fixed = 1;
	b->ct_bits = ct_section(b);
}

/* order of the units */
static int order_key(const Block *b, int ch, int u)
{
	const Chan *c = &b->c[ch];
	int key = c->s[u] - round_half(u / 8.0) + (int)(c->C[u] - u / 16);

	if (u >= 12) {
		int least = 64;

		for (int j = u - 4; j < u; j++)
			least = c->s[u] - c->s[j] < least ? c->s[u] - c->s[j] : least;
		if (least > 3)
			key += least / 2;
	}
	return key;
}

static void shell_sort(int *item, int *key, int n)
{
	int gap = 1;

	while (gap * 3 + 1 <= n)
		gap = gap * 3 + 1;
	for (; gap > 0; gap = (gap - 1) / 3)
		for (int i = gap; i < n; i++) {
			int it = item[i], k = key[i], j = i;

			for (; j >= gap && key[j - gap] < k; j -= gap) {
				item[j] = item[j - gap];
				key[j] = key[j - gap];
			}
			item[j] = it;
			key[j] = k;
		}
}

static void make_order(Block *b)
{
	int key[64], list[64] = { 0 }, units_I = atrac3p_subband_to_qu[b->I];

	/* every unit the block covers, also those without a word length: they
	 * are skipped later, but move where equal keys end up */
	b->norder = 0;
	for (int ch = 0; ch < b->nch; ch++)
		for (int u = 0; u < b->U; u++) {
			list[b->norder] = key[b->norder] = order_key(b, ch, u);
			b->order[b->norder++] = ch << 5 | u;
		}
	shell_sort(b->order, key, b->norder);
	/* the pair list: every unit below the intensity start, past U too, its key
	 * entries u and U + u of the keys laid out as one list (channel 0's,
	 * channel 1's, then 0s): past U, channel 1's key of unit u - U or 0 */
	b->npair = 0;
	if (b->stereo)
		for (int u = 0; u < units_I; u++) {
			key[b->npair] = list[u] + (b->U + u < 64 ? list[b->U + u] : 0);
			b->pair[b->npair++] = u;
		}
	shell_sort(b->pair, key, b->npair);
}

typedef struct {
	int wl, lam, ct, wl_bits, wl_ch[2], ct_bits, cost[16];
	int q[128];
} Saved;

static void save_unit(const Block *b, int ch, int u, Saved *s)
{
	int first = atrac3p_qu_to_spec_pos[u];

	s->wl = b->code.ch[ch].wl[u];
	s->lam = b->c[ch].lam[u];
	s->ct = b->code.ch[ch].ct[u];
	s->wl_bits = b->wl_bits;
	memcpy(s->wl_ch, b->wl_ch, sizeof(s->wl_ch));
	s->ct_bits = b->ct_bits;
	memcpy(s->cost, b->c[ch].cost[u], sizeof(s->cost));
	memcpy(s->q, b->code.ch[ch].q + first, unit_lines(u) * sizeof(int));
}

static void restore_unit(Block *b, int ch, int u, const Saved *s)
{
	int first = atrac3p_qu_to_spec_pos[u];

	b->code.ch[ch].wl[u] = s->wl;
	b->c[ch].lam[u] = s->lam;
	b->code.ch[ch].ct[u] = s->ct;
	b->wl_bits = s->wl_bits;
	memcpy(b->wl_ch, s->wl_ch, sizeof(b->wl_ch));
	b->ct_bits = s->ct_bits;
	memcpy(b->c[ch].cost[u], s->cost, sizeof(s->cost));
	memcpy(b->code.ch[ch].q + first, s->q, unit_lines(u) * sizeof(int));
}

/* After a unit changed: its table, kept only if another is cheaper even with
 * the code-table section re-priced. */
static void retable(Block *b, int ch, int u)
{
	int set = b->code.ch[ch].table_set, *ct = &b->code.ch[ch].ct[u], old = *ct, oldbits = b->ct_bits;
	int best = best_table(b, ch, u, set), before;

	if (best == old)
		return;
	before = total(b);
	*ct = best;
	b->ct_bits = ct_section(b);
	if (total(b) >= before && b->c[ch].cost[u][set * 8 + old] < NO_BITS) {
		*ct = old;
		b->ct_bits = oldbits;
	}
}

/* Raises a unit's word length by 1; kept if the block still fits. */
static int trial_wordlen(Block *b, int ch, int u, int B)
{
	Saved s;

	save_unit(b, ch, u, &s);
	b->code.ch[ch].wl[u]++;
	price_unit(b, ch, u);
	retable(b, ch, u);
	price_wordlens(b, ch);
	if (total(b) <= B)
		return 1;
	restore_unit(b, ch, u, &s);
	return 0;
}

static void raise_wordlens(Block *b, int B)
{
	int mu = b->code.profile_r ? 16 : 4, stopped[64] = { 0 };

	if (b->stereo && total(b) <= B - mu)
		for (int i = 0; i < b->npair; i++) {
			int u = b->pair[i], *w0 = &b->code.ch[0].wl[u], *w1 = &b->code.ch[1].wl[u];
			int mu_u = unit_lines(u) / 16 > mu ? unit_lines(u) / 16 : mu, ch = *w1 < *w0;

			/* the coded indexes as they are now: refitted in the second round */
			if (*w0 != *w1 && *w0 && *w1 && abs(b->code.ch[0].sf[u] - b->code.ch[1].sf[u]) <= 10 &&
			    total(b) <= B - mu_u && b->code.ch[ch].wl[u] < 7)
				trial_wordlen(b, ch, u, B);
		}
	for (int p = 0; p < 7 && total(b) <= B - mu; p++)
		for (int i = 0; i < b->norder; i++) {
			int ch = b->order[i] >> 5, u = b->order[i] & 31, w = b->code.ch[ch].wl[u];
			int mu_u = unit_lines(u) / 16 > mu ? unit_lines(u) / 16 : mu;

			if (stopped[i] || !w || w >= b->c[ch].Wmax[u] || b->c[ch].lam[u] >= 15 ||
			    total(b) > B - mu_u)
				continue;
			stopped[i] = !trial_wordlen(b, ch, u, B);
		}
}

static void lower_levels(Block *b, int B)
{
	int mu = b->code.profile_r ? 16 : 4;

	if (total(b) > B - mu)
		return;
	for (int i = 0; i < b->norder; i++) {
		int ch = b->order[i] >> 5, u = b->order[i] & 31;
		int mu_u = unit_lines(u) / 16 > mu ? unit_lines(u) / 16 : mu;
		Saved s;

		if (!b->c[ch].lam[u] || !b->code.ch[ch].wl[u] || total(b) > B - mu_u)
			continue;
		save_unit(b, ch, u, &s);
		b->c[ch].lam[u]--;
		price_unit(b, ch, u);
		retable(b, ch, u);
		if (total(b) > B)
			restore_unit(b, ch, u, &s);
	}
}

/* --- 8. power levels and the scale-factor refit --- */

/* The gain headroom the reader divides the noise by (h). */
static int headroom(const Block *b, int ch, int sb)
{
	int src = ch ^ (b->stereo && b->code.swap[sb]);
	const A3pGain *g1 = &b->in->ch[src].gain[sb], *g2 = &b->in->ch[src].gain_prev[sb];
	int lev = g1->num_points > 0 ? 6 - g1->lev[0] : 0, gcv = 0;

	for (int i = 0; i < g2->num_points; i++)
		gcv = lev - (g2->lev[i] - 6) > gcv ? lev - (g2->lev[i] - 6) : gcv;
	for (int i = 0; i < g1->num_points; i++)
		gcv = 6 - g1->lev[i] > gcv ? 6 - g1->lev[i] : gcv;
	return gcv;
}

/* Noise seed of each coded subband (atrac3plusdec.c). */
static void noise_seeds(const Block *b, int *seed)
{
	int sum = 0;

	for (int u = 0; u < b->code.used; u++)
		for (int ch = 0; ch < b->nch; ch++)
			sum += b->code.ch[ch].sf[u];
	for (int sb = 0; sb < 16; sb++, sum += 128)
		seed[sb] = sum & 0x3FC;
}

/* The power compensation noise of a unit, in quantiser steps, at level lev.
 * Every unit of a subband takes the noise from the subband's seed on, not
 * from its own place in the subband: the reader adds the same 128-entry
 * run to each unit (ff_atrac3p_power_compensation). */
static void unit_noise(const Block *b, const int *seed, int ch, int u, int w, float lev, float *out)
{
	int sb = sb_of(u);
	float scale = lev / (float)(1 << headroom(b, ch, sb)) / (float)(1 << w);

	for (int i = 0; i < unit_lines(u); i++)
		out[i] = atrac3p_noise_tab[(seed[sb] + i) & 0x3FF] * scale;
}

/* The lines, word length and crest a unit is coded with (a copied unit:
 * channel 0's). */
static int coded_unit(const Block *b, int ch, int u, const int **q, float *C)
{
	int src = ch && copied(b, u) ? 0 : ch;

	*q = b->code.ch[src].q + atrac3p_qu_to_spec_pos[u];
	*C = b->c[src].C[u];
	return b->code.ch[src].wl[u];
}

static void power_levels(Block *b)
{
	int seed[16], ngroups = b->code.used > 2 ? atrac3p_subband_to_num_powgrps[a3p_subbands(b->code.used) - 1] : 0;

	noise_seeds(b, seed);
	for (int ch = 0; ch < b->nch; ch++) {
		double e[5] = { 0 }, sum[5] = { 0 }, L[5] = { 0 };
		int *lev = b->code.ch[ch].power, first = a3p_tune_power_first[b->k];

		for (int g = 0; g < 5; g++)
			lev[g] = 15;
		if (b->phi)
			continue;
		for (int u = first; u < b->code.used; u++) {
			const int *q;
			float C, noise[128];
			int w = coded_unit(b, ch, u, &q, &C), n = unit_lines(u), sb = sb_of(u);
			int g = atrac3p_subband_to_powgrp[sb], s = b->code.ch[ch].sf[u], j;
			double qs = 0, ns = 0, m, alpha, nu, om;

			if (!w)
				continue;
			m = atrac3p_mant_tab[w];
			/* Level 1.0 in every subband, swapped ones too, with the headroom
			 * of the channel the reader takes. */
			unit_noise(b, seed, ch, u, w, 1.0f, noise);
			for (int i = 0; i < n; i++) {
				qs += abs(q[i]);
				ns += fabsf(noise[i]);
			}
			alpha = 1 / C - m * qs / n;
			nu = m * ns / n;
			for (j = 0; u - j > 0 && atrac3p_subband_to_powgrp[sb_of(u - j - 1)] == g; j++)
				;
			om = 128 * pow(1.5, j);
			if (nu > 0)
				e[g] += alpha / nu * om * s;
			sum[g] += om * s;
			L[g] += om * C * s;
		}
		for (int g = atrac3p_subband_to_powgrp[sb_of(first < 32 ? first : 31)]; g < ngroups; g++) {
			int l = 15;

			if (e[g] <= 0 || sum[g] <= 0)
				continue;
			e[g] /= sum[g];
			L[g] /= sum[g];
			for (int i = 0; i < 15; i++)
				if (atrac3p_pwc_levs[i] < e[g]) {
					l = i;
					break;
				}
			if (e[g] <= 0.15625)
				l = 15;
			if (l < 15) {
				l += b->k >= 19 ? 5 : 4;
				l += (L[g] > 3) + (L[g] > 6);
			}
			lev[g] = l > 15 ? 15 : l;
		}
	}
}

static void refit_scales(Block *b)
{
	int seed[16], stereo23 = (b->stereo && b->k <= 23) || (!b->stereo && b->k == 9);
	int reach = stereo23 ? 10 : 5;
	double up = stereo23 ? cbrt(2) : pow(2, 1 / 6.0), down = stereo23 ? 1 / cbrt(2) : pow(2, -0.5);

	noise_seeds(b, seed);
	for (int ch = 0; ch < b->nch; ch++)
		for (int u = a3p_tune_refit_first[b->k]; u < b->code.used; u++) {
			const int *q;
			float C0, noise[128];
			int w = coded_unit(b, ch, u, &q, &C0), *s = &b->code.ch[ch].sf[u], old = *s, k = 0;
			int n = unit_lines(u), first = atrac3p_qu_to_spec_pos[u];
			int lev = b->code.ch[ch ^ (b->stereo && b->code.swap[sb_of(u)])].power[atrac3p_subband_to_powgrp[sb_of(u)]];
			double Ec = 0, Et = 0, qa = 0, F, m, g, C = C0;   /* a copied unit: channel 0's */

			/* units without a word length (and silent channel 1 units) keep the
			 * index they were measured with */
			if (!w || !*s)
				continue;
			F = sf(*s);
			m = atrac3p_mant_tab[w];
			unit_noise(b, seed, ch, u, w, atrac3p_pwc_levs[lev], noise);
			for (int i = 0; i < n; i++) {
				double v = q[i] + noise[i];

				Ec += v * v;
				qa += fabs(v);
				Et += (double)b->c[ch].x[first + i] * b->c[ch].x[first + i];
			}
			Ec *= F * m * F * m;
			if (Ec == 0 || Et == 0)
				continue;
			g = qa > 0 ? n / (C * m * qa) : 0;
			if (Ec < Et) {
				while (*s + k < 63 && Ec * exp2(2 * k / 3.0) < Et)
					k++;
				if (Ec * exp2(2 * k / 3.0) > Et * up)
					k--;
				if ((C <= 3 && g > 3) || (C > 3 && (g > 1.5 || g < 0.75)))
					k--;
				k = k < 0 ? 0 : k > reach ? reach : k;
				*s = old + k;
			} else if (C < 6 || g < 0.5) {
				while (*s - k > 0 && Ec * exp2(-2 * k / 3.0) > Et)
					k++;
				if (k && Ec * exp2(-2 * k / 3.0) < Et * down)
					k--;
				*s = old - k;
			}
		}
}

/* over after the refit. */
static void last_resorts(Block *b, int B)
{
	int F = a3p_tune_raise_from[b->set][b->k], step[2][32] = { { 0 } }, top = b->code.used - 1;
	int bottom = b->code.used <= F ? (F - 2 > 0 ? F - 2 : 0) : F;

	for (int p = 0; p < 15 && total(b) > B; p++) {
		for (int ch = 0; ch < b->nch; ch++)
			for (int u = 0; u < 32; u++)
				step[ch][u]++;
		for (int u = top; u >= bottom; u--)
			for (int ch = 0; ch < b->nch; ch++) {
				Chan *c = &b->c[ch];
				Saved s;
				int before = total(b);

				if (before <= B)
					return;
				if (!raisable(b, ch, u) || c->lam[u] + step[ch][u] > 15)
					continue;
				save_unit(b, ch, u, &s);
				c->lam[u] += step[ch][u];
				price_unit(b, ch, u);
				retable(b, ch, u);
				if (total(b) < before)
					step[ch][u] = 0;
				else
					restore_unit(b, ch, u, &s);
			}
	}
	for (int u = top; u >= 0; u--)
		for (int ch = 0; ch < b->nch; ch++) {
			Chan *c = &b->c[ch];
			int first = atrac3p_qu_to_spec_pos[u], n = unit_lines(u), w = b->code.ch[ch].wl[u];

			if (!w)
				continue;
			for (int l = c->lam[u] + 1; l <= 61; l++) {
				float z = c->r[u] * atrac3p_mant_tab[w] * exp2f(l / 10.0f) / 2, keep[128];
				int before = total(b);
				Saved s;

				if (before <= B)
					return;
				save_unit(b, ch, u, &s);
				memcpy(keep, c->xn + first, n * sizeof(float));
				for (int i = first; i < first + n; i++)
					if (fabsf(c->xn[i]) < z)
						c->xn[i] = 0;
				price_unit(b, ch, u);
				retable(b, ch, u);
				if (total(b) >= before) {
					restore_unit(b, ch, u, &s);
					memcpy(c->xn + first, keep, n * sizeof(float));
				}
			}
		}
}

/* --- 9. validity --- */

static int valid(const Block *b)
{
	const A3pBlockCode *code = &b->code;

	for (int ch = 0; ch < b->nch; ch++)
		for (int u = 0; u < 32; u++)
			if (code->ch[ch].wl[u] < 0 || code->ch[ch].wl[u] > 7 || code->ch[ch].sf[u] < 0 ||
			    code->ch[ch].sf[u] > 63 || code->ch[ch].ct[u] < 0 || code->ch[ch].ct[u] >= ntables(b))
				return 0;
	return 1;
}

static void mute(Block *b)
{
	A3pBlockCode *code = &b->code;

	for (int ch = 0; ch < b->nch; ch++) {
		memset(code->ch[ch].wl, 0, sizeof(code->ch[ch].wl));
		for (int g = 0; g < 5; g++)
			code->ch[ch].power[g] = 15;
	}
	code->tonal = 1;   /* word lengths in mode 0 */
	code->mute = 1;
	a3p_block_set_used(code);
}

/* The fit, power levels and validity check against B bits; returns the bits the block takes. */
static int fit(Block *b, int B)
{
	BitWriter cnt = a3p_counter();

	start_levels(b);
	shift_wordlens(b, B);
	if (total(b) > B)
		raise_levels(b, B);
	choose_sets(b);
	if (total(b) > B)
		clear_units(b, B);
	fix_tables(b);
	make_order(b);
	raise_wordlens(b, B);
	lower_levels(b, B);
	power_levels(b);
	if (!b->lfe) {
		refit_scales(b);
		price_fixed(b);
		if (total(b) > B)
			last_resorts(b, B);
		if (!b->code.profile_r) {
			raise_wordlens(b, B);
			lower_levels(b, B);
		}
	}
	a3p_put_block(&cnt, &b->code);
	if (!valid(b) || (int)cnt.pos > B) {
		mute(b);
		cnt = a3p_counter();
		a3p_put_block(&cnt, &b->code);
	}
	return (int)cnt.pos;
}

/* --- 2. the frame --- */

/* Every kept value starts at 0, the crests too. The caller also codes the
 * frames the delay swallows, so the first written frame sees the state they
 * leave. */
A3pCoder *atrac3plus_coder_new(void)
{
	return calloc(1, sizeof(A3pCoder));
}

void atrac3plus_coder_free(A3pCoder *c)
{
	free(c);
}

int atrac3plus_code_frame(A3pCoder *coder, const A3pBlockAnalysis *blocks, int nblocks,
                          uint8_t *frame, int frame_bytes)
{
	Block *blk = coder->blk;
	int Bf = 8 * frame_bytes - 2 * nblocks - 3, maxM = 0, given[MAX_BLOCKS], fitted[MAX_BLOCKS];
	int fixed[MAX_BLOCKS] = { 0 }, fixed_bits = 0, sum_sigma = 0, sum_spec = 0, left, spare;
	double share[MAX_BLOCKS] = { 0 };
	BitWriter bw;

	if (nblocks < 1 || nblocks > MAX_BLOCKS)
		return -1;
	atrac3p_init_tables();
	for (int i = 0; i < nblocks; i++) {
		Block *b = &blk[i];

		memset(b, 0, sizeof(*b));
		b->in = &blocks[i];
		b->hist = coder->h[i];
		prepare(b);
		if (!b->lfe && largest_mean(b) > maxM)
			maxM = largest_mean(b);
	}
	for (int i = 0; i < nblocks; i++) {
		Block *b = &blk[i];

		normalise(b, nblocks > 1 && !b->lfe ? maxM : largest_mean(b));
		if (b->joint)
			stereo_decisions(b);
		estimate(b, Bf);
	}
	if (nblocks == 1)
		fitted[0] = fit(&blk[0], Bf);
	else {
		for (int i = 0; i < nblocks; i++) {
			Block *b = &blk[i];

			if (b->lfe || b->code.used < 2) {
				fixed[i] = 1;
				fixed_bits += fitted[i] = fit(b, b->sigma + b->spec);
			} else {
				sum_sigma += b->sigma;
				sum_spec += b->spec;
			}
		}
		left = Bf - fixed_bits - sum_sigma;
		spare = left - sum_spec;
		for (int i = 0; i < nblocks; i++) {
			Block *b = &blk[i];

			if (fixed[i])
				continue;
			share[i] = sum_spec ? (double)b->spec / sum_spec : 0;
			given[i] = spare > 0 ? b->sigma + b->spec + 8 * (int)floor(spare * share[i] / 8)
			                     : b->sigma + 8 * (int)(left * share[i] / 8);
		}
		{
			int carry = 0, after = fixed_bits;

			for (int i = nblocks - 1; i >= 0; i--) {
				int budget;

				if (fixed[i])
					continue;
				budget = given[i] + 8 * (int)floor(carry * share[i] / 8);
				if (i == 0 && carry > 0)
					budget = Bf - after;
				fitted[i] = fit(&blk[i], budget);
				carry = budget - fitted[i];
				after += fitted[i];
			}
		}
	}

	oa3_bw_init(&bw, frame, frame_bytes);
	bw_put(&bw, 0, 1);
	for (int i = 0; i < nblocks; i++) {
		bw_put(&bw, blk[i].stereo ? 1 : 0, 2);
		a3p_put_block(&bw, &blk[i].code);
	}
	bw_put(&bw, 3, 2);
	for (size_t p = (bw.pos + 7) / 8; p < (size_t)frame_bytes; p++)
		frame[p] = 0x01;

	/* the history for the next frame */
	for (int i = 0; i < nblocks; i++)
		for (int ch = 0; ch < blk[i].nch; ch++) {
			History *h = &coder->h[i][ch];

			memcpy(h->sY, blk[i].c[ch].sY, sizeof(h->sY));
			memcpy(h->crest, blk[i].c[ch].c, sizeof(h->crest));
		}
	return bw.overflow ? -1 : 0;
}
