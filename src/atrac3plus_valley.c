/*
 * openat3 — the contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * ATRAC3plus valley-splitting gain control. Each frame splits the stretch
 * between F2's and F3's loudest groups at its quietest-to-loudest nodes,
 * recording a step up and down around each valley; F2's records are then
 * shortlisted to 7 locations, and F1's (shortlisted last frame) become the
 * coded frame's points.
 */

#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "atrac3plus_analysis.h"
#include "dsp.h"
#include "once.h"

#define SB 128

/* 1: compare costs signed. 0: modulo 2^32, so negative ones rank last. */
#define FIX_SIGNED_COSTS 1

enum { START, END };            /* a frame's sides, for the level budgets */

static long long key(long long cost)
{
	return FIX_SIGNED_COSTS ? cost : (long long)(uint32_t)cost;
}

static double w[16], cs[16][9], sn[16][9];   /* transient()'s window and DFT */

static void build_tables(void)
{
	for (int i = 0; i < 16; i++) {
		w[i] = sin(M_PI * (2 * i + 1) / 32) * sin(M_PI * (2 * i + 1) / 32);
		for (int k = 0; k < 9; k++) {
			cs[i][k] = cos(2 * M_PI * i * k / 16);
			sn[i][k] = sin(2 * M_PI * i * k / 16);
		}
	}
}

/* The transient measure of 16 samples. */
static double transient(const float *x)
{
	double m[9], tot = 0, l7 = 0, l0 = 0, a1, b1, a2, b2, eps = 1e-8;
	int zero = 1;

	RUN_ONCE(build_tables);
	for (int i = 0; i < 16; i++)
		zero &= x[i] == 0;
	if (zero)
		return 1;
	for (int k = 0; k < 9; k++) {
		double re = 0, im = 0;

		for (int i = 0; i < 16; i++) {
			re += w[i] * x[i] * cs[i][k];
			im += w[i] * x[i] * sn[i][k];
		}
		m[k] = sqrt(re * re + im * im);
	}
	for (int k = 0; k < 8; k++) {
		tot += m[k] * m[k];
		if (k >= 1)
			l7 += log(m[k] + eps);
		if (k <= 6)
			l0 += log(m[k] + eps);
	}
	tot = sqrt(tot) + eps;
	a1 = log(tot / exp(l7 / 7));
	b1 = log(tot / (m[0] + eps)) + eps;
	a2 = log(tot / exp(l0 / 7));
	b2 = log(tot / (m[7] + eps)) + eps;
	return fmax(1, fmax(1 + log(a1 / b1 + eps) / log(256), 1 + log(a2 / b2 + eps) / log(256)));
}

typedef struct {
	int s, e, n;                /* groups s+1..e-1, its peak group n */
	int depth;                  /* the root's: 0 */
	int split[2];               /* its left / right side is split further */
	double ref;                 /* R */
	/* Levels used by it and its ancestors: [F2 / F3][START / END]. The budgets
	 * follow the path from the root (a part starts with its parent's), not the
	 * whole frame; measured on the corpus, a frame-wide budget matches the
	 * reference much less often on loud signals. */
	int used[2][2];
} Stretch;

typedef struct {
	const float *x;             /* F2's first sample; F1 before, F4 after */
	float p[96];                /* group peaks of F2, F3, F4 */
	int root_s, root_e;
	A3pStepRecords *frames;     /* F1, F2, F3 */
	long *order;
	double measure[96];         /* measure_at()'s answers so far */
	char measured[96];
} Search;

static int peak_group(const Search *sr, int from, int to)
{
	int n = from;

	for (int g = from + 1; g <= to; g++)
		if (sr->p[g] > sr->p[n])
			n = g;
	return n;
}

/* The transient measure at the step between groups j and j + 1. A part asks
 * again at the end it has in common with its parent. */
static double measure_at(Search *sr, int j)
{
	if (!sr->measured[j]) {
		sr->measure[j] = transient(sr->x + 4 * (j + 2) - 12);
		sr->measured[j] = 1;
	}
	return sr->measure[j];
}

/* Inserts record i into the list: by location, highest first (so the first met
 * going down is the last met going up); within its location before the first
 * record whose depth is at most its own (negative step) or at least its own
 * (positive), else after the last. Removed records do not count. */
static void list_insert(A3pStepRecords *f, int i)
{
	const A3pStepRecord *r = &f->r[i];
	int at = 0;

	for (; at < f->n - 1; at++) {
		const A3pStepRecord *o = &f->r[f->list[at]];

		if (!o->alive || o->loc > r->loc)
			continue;
		if (o->loc < r->loc || (r->step < 0 ? o->depth <= r->depth : o->depth >= r->depth))
			break;
	}
	memmove(&f->list[at + 1], &f->list[at], (size_t)(f->n - 1 - at) * sizeof(int));
	f->list[at] = i;
}

