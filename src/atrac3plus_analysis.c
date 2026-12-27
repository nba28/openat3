/*
 * openat3 — the contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * ATRAC3plus analysis. The filter bank and MDCT are the transposes of FFmpeg's
 * synthesis (libavcodec/atrac3plusdsp.c, LGPL-2.1-or-later); the PQF prototype
 * is built from its ipqf_coeffs1/2 (atrac3plus_data.c).
 */

#include <math.h>
#include <string.h>

#include "atrac3plus_analysis.h"
#include "atrac3plus_tab.h"
#include "dsp.h"
#include "once.h"

#define SB 128                  /* samples a subband gets a frame */
#define PQF_HIST 368            /* filter bank history */

/* --- configuration --- */

static void block_config(A3pBlockConfig *b, const A3pFormatRow *row, int mode, int bits,
                         int src0, int src1)
{
	long long bps = (bits + 7) / 8 * 8LL * row->rate;   /* x 2048 */
	int line, stereo = mode == A3P_MODE_JOINT || mode == A3P_MODE_STEREO;
	int bw = mode == A3P_MODE_LFE ? row->rate / 256 : row->bandwidth;

	memset(b, 0, sizeof(*b));
	b->mode = mode;
	b->channels = stereo ? 2 : 1;
	b->src[0] = src0;
	b->src[1] = src1;
	b->bits = bits;
	for (int i = 0; i < A3P_CLASS_ROWS && !b->rate_class; i++)
		if (a3p_class_thresholds[i][0] * 2048LL <= bps)
			b->rate_class = a3p_class_thresholds[i][1];

	line = (int)((long long)bw * 4096 / row->rate);
	b->units = 1;
	for (int u = 0; u < 32; u++)
		b->units += atrac3p_qu_to_spec_pos[u + 1] < line;
	if (b->units > 32)
		b->units = 32;
	b->coded_subbands = (atrac3p_qu_to_spec_pos[b->units] + SB - 1) / SB;
	if (b->coded_subbands < 1)
		b->coded_subbands = 1;
}

/* The switches and the intensity start follow the class, after its adjustments. */
static void block_switches(A3pBlockConfig *b, int rate, int reduced)
{
	int stereo = b->channels == 2, c = b->rate_class;

	b->intensity_start = b->mode == A3P_MODE_JOINT ? a3p_intensity_start[rate == 48000][c] : 16;
	b->h = !reduced && b->mode != A3P_MODE_LFE && (stereo ? c > 18 : c > 14);
	b->t = reduced ? stereo && c > 22 : b->h;
}

int atrac3plus_config(int rate, int channels, int kbps, int reduced, A3pConfig *cfg)
{
	const A3pFormatRow *row = NULL;
	int bits, s, m;

	for (int i = 0; i < A3P_FORMAT_ROWS; i++)
		if (a3p_format_rows[i].rate == rate && a3p_format_rows[i].channels == channels &&
		    a3p_format_rows[i].kbps == kbps)
			row = &a3p_format_rows[i];
	if (!row || (reduced && (rate != 44100 || channels != 2)))
		return -1;
	memset(cfg, 0, sizeof(*cfg));
	cfg->rate = rate;
	cfg->channels = channels;
	cfg->kbps = kbps;
	cfg->frame_bytes = row->frame_bytes;
	cfg->reduced = reduced;
	bits = row->frame_bytes * 8;
	m = row->mode == 'M' ? A3P_MODE_MONO : row->mode == 'J' ? A3P_MODE_JOINT : A3P_MODE_STEREO;
	if (channels <= 2) {
		cfg->nblocks = 1;
		block_config(&cfg->block[0], row, m, bits, 0, 1);
	} else {
		/* stereo, mono, stereo (, stereo), LFE: WAV channels 0 1, 2, 4 5 (, 6 7), 3 */
		s = (bits - 136) / (channels == 6 ? 5 : 7);
		block_config(&cfg->block[0], row, m, 2 * s, 0, 1);
		block_config(&cfg->block[1], row, A3P_MODE_MONO, s, 2, 2);
		block_config(&cfg->block[2], row, m, 2 * s, 4, 5);
		if (channels == 8)
			block_config(&cfg->block[3], row, m, 2 * s, 6, 7);
		cfg->nblocks = channels == 6 ? 4 : 5;
		block_config(&cfg->block[cfg->nblocks - 1], row, A3P_MODE_LFE, 136, 3, 3);
		for (int i = 0; i < cfg->nblocks; i++) {
			A3pBlockConfig *b = &cfg->block[i];

			if (channels == 6 && kbps == 256 && b->mode != A3P_MODE_LFE)
				b->rate_class += b->mode == A3P_MODE_MONO ? 2 : -1;
			/* 384 kbps */
			if (channels == 8 && kbps == 384 && b->mode == A3P_MODE_MONO)
				b->rate_class += 2;
		}
	}
	for (int i = 0; i < cfg->nblocks; i++)
		block_switches(&cfg->block[i], rate, reduced);
	return 0;
}

