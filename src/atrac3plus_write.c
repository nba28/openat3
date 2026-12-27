/*
 * openat3 — the contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * ATRAC3plus section writers. Each section is the exact inverse of FFmpeg's
 * reader (libavcodec/atrac3plus.c): every coding mode the reader offers is
 * written to a counting writer, the cheapest is kept (the first on a tie) and
 * written. A coding that cannot represent the values is marked by an impossible
 * bit count, so it is never kept.
 */

#include <assert.h>
#include <stdlib.h>
#include <string.h>

#include "atrac3plus_code.h"

#define NONE (1 << 24)   /* bit count of a coding that cannot be used */

static void fail(BitWriter *bw)
{
	bw->pos += NONE;
	bw->overflow = 1;
}

static void put_vlc(BitWriter *bw, const Huff *h, int sym)
{
	if (!huff_put(bw, h, sym))
		fail(bw);
}

/* Bits needed for values 0..range. */
static int width(int range)
{
	int w = 0;

	while (range >> w)
		w++;
	return w;
}

static int log2i(unsigned v)
{
	int n = 0;

	while (v >>= 1)
		n++;
	return n;
}

/* Keeps the cheapest of a series of candidate codings. */
typedef struct {
	long best;
	int found;
} Cheapest;

static int cheaper_bits(Cheapest *c, long bits)
{
	if (bits >= NONE || (c->found && bits >= c->best))
		return 0;
	c->best = bits;
	c->found = 1;
	return 1;
}

static int cheaper(Cheapest *c, const BitWriter *cnt)
{
	return cheaper_bits(c, (long)cnt->pos);
}

int a3p_put_flags(BitWriter *bw, const int *f, int n)
{
	size_t start = bw->pos;
	int any = 0, all = 1;

	for (int i = 0; i < n; i++) {
		any |= f[i] != 0;
		all &= f[i] != 0;
	}
	bw_put(bw, any, 1);
	if (any) {
		bw_put(bw, !all, 1);
		for (int i = 0; i < n && !all; i++)
			bw_put(bw, f[i] != 0, 1);
	}
	return (int)(bw->pos - start);
}

void a3p_block_set_used(A3pBlockCode *b)
{
	int u;

	for (u = b->nq; u > 0; u--)
		if (b->ch[0].wl[u - 1] || (b->nch == 2 && b->ch[1].wl[u - 1]))
			break;
	b->used = u;
}

/* --- word lengths (decode_channel_wordlen) --- */

/* How many of a row's n values fill mode f codes (num_coded_units), and
 * its split; -1 if the fill mode cannot code the row. */
static int fill_count(const int *row, int n, int ch, int f, int *split)
{
	int c = n, z = 0, o = 0;

	*split = 0;
	switch (f) {
	case 1:
		while (c > 0 && !row[c - 1])
			c--;
		break;
	case 2:
		while (c > 0 && (row[c - 1] == 1 || (ch && !row[c - 1])))
			c--;
		break;
	case 3:
		for (; c > 0 && !row[c - 1]; c--)
			z++;
		for (; c > 0 && row[c - 1] == 1; c--)
			o++;
		if (!ch) {
			if (z < 1 || z > 4)
				return -1;
			*split = z;
		} else {
			if (o < 3)
				return -1;
			*split = o > 6 ? 6 : o;
			c += o - *split;
		}
		break;
	}
	return c > 31 && f ? -1 : c;
}

typedef struct {
	int mode, row, fill, n, split, vlc;
	int pos, bits, min;   /* mode 1, channel 0 */
	int pairs, shape;     /* mode 2, channel 0 */
} WlCode;

/* The values the reader predicts for shape coding (unpack_vq_shape). */
static void unpack_shape(int start, const int8_t *shape, int *dst, int n)
{
	for (int i = 0; i < n; i++)
		dst[i] = i < 3 ? start : start - shape[atrac3p_qu_num_to_seg[i] - 1];
}

static void wl_emit(BitWriter *bw, const A3pBlockCode *b, int ch, const WlCode *c, const int *row)
{
	const int *w = b->ch[ch].wl, *w0 = b->ch[0].wl;
	const Huff *h = &atrac3p_wl_huff[c->vlc];
	int pred[32];

	bw_put(bw, c->mode, 2);
	if (!c->mode) {
		for (int u = 0; u < b->nq; u++)
			bw_put(bw, w[u], 3);
		return;
	}
	if ((c->mode == 1 && !ch) || c->mode == 3)
		bw_put(bw, c->row, 2);
	bw_put(bw, c->fill, 2);
	if (c->fill) {
		bw_put(bw, c->n, 5);
		if (c->fill == 3)
			bw_put(bw, c->split - 1 - 2 * ch, 2);
	}
	if (c->n) {
		if (c->mode == 1 && !ch) {
			bw_put(bw, c->pos, 5);
			bw_put(bw, c->bits, 2);
			bw_put(bw, c->min, 3);
			for (int i = 0; i < c->n; i++)
				bw_put(bw, i < c->pos ? row[i] : row[i] - c->min, i < c->pos ? 3 : c->bits);
		} else if (c->mode == 1 || (c->mode == 2 && ch)) {
			bw_put(bw, c->vlc, 2);
			for (int i = 0; i < c->n; i++) {
				int d = w[i] - w0[i];

				if (c->mode == 2 && i)
					d -= w[i - 1] - w0[i - 1];
				put_vlc(bw, h, d & 7);
			}
		} else if (c->mode == 2) {
			int start = row[32];  /* group 0's mean, kept past the row */

			bw_put(bw, c->pairs, 1);
			bw_put(bw, c->vlc, 1);
			bw_put(bw, start, 3);
			bw_put(bw, c->shape, 4);
			unpack_shape(start, atrac3p_wl_shapes[start][c->shape], pred, c->n);
			for (int i = 0; i < c->n; i++) {
				if (c->pairs && i + 1 < c->n && !(i & 1)) {
					int zero = !((w[i] - pred[i]) & 7) && !((w[i + 1] - pred[i + 1]) & 7);

					bw_put(bw, zero, 1);
					if (zero) {
						i++;
						continue;
					}
				}
				put_vlc(bw, h, (w[i] - pred[i]) & 7);
			}
		} else {
			bw_put(bw, c->vlc, 2);
			bw_put(bw, row[0], 3);
			for (int i = 1; i < c->n; i++)
				put_vlc(bw, h, (row[i] - row[i - 1]) & 7);
		}
	}
	if (c->fill == 2 && ch)
		for (int u = c->n; u < b->nq; u++)
			bw_put(bw, row[u], 1);
}