/* A new record, or NULL when the frame has no room (64 records). */
static A3pStepRecord *add_record(Search *sr, int frame, int loc, int step, int cost, int depth)
{
	A3pStepRecords *f = &sr->frames[frame];
	A3pStepRecord *r;

	if (f->n >= A3P_STEP_RECORDS)
		return NULL;
	r = &f->r[f->n++];
	*r = (A3pStepRecord){ loc, step, cost, -1, -1, 0, 1, depth, (*sr->order)++ };
	list_insert(f, (int)(r - f->r));
	return r;
}

/* A part (s, e) of parent par: its peak, split flags, steps and R; the nodes
 * it uses or drops are taken from *nodes. */
static void make_part(Search *sr, const Stretch *par, int s, int e, Stretch *out, int *nodes)
{
	int inside = e - s - 1, at_start = s == sr->root_s, at_end = e == sr->root_e;
	int n = peak_group(sr, s + 1, e - 1), fs = (s + 1) / 32 + 1, fe = (e - 1) / 32 + 1;
	int k = 0, clipped = 0, least, cnt[2], need[3] = { 0 };
	float peak = sr->p[n];
	double t = 1, bias;

	*out = (Stretch){ s, e, n, par->depth + 1, { 0, 0 }, 0, { { 0 } } };
	memcpy(out->used, par->used, sizeof(out->used));
	(*nodes)--;
	cnt[0] = n - s - 1;
	cnt[1] = e - n - 1;
	for (int side = 0; side < 2; side++) {
		int edge = side ? at_end : at_start;

		out->split[side] = cnt[side] > 0 && (cnt[side] > 3 || edge);
		if (cnt[side] > 0 && !out->split[side])
			*nodes -= cnt[side];
	}
	if (peak > 0) {
		if (!at_start)
			t = measure_at(sr, s);
		if (!at_end)
			t = fmax(t, measure_at(sr, e - 1));
	}
	bias = at_start ? a3p_valley_bias_start : at_end ? a3p_valley_bias_end :
	       inside >= 32 ? a3p_valley_bias_32 : inside >= 16 ? a3p_valley_bias_end :
	       inside >= 8 ? a3p_valley_bias_8 : 0;
	if (peak > 0 && sr->p[par->n] > 0 && !(t * peak > par->ref)) {
		k = (int)floor(log2(par->ref / (t * peak)) + bias);
		if (!at_end && k > 9 - out->used[fe - 1][END]) {
			k = 9 - out->used[fe - 1][END];
			clipped = 1;
		}
		if (!at_start && k > 6 - out->used[fs - 1][START]) {
			k = 6 - out->used[fs - 1][START];
			clipped = 1;
		}
	}
	least = at_start || at_end ? 1 : inside >= 12 ? 1 : inside >= 8 ? 2 : inside >= 6 ? 3 : 4;
	/* records are bounded at 64 a frame; a step whose records do not all fit
	 * (both may go to one frame) is below the least */
	need[fe] = !at_end;
	need[fs] += !at_start;
	if (sr->frames[1].n + need[1] > A3P_STEP_RECORDS || sr->frames[2].n + need[2] > A3P_STEP_RECORDS)
		k = 0;
	if (k < least) {
		out->ref = clipped ? peak : peak + (par->ref - peak) / t;
	} else {
		/* n of the width: the split group, the part's root-side neighbour */
		int width = at_start ? 2 * (e - 16) : at_end ? 2 * (47 - s) : 2 * inside;
		A3pStepRecord *re = NULL, *rs = NULL;

		/* the room was checked above: these do not fail */
		if (!at_end && (re = add_record(sr, fe, (e - 1) % 32, k, width * k, out->depth)))
			out->used[fe - 1][END] += k;
		if (!at_start && (rs = add_record(sr, fs, (s + 1) % 32, -k, width * k, out->depth)))
			out->used[fs - 1][START] += k;
		if (re && rs) {
			re->pair_frame = fs;
			re->pair = (int)(rs - sr->frames[fs].r);
			rs->pair_frame = fe;
			rs->pair = (int)(re - sr->frames[fe].r);
		}
		out->ref = peak;
	}
}

