/*
 * openat3 — the contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * ATRAC3plus gain control: the look-ahead search, the points' tidying, sharing
 * between the channels and smoothing. The valley search is atrac3plus_valley.c.
 *
 * Levels: lev[g] for groups g = 0..32 is the exponent group g is raised by,
 * relative to group 32 (the next frame's first). A point at location g with
 * code lev[g] + 6 marks each change between g and g + 1.
 */

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "atrac3plus_analysis.h"

#define SB 128

/* 1: store the second pass's release total and use it in its release budget. 0:
 * the budget is always 6. */
#define FIX_SECOND_RELEASE_TOTAL 1

static int imin(int a, int b) { return a < b ? a : b; }
static int imax(int a, int b) { return a > b ? a : b; }

/* --- points --- */

int atrac3plus_gain_points(const int *lev, A3pGain *g)
{
	int n = 0;

	for (int i = 0; i < 32; i++)
		if (lev[i] != lev[i + 1]) {
			if (n == 7) {
				g->num_points = 0;
				return -1;
			}
			g->loc[n] = i;
			g->lev[n++] = lev[i] + 6;
		}
	g->num_points = n;
	return n;
}

static void remove_point(A3pGain *g, int i)
{
	for (g->num_points--; i < g->num_points; i++) {
		g->loc[i] = g->loc[i + 1];
		g->lev[i] = g->lev[i + 1];
	}
}

/* Tidies the points: each rule in 7 passes; a removal skips the pair after it. */
void atrac3plus_gain_tidy(A3pGain *g)
{
	for (int rule = 0; rule < 3; rule++)
		for (int pass = 0; pass < 7; pass++) {
			if (rule == 1) {
				if (g->num_points && g->lev[g->num_points - 1] == 6)
					g->num_points--;
				continue;
			}
			for (int i = 0; i + 1 < g->num_points; i++)
				if (rule ? g->loc[i] == g->loc[i + 1] : g->lev[i] == g->lev[i + 1])
					remove_point(g, i);
		}
}

static int gain_of(const A3pGain *g)
{
	return g->num_points ? g->lev[0] - 6 : 0;
}

static int points_equal(const A3pGain *a, const A3pGain *b)
{
	if (a->num_points != b->num_points)
		return 0;
	for (int i = 0; i < a->num_points; i++)
		if (a->loc[i] != b->loc[i] || a->lev[i] != b->lev[i])
			return 0;
	return 1;
}

/* Same non-zero count, different, every location and level within 1. */
static int points_near(const A3pGain *a, const A3pGain *b)
{
	if (a->num_points != b->num_points || !a->num_points || points_equal(a, b))
		return 0;
	for (int i = 0; i < a->num_points; i++)
		if (abs(a->loc[i] - b->loc[i]) > 1 || abs(a->lev[i] - b->lev[i]) > 1)
			return 0;
	return 1;
}

/* The earlier location and the higher level of each pair. */
static void points_merge(A3pGain *dst, const A3pGain *a, const A3pGain *b)
{
	for (int i = 0; i < a->num_points; i++) {
		dst->loc[i] = imin(a->loc[i], b->loc[i]);
		dst->lev[i] = imax(a->lev[i], b->lev[i]);
	}
	dst->num_points = a->num_points;
}

static int changes(const int *lev)
{
	int n = 0;

	for (int g = 0; g < 32; g++)
		n += lev[g] != lev[g + 1];
	return n;
}

/* --- the look-ahead search --- */

typedef struct {
	int n, loc[8], lev[8];
	double frac;                /* the last point's fraction */
	int any;
} List;

/* One pass over group peaks q[0..64]. */
typedef struct {
	const float *q;
	float P[36];                /* pair maxima */
	int best, best1;            /* the largest pair's louder group; of pairs below 32 */
	float early, late, phi;
	float rise;                 /* the attack running level */
	List att, rel;
	float rel_level, first_rel;
	int steep;
} Pass;

typedef struct {
	int b, reduced;
	float sigma, kappa;
	float start;                /* S */
	int budget;                 /* M */
	int *rest_flag;
} Ctx;

static double ratio(float v, float p)
{
	return v > 4 ? (double)p / v : (double)p / 4;
}

/* Step level from a ratio's log2 x. */
static int step_level(const List *l, double x, int reduced)
{
	if (reduced || !l->any || x < 2)
		return (int)floor(x + 0.5);
	return (int)floor(x + l->frac);
}

/* The fraction is x less the step level before its budget cut. */
static void place(List *l, int loc, int level, double x, int k)
{
	l->loc[l->n] = loc;
	l->lev[l->n++] = level;
	l->frac = x - k;
	l->any = 1;
}

static int list_total(const List *l)
{
	int t = 0;

	for (int i = 0; i < l->n; i++)
		t += l->lev[i];
	return t;
}

static int list_first(const List *l)
{
	int f = l->n ? l->loc[0] : 0;

	for (int i = 1; i < l->n; i++)
		f = imin(f, l->loc[i]);
	return f;
}