/* --- tables made once --- */

static float pqf_win[12][32];       /* (-1)^r P[32r + j] */
static float pqf_cos[16][32];       /* cos(pi/16 (b + 1/2)(j - 39.5)) */
static float mdct_win[4][256];      /* by 2 x previous shape + this shape */
static float ramp[129];             /* sin(k pi / 128) */
static double dft_cos[128], dft_sin[128];   /* of 2 pi m / 128 */
static Mdct mdct;

static void build_tables(void)
{
	float half[2][128];

	/* the analysis prototype from FFmpeg's synthesis coefficients */
	for (int r = 0; r < 12; r++)
		for (int j = 0; j < 32; j++) {
			int n = 32 * r + j;
			double h = j < 16 ? atrac3p_ipqf_coeffs1[r][j] : atrac3p_ipqf_coeffs2[r][j - 16];
			double p = -2 * h * ((n + 8) / 32 % 2 ? -1 : 1);

			pqf_win[r][j] = (float)(r % 2 ? -p : p);
		}
	for (int b = 0; b < 16; b++)
		for (int j = 0; j < 32; j++)
			pqf_cos[b][j] = (float)cos(M_PI / 16 * (b + 0.5) * (j - 39.5));
	/* the sine window's half, and the steep one */
	for (int n = 0; n < 128; n++) {
		half[0][n] = (float)sin(M_PI * (n + 0.5) / 256);
		half[1][n] = n < 32 ? 0 : n >= 96 ? 1 : (float)sin(M_PI * (n - 32 + 0.5) / 128);
	}
	for (int id = 0; id < 4; id++)
		for (int n = 0; n < 128; n++) {
			mdct_win[id][n] = half[id >> 1][n];
			mdct_win[id][255 - n] = half[id & 1][n];
		}
	for (int k = 0; k <= 128; k++)
		ramp[k] = (float)sin(k * M_PI / 128);
	for (int m = 0; m < 128; m++) {
		dft_cos[m] = cos(2 * M_PI * m / 128);
		dft_sin[m] = sin(2 * M_PI * m / 128);
	}
	oa3_mdct_init(&mdct, SB);
}

void atrac3plus_analysis_init(A3pAnalysis *a, const A3pConfig *cfg, int block)
{
	RUN_ONCE(build_tables);
	memset(a, 0, sizeof(*a));
	a->cfg = cfg->block[block];
	a->rate = cfg->rate;
	a->reduced = cfg->reduced;
	/* The starting state: 0 (the stereo state, intensity gains included) but
	 * the look-ahead search's levels (Phi, T, rho, rho' at 4, F1's group-peak
	 * sums at 128) and the valley search's stereo energy change, "none yet".
	 * The transient measures of the zero history are its 1.0, F1's kept group
	 * peaks (4) those computed from it. */
	for (int b = 0; b < 16; b++)
		a->valley_change[b] = 1;
	for (int ch = 0; ch < 2; ch++)
		for (int b = 0; b < 16; b++) {
			A3pGainState *g = &a->gain[ch][b];

			g->top = g->rest = g->rest2 = g->phi = 4;
			g->sums[0] = g->sums[1] = 128;
		}

	a->out.mode = a->cfg.mode;
	a->out.channels = a->cfg.channels;
	a->out.sample_rate = cfg->rate;
	a->out.rate_class = a->cfg.rate_class;
	a->out.reduced = cfg->reduced;
	a->out.intensity_start = a->cfg.intensity_start;
}