/* The bits wl_emit writes for candidate c. */
static long wl_count(const A3pBlockCode *b, int ch, const WlCode *c, const int *row)
{
	BitWriter cnt = a3p_counter();

	wl_emit(&cnt, b, ch, c, row);
	return (long)cnt.pos;
}

/* The bits around a candidate's values: mode, row, fill mode with its counts,
 * and a fill's flags. */
static long wl_frame(const A3pBlockCode *b, int ch, const WlCode *c)
{
	int row = (c->mode == 1 && !ch) || c->mode == 3 ? 2 : 0;

	return 2 + row + 2 + (c->fill ? 5 : 0) + (c->fill == 3 ? 2 : 0) + (c->fill == 2 && ch ? b->nq - c->n : 0);
}

/* sum[v][i]: the bits of the first i of n symbols in word-length table v; NONE
 * once a symbol has no code there. */
static void wl_sums(const int *sym, int n, long sum[4][33])
{
	for (int v = 0; v < 4; v++) {
		sum[v][0] = 0;
		for (int i = 0; i < n; i++) {
			int len = huff_len(&atrac3p_wl_huff[v], sym[i]);

			sum[v][i + 1] = len && sum[v][i] < NONE ? sum[v][i] + len : NONE;
		}
	}
}

/* Tries candidate c, which takes bits bits, keeping it in best if cheaper. The
 * search prices most candidates without writing them; make sanitize checks
 * every price against wl_emit. */
static void wl_try(Cheapest *cost, WlCode *best, const WlCode *c, long bits, const A3pBlockCode *b,
                   int ch, const int *row, int *best_row)
{
#ifdef OPENAT3_CHECK_PRICES
	assert(bits < NONE ? bits == wl_count(b, ch, c, row) : wl_count(b, ch, c, row) >= NONE);
#else
	(void)b;
	(void)ch;
#endif
	if (cheaper_bits(cost, bits)) {
		*best = *c;
		memcpy(best_row, row, 33 * sizeof(int));
	}
}

/* Row k of a channel's word lengths: minus the reader's weights; 0 if a
 * value would be negative. */
static int wl_row(const A3pBlockCode *b, int ch, int k, int *row)
{
	for (int u = 0; u < b->nq; u++) {
		row[u] = b->ch[ch].wl[u] - (k ? atrac3p_wl_weights[3 * ch + k - 1][u] : 0);
		if (row[u] < 0)
			return 0;
	}
	for (int u = b->nq; u < 33; u++)
		row[u] = 0;
	return 1;
}

int a3p_put_wordlens(BitWriter *bw, const A3pBlockCode *b, int ch)
{
	const int *w = b->ch[ch].wl, *w0 = b->ch[0].wl;
	Cheapest cost = { 0, 0 };
	WlCode best = { 0 }, c;
	int row[33], best_row[33], sym[32], n, split, nq = b->nq;
	long sum[4][33];

	wl_row(b, ch, 0, row);
	wl_try(&cost, &best, &best, wl_count(b, ch, &best, row), b, ch, row, best_row);
	if (b->tonal)
		goto out;
	/* mode 1 */
	if (ch) {
		for (int i = 0; i < nq; i++)
			sym[i] = (w[i] - w0[i]) & 7;
		wl_sums(sym, nq, sum);
		for (int f = 0; f < 4; f++) {
			if ((n = fill_count(row, nq, ch, f, &split)) < 0)
				continue;
			for (int v = 0; v < 4; v++) {
				c = (WlCode){ .mode = 1, .fill = f, .n = n, .split = split, .vlc = v };
				wl_try(&cost, &best, &c, wl_frame(b, ch, &c) + (n ? 2 + sum[v][n] : 0), b, ch, row, best_row);
			}
		}
	} else if (!b->profile_r) {
		for (int k = 0; k < 4; k++) {
			if (!wl_row(b, ch, k, row))
				continue;
			for (int f = 0; f < 4; f++) {
				if ((n = fill_count(row, nq, ch, f, &split)) < 1)
					continue;
				for (int bits = 0; bits < 4; bits++) {
					int t = n, lo = 8, hi = -1;

					if (bits < 3)
						for (; t > 0; t--) {
							int l = lo < row[t - 1] ? lo : row[t - 1];
							int h = hi > row[t - 1] ? hi : row[t - 1];

							if (h - l > (1 << bits) - 1)
								break;
							lo = l;
							hi = h;
						}
					if (t > 31)
						continue;
					c = (WlCode){ .mode = 1, .row = k, .fill = f, .n = n, .split = split,
					              .pos = t, .bits = bits, .min = t < n ? lo : 0 };
					wl_try(&cost, &best, &c, wl_frame(b, ch, &c) + 10 + 3 * t + bits * (n - t), b, ch, row,
					       best_row);
				}
			}
		}
	}
	/* mode 2 */
	wl_row(b, ch, 0, row);
	if (ch) {
		for (int i = 0; i < nq; i++)
			sym[i] = (w[i] - w0[i] - (i ? w[i - 1] - w0[i - 1] : 0)) & 7;
		wl_sums(sym, nq, sum);
		for (int f = 0; f < 4; f++) {
			if ((n = fill_count(row, nq, ch, f, &split)) < 0)
				continue;
			for (int v = 0; v < 4; v++) {
				c = (WlCode){ .mode = 2, .fill = f, .n = n, .split = split, .vlc = v };
				wl_try(&cost, &best, &c, wl_frame(b, ch, &c) + (n ? 2 + sum[v][n] : 0), b, ch, row, best_row);
			}
		}
	} else if (!b->profile_r) {
		int mean[10], total[10] = { 0 }, pred[32];

		/* the block's shape groups, each over its full size: units past
		 * the block's count 0 */
		for (int u = 0; u < nq; u++)
			total[atrac3p_qu_num_to_seg[u]] += row[u];
		for (int g = 0; g < 10; g++)
			mean[g] = (int)((double)total[g] / (g == 9 ? 5 : 3) + 0.5);
		row[32] = mean[0];
		for (int f = 0; f < 4; f++) {
			int groups, shape = 0, bad = 0;
			long dist = -1;

			if ((n = fill_count(row, nq, ch, f, &split)) < 1)
				continue;
			groups = atrac3p_qu_num_to_seg[n - 1] + 1;
			for (int s = 0; s < 16; s++) {
				long d = 0;

				for (int g = 1; g < groups; g++) {
					long e = atrac3p_wl_shapes[mean[0]][s][g - 1] - (mean[0] - mean[g]);
					d += e * e;
				}
				if (dist < 0 || d < dist) {
					dist = d;
					shape = s;
				}
			}
			unpack_shape(mean[0], atrac3p_wl_shapes[mean[0]][shape], pred, n);
			for (int i = 0; i < n; i++) {
				int d = (row[i] - pred[i]) & 7;
				bad |= d >= 3 && d <= 5;
			}
			if (bad)
				continue;
			for (int pairs = 0; pairs < 2; pairs++)
				for (int v = 0; v < 2; v++) {
					c = (WlCode){ .mode = 2, .fill = f, .n = n, .split = split, .vlc = v,
					              .pairs = pairs, .shape = shape };
					wl_try(&cost, &best, &c, wl_count(b, ch, &c, row), b, ch, row, best_row);
				}
		}
	}
	/* mode 3 */
	for (int k = 0; k < 4; k++) {
		if (!wl_row(b, ch, k, row))
			continue;
		for (int i = 1; i < nq; i++)
			sym[i] = (row[i] - row[i - 1]) & 7;
		wl_sums(sym + 1, nq - 1, sum);
		for (int f = 0; f < 4; f++) {
			if ((n = fill_count(row, nq, ch, f, &split)) < 0)
				continue;
			for (int v = 0; v < 4; v++) {
				c = (WlCode){ .mode = 3, .row = k, .fill = f, .n = n, .split = split, .vlc = v };
				wl_try(&cost, &best, &c, wl_frame(b, ch, &c) + (n ? 5 + sum[v][n - 1] : 0), b, ch, row, best_row);
			}
		}
	}
out:
	{
		size_t start = bw->pos;

		wl_emit(bw, b, ch, &best, best_row);
		return (int)(bw->pos - start);
	}
}