/* The search on F2-F3: step records into frames[1] (F2) and frames[2] (F3). */
static void split(Search *sr)
{
	float before = 0, pk2 = 0, pk3 = 0;
	int g2 = 0, g3 = 32, nodes, head = 0, tail = 0;
	Stretch q[64];

	for (int g = 0; g < 96; g++) {
		float m = 0;

		for (int j = 0; j < 4; j++)
			m = fmaxf(m, fabsf(sr->x[4 * g + j]));
		sr->p[g] = m;
	}
	for (int j = -4; j < 0; j++)
		before = fmaxf(before, fabsf(sr->x[j]));
	g2 = peak_group(sr, 0, 31);
	g3 = peak_group(sr, 32, 63);
	pk2 = sr->p[g2];
	pk3 = sr->p[g3];
	q[0] = (Stretch){ g2 - 1, g3 + 1, pk3 > pk2 ? g3 : g2, 0, { pk3 > pk2, pk3 <= pk2 }, fmax(pk2, pk3), { { 0 } } };
	if (before > pk2 && pk2 > 0)
		q[0].used[0][START] = (int)fmin(6, 1 + floor(log2((double)before / pk2)));
	if (sr->p[64] > pk3 && pk3 > 0)
		q[0].used[1][END] = (int)fmin(9, 1 + floor(log2((double)sr->p[64] / pk3)));

	sr->root_s = g2 - 1;
	sr->root_e = g3 + 1;
	tail = 1;
	nodes = g3 - g2;    /* the nodes G2..G3 less the root's */
	while (head < tail && nodes > 0) {
		Stretch par = q[head++];

		for (int side = 0; side < 2 && tail < 64 && nodes > 0; side++) {
			int s = side ? par.n : par.s, e = side ? par.e : par.n;

			if (par.split[side] && e - s > 1)
				make_part(sr, &par, s, e, &q[tail++], &nodes);
		}
	}
}

/* --- the shortlist of F2's records --- */

static int distinct_locations(const A3pStepRecords *f)
{
	uint32_t seen = 0;
	int n = 0;

	for (int i = 0; i < f->n; i++)
		if (f->r[i].alive && !(seen >> f->r[i].loc & 1)) {
			seen |= 1u << f->r[i].loc;
			n++;
		}
	return n;
}

static int cheaper(const A3pStepRecord *a, const A3pStepRecord *b)
{
	long long ka = key(a->cost), kb = key(b->cost);

	return ka < kb || (ka == kb && a->order > b->order);
}

/* A merge: the records at location from move one group onto to; mover is the
 * record that moves, land the one it lands on. */
typedef struct {
	long long cost;             /* INT64_MAX: none */
	int from, to, mover, land;
} Merge;

/* The merge around record v with the adjacent location on side dir (-1
 * lower, +1 higher). The first record met there (going down the first of
 * that location in list order, going up the last) must have v's sign. Of
 * the two, the one on the valley's outer side moves inward (a negative step
 * to the higher location, a positive one to the lower), with every record
 * at its location. A record moves only once: no merge moves a location
 * where one has moved. */
static Merge merge_at(const A3pStepRecords *f, int v, int dir)
{
	const A3pStepRecord *r = &f->r[v];
	Merge m = { INT64_MAX, 0, 0, -1, -1 };
	int nb = -1, sum = 0, inward = r->step < 0 ? 1 : -1;

	for (int k = 0; k < f->n; k++) {
		int i = f->list[k];

		if (f->r[i].alive && f->r[i].loc == r->loc + dir && (nb < 0 || dir > 0))
			nb = i;
	}
	if (nb < 0 || (f->r[nb].step < 0) != (r->step < 0))
		return m;
	m.mover = dir == inward ? v : nb;
	m.land = dir == inward ? nb : v;
	m.from = f->r[m.mover].loc;
	m.to = f->r[m.land].loc;
	for (int i = 0; i < f->n; i++)
		if (f->r[i].alive && f->r[i].loc == m.from) {
			if (f->r[i].moved)
				return (Merge){ INT64_MAX, 0, 0, -1, -1 };
			sum += f->r[i].step;
		}
	m.cost = key(2LL * (r->step < 0 ? -sum : sum));
	return m;
}

static void drop_record(A3pStepRecords *frames, A3pStepRecord *r)
{
	r->alive = 0;
	if (r->pair >= 0)
		frames[r->pair_frame].r[r->pair].alive = 0;
}