/* --- the filter bank, into F8 --- */

static void pqf(A3pAnalysis *a, int ch, const float *in)
{
	float *x = a->pqf[ch];

	memmove(x, x + 2048, PQF_HIST * sizeof(float));
	memcpy(x + PQF_HIST, in, 2048 * sizeof(float));
	for (int t = 0; t < SB; t++) {
		float z[32] = { 0 };

		for (int r = 0; r < 12; r++)
			for (int j = 0; j < 32; j++)
				z[j] += pqf_win[r][j] * x[16 * t + 32 * r + j];
		for (int b = 0; b < 16; b++) {
			float y = 0;

			for (int j = 0; j < 32; j++)
				y += pqf_cos[b][j] * z[j];
			a->hist[ch][b][8][t] = y;
		}
	}
}

/* --- stereo --- */

/* Side level D of n samples, dB. */
static float side_level(const float *l, const float *r, int n)
{
	double el = 0, er = 0, s = 0;

	for (int i = 0; i < n; i++) {
		el += (double)l[i] * l[i];
		er += (double)r[i] * r[i];
		s += (double)(l[i] - r[i]) * (l[i] - r[i]);
	}
	if ((el == 0 && er == 0) || s == 0)
		return 60;
	if (el == 0 || er == 0)
		return 0;
	return (float)fmin(60, -20 * log10(s / fmax(el, er)));
}

static double energy(const float *x, int n)
{
	double e = 0;

	for (int i = 0; i < n; i++)
		e += (double)x[i] * x[i];
	return e;
}

/* pull the channels' F7 toward each other where they hardly differ. */
static void blend(A3pAnalysis *a)
{
	int is = a->cfg.intensity_start;

	for (int b = 0; b < 16; b++) {
		float *l = a->hist[0][b][7], *r = a->hist[1][b][7];   /* F7-F8 */
		double w = b >= is ? 1 : ldexp(1, b - is), d = 0, s = 0, beta = 0;
		float b0, b1, b2;

		if (w < 0.01)
			continue;
		for (int i = 0; i < 2 * SB; i++) {
			d += fabs((double)l[i] - r[i]);
			s += fabs((double)l[i]) + fabs((double)r[i]);
		}
		if (s > 0) {
			double ratio = d / s;

			if (ratio < a3p_blend_r_low)
				beta = 1;
			else if (ratio <= a3p_blend_r_high)
				beta = 0.5 + a3p_blend_atan_scale * atan(10 * (0.5 - ratio));
		}
		beta = fmin(beta, 1.0 / 8);
		b0 = (float)(a->beta[1][b] * w / 2);
		b1 = (float)(a->beta[0][b] * w / 2);
		b2 = (float)(beta * w / 2);
		a->beta[1][b] = a->beta[0][b];
		a->beta[0][b] = (float)beta;
		for (int i = 0; i < SB; i++) {
			float t = i < 64 ? (b0 + b1) + (b1 - b0) * ramp[i] : (b1 + b2) + (b1 - b2) * ramp[128 - i];
			float li = l[i], ri = r[i];

			l[i] = li * (1 - t) + ri * t;
			r[i] = ri * (1 - t) + li * t;
		}
	}
}

/* Ramp length for two successive intensity gains. */
static int ramp_len(float g0, float g1)
{
	double q = g0 == 0 || g1 == 0 ? 32 : fmax(g0, g1) / fmin(g0, g1);

	return q > 16 ? 8 : q > 8 ? 16 : q > 4 ? 32 : 64;
}