static void pass_init(Pass *p, const float *q)
{
	float top = -1, top1 = -1;

	memset(p, 0, sizeof(*p));
	p->q = q;
	for (int i = 0; i < 36; i += 2) {
		p->P[i] = p->P[i + 1] = fmaxf(q[i], q[i + 1]);
		if (p->P[i] > top) {
			top = p->P[i];
			p->best = q[i + 1] > q[i] ? i + 1 : i;
		}
		if (i < 32 && p->P[i] > top1) {
			top1 = p->P[i];
			p->best1 = q[i + 1] > q[i] ? i + 1 : i;
		}
	}
	for (int i = 0; i < 16; i++) {
		p->early = fmaxf(p->early, p->P[i]);
		p->late = fmaxf(p->late, p->P[16 + i]);
	}
	p->phi = fmaxf(p->early, p->late);
}

/* S and the attack running level from the carried rest level. */
static float start_level(const Pass *p, float rest)
{
	if (rest > 1.5f * p->early || (rest > p->early && p->late > 1.5f * p->early))
		return p->early;
	return rest;
}

/* Step 1: attacks, forward. */
static void attacks(Pass *p, Ctx *c, int *used, float factor)
{
	float v = p->rise, w = 0;
	int end = imin(p->best, 32);

	for (int i = 0; i < end && p->att.n < 6; i++) {
		v = fmaxf(v, p->q[i]);
		if (!p->att.n) {
			w = fmaxf(i ? w : c->start, p->q[i]);
			if (i > 25)
				v = fminf(v, w);
		}
		if (p->q[i + 1] > factor * v) {
			double x = log2(ratio(v, p->q[i + 1]));
			int k = step_level(&p->att, x, c->reduced), cut;

			if (c->reduced && !p->att.n && *c->rest_flag)
				k = (int)floor(x);
			if (k > 0) {
				if (c->reduced && !p->att.n)
					*c->rest_flag = 0;
				cut = imax(0, imin(k, c->budget - *used));
				place(&p->att, i, cut, x, k);
				*used += cut;
			}
		}
	}
}

/* The release level and the steep end. */
static void release_level(Pass *p)
{
	float a = 0, b = 0;

	for (int g = 32; g < 48; g++) {
		a = fmaxf(a, p->q[g]);
		b = fmaxf(b, p->q[g + 16]);
	}
	p->rel_level = b > 1.75f * a ? a : fmaxf(a, b);
	p->steep = p->rel_level > 1.75f * p->late;
	if (p->steep)
		p->rel_level = p->late;
	p->first_rel = p->rel_level;
}

static float group_max(const float *q, int from, int n)
{
	float m = 0;

	for (int i = 0; i < n; i++)
		m = fmaxf(m, q[from + i]);
	return m;
}

/* Releases, backward, over pair (stride 2) or quad maxima. */
static void releases(Pass *p, const Ctx *c, int stride, float sigma, int *used, int budget)
{
	float v = p->rel_level;

	for (int i = 32; i > p->best1 && p->att.n + p->rel.n < 7; i -= stride) {
		float here = group_max(p->q, i, stride), before = group_max(p->q, i - stride, stride);

		if (i != 32 || !p->steep)
			v = fmaxf(v, here);
		if (before > 1.75f * sigma * v) {
			double x = log2(ratio(v, before));
			int k = step_level(&p->rel, x, c->reduced), loc = i;

			if (k <= 0)
				continue;
			while (loc > i - stride + 1 && p->q[loc - 1] <= here)
				loc--;
			if (!p->rel.n)
				p->first_rel = v;
			place(&p->rel, loc, imax(0, imin(k, budget - *used)), x, k);
			*used += p->rel.lev[p->rel.n - 1];
		}
	}
}

/* Step 4: a steep end raises everything before group 32. */
static void steep_end(Pass *p, const Ctx *c, int plain)
{
	double x;
	int k;

	if (!p->rel.n || !p->steep || !(p->q[32] > 1.75f * p->first_rel))
		return;
	x = log2((double)p->q[32] / p->first_rel);
	k = plain ? (int)floor(x + 0.5) : step_level(&p->att, x, c->reduced);
	if (k <= 0)
		return;
	for (int i = 0; i < p->att.n; i++)
		if (p->att.loc[i] == 31) {
			p->att.lev[i] = k;
			return;
		}
	if (p->att.n + p->rel.n < 7)
		place(&p->att, 31, k, x, k);
}

/* Step 8: an attack at p raises groups <= p, a release groups >= p. */
static void cumulate(const Pass *p, int *lev)
{
	for (int g = 0; g <= 32; g++) {
		lev[g] = 0;
		for (int i = 0; i < p->att.n; i++)
			lev[g] += p->att.loc[i] >= g ? p->att.lev[i] : 0;
		for (int i = 0; i < p->rel.n; i++)
			lev[g] += p->rel.loc[i] <= g ? p->rel.lev[i] : 0;
	}
	for (int g = 0; g <= 32; g++)
		lev[g] -= lev[32];
}