static void shortlist(A3pStepRecords *frames)
{
	A3pStepRecords *f = &frames[1];

	while (distinct_locations(f) > 7) {
		int order[A3P_STEP_RECORDS], n = 0, visited[4], nv = 0, stop = 0;
		Merge best = { INT64_MAX, 0, 0, -1, -1 };

		for (int i = 0; i < f->n; i++) {
			int j = n++;

			if (!f->r[i].alive) {
				n--;
				continue;
			}
			for (; j > 0 && cheaper(&f->r[i], &f->r[order[j - 1]]); j--)
				order[j] = order[j - 1];
			order[j] = i;
		}
		for (int i = 0; i < n && nv < 4 && !stop; i++) {
			const A3pStepRecord *r = &f->r[order[i]];
			int skip = 0;

			for (int v = 0; v < nv; v++)
				skip |= r->pair_frame == 1 && r->pair == visited[v];
			if (skip)
				continue;
			visited[nv++] = order[i];
			/* Each record looks toward lower locations first. */
			for (int dir = -1; dir <= 1; dir += 2) {
				Merge m = merge_at(f, order[i], dir);

				if (m.cost < best.cost)
					best = m;
			}
			if (r->pair >= 0 && r->pair_frame == 1 && f->r[r->pair].alive)
				for (int dir = -1; dir <= 1 && !stop; dir += 2) {
					Merge m = merge_at(f, r->pair, dir);

					if (m.cost < best.cost) {
						best = m;
						stop = dir > 0;   /* toward later locations: ends the search */
					}
				}
		}
		if (best.mover >= 0 && best.cost < key(4LL * f->r[order[0]].cost)) {
			int moved_cost = f->r[best.mover].cost, land_cost = f->r[best.land].cost;

			/* Moved records keep their list places, which puts them first at a
			 * lower location and last at a higher one. */
			for (int i = 0; i < f->n; i++) {
				A3pStepRecord *o = &f->r[i];

				if (!o->alive)
					continue;
				if (o->loc == best.from) {
					o->loc = best.to;
					o->moved = 1;
					o->cost += land_cost;
				} else if (o->loc == best.to) {
					o->cost += moved_cost;
				}
			}
		} else {
			drop_record(frames, &f->r[order[0]]);
		}
	}
}

/* F1's records as points. */
static void points(const A3pStepRecords *f, A3pGain *g)
{
	int sum[32] = { 0 }, c = 0, prev = 0, n = 0, loc[32], lev[32];

	for (int i = 0; i < f->n; i++)
		if (f->r[i].alive)
			sum[f->r[i].loc] += f->r[i].step;
	for (int l = 31; l >= 0; l--) {
		int cl;

		c += sum[l];
		cl = c < -6 ? -6 : c > 9 ? 9 : c;
		if (cl != prev) {
			loc[n] = l;
			lev[n++] = cl + 6;
			prev = cl;
		}
	}
	g->num_points = n > 7 ? 7 : n;
	for (int i = 0; i < g->num_points; i++) {
		g->loc[i] = loc[n - 1 - i];
		g->lev[i] = lev[n - 1 - i];
	}
}

void atrac3plus_valley(A3pAnalysis *a, int coded, int shape[2][16])
{
	int nch = a->cfg.channels;

	for (int ch = 0; ch < nch; ch++)
		for (int b = 0; b < 16; b++) {
			A3pStepRecords *fr = a->steps[ch][b];

			/* F1 <- F2 <- F3; pairs follow, a pair in the dropped F1 is gone */
			fr[0] = fr[1];
			fr[1] = fr[2];
			fr[2].n = 0;
			for (int k = 0; k < 2; k++)
				for (int i = 0; i < fr[k].n; i++)
					if (fr[k].r[i].pair >= 0 && --fr[k].r[i].pair_frame < 0)
						fr[k].r[i].pair = -1;
			a->gain[ch][b].pts.num_points = 0;
			if (b < coded) {
				Search sr = { a->hist[ch][b][2], { 0 }, 0, 0, fr, &a->step_order, { 0 }, { 0 } };

				split(&sr);
				shortlist(fr);
				points(&fr[0], &a->gain[ch][b].pts);
			}
		}
	/* stereo: a subband whose channels change alike takes the swap-named
	 * channel's points */
	for (int b = a->cfg.intensity_start > 6 ? a->cfg.intensity_start : 6; nch == 2 && b < coded; b++) {
		double e[2], den, change;

		for (int ch = 0; ch < 2; ch++) {
			e[ch] = 0;
			for (int i = 0; i < SB; i++)
				e[ch] += (double)a->hist[ch][b][2][i] * a->hist[ch][b][2][i];
		}
		den = (double)a->valley_energy[0][b] * e[1];
		change = den == 0 ? -1 : e[0] * a->valley_energy[1][b] / den;
		if (a->valley_change[b] > 0.5 && a->valley_change[b] < 2 && change > 0.5 && change < 2) {
			int named = a->swap_next[b];

			a->gain[!named][b] = a->gain[named][b];
			shape[!named][b] = shape[named][b];
		}
		a->valley_change[b] = (float)change;
		a->valley_energy[0][b] = (float)e[0];
		a->valley_energy[1][b] = (float)e[1];
	}
}