/* --- scale factors (decode_channel_sf_idx) --- */

typedef struct {
	int mode, row, vlc;
	int pos, bits, min;   /* mode 1 */
} SfCode;

typedef struct {
	int row[4][32];       /* rows 0-2: weighted indexes; 3: shape residuals */
	int valid[4];
	int start, shape;     /* row 3's prediction */
} SfRows;

static void sf_rows(const A3pBlockCode *b, SfRows *r)
{
	const int *s = b->ch[0].sf;
	int n = b->used, sum[10] = { 0 }, mean[10], groups, pred[32];
	long dist = -1;

	for (int k = 0; k < 3; k++) {
		r->valid[k] = 1;
		for (int u = 0; u < n; u++) {
			r->row[k][u] = s[u] + (k ? atrac3p_sf_weights[k - 1][u] : 0);
			r->valid[k] &= r->row[k][u] <= 63;
		}
	}
	/* The block's shape groups, each over its full size (3 units, the
	 * tenth 5): units past the used ones count with their own index, those
	 * past the block's units are 0 (atrac3plus_alloc.c). */
	for (int u = 0; u < 32; u++)
		sum[atrac3p_qu_num_to_seg[u]] += s[u];
	for (int g = 0; g < 10; g++)
		mean[g] = (int)((double)sum[g] / (g == 9 ? 5 : 3) + 0.5);
	r->start = mean[0];
	r->shape = 0;
	groups = n ? atrac3p_qu_num_to_seg[n - 1] + 1 : 0;
	for (int sh = 0; sh < 64; sh++) {
		long d = 0;

		for (int g = 1; g < groups; g++) {
			long e = atrac3p_sf_shapes[sh][g - 1] - (mean[0] - mean[g]);
			d += e * e;
		}
		if (dist < 0 || d < dist) {
			dist = d;
			r->shape = sh;
		}
	}
	unpack_shape(r->start, atrac3p_sf_shapes[r->shape], pred, n);
	for (int u = 0; u < n; u++)
		r->row[3][u] = ((s[u] - pred[u] + 32) & 63) - 32;
	r->valid[3] = 1;
}

static void sf_emit(BitWriter *bw, const A3pBlockCode *b, int ch, const SfCode *c, const SfRows *r)
{
	const int *s = b->ch[ch].sf, *s0 = b->ch[0].sf, *v = r ? r->row[c->row] : NULL;
	int n = b->used;

	bw_put(bw, c->mode, 2);
	if (c->mode == 0) {
		for (int u = 0; u < n; u++)
			bw_put(bw, s[u], 6);
		return;
	}
	if (ch) {
		const Huff *h = &atrac3p_sf_huff[c->vlc];

		if (c->mode == 3)
			return;
		bw_put(bw, c->vlc, 2);
		for (int u = 0; u < n; u++) {
			int d = s[u] - s0[u];

			if (c->mode == 2 && u)
				d -= s[u - 1] - s0[u - 1];
			put_vlc(bw, h, d & 63);
		}
		return;
	}
	if (c->mode != 2)
		bw_put(bw, c->row, 2);
	if (c->mode != 1)
		bw_put(bw, c->vlc, 2);
	if (c->row == 3 || c->mode == 2) {
		bw_put(bw, r->start, 6);
		bw_put(bw, r->shape, 6);
	}
	if (c->mode == 1) {
		int head = c->row == 3 ? 4 : 6, off = c->row == 3 ? 7 : 0;

		bw_put(bw, c->pos, 5);
		bw_put(bw, c->bits, c->row == 3 ? 2 : 3);
		bw_put(bw, c->min + off, head);
		for (int u = 0; u < n; u++)
			bw_put(bw, u < c->pos ? v[u] + off : v[u] - c->min, u < c->pos ? head : c->bits);
	} else if (c->mode == 2) {
		for (int u = 0; u < n; u++)
			put_vlc(bw, &atrac3p_sf_huff[4 + c->vlc], v[u] & 15);
	} else if (c->row == 3) {
		bw_put(bw, v[0] + 8, 4);
		for (int u = 1; u < n; u++)
			put_vlc(bw, &atrac3p_sf_huff[4 + c->vlc], (v[u] - v[u - 1]) & 15);
	} else {
		bw_put(bw, v[0], 6);
		for (int u = 1; u < n; u++)
			put_vlc(bw, &atrac3p_sf_huff[c->vlc], (v[u] - v[u - 1]) & 63);
	}
}

static void sf_try(Cheapest *cost, SfCode *best, const SfCode *c, const A3pBlockCode *b, int ch,
                   const SfRows *r)
{
	BitWriter cnt = a3p_counter();

	sf_emit(&cnt, b, ch, c, r);
	if (cheaper(cost, &cnt))
		*best = *c;
}