/* from the intensity start up, both channels' F6 become the sum at each
 * channel's own level. d_ahead: the side levels of F6, just measured. */
static void intensity(A3pAnalysis *a, const float *d_ahead)
{
	for (int b = 0; b < 16; b++) {
		float g[2] = { 0.25f, 0.25f }, *l6 = a->hist[0][b][6], *r6 = a->hist[1][b][6];

		if (b >= a->cfg.intensity_start && d_ahead[b] > -11) {
			const float *l7 = a->hist[0][b][7], *r7 = a->hist[1][b][7];
			double el = energy(l7, SB), er = energy(r7, SB), es = 0;
			float sum[SB];

			for (int i = 0; i < SB; i++)
				es += (double)(l7[i] + r7[i]) * (l7[i] + r7[i]);
			if (es > 0) {
				g[0] = (float)(0.5 * sqrt(el / es));
				g[1] = (float)(0.5 * sqrt(er / es));
			}
			for (int i = 0; i < SB; i++)
				sum[i] = l6[i] + r6[i];
			for (int c = 0; c < 2; c++) {
				float g0 = a->gamma[1][c][b], g1 = a->gamma[0][c][b], g2 = g[c];
				float *x = c ? r6 : l6;
				int m1 = ramp_len(g0, g1), m2 = ramp_len(g1, g2);

				for (int i = 0; i < SB; i++) {
					float v = 2 * g1;

					if (i < m1)
						v = (g0 + g1) + (g1 - g0) * ramp[i * 64 / m1];
					else if (i >= SB - m2)
						v = (g1 + g2) + (g1 - g2) * ramp[(SB - i) * 64 / m2];
					x[i] = sum[i] * v;
				}
			}
		}
		for (int c = 0; c < 2; c++) {
			a->gamma[1][c][b] = a->gamma[0][c][b];
			a->gamma[0][c][b] = g[c];
		}
	}
}

/* side levels, energies and the swap decision of F1-F2, for the next frame's
 * coded block; the coded block takes last frame's. */
static void side_levels(A3pAnalysis *a, int coded)
{
	A3pBlockAnalysis *o = &a->out;

	memcpy(a->d_prev, a->d, sizeof(a->d));
	memcpy(a->d, a->d_next, sizeof(a->d));
	memcpy(o->side, a->d, sizeof(a->d));
	memcpy(o->energy, a->e_next, sizeof(o->energy));
	memcpy(o->swap, a->swap_next, sizeof(o->swap));
	for (int b = 0; b < 16; b++) {
		const float *l = a->hist[0][b][1], *r = a->hist[1][b][1];   /* F1-F2 */
		double el, er;

		a->d_next[b] = a->e_next[0][b] = a->e_next[1][b] = 0;
		a->swap_next[b] = 0;
		if (b >= coded)
			continue;
		el = energy(l, 2 * SB);
		er = energy(r, 2 * SB);
		a->d_next[b] = side_level(l, r, 2 * SB);
		a->e_next[0][b] = (float)el;
		a->e_next[1][b] = (float)er;
		a->swap_next[b] = (er > 8 * el || (o->swap[b] && er > 4 * el)) && a->d_next[b] >= 0;
	}
}

/* --- window shapes of F1 --- */

/* Magnitude spectrum, lines 0..n/2-1 of n = 128 / step samples taken every
 * step-th. */
static void magnitudes(const float *x, int n, int step, double *mag)
{
	for (int k = 0; k < n / 2; k++) {
		double re = 0, im = 0;

		for (int i = 0; i < n; i++) {
			int m = k * i % n * step;

			re += x[i * step] * dft_cos[m];
			im -= x[i * step] * dft_sin[m];
		}
		mag[k] = sqrt(re * re + im * im);
	}
}