/* Swings of F2 (the busy test). */
static int swings(const float *q)
{
	enum { NONE, RISE, FALL };
	float v = fmaxf(q[31], q[32]);
	int count = 0, event = NONE, counted = NONE, at = -100;

	for (int g = 33; g < 64; g++) {
		float x = q[g];

		if (x > v && x >= 4 * v) {
			/* 3 groups have passed: g - (the event's group) >= 3 */
			if (event != RISE && counted != RISE && g - at >= 3) {
				count++;
				counted = RISE;
			}
			event = RISE;
			at = g;
			v = x;
		} else if (x > v) {
			v = x;
		} else if (v >= 4 * x && event != FALL) {
			if (counted != FALL) {
				count++;
				counted = FALL;
			}
			event = FALL;
			at = g;
			v = x;
		}
	}
	return count;
}

/* Rule 10: the rest level from levels without raises. *last gets the last
 * change's group (0 if none). */
static float rest_level(const Pass *p, const int *lev, float near, int *last)
{
	int l = -1;
	float largest;

	for (int g = 0; g < 32; g++)
		if (lev[g] != lev[g + 1])
			l = g;
	*last = imax(l, 0);
	if (l < 0)
		return p->late < p->phi && near > p->phi ? p->late : p->phi;
	/* The groups after the last change run to group 32. */
	largest = group_max(p->q, l + 1, 32 - l);
	if (lev[l] > lev[l + 1])
		return l < 16 && largest <= near ? p->late : largest;
	return l < 16 && p->first_rel > near && largest < near ? p->late : p->first_rel;
}

/* --- raising quiet runs --- */

enum { FROM_NOTHING, FROM_ATTACK, FROM_RELEASE };     /* how a segment is entered */
enum { TO_ATTACK, TO_RELEASE, TO_END };              /* and left */

typedef struct {
	int s, e, raise, alive;     /* groups s..e-1 */
	double ratio;
	float peak;
} Raise;

typedef struct {
	int s, e, shortest, from, to;
	float peak;
} Run;

typedef struct {
	const float *q;
	int *lev;
	float sigma, phi, mean;
	int changes, stop;
	Raise raise[64];
	int nraise;
} Refine;

static const int shortest_run[3][3] = { { 5, 5, 6 }, { 5, 5, 5 }, { 5, 5, 5 } };

static void raise_levels(int *lev, int s, int e, int k)
{
	for (int g = s; g < e && g <= 32; g++)
		lev[g] += k;
}

/* Passes the run s..e-1 to the raise; lists it for the re-search. */
static void raise_run(Refine *r, const Run *at, int s, int e, Run *list, int *nlist)
{
	const float *q = r->q;
	int *lev = r->lev, k, raised = 0;
	float peak = fmaxf(4, group_max(q, s, e - s));
	double before = ldexp(q[s - 1], lev[s - 1]) / ldexp(peak, lev[s]);
	double after = e > 32 ? q[e] / peak : ldexp(q[e], lev[e]) / ldexp(peak, lev[e - 1]);
	double m = fmin(before, after) / r->sigma;

	k = (int)floor(log2(m));
	if (at->from == FROM_NOTHING && at->to == TO_END && 2 * peak > r->mean)
		k = 0;
	if (k == 1 && peak < 5 && r->phi > 100)
		k = 0;
	if (k > 0 && r->nraise < 64) {
		int n;

		raise_levels(lev, s, e, k);
		n = changes(lev);
		if (n <= 7) {
			r->raise[r->nraise++] = (Raise){ s, e, k, 1, m, peak };
			r->changes = n;
			raised = 1;
		} else {
			raise_levels(lev, s, e, -k);
		}
	}
	if (e - s > 7 && s < 32 && r->changes < 7 && *nlist < 64) {
		Run *l = &list[(*nlist)++];

		*l = (Run){ s, e, at->shortest, at->from, at->to, peak };
		if (raised) {   /* counts as "after release, left by attack" */
			l->shortest = shortest_run[FROM_RELEASE][TO_ATTACK];
			l->from = FROM_RELEASE;
			l->to = TO_ATTACK;
		}
	}
}

/* Quiet runs of groups at->s..at->e-1 (the last segment's may go on to 63):
 * limit * q <= ref. whole: the final run is raised only if it is not the whole
 * range (the re-search). keep0: a final run from group 0 is listed instead. */