static int in_range(const int *v, int n, int lo, int hi)
{
	for (int i = 0; i < n; i++)
		if (v[i] < lo || v[i] > hi)
			return 0;
	return 1;
}

int a3p_put_scalefactors(BitWriter *bw, const A3pBlockCode *b, int ch)
{
	SfRows r;
	Cheapest cost = { 0, 0 };
	SfCode best = { 0 }, c;
	int n = b->used;
	size_t start = bw->pos;

	if (!n)
		return 0;
	sf_try(&cost, &best, &best, b, ch, NULL);
	if (ch) {
		for (int mode = 1; mode < 4; mode++)
			for (int v = 0; v < (mode == 3 ? 1 : 4); v++) {
				if (mode == 3 && memcmp(b->ch[0].sf, b->ch[1].sf, n * sizeof(int)))
					continue;
				c = (SfCode){ .mode = mode, .vlc = v };
				sf_try(&cost, &best, &c, b, ch, NULL);
			}
		sf_emit(bw, b, ch, &best, NULL);
		return (int)(bw->pos - start);
	}
	sf_rows(b, &r);
	/* mode 1 */
	for (int k = 0; k < 3; k++) {
		if (!r.valid[k])
			continue;
		for (int bits = 0; bits < 7; bits++) {
			int t = n, lo = 64, hi = -1;

			if (bits < 6)
				for (; t > 0; t--) {
					int l = lo < r.row[k][t - 1] ? lo : r.row[k][t - 1];
					int h = hi > r.row[k][t - 1] ? hi : r.row[k][t - 1];

					if (h - l > (1 << bits) - 1)
						break;
					lo = l;
					hi = h;
				}
			if (t > 31)
				continue;
			c = (SfCode){ .mode = 1, .row = k, .pos = t, .bits = bits, .min = t < n ? lo : 0 };
			sf_try(&cost, &best, &c, b, ch, &r);
		}
	}
	for (int h = 0; h < n && h < 32; h++) {
		const int *v = r.row[3];
		int lo = 99, hi = -99;

		if (!in_range(v, h, -7, 8))
			break;
		for (int u = h; u < n; u++) {
			lo = v[u] < lo ? v[u] : lo;
			hi = v[u] > hi ? v[u] : hi;
		}
		if (lo < -7 || lo > 8 || hi - lo > 7)
			continue;
		c = (SfCode){ .mode = 1, .row = 3, .pos = h, .bits = width(hi - lo), .min = lo };
		sf_try(&cost, &best, &c, b, ch, &r);
	}
	/* mode 2 */
	if (in_range(r.row[3], n, -7, 7))
		for (int v = 0; v < 4; v++) {
			c = (SfCode){ .mode = 2, .row = 3, .vlc = v };
			sf_try(&cost, &best, &c, b, ch, &r);
		}
	/* mode 3 */
	for (int k = 0; k < 4; k++) {
		if (!r.valid[k])
			continue;
		if (k == 3) {
			int ok = r.row[3][0] >= -8 && r.row[3][0] <= 7;

			for (int u = 1; u < n; u++)
				ok &= abs(r.row[3][u] - r.row[3][u - 1]) <= 7;
			if (!ok)
				continue;
		}
		for (int v = 0; v < 4; v++) {
			c = (SfCode){ .mode = 3, .row = k, .vlc = v };
			sf_try(&cost, &best, &c, b, ch, &r);
		}
	}
	sf_emit(bw, b, ch, &best, &r);
	return (int)(bw->pos - start);
}

/* --- code tables (decode_code_table_indexes) --- */

/* A unit's code table state: 1 coded, 2 the copy/silent flag, 0 nothing. */
static int ct_state(const A3pBlockCode *b, int ch, int u)
{
	if (b->ch[ch].wl[u])
		return 1;
	return ch && b->ch[0].wl[u] ? 2 : 0;
}

static void ct_emit(BitWriter *bw, const A3pBlockCode *b, int ch, int mode, int count)
{
	const A3pChanCode *c = &b->ch[ch];
	int full = b->full_table, mask = full ? 7 : 3, pred = 0;
	const Huff *vlc = &atrac3p_ct_huff[full], *delta = &atrac3p_ct_huff[full ? 2 : 0];
	const Huff *diff = &atrac3p_ct_huff[full ? 3 : 0];

	bw_put(bw, c->table_set, 1);
	bw_put(bw, mode, 2);
	if (mode == 3 && !ch)
		return;
	bw_put(bw, count < b->used, 1);
	if (count < b->used)
		bw_put(bw, count, 5);
	for (int u = 0; u < count; u++) {
		int s = ct_state(b, ch, u), t = c->ct[u];

		if (s == 2)
			bw_put(bw, t, 1);
		if (s != 1)
			continue;
		switch (mode) {
		case 0:
			bw_put(bw, t, full + 2);
			break;
		case 1:
			put_vlc(bw, vlc, t);
			break;
		case 2:
			put_vlc(bw, u ? delta : vlc, u ? (t - pred) & mask : t);
			pred = t;
			break;
		case 3:
			put_vlc(bw, diff, (t - (b->ch[0].wl[u] ? b->ch[0].ct[u] : 0)) & mask);
			break;
		}
	}
}

static int ct_put_channel(BitWriter *bw, const A3pBlockCode *b, int ch)
{
	Cheapest cost = { 0, 0 };
	int count = 0, best_mode = 0, best_count = b->used, zero = 1;
	size_t start = bw->pos;

	for (int u = 0; u < b->used; u++)
		if (ct_state(b, ch, u) && b->ch[ch].ct[u]) {
			count = u + 1;
			zero = 0;
		}
	if (zero)
		count = b->used;
	for (int mode = 0; mode < 4; mode++) {
		if (mode == 3 && !ch && !zero)
			continue;
		for (int k = 0; k < 2; k++) {
			BitWriter cnt = a3p_counter();
			int n = k ? count : b->used;

			if (k && n >= b->used)
				continue;
			ct_emit(&cnt, b, ch, mode, n);
			if (cheaper(&cost, &cnt)) {
				best_mode = mode;
				best_count = n;
			}
		}
	}
	ct_emit(bw, b, ch, best_mode, best_count);
	return (int)(bw->pos - start);
}

int a3p_put_codetables(BitWriter *bw, const A3pBlockCode *b)
{
	size_t start = bw->pos;

	if (!b->used)
		return 0;
	bw_put(bw, b->full_table, 1);
	for (int ch = 0; ch < b->nch; ch++)
		ct_put_channel(bw, b, ch);
	return (int)(bw->pos - start);
}