static void window_shapes(A3pAnalysis *a, int ch, int *shape)
{
	int c = a->cfg.rate_class, measured = c >= 27 ? 16 : 11, steep = 0;
	const float *limit = a3p_shape_limit[c >= 19];
	float *kappa = a->kappa[ch], *sigma = a->sigma[ch];

	for (int b = 0; b < 16; b++) {
		shape[b] = 0;
		kappa[b] = 1;
		sigma[b] = 1;
	}
	/* History gain control: the sine window throughout, and neither it nor
	 * join_shapes reads the measures. */
	if (a->cfg.h)
		return;
	if (a->flags & 1 << 4) {     /* the coded block was found concentrated tones */
		for (int b = 0; b < 16; b++) {
			kappa[b] = 0;
			sigma[b] = 8;
		}
		return;
	}
	for (int b = 0; b < measured; b++) {
		/* Subbands 2 up: the even samples 0, 2, ..., 126. */
		int lines = b < 2 ? 64 : 32;
		double mag[64], sum = 0, max = 0;
		int peak = 0;

		magnitudes(a->hist[ch][b][1], 2 * lines, b < 2 ? 1 : 2, mag);
		for (int k = 0; k < lines; k++) {
			sum += mag[k];
			if (mag[k] > max) {
				max = mag[k];
				peak = k;
			}
		}
		if (sum > 0)
			kappa[b] = (float)(max * lines / sum);
		shape[b] = kappa[b] < limit[b];
		steep += shape[b];
		if (b == 0) {
			double low = 0, rest = 0;

			for (int k = 0; k < lines; k++)
				*(k < lines / 8 ? &low : &rest) += mag[k];
			if (low / (lines / 8) > 16 * rest / (lines - lines / 8) && peak < 4)
				sigma[0] = (float)(peak == 3 ? 1.5 : 8 >> peak);
		}
	}
	if (c >= 27 && steep >= 4) {
		int delta = steep >= 12 ? 3 : steep >= 8 ? 2 : 1;

		for (int b = 0; b < 16; b++)
			shape[b] |= kappa[b] < limit[b] + delta;
	}
}

/* Joint stereo: the channels' shapes made alike. */
static void join_shapes(A3pAnalysis *a, int shape[2][16])
{
	for (int b = 0; b < 16; b++) {
		int from;

		if (b >= a->cfg.intensity_start)
			from = a->out.swap[b];
		else if (shape[0][b] != shape[1][b] &&
		         (fabs((double)a->kappa[0][b] - a->kappa[1][b]) < 1 || a->d[b] > 20))
			from = a->kappa[0][b] > a->kappa[1][b] ? 0 : 1;
		else
			continue;
		shape[0][b] = shape[1][b] = shape[from][b];
	}
}

/* --- MDCT of F0-F1 --- */

int atrac3plus_gain_window(const A3pGain *prev, const A3pGain *now, float *w)
{
	int e[65];

	if (!prev->num_points && !now->num_points)
		return 0;
	for (int k = 0; k < 64; k++) {
		int e1 = 0, e2 = 0, i;

		for (i = 0; i < prev->num_points && prev->loc[i] < k; i++)
			;
		if (i < prev->num_points)
			e1 = prev->lev[i] - 6;
		for (i = 0; i < now->num_points && now->loc[i] + 32 < k; i++)
			;
		if (i < now->num_points)
			e2 = now->lev[i] - 6;
		e[k] = e1 + e2;
	}
	e[64] = 0;
	for (int k = 0; k < 64; k++)
		for (int j = 0; j < 4; j++)
			w[4 * k + j] = (float)exp2(e[k] + (e[k + 1] - e[k]) * j / 4.0);
	return 1;
}

static void transform(const float *x, int wind_id, int odd, float *out)
{
	oa3_mdct_forward(&mdct, x, mdct_win[wind_id], 1.0 / 64, out);
	if (odd)
		for (int k = 0; k < SB / 2; k++) {
			float t = out[k];

			out[k] = out[SB - 1 - k];
			out[SB - 1 - k] = t;
		}
}