static void scan(Refine *r, const Run *at, float limit, float ref, int last, int whole,
                 int keep0, Run *list, int *nlist)
{
	const float *q = r->q;
	int open = -1, g, end = last ? 63 : at->e - 1;

	for (g = at->s; g <= end; g++) {
		if (g >= at->e && open < 0)
			break;
		if (limit * q[g] <= ref) {
			if (open < 0)
				open = g;
			continue;
		}
		if (open < 0)
			continue;
		if (g - 1 > 32)
			break;      /* the run passed group 32: the final run */
		if (g - open > at->shortest && open >= 1 && open <= 32)
			raise_run(r, at, open, g, list, nlist);
		if (r->changes >= 7) {
			r->stop = 1;
			return;
		}
		open = -1;
	}
	if (open < 0)
		return;
	if (keep0 && open == 0 && at->e - 1 < 32) {
		if (at->e > at->shortest && *nlist < 64)
			list[(*nlist)++] = (Run){ 0, at->e, at->shortest, at->from, at->to,
			                          fmaxf(4, group_max(q, 0, at->e)) };
		return;
	}
	if (g - open > at->shortest && open >= 1 && open <= 32 && !(whole && open == at->s && g == at->e))
		raise_run(r, at, open, g, list, nlist);
}

static int longest(const Run *list, int n)
{
	int best = -1;

	for (int i = 0; i < n; i++)
		if (best < 0 || list[i].e - list[i].s > list[best].e - list[best].s)
			best = i;
	return best;
}

/* Step 9 on lev (in place); r->raise gets the kept raises. */
static void refine(Refine *r, const Pass *p, float sigma, int keep0)
{
	const float *q = r->q;
	int *lev = r->lev, sa = 0, from = FROM_NOTHING, nlist = 0, iters;
	Run list[64];

	r->changes = changes(lev);
	r->mean = 0;
	for (int g = 0; g < 32; g++)
		r->mean += q[g] / 32;
	for (int g = 0; g <= 32 && !r->stop; g++) {
		Run seg;
		float peak, ref;
		int to;

		if (g < 32 && lev[g] == lev[g + 1])
			continue;
		to = g == 32 ? TO_END : lev[g] > lev[g + 1] ? TO_ATTACK : TO_RELEASE;
		peak = fmaxf(4, group_max(q, sa, g - sa + 1));
		if (from == FROM_NOTHING)
			ref = to == TO_ATTACK ? p->rise : to == TO_RELEASE ? q[g] : peak;
		else if (from == FROM_ATTACK)
			ref = to == TO_RELEASE ? fminf(q[sa], q[g]) : q[sa];
		else
			ref = to == TO_ATTACK ? peak : to == TO_RELEASE ? q[g] : p->rel_level;
		seg = (Run){ sa, g + 1, shortest_run[from][to], from, to, peak };
		if (g + 1 - sa > seg.shortest)
			scan(r, &seg, (float)(to == TO_END ? 2 * sigma : a3p_run_limit * sigma), ref,
			     to == TO_END, 0, keep0 && from == FROM_NOTHING, list, &nlist);
		from = to == TO_ATTACK ? FROM_ATTACK : FROM_RELEASE;
		sa = g + 1;
	}
	/* re-search the longest listed run, then the longest of its sub-runs */
	iters = imin(3, 7 - r->changes);
	for (int it = 0, i = longest(list, nlist); it < iters && i >= 0 && !r->stop; it++) {
		Run cur = list[i], sub[64];
		int nsub = 0;

		scan(r, &cur, 2 * sigma, cur.peak, 0, 1, 0, sub, &nsub);
		memcpy(list, sub, nsub * sizeof(Run));
		nlist = nsub;
		i = longest(list, nlist);
	}
	/* take raises back while over 7 changes: by length + ratio, then earliest */
	while (changes(lev) > 7) {
		int best = -1;

		for (int i = 0; i < r->nraise; i++)
			if (r->raise[i].alive &&
			    (best < 0 || r->raise[i].e - r->raise[i].s + r->raise[i].ratio <
			                 r->raise[best].e - r->raise[best].s + r->raise[best].ratio))
				best = i;
		if (best < 0)
			break;
		r->raise[best].alive = 0;
		raise_levels(lev, r->raise[best].s, r->raise[best].e, -r->raise[best].raise);
	}
}

/* --- the search of one subband and channel --- */

static void group_peaks(const float *x, float *q, int n)
{
	for (int g = 0; g < n; g++) {
		float m = 4;

		for (int j = 0; j < 4; j++)
			m = fmaxf(m, fabsf(x[4 * g + j]));
		q[g] = m;
	}
}

static double mean_of(const float *v, int from, int to)
{
	double s = 0;

	for (int g = from; g <= to; g++)
		s += v[g];
	return s / (to - from + 1);
}