/* --- spectrum (decode_spectrum) --- */

int a3p_spec_table(const A3pBlockCode *b, int ch, int u)
{
	const A3pChanCode *c = &b->ch[ch];
	int w = c->wl[u], t = c->ct[u];

	if (!b->full_table)
		t = atrac3p_ct_restricted_to_full[c->table_set][w - 1][t];
	return (c->table_set * 8 + t) * 7 + w - 1;
}

int a3p_put_unit_spectrum(BitWriter *bw, int t, const int *v, int n)
{
	const Atrac3pSpecCodeTab *tab = &atrac3p_spectra_tabs[t];
	const Huff *h = &atrac3p_spec_huff[t];
	int per_group = tab->group_size * tab->num_coeffs, mask = (1 << tab->bits) - 1;
	size_t start = bw->pos;

	for (int pos = 0; pos < n; pos += per_group) {
		int any = 0;

		for (int i = 0; i < per_group; i++)
			any |= v[pos + i];
		if (tab->group_size > 1) {
			bw_put(bw, any != 0, 1);
			if (!any)
				continue;
		}
		for (int j = 0; j < per_group; j += tab->num_coeffs) {
			const int *c = v + pos + j;
			int sym = 0;

			for (int i = 0; i < tab->num_coeffs; i++) {
				int a = tab->is_signed ? c[i] : abs(c[i]);

				if (tab->is_signed ? a < -(mask + 1) / 2 || a > mask / 2 : a > mask)
					return -1;
				sym |= (a & mask) << (i * tab->bits);
			}
			if (!huff_put(bw, h, sym))
				return -1;
			if (!tab->is_signed)
				for (int i = 0; i < tab->num_coeffs; i++)
					if (c[i])
						bw_put(bw, c[i] < 0, 1);
		}
	}
	return (int)(bw->pos - start);
}

void a3p_unit_values(A3pUnitValues *s, const int *v, int n)
{
	s->v = v;
	s->n = n;
	s->lo = s->hi = s->nonzero = s->forms = 0;
	for (int i = 0; i < n; i++) {
		s->lo = v[i] < s->lo ? v[i] : s->lo;
		s->hi = v[i] > s->hi ? v[i] : s->hi;
		s->nonzero += v[i] != 0;
	}
}

/* The unit's symbols in tables of tab's form, made when first asked for. */
static const uint8_t *unit_symbols(A3pUnitValues *s, const Atrac3pSpecCodeTab *tab)
{
	int num_coeffs = tab->num_coeffs, bits = tab->bits, is_signed = tab->is_signed, mask = (1 << bits) - 1;
	int nsym = s->n / num_coeffs, k = 0;
	uint8_t *sym;

	while (k < s->forms && (s->form[k].num_coeffs != num_coeffs || s->form[k].bits != bits ||
	                        s->form[k].is_signed != is_signed))
		k++;
	if (k < s->forms)
		return s->form[k].sym;
	if (k == A3P_UNIT_FORMS)    /* more forms than a table set has: start over */
		k = s->forms = 0;
	s->forms++;
	s->form[k].num_coeffs = num_coeffs;
	s->form[k].bits = bits;
	s->form[k].is_signed = is_signed;
	sym = s->form[k].sym;
	for (int j = 0; j < nsym; j++) {
		const int *c = s->v + j * num_coeffs;
		int a = 0;

		for (int i = 0; i < num_coeffs; i++)
			a |= ((is_signed ? c[i] : abs(c[i])) & mask) << (i * bits);
		sym[j] = (uint8_t)a;
	}
	return sym;
}

int a3p_unit_spectrum_bits(A3pUnitValues *s, int t)
{
	const Atrac3pSpecCodeTab *tab = &atrac3p_spectra_tabs[t];
	const uint8_t *len_of = atrac3p_spec_huff[t].len_of, *sym;
	int group = tab->group_size, mask = (1 << tab->bits) - 1, nsym = s->n / tab->num_coeffs;
	int bits = tab->is_signed ? 0 : s->nonzero;    /* the signs */

	if (tab->is_signed ? s->lo < -(mask + 1) / 2 || s->hi > mask / 2 : s->lo < -mask || s->hi > mask)
		return -1;
	sym = unit_symbols(s, tab);
	for (int j = 0; j < nsym; j += group) {
		if (group > 1) {
			int any = 0;

			for (int i = 0; i < group; i++)
				any |= sym[j + i];
			bits++;
			if (!any)
				continue;
		}
		for (int i = 0; i < group; i++) {
			if (!len_of[sym[j + i]])
				return -1;
			bits += len_of[sym[j + i]];
		}
	}
	return bits;
}

int a3p_put_spectrum(BitWriter *bw, const A3pBlockCode *b, int ch)
{
	const A3pChanCode *c = &b->ch[ch];
	size_t start = bw->pos;

	for (int u = 0; u < b->used; u++)
		if (c->wl[u]) {
			int first = atrac3p_qu_to_spec_pos[u];

			if (a3p_put_unit_spectrum(bw, a3p_spec_table(b, ch, u), c->q + first,
			                          atrac3p_qu_to_spec_pos[u + 1] - first) < 0)
				fail(bw);
		}
	if (b->used > 2)
		for (int i = 0; i < atrac3p_subband_to_num_powgrps[a3p_subbands(b->used) - 1]; i++)
			bw_put(bw, c->power[i], 4);
	return (int)(bw->pos - start);
}

/* --- gain control (decode_gainc_data) --- */

static int gain_equal(const A3pGain *a, const A3pGain *b)
{
	if (a->num_points != b->num_points)
		return 0;
	for (int i = 0; i < a->num_points; i++)
		if (a->lev[i] != b->lev[i] || a->loc[i] != b->loc[i])
			return 0;
	return 1;
}

/* Level the reader predicts from a reference (gainc_level_mode3s). */
static int ref_lev(const A3pGain *ref, int i)
{
	return i >= ref->num_points ? 7 : ref->lev[i];
}