static void spectra(A3pAnalysis *a, int ch, int coded)
{
	A3pChannelAnalysis *o = &a->out.ch[ch];

	memset(o->spec, 0, sizeof(o->spec));
	memset(o->plain, 0, sizeof(o->plain));
	for (int b = 0; b < coded; b++) {
		const float *x = a->hist[ch][b][0];   /* F0-F1 */
		int id = 2 * o->wnd_shape_prev[b] + o->wnd_shape[b];
		float w[2 * SB], z[2 * SB];

		transform(x, id, b & 1, o->plain + b * SB);
		/* Reduced analysis: spectrum A apart only for subbands 0-3 when more are coded. */
		if (atrac3plus_gain_window(&o->gain_prev[b], &o->gain[b], w)) {
			for (int i = 0; i < 2 * SB; i++)
				z[i] = x[i] * w[i];
			transform(z, id, b & 1, o->spec + b * SB);
			if (a->reduced && coded > 4 && b >= 4)
				memcpy(o->plain + b * SB, o->spec + b * SB, SB * sizeof(float));
		} else
			memcpy(o->spec + b * SB, o->plain + b * SB, SB * sizeof(float));
	}
}

/* --- a frame --- */

void atrac3plus_analysis_frame(A3pAnalysis *a, const float *const *in)
{
	A3pBlockAnalysis *o = &a->out;
	int nch = a->cfg.channels, coded = a->cfg.coded_subbands, shape[2][16];

	/* shift the history, filter into F8 */
	for (int ch = 0; ch < nch; ch++) {
		for (int b = 0; b < 16; b++)
			memmove(a->hist[ch][b][0], a->hist[ch][b][1], (A3P_HISTORY - 1) * SB * sizeof(float));
		pqf(a, ch, in[ch]);
	}
	/* side levels of F6, blend F7, intensity on F6 */
	if (nch == 2) {
		float *d_ahead = a->d_ahead[a->frame % 6];

		for (int b = 0; b < 16; b++)
			d_ahead[b] = side_level(a->hist[0][b][6], a->hist[1][b][6], SB);
		if (a->cfg.mode == A3P_MODE_JOINT) {
			blend(a);
			intensity(a, d_ahead);
		}
		/* made five frames ago: F1 now */
		memcpy(o->side_newer, a->d_ahead[(a->frame + 1) % 6], sizeof(o->side_newer));
	}
	/* tones; the decision history shifts, bit 0 is this frame's */
	a->flags = (a->flags << 1) & 0x7f;
	atrac3plus_tones(a);
	o->tone_history = a->flags;
	o->tones = a->tones[4].set;
	/* units; a concentrated tone decision near the coded block codes all */
	o->units = a->cfg.units;
	if (a->flags & 0x7c) {
		o->units = 32;
		coded = 16;
	}
	/* side levels, energies, swaps of F1-F2 */
	if (nch == 2)
		side_levels(a, coded);
	/* window shapes */
	for (int ch = 0; ch < nch; ch++)
		window_shapes(a, ch, shape[ch]);
	if (a->cfg.mode == A3P_MODE_JOINT)
		join_shapes(a, shape);
	/* 9-11: gain control, sharing, smoothing; the coded subbands' points */
	for (int ch = 0; ch < nch; ch++)
		memcpy(o->ch[ch].gain_prev, o->ch[ch].gain, sizeof(o->ch[ch].gain));
	atrac3plus_gain(a, coded, shape);
	memcpy(o->gain_shared, a->gain_marks, sizeof(o->gain_shared));
	/* the spectra */
	for (int ch = 0; ch < nch; ch++) {
		A3pChannelAnalysis *c = &o->ch[ch];

		memcpy(c->wnd_shape_prev, c->wnd_shape, sizeof(c->wnd_shape));
		memcpy(c->wnd_shape, shape[ch], sizeof(c->wnd_shape));
		for (int b = 0; b < 16; b++)
			c->gain[b] = b < coded ? a->gain[ch][b].pts : (A3pGain){ 0 };
		spectra(a, ch, coded);
	}
	a->frame++;
}