static void lookahead(A3pAnalysis *a, int ch, int b, int coded)
{
	A3pGainState *st = &a->gain[ch][b];
	const float *x = a->hist[ch][b][1];      /* F1, F2, F3 */
	int c = a->cfg.rate_class, stereo = a->cfg.channels == 2, reduced = a->reduced;
	int second = !reduced && b < coded && (stereo ? c >= 12 && c <= 15 : c <= 15);
	int had = st->pts.num_points > 0, high = 0, used_a = 0, used_r = 0, budget_r;
	int prev_att = st->att_total, prev_rel = st->rel_total, nsw, busy, lev0[33], lev[33], last;
	int first_found;
	float q[65], q2[65], d[2 * SB], sigma = a->sigma[ch][b], kappa = a->kappa[ch][b];
	float fa = 1.5f * sigma, near;
	/* F1's group-peak sums, carried as last frame's F2 sums: they are this
	 * frame's but on the first frame (128) and after the state was given by the
	 * other channel */
	double sum1 = st->sums[0], sum2 = st->sums[1];
	Pass p, p2;
	Ctx cx;

	for (int i = 0; i < st->pts.num_points; i++)
		high = imax(high, st->pts.lev[i] - 6);
	/* F1's group peaks of both passes are kept from last frame's F2; computing
	 * them gives the same. They stay the channel's own when its state is given
	 * by the other (sharing, smoothing, the valley search); carried with that
	 * state, make compare falls from 35 to 20 dB at stereo 48 kbps. */
	group_peaks(x, q, 65);
	for (int i = 0; i < 2 * SB; i++)
		d[i] = (x[i - 1] - x[i]) / 2;    /* x[-1]: F0's last sample */
	group_peaks(d, q2, 64);
	q2[64] = 4;
	st->sums[0] = st->sums[1] = 0;
	for (int g = 32; g < 64; g++) {
		st->sums[0] += q[g];
		st->sums[1] += q2[g];
	}

	/* the previous frame peak; channel 1's follows channel 0's in a near-mono subband */
	st->phi_prev = st->phi;
	if (ch == 1 && a->d[b] > 30) {
		double mean = 0, r;

		for (int i = 0; i < coded; i++)
			mean += a->d[i] / coded;
		r = (double)a->gain[0][b].phi_prev / st->phi_prev;
		if (mean > 30 && r > 0.5 && r < 2)
			st->phi_prev = a->gain[0][b].phi_prev;
	}

	pass_init(&p, q);
	cx = (Ctx){ b, reduced, sigma, kappa, start_level(&p, st->rest), 0, &st->rest_flag };
	/* the attack budget stops at 0 */
	cx.budget = imax(0, (int)log2(65536.0 / st->top));
	p.rise = had ? st->rest : cx.start;
	st->phi = p.phi;
	nsw = swings(q);
	busy = nsw > 3 || st->swings[0] > 3 || st->swings[1] > 3;
	st->swings[1] = st->swings[0];
	st->swings[0] = nsw;

	/* 1: attacks */
	if (b == 0 && c < 27 && kappa >= 10)
		fa = 2.25f * sigma;
	attacks(&p, &cx, &used_a, fa);

	/* 2: subband 0 borrows from subband 1 */
	if (b == 0 && sigma == 1 && kappa <= 15) {
		const A3pGainState *s1 = &a->gain[ch][1];

		/* the highest exponent of the previous frame's points, at least 0 */
		if (!p.att.n && s1->att_count >= 1 && s1->att_total >= 2 && s1->att_first < s1->rel_last &&
		    high + list_total(&p.att) < cx.budget && p.phi > s1->phi) {
			place(&p.att, s1->att_first, 1, 1, 1);   /* fraction 0 */
			used_a++;
		}
		if ((p.att.n == 1 || p.att.n == 2) && list_total(&p.att) <= 2 && p.phi > s1->phi &&
		    used_a < cx.budget && s1->att_total >= 4) {
			int f = 0;

			for (int i = 1; i < p.att.n; i++)
				if (p.att.loc[i] < p.att.loc[f])
					f = i;
			p.att.lev[f]++;
			used_a++;
			if (p.att.n == 1)
				p.att.loc[0] = s1->att_first;
		}
	}
	st->att_count = p.att.n;
	st->att_first = list_first(&p.att);
	st->att_total = list_total(&p.att);

	/* 3, 4: releases, steep end */
	budget_r = 6 + imin(0, prev_att - prev_rel + st->att_total);
	release_level(&p);
	if (p.att.n || kappa <= 15)
		releases(&p, &cx, 2, sigma, &used_r, budget_r);
	steep_end(&p, &cx, 0);

	/* 5: no attacks: over the pair maxima */
	if (!p.att.n) {
		float v = p.rise, s5 = b ? sigma : 2 * sigma;

		for (int i = 0; i < imin(p.best, 30) && p.att.n < 6 - p.rel.n; i += 2) {
			v = fmaxf(v, p.P[i]);
			if (p.P[i + 2] > 1.5f * s5 * v) {
				double xl = log2(ratio(v, p.P[i + 2]));
				int k = step_level(&p.att, xl, reduced);

				if (k > 0) {
					int cut = imax(0, imin(k, cx.budget - used_a));

					place(&p.att, i + 1, cut, xl, k);
					used_a += cut;
				}
			}
		}
		if (p.att.n) {
			st->att_count = p.att.n;
			st->att_first = list_first(&p.att);
			st->att_total = list_total(&p.att);
			budget_r = 6 + imin(0, st->att_total + prev_att - prev_rel);
			used_r = 0;
		}
	}

	/* 6: no releases: over the quad maxima */
	if (!p.rel.n && kappa <= 15) {
		releases(&p, &cx, 4, b ? sigma : 2 * sigma, &used_r, budget_r);
		steep_end(&p, &cx, 0);
	}
	st->rel_last = p.rel.n ? p.rel.loc[p.rel.n - 1] : 31;
	st->rel_total = list_total(&p.rel);
	first_found = p.att.n + p.rel.n > 0;

	/* 7: the second pass, on the differences; its points moved in */
	if (second) {
		int used2 = 0, used2r = 0, budget2, nfa = p.att.n, nfr = p.rel.n, lev2[33];
		Ctx c2 = cx;
		float G[33];

		pass_init(&p2, q2);
		c2.start = start_level(&p2, st->rest2);
		p2.rise = had ? st->rest2 : c2.start;
		attacks(&p2, &c2, &used2, fa);
		budget2 = 6;
		if (FIX_SECOND_RELEASE_TOTAL)
			budget2 += imin(0, st->att_total2 - st->rel_total2 + list_total(&p2.att));
		release_level(&p2);
		if (p2.att.n || kappa <= 15)
			releases(&p2, &c2, 2, sigma, &used2r, budget2);
		steep_end(&p2, &c2, 1);

		cumulate(&p, lev);
		for (int g = 0; g <= 32; g++)
			G[g] = ldexpf(q[g], lev[g]);
		for (int j = 0; j < p2.att.n && p.att.n + p.rel.n < 7; j++) {
			int at = p2.att.loc[j], skip = b == 0 && sum1 > 100000 && sum2 < sum1 / 10;

			for (int i = 0; i < nfa; i++)
				skip |= abs(p.att.loc[i] - at) <= 1;
			if (!skip && ldexp(mean_of(G, 0, at), p2.att.lev[j]) <
			             a3p_insert_factor * mean_of(G, at + 1, 32)) {
				int cut = imax(0, imin(p2.att.lev[j], cx.budget - used_a));

				p.att.loc[p.att.n] = at;
				p.att.lev[p.att.n++] = cut;
				used_a += cut;
			}
		}
		cumulate(&p, lev);
		for (int g = 0; g <= 32; g++)
			G[g] = ldexpf(q[g], lev[g]);
		for (int j = 0; j < p2.rel.n && p.att.n + p.rel.n < 7; j++) {
			int at = p2.rel.loc[j], skip = at < 1;

			for (int i = 0; i < nfr; i++)
				skip |= abs(p.rel.loc[i] - at) <= 1;
			if (!skip && ldexp(mean_of(G, at, 32), p2.rel.lev[j]) < mean_of(G, 0, at - 1)) {
				int cut = imax(0, imin(p2.rel.lev[j], budget_r - used_r));

				p.rel.loc[p.rel.n] = at;
				p.rel.lev[p.rel.n++] = cut;
				used_r += cut;
			}
		}
		/* the second pass's own rest level and totals */
		cumulate(&p2, lev2);
		st->rest2 = rest_level(&p2, lev2, a3p_rest_limit[b] * sigma * p2.late, &last);
		st->att_total2 = list_total(&p2.att);
		st->rel_total2 = list_total(&p2.rel);
	}

	/* 8: cumulative levels; 9: raising quiet runs */
	cumulate(&p, lev0);
	memcpy(lev, lev0, sizeof(lev));
	Refine r = { q, lev, sigma, p.phi, 0, 0, 0, { { 0 } }, 0 };

	if (!busy && second && changes(lev) < 7)
		refine(&r, &p, sigma, !first_found && p.att.n + p.rel.n > 0);
	for (int g = 0; g <= 32; g++)
		lev[g] = imax(-6, imin(9, lev[g] - lev[32]));

	/* 10: the rest level, from the levels before the raises */
	near = a3p_rest_limit[b] * sigma * p.late;
	st->rest = rest_level(&p, lev0, near, &last);
	st->rest_flag = 0;
	for (int i = 0; i < r.nraise; i++) {
		const Raise *ra = &r.raise[i];

		if (ra->alive && ra->e - 1 > 32 && ra->s >= last + 1) {
			st->rest = fminf(st->rest, ra->peak);
			st->rest_flag = 1;
			last = ra->s - 1;
		}
	}

	/* 11: the top gained peak; 12: the points */
	st->top = 0;
	for (int g = 0; g < 32; g++)
		st->top = fmaxf(st->top, ldexpf(q[g], lev[g]));
	if (atrac3plus_gain_points(lev, &st->pts) < 0) {
		float rest = p.late < p.phi && near > p.phi ? p.late : p.phi;

		st->att_total = st->rel_total = st->att_count = st->att_first = st->rel_last = 0;
		st->rest_flag = 0;
		st->top = p.phi;
		st->rest = rest;
		if (second) {
			float n2 = a3p_rest_limit[b] * sigma * p2.late;

			st->rest2 = p2.late < p2.phi && n2 > p2.phi ? p2.late : p2.phi;
			st->att_total2 = st->rel_total2 = 0;
		}
	}
}