static void npoints_emit(BitWriter *bw, const A3pGain *g, const A3pGain *ref, int n, int ch, int mode)
{
	int lo = 7, hi = 0, w;

	bw_put(bw, mode, 2);
	for (int sb = 0; sb < n; sb++) {
		lo = g[sb].num_points < lo ? g[sb].num_points : lo;
		hi = g[sb].num_points > hi ? g[sb].num_points : hi;
	}
	w = width(hi - lo);
	if (mode == 3 && !ch) {
		bw_put(bw, w, 2);
		bw_put(bw, lo, 3);
	}
	for (int sb = 0; sb < n; sb++) {
		int p = g[sb].num_points;

		switch (mode) {
		case 0:
			bw_put(bw, p, 3);
			break;
		case 1:
			put_vlc(bw, &atrac3p_gain_huff[0], p);
			break;
		case 2:
			if (ch)
				put_vlc(bw, &atrac3p_gain_huff[1], (p - ref[sb].num_points) & 7);
			else if (!sb)
				put_vlc(bw, &atrac3p_gain_huff[0], p);
			else
				put_vlc(bw, &atrac3p_gain_huff[1], (p - g[sb - 1].num_points) & 7);
			break;
		case 3:
			if (ch) {
				if (p != ref[sb].num_points)
					fail(bw);
			} else
				bw_put(bw, p - lo, w);
			break;
		}
	}
}

static void lev_chain(BitWriter *bw, const A3pGain *g)
{
	for (int i = 0; i < g->num_points; i++)
		put_vlc(bw, &atrac3p_gain_huff[i ? 3 : 2], i ? (g->lev[i] - g->lev[i - 1]) & 15 : g->lev[i]);
}

static int lev_copies(const A3pGain *g, const A3pGain *ref)
{
	for (int i = 0; i < g->num_points; i++)
		if (g->lev[i] != ref_lev(ref, i))
			return 0;
	return 1;
}

static void levels_emit(BitWriter *bw, const A3pGain *g, const A3pGain *ref, int n, int ch, int mode)
{
	int lo = 15, hi = 0, w;

	bw_put(bw, mode, 2);
	for (int sb = 0; sb < n; sb++)
		for (int i = 0; i < g[sb].num_points; i++) {
			lo = g[sb].lev[i] < lo ? g[sb].lev[i] : lo;
			hi = g[sb].lev[i] > hi ? g[sb].lev[i] : hi;
		}
	if (mode == 3 && !ch) {
		if (hi < lo)
			lo = hi = 0;
		if ((w = width(hi - lo)) > 3)
			fail(bw);
		bw_put(bw, w, 2);
		bw_put(bw, lo, 4);
	} else
		w = 0;
	for (int sb = 0; sb < n; sb++) {
		const A3pGain *d = &g[sb];

		if (mode == 1 && !ch) {
			lev_chain(bw, d);
			continue;
		}
		if (mode == 2 && ch) {
			if (d->num_points) {
				int own = !lev_copies(d, &ref[sb]);

				bw_put(bw, own, 1);
				if (own)
					lev_chain(bw, d);
			}
			continue;
		}
		if (mode == 2 && !sb) {
			lev_chain(bw, d);
			continue;
		}
		if (mode == 3 && ch) {
			if (!lev_copies(d, &ref[sb]))
				fail(bw);
			continue;
		}
		for (int i = 0; i < d->num_points; i++)
			switch (mode) {
			case 0:
				bw_put(bw, d->lev[i], 4);
				break;
			case 1:
				put_vlc(bw, &atrac3p_gain_huff[5], (d->lev[i] - ref_lev(&ref[sb], i)) & 15);
				break;
			case 2:
				put_vlc(bw, &atrac3p_gain_huff[4], (d->lev[i] - ref_lev(&g[sb - 1], i)) & 15);
				break;
			case 3:
				bw_put(bw, d->lev[i] - lo, w);
				break;
			}
	}
}

/* gainc_loc_mode0 */
static void loc_direct(BitWriter *bw, const A3pGain *g, int i)
{
	int prev = i ? g->loc[i - 1] : 0;

	if (!i || prev < 15)
		bw_put(bw, g->loc[i], 5);
	else if (prev >= 30) {
		if (g->loc[i] != 31)
			fail(bw);
	} else
		bw_put(bw, g->loc[i] - prev - 1, log2i(30 - prev) + 1);
}

/* Writes a location delta the reader adds without wrapping. */
static void loc_delta(BitWriter *bw, int tab, int d)
{
	if (d < 0)
		fail(bw);
	else
		put_vlc(bw, &atrac3p_gain_huff[tab], d);
}

/* gainc_loc_mode1 */
static void loc_chain(BitWriter *bw, const A3pGain *g)
{
	for (int i = 0; i < g->num_points; i++)
		if (!i)
			bw_put(bw, g->loc[0], 5);
		else
			loc_delta(bw, g->lev[i] <= g->lev[i - 1] ? 7 : 9, g->loc[i] - g->loc[i - 1]);
}

static void locations_emit(BitWriter *bw, const A3pGain *g, const A3pGain *ref, int n, int ch, int mode)
{
	int lo = 31, hi = 0, w = 1;

	bw_put(bw, mode, 2);
	if (mode == 3 && !ch) {
		for (int sb = 0; sb < n; sb++)
			for (int i = 0; i < g[sb].num_points; i++) {
				lo = g[sb].loc[i] - i < lo ? g[sb].loc[i] - i : lo;
				hi = g[sb].loc[i] - i > hi ? g[sb].loc[i] - i : hi;
			}
		if (hi < lo)
			lo = hi = 0;
		w = width(hi - lo) > 1 ? width(hi - lo) : 1;
		if (w > 4)
			fail(bw);
		bw_put(bw, w - 1, 2);
		bw_put(bw, lo, 5);
	}
	for (int sb = 0; sb < n; sb++) {
		const A3pGain *d = &g[sb], *r = &ref[sb], *p = sb ? &g[sb - 1] : NULL;

		if (!d->num_points)
			continue;
		switch (mode) {
		case 0:
			for (int i = 0; i < d->num_points; i++)
				loc_direct(bw, d, i);
			break;
		case 1:
			if (!ch) {
				loc_chain(bw, d);
				break;
			}
			put_vlc(bw, &atrac3p_gain_huff[10], (d->loc[0] - (r->num_points ? r->loc[0] : 0)) & 31);
			for (int i = 1; i < d->num_points; i++) {
				int more = i >= r->num_points;

				if (d->lev[i] > d->lev[i - 1]) {
					if (more)
						loc_delta(bw, 9, d->loc[i] - d->loc[i - 1]);
					else {
						bw_put(bw, d->loc[i] != r->loc[i], 1);
						if (d->loc[i] != r->loc[i])
							loc_direct(bw, d, i);
					}
				} else if (more)
					loc_delta(bw, 7, d->loc[i] - d->loc[i - 1]);
				else
					put_vlc(bw, &atrac3p_gain_huff[10], (d->loc[i] - r->loc[i]) & 31);
			}
			break;
		case 2:
			if (ch) {
				int clone = d->num_points <= r->num_points &&
				            !memcmp(d->loc, r->loc, d->num_points * sizeof(int));

				if (d->num_points <= r->num_points)
					bw_put(bw, !clone, 1);
				if (!clone)
					loc_chain(bw, d);
				break;
			}
			if (!sb) {
				for (int i = 0; i < d->num_points; i++)
					loc_direct(bw, d, i);
				break;
			}
			put_vlc(bw, &atrac3p_gain_huff[6], (d->loc[0] - (p->num_points ? p->loc[0] : 0)) & 31);
			for (int i = 1; i < d->num_points; i++) {
				int more = i >= p->num_points, tab = (d->lev[i] > d->lev[i - 1]) * 2 + more + 6;

				if (more)
					loc_delta(bw, tab, d->loc[i] - d->loc[i - 1]);
				else
					put_vlc(bw, &atrac3p_gain_huff[tab], (d->loc[i] - p->loc[i]) & 31);
			}
			break;
		case 3:
			for (int i = 0; i < d->num_points; i++)
				if (!ch)
					bw_put(bw, d->loc[i] - i - lo, w);
				else if (i >= r->num_points)
					loc_direct(bw, d, i);
				else if (d->loc[i] != r->loc[i])
					fail(bw);
			break;
		}
	}
}