/* --- sharing between channels (joint stereo) --- */

/* Channel from gives its subband state to the other. */
static void give(A3pAnalysis *a, int from, int b, int shape[2][16])
{
	a->gain[!from][b] = a->gain[from][b];
	shape[!from][b] = shape[from][b];
}

static void share(A3pAnalysis *a, int shape[2][16])
{
	int c = a->cfg.rate_class, near[16], marks[16];
	double lambda = c < 19 ? 20 : c < 23 ? 30 : 40;

	for (int b = 0; b < 16; b++) {
		const A3pGainState *s0 = &a->gain[0][b], *s1 = &a->gain[1][b];
		int g0 = gain_of(&s0->pts), g1 = gain_of(&s1->pts);

		near[b] = g0 - g1 < 2 || g0 < 1 || (s0->phi_prev >= s1->phi_prev && s1->phi_prev < 32768);
	}
	for (int b = 0; b < 16; b++) {
		int s;

		if (!near[b])
			continue;
		s = a->d[b] > lambda;
		if (!s && a->d[b] > a3p_share_diff[b] && b > a->cfg.intensity_start) {
			int lo = b == 15 ? 13 : b - 1;

			s = a->gain_marks[lo] && a->gain_marks[lo + 1] && a->gain_marks[lo + 2];
		}
		if (s)
			give(a, a->gain[1][b].pts.num_points < a->gain[0][b].pts.num_points, b, shape);
	}
	for (int b = 0; b < 16; b++) {
		marks[b] = points_equal(&a->gain[0][b].pts, &a->gain[1][b].pts);
		if (near[b] && !marks[b] && a->d[b] >= a3p_share_second * lambda &&
		    a->d_prev[b] >= a3p_share_second * lambda) {
			give(a, a->gain[1][b].pts.num_points < a->gain[0][b].pts.num_points, b, shape);
			marks[b] = 1;
		}
	}
	memcpy(a->gain_marks, marks, sizeof(marks));
}

/* --- smoothing --- */

/* "fewer" has one point fewer than "more", at its locations, with like steps. */
static int one_more(const A3pGain *f, const A3pGain *m)
{
	int idx[7], n = f->num_points;

	if (n < 2 || m->num_points != n + 1)
		return 0;
	for (int i = 0; i < n; i++) {
		idx[i] = -1;
		for (int j = 0; j < m->num_points; j++)
			if (m->loc[j] == f->loc[i])
				idx[i] = j;
		if (idx[i] < 0)
			return 0;
	}
	for (int i = 0; i + 1 < n; i++)
		if (abs((f->lev[i + 1] - f->lev[i]) - (m->lev[idx[i + 1]] - m->lev[idx[i]])) > 1)
			return 0;
	return abs(f->lev[0] - m->lev[0]) <= 1 && abs(f->lev[n - 1] - m->lev[n]) <= 1;
}

/* Subband 0 takes subband 1's strongest step. */
static void subband0_attack(A3pAnalysis *a, int ch, int coded)
{
	const A3pGain *g1 = &a->gain[ch][1].pts;
	A3pGain *g0 = &a->gain[ch][0].pts;
	int step = 0, loc = 0, n = g0->num_points, rising = 0;

	for (int i = 0; i + 1 < g1->num_points; i++)
		if (g1->lev[i] - g1->lev[i + 1] > step) {
			step = g1->lev[i] - g1->lev[i + 1];
			loc = g1->loc[i];
		}
	if (g1->num_points && g1->lev[g1->num_points - 1] - 6 > step) {
		step = g1->lev[g1->num_points - 1] - 6;
		loc = g1->loc[g1->num_points - 1];
	}
	if (step <= 1 || gain_of(g0) >= 3)
		return;
	for (int s = 2; s <= 3 && s < coded; s++) {
		const A3pGain *g = &a->gain[ch][s].pts;
		int hit = 0;

		for (int i = 0; i < g->num_points; i++)
			hit |= abs(g->loc[i] - loc) <= 1;
		if (!hit)
			return;
	}
	for (int i = 0; i + 1 < n; i++)
		rising |= g0->lev[i + 1] > g0->lev[i];
	if (!n) {
		if (a->cfg.channels == 2 && gain_of(&a->gain[!ch][1].pts) > 1)
			*g0 = (A3pGain){ 1, { 7 }, { loc } };
	} else if (n < 7 && loc < g0->loc[0]) {
		memmove(g0->lev + 1, g0->lev, n * sizeof(int));
		memmove(g0->loc + 1, g0->loc, n * sizeof(int));
		g0->loc[0] = loc;
		g0->lev[0] = imin(15, g0->lev[1] + 1);
		g0->num_points++;
	} else if (n < 7 && loc > g0->loc[n - 1]) {
		for (int i = 0; i < n; i++)
			g0->lev[i] = imin(15, g0->lev[i] + 1);
		g0->loc[n] = loc;
		g0->lev[n] = 7;
		g0->num_points++;
	} else if (loc <= 7 && !rising && g0->lev[n - 1] > 5 && abs(loc - g0->loc[0]) <= 1) {
		g0->lev[0] = imin(15, g0->lev[0] + 1);
	}
	atrac3plus_gain_tidy(g0);
}