typedef void GainEmit(BitWriter *, const A3pGain *, const A3pGain *, int, int, int);

static void gain_part(BitWriter *bw, GainEmit *emit, const A3pGain *g, const A3pGain *ref, int n, int ch)
{
	Cheapest cost = { 0, 0 };
	int best = 0;

	for (int mode = 0; mode < 4; mode++) {
		BitWriter cnt = a3p_counter();

		emit(&cnt, g, ref, n, ch, mode);
		if (cheaper(&cost, &cnt))
			best = mode;
	}
	emit(bw, g, ref, n, ch, best);
}

int a3p_put_gain(BitWriter *bw, const A3pBlockCode *b, int ch)
{
	const A3pGain *g = b->ch[ch].gain, *ref = b->ch[0].gain;
	int total = 0, coded;
	size_t start = bw->pos;

	for (int sb = 0; sb < 16; sb++)
		if (g[sb].num_points)
			total = sb + 1;
	bw_put(bw, total > 0, 1);
	if (!total)
		return 1;
	for (coded = total; coded > 1 && gain_equal(&g[coded - 1], &g[coded - 2]); coded--)
		;
	bw_put(bw, coded - 1, 4);
	bw_put(bw, coded < total, 1);
	if (coded < total)
		bw_put(bw, total - 1, 4);
	gain_part(bw, npoints_emit, g, ref, coded, ch);
	gain_part(bw, levels_emit, g, ref, coded, ch);
	gain_part(bw, locations_emit, g, ref, coded, ch);
	return (int)(bw->pos - start);
}

/* --- tones (decode_tones_info), amplitude mode 1 --- */

typedef struct {
	const A3pToneSet *t;
	int nch, has[2][16];
} Tones;

static void env_direct(BitWriter *bw, const Tones *t, int ch)
{
	for (int sb = 0; sb < t->t->num_bands; sb++) {
		const A3pEnvelope *e = &t->t->band[ch][sb].env;

		if (!t->has[ch][sb])
			continue;
		bw_put(bw, e->has_start, 1);
		if (e->has_start)
			bw_put(bw, e->start_pos, 5);
		bw_put(bw, e->has_stop, 1);
		if (e->has_stop)
			bw_put(bw, e->stop_pos, 5);
	}
}

static void env_emit(BitWriter *bw, const Tones *t, int ch, int mode)
{
	if (ch)
		bw_put(bw, mode, 1);
	if (!mode) {
		env_direct(bw, t, ch);
		return;
	}
	for (int sb = 0; sb < t->t->num_bands; sb++) {
		const A3pEnvelope *e = &t->t->band[1][sb].env, *r = &t->t->band[0][sb].env;

		if (t->has[1][sb] && (e->has_start != r->has_start || e->has_stop != r->has_stop ||
		                      (e->has_start && e->start_pos != r->start_pos) ||
		                      (e->has_stop && e->stop_pos != r->stop_pos)))
			fail(bw);
	}
}

static void numwavs_emit(BitWriter *bw, const Tones *t, int ch, int mode)
{
	bw_put(bw, mode, ch + 1);
	for (int sb = 0; sb < t->t->num_bands; sb++) {
		int n = t->t->band[ch][sb].num_wavs, r = t->t->band[0][sb].num_wavs;

		if (!t->has[ch][sb])
			continue;
		switch (mode) {
		case 0:
			bw_put(bw, n, 4);
			break;
		case 1:
			put_vlc(bw, &atrac3p_tone_huff[1], n);
			break;
		case 2:
			if (n - r < -4 || n - r > 3)
				fail(bw);
			put_vlc(bw, &atrac3p_tone_huff[2], (n - r) & 7);
			break;
		case 3:
			if (n != r)
				fail(bw);
			break;
		}
	}
}

/* A band's frequencies coded directly, ascending (dir 0) or descending. */
static void freq_direct(BitWriter *bw, const A3pToneBand *b, int dir)
{
	const A3pWave *w = b->wav;
	int n = b->num_wavs;

	if (n > 1)
		bw_put(bw, dir, 1);
	if (dir) {
		bw_put(bw, w[n - 1].freq, 10);
		for (int i = n - 2; i >= 0; i--) {
			int nbits = log2i(w[i + 1].freq) + 1;

			if (w[i].freq >= 1 << nbits)
				fail(bw);
			bw_put(bw, w[i].freq, nbits);
		}
		return;
	}
	for (int i = 0; i < n; i++)
		if (!i || w[i - 1].freq < 512)
			bw_put(bw, w[i].freq, 10);
		else {
			int nbits = log2i(1023 - w[i - 1].freq) + 1, v = w[i].freq - 1024 + (1 << nbits);

			if (v < 0)
				fail(bw);
			bw_put(bw, v, nbits);
		}
}