static float peak_of(const float *x, const float *w)
{
	float m = 0;

	for (int i = 0; i < 2 * SB; i++)
		m = fmaxf(m, fabsf(w ? x[i] * w[i] : x[i]));
	return m;
}

static float gained_peak(const A3pAnalysis *a, int ch, int b)
{
	float w[2 * SB];
	const float *x = a->hist[ch][b][0];

	return atrac3plus_gain_window(&a->out.ch[ch].gain_prev[b], &a->gain[ch][b].pts, w)
	       ? peak_of(x, w) : peak_of(x, NULL);
}

/* no subband's gained peak far over its plain one, or over 65536. */
static void overflow_limit(A3pAnalysis *a, int coded, int shape[2][16])
{
	int nch = a->cfg.channels;

	for (int b = 0; b < coded; b++) {
		float plain[2], gained[2];
		int on[2], equal = nch == 2 && points_equal(&a->gain[0][b].pts, &a->gain[1][b].pts);

		for (int ch = 0; ch < nch; ch++) {
			on[ch] = a->gain[ch][b].pts.num_points || a->out.ch[ch].gain_prev[b].num_points;
			plain[ch] = peak_of(a->hist[ch][b][0], NULL);
			gained[ch] = gained_peak(a, ch, b);
		}
		if (nch == 2) {
			int lo = plain[0] < plain[1] ? 0 : 1, hi = !lo;

			if (plain[lo] * a3p_peak_factor > plain[hi])
				plain[0] = plain[1] = fmaxf(plain[0], plain[1]);
			if (gained[hi] > a3p_gained_low * gained[lo] && gained[hi] < a3p_peak_factor * gained[lo])
				gained[0] = gained[1] = fmaxf(gained[0], gained[1]);
		}
		for (int ch = 0; ch < nch; ch++) {
			A3pGain *g = &a->gain[ch][b].pts;

			for (int it = 0; on[ch] && it < 2 && g->num_points &&
			                 (gained[ch] > 65536 || gained[ch] > 8 * plain[ch]); it++) {
				int i = 0;

				while (i + 1 < g->num_points && g->lev[i] <= g->lev[i + 1])
					i++;
				if (i + 1 < g->num_points || g->lev[i] > 6)
					g->lev[i]--;
				else
					break;
				atrac3plus_gain_tidy(g);
				gained[ch] = gained_peak(a, ch, b);
			}
		}
		if (equal && !points_equal(&a->gain[0][b].pts, &a->gain[1][b].pts))
			give(a, gain_of(&a->gain[1][b].pts) < gain_of(&a->gain[0][b].pts), b, shape);
	}
}

static void smooth(A3pAnalysis *a, int coded, int shape[2][16])
{
	int nch = a->cfg.channels;

	/* 1: the channels made alike */
	for (int b = 0; nch == 2 && b < coded; b++) {
		A3pGain *g0 = &a->gain[0][b].pts, *g1 = &a->gain[1][b].pts;
		int more = g1->num_points > g0->num_points;
		A3pGain *m = more ? g1 : g0, *f = more ? g0 : g1;

		if (one_more(f, m))
			*f = *m;
		if (points_near(g0, g1)) {
			points_merge(g0, g0, g1);
			*g1 = *g0;
			atrac3plus_gain_tidy(g0);
			atrac3plus_gain_tidy(g1);
		}
	}
	/* 2: the subbands made alike */
	for (int ch = 0; ch < nch; ch++) {
		if (coded > 1)
			subband0_attack(a, ch, coded);
		for (int b = 2; b + 1 < coded; b++) {
			A3pGain *g = &a->gain[ch][b].pts, *n = &a->gain[ch][b + 1].pts;

			if (points_near(g, n)) {
				points_merge(g, g, n);
				atrac3plus_gain_tidy(g);
			}
		}
	}
	overflow_limit(a, coded, shape);
}

/* --- a block's gain control --- */

void atrac3plus_gain(A3pAnalysis *a, int coded, int shape[2][16])
{
	int c = a->cfg.rate_class, nch = a->cfg.channels;

	if (a->cfg.mode == A3P_MODE_LFE)
		return;
	int sharing = a->cfg.mode == A3P_MODE_JOINT && c < 24 && !a->cfg.h;

	if (a->cfg.h) {
		atrac3plus_valley(a, coded, shape);
	} else {
		for (int ch = 0; ch < nch; ch++)
			for (int b = 15; b >= 0; b--)
				lookahead(a, ch, b, coded);
		if (sharing)
			share(a, shape);
	}
	if (!a->reduced && (nch == 1 ? c <= 15 : c <= 19))
		smooth(a, coded, shape);
	/* The gain-shared marks (handed over) are the sharing's only; without
	 * sharing they stay 0 (as they start), even where both channels' points are
	 * equal. Marking those instead, make compare's stereo agreement falls
	 * (noise at 256 kbps: 73% against 100%). */
}