static void freq_emit(BitWriter *bw, const Tones *t, int ch, int mode)
{
	if (ch)
		bw_put(bw, mode, 1);
	for (int sb = 0; sb < t->t->num_bands; sb++) {
		const A3pToneBand *b = &t->t->band[ch][sb], *r = &t->t->band[0][sb];

		if (!t->has[ch][sb] || !b->num_wavs)
			continue;
		if (!mode) {
			BitWriter up = a3p_counter(), down = a3p_counter();

			freq_direct(&up, b, 0);
			freq_direct(&down, b, 1);
			freq_direct(bw, b, down.pos < up.pos);
			continue;
		}
		for (int i = 0; i < b->num_wavs; i++) {
			int pred = i < r->num_wavs ? r->wav[i].freq : r->num_wavs ? r->wav[r->num_wavs - 1].freq : 0;
			int d = b->wav[i].freq - pred;

			if (d < -128 || d > 127)
				fail(bw);
			put_vlc(bw, &atrac3p_tone_huff[6], d & 255);
		}
	}
}

/* The reader's reference wave (refwaves) for channel 1's wave j of a band,
 * or -1. */
static int ref_wave(const A3pToneBand *b, const A3pToneBand *r, int j)
{
	int fi = 0, maxdiff = 1024;

	for (int i = 0; i < r->num_wavs; i++) {
		int diff = abs(b->wav[j].freq - r->wav[i].freq);

		if (diff < maxdiff) {
			maxdiff = diff;
			fi = i;
		}
	}
	if (maxdiff < 8)
		return fi;
	return j < r->num_wavs ? j : -1;
}

static void amp_emit(BitWriter *bw, const Tones *t, int ch, int mode)
{
	bw_put(bw, mode, ch + 1);
	for (int sb = 0; sb < t->t->num_bands; sb++) {
		const A3pToneBand *b = &t->t->band[ch][sb], *r = &t->t->band[0][sb];

		if (!t->has[ch][sb])
			continue;
		for (int i = 0; i < b->num_wavs; i++) {
			int a = b->wav[i].amp_sf, k = ch ? ref_wave(b, r, i) : -1;

			switch (mode) {
			case 0:
				bw_put(bw, a, 6);
				break;
			case 1:
				if (a < 20)
					fail(bw);
				else
					put_vlc(bw, &atrac3p_tone_huff[3], a - 20);
				break;
			case 2:
				a -= k >= 0 ? r->wav[k].amp_sf : 34;
				if (a < -16 || a > 15)
					fail(bw);
				put_vlc(bw, &atrac3p_tone_huff[5], a & 31);
				break;
			case 3:
				if (a != (k >= 0 ? r->wav[k].amp_sf : 32))
					fail(bw);
				break;
			}
		}
	}
}

typedef void ToneEmit(BitWriter *, const Tones *, int, int);

static void tone_part(BitWriter *bw, ToneEmit *emit, const Tones *t, int ch, int modes)
{
	Cheapest cost = { 0, 0 };
	int best = 0;

	for (int mode = 0; mode < modes; mode++) {
		BitWriter cnt = a3p_counter();

		emit(&cnt, t, ch, mode);
		if (cheaper(&cost, &cnt))
			best = mode;
	}
	emit(bw, t, ch, best);
}

void a3p_tone_master(A3pToneSet *t, int nch, int master[16])
{
	for (int sb = 0; sb < 16; sb++) {
		master[sb] = nch == 2 && sb < t->num_bands && !t->sharing[sb] &&
		             !t->band[0][sb].num_wavs && t->band[1][sb].num_wavs;
		if (master[sb]) {
			A3pToneBand v = t->band[0][sb];

			t->band[0][sb] = t->band[1][sb];
			t->band[1][sb] = v;
		}
	}
}

int a3p_put_tones(BitWriter *bw, const A3pBlockCode *b)
{
	A3pToneSet x = b->tones;    /* as coded: master bands exchanged */
	Tones t = { &x, b->nch, { { 0 } } };
	size_t start = bw->pos;
	int total = 0, master[16];

	a3p_tone_master(&x, b->nch, master);

	bw_put(bw, b->tones.present, 1);
	if (!b->tones.present)
		return 1;
	bw_put(bw, 1, 1);    /* amplitude mode 1 */
	put_vlc(bw, &atrac3p_tone_huff[0], x.num_bands - 1);
	if (b->nch == 2) {
		a3p_put_flags(bw, x.sharing, x.num_bands);
		a3p_put_flags(bw, master, x.num_bands);
		a3p_put_flags(bw, x.invert, x.num_bands);
	}
	for (int ch = 0; ch < b->nch; ch++)
		for (int sb = 0; sb < x.num_bands; sb++) {
			t.has[ch][sb] = !ch || !x.sharing[sb];
			if (t.has[ch][sb])
				total += x.band[ch][sb].num_wavs;
		}
	if (total > 48)
		fail(bw);
	for (int ch = 0; ch < b->nch; ch++) {
		tone_part(bw, env_emit, &t, ch, ch ? 2 : 1);
		tone_part(bw, numwavs_emit, &t, ch, ch ? 4 : 2);
		tone_part(bw, freq_emit, &t, ch, ch ? 2 : 1);
		tone_part(bw, amp_emit, &t, ch, ch ? 4 : 2);
		for (int sb = 0; sb < x.num_bands; sb++)
			for (int i = 0; t.has[ch][sb] && i < x.band[ch][sb].num_wavs; i++)
				bw_put(bw, x.band[ch][sb].wav[i].phase, 5);
	}
	return (int)(bw->pos - start);
}

/* --- the block (ff_atrac3p_decode_channel_unit) --- */

int a3p_put_block(BitWriter *bw, const A3pBlockCode *b)
{
	size_t start = bw->pos;
	int ncs = a3p_subbands(b->used);

	bw_put(bw, b->nq - 1, 5);
	bw_put(bw, b->mute, 1);
	for (int ch = 0; ch < b->nch; ch++)
		a3p_put_wordlens(bw, b, ch);
	for (int ch = 0; ch < b->nch; ch++)
		a3p_put_scalefactors(bw, b, ch);
	a3p_put_codetables(bw, b);
	for (int ch = 0; ch < b->nch; ch++)
		a3p_put_spectrum(bw, b, ch);
	if (b->nch == 2) {
		a3p_put_flags(bw, b->swap, ncs);
		a3p_put_flags(bw, b->negate, ncs);
	}
	for (int ch = 0; ch < b->nch; ch++)
		a3p_put_flags(bw, b->ch[ch].wnd, a3p_subbands(b->nq));
	for (int ch = 0; ch < b->nch; ch++)
		a3p_put_gain(bw, b, ch);
	a3p_put_tones(bw, b);
	bw_put(bw, 0, 1);    /* no noise */
	return (int)(bw->pos - start);
}
