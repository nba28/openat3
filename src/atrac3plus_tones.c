/*
 * openat3 — the contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * ATRAC3plus tones: the sine waves the decoder adds back. Found in F4-F5,
 * subtracted from F4, and written four frames later when F4-F5 are the coded
 * block.
 *
 * The synthesis is FFmpeg's (libavcodec/atrac3plusdsp.c, waves_synth and
 * ff_atrac3p_generate_tones, LGPL-2.1-or-later), so the encoder subtracts
 * exactly what the decoder adds. FFmpeg's code is Copyright (c) 2010-2013 Maxim Poliakovski.
 */

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "atrac3plus_analysis.h"
#include "dsp.h"
#include "once.h"

#define W 256                   /* the window F4-F5 */
#define BINS A3P_TONE_BINS

enum { NEITHER, CONCENTRATED, FLAT };

static int imax_(int a, int b) { return a > b ? a : b; }

static float sine_table[2048], hann[256], amp_sf_tab[64];
static double dsin[2048], dcos[2048];

static void build_tables(void)
{
	for (int i = 0; i < 2048; i++) {
		sine_table[i] = (float)sin(2 * M_PI * i / 2048);
		dsin[i] = sin(2 * M_PI * i / 2048);
		dcos[i] = cos(2 * M_PI * i / 2048);
	}
	for (int i = 0; i < 256; i++)
		hann[i] = (1.0f - (float)cos(2 * M_PI * i / 256.0f)) * 0.5f;
	for (int i = 0; i < 64; i++)
		amp_sf_tab[i] = exp2f((i - 3) / 4.0f);
}

static void init_tables(void)
{
	RUN_ONCE(build_tables);
}

/* |X_k|^2 of the 256-point DFT, k = 0..128: an iterative radix-2 FFT. */
static void power(const float *x, double *pw)
{
	double re[W], im[W];

	for (int i = 0; i < W; i++) {
		int r = 0;

		for (int b = 0; b < 8; b++)
			r |= (i >> b & 1) << (7 - b);
		re[r] = x[i];
		im[r] = 0;
	}
	for (int len = 2; len <= W; len *= 2)
		for (int i = 0; i < W; i += len)
			for (int j = 0; j < len / 2; j++) {
				int t = j * (2048 / len), u = i + j, v = u + len / 2;
				double wr = dcos[t], wi = -dsin[t];
				double xr = re[v] * wr - im[v] * wi, xi = re[v] * wi + im[v] * wr;

				re[v] = re[u] - xr;
				im[v] = im[u] - xi;
				re[u] += xr;
				im[u] += xi;
			}
	for (int k = 0; k < BINS; k++)
		pw[k] = re[k] * re[k] + im[k] * im[k];
}

/* The first bin with the largest (weighted) power; -1 if all are 0. */
static int peak_bin(const double *pw, const float *weight)
{
	int k = -1;
	double m = 0;

	for (int i = 0; i < BINS; i++) {
		double p = weight ? pw[i] * weight[i] : pw[i];

		if (p > m) {
			m = p;
			k = i;
		}
	}
	return k;
}

static double energy(const float *x, int n)
{
	double e = 0;

	for (int i = 0; i < n; i++)
		e += (double)x[i] * x[i];
	return e;
}

/* --- the synthesis (the decoder's) --- */

static void waves_synth(const A3pToneSet *ts, int ch, int b, const A3pEnvelope *env, int off,
                        float *out)
{
	const A3pToneBand *tb = &ts->band[ch][b];
	int pos;

	for (int w = 0; w < tb->num_wavs; w++) {
		const A3pWave *wv = &tb->wav[w];
		float amp = amp_sf_tab[wv->amp_sf];
		int inc = wv->freq;

		pos = (wv->phase * 64 - (off ^ 128) * inc) & 2047;
		for (int i = 0; i < 128; i++) {
			out[i] += sine_table[pos] * amp;
			pos = (pos + inc) & 2047;
		}
	}
	if (ts->invert[b] && ch)
		for (int i = 0; i < 128; i++)
			out[i] = -out[i];
	if (env->has_start) {
		pos = env->start_pos * 4 - off;
		if (pos > 0 && pos <= 128) {
			memset(out, 0, pos * sizeof(float));
			if (!env->has_stop || env->start_pos != env->stop_pos)
				for (int i = 0; i < 4 && pos + i < 128; i++)
					out[pos + i] *= hann[32 * i];
		}
	}
	if (env->has_stop) {
		pos = (env->stop_pos + 1) * 4 - off;
		if (pos > 0 && pos <= 128) {
			for (int i = 1; i <= 4; i++)
				out[pos - i] *= hann[32 * (i - 1)];
			memset(out + pos, 0, (128 - pos) * sizeof(float));
		}
	}
}

void atrac3plus_tones_synth(const A3pToneFrame *prev, const A3pToneFrame *now, int ch, int b,
                            float *out)
{
	const A3pEnvelope *pe = &prev->synth[ch][b], *ne = &now->synth[ch][b];
	int pw = prev->set.band[ch][b].num_wavs, nw = now->set.band[ch][b].num_wavs;
	int reg1 = pe->stop_pos >= 32, reg2 = ne->start_pos < 32;
	float w1[128] = { 0 }, w2[128] = { 0 };

	init_tables();
	if (pw && reg1)
		waves_synth(&prev->set, ch, b, pe, 128, w1);
	if (nw && reg2)
		waves_synth(&now->set, ch, b, ne, 0, w2);
	for (int i = 0; i < 128; i++) {
		if (pw && nw && reg1 && reg2) {
			w1[i] *= hann[128 + i];
			w2[i] *= hann[i];
		} else {
			if (pw && !pe->has_stop)
				w1[i] *= hann[128 + i];
			if (nw && !ne->has_start)
				w2[i] *= hann[i];
		}
		out[i] = w1[i] + w2[i];
	}
}

/* FFmpeg's curr_env from the previous frame's coded envelope and this one's. */
static void synth_envelope(const A3pEnvelope *prev, const A3pEnvelope *now, A3pEnvelope *cur)
{
	cur->has_start = 1;
	if (now->has_start && now->start_pos < now->stop_pos)
		cur->start_pos = now->start_pos + 32;
	else if (prev->has_start)
		cur->start_pos = prev->start_pos;
	else
		cur->has_start = cur->start_pos = 0;
	cur->has_stop = 1;
	if (prev->has_stop && prev->stop_pos >= cur->start_pos)
		cur->stop_pos = prev->stop_pos;
	else if (now->has_stop)
		cur->stop_pos = now->stop_pos + 32;
	else
		cur->has_stop = 0, cur->stop_pos = 64;
}

static const A3pEnvelope env_none = { 0, 0, -1, 32 };

static int env_equal(const A3pEnvelope *a, const A3pEnvelope *b)
{
	return a->has_start == b->has_start && a->has_stop == b->has_stop &&
	       (!a->has_start || a->start_pos == b->start_pos) &&
	       (!a->has_stop || a->stop_pos == b->stop_pos);
}

/* --- the coded envelope of a band's F4-F6 --- */

static float abs_peak(const float *x, int n)
{
	float m = 0;

	for (int i = 0; i < n; i++)
		m = fmaxf(m, fabsf(x[i]));
	return m;
}

static void coded_envelope(const float *f4, A3pEnvelope *env)
{
	const float *f5 = f4 + 128, *f6 = f4 + 256;
	float G[32], PR[32], before = abs_peak(f4 + 64, 64), after = abs_peak(f6, 64);
	float tail = abs_peak(f4 + 120, 8), next = abs_peak(f6, 4), loudest = 0, m;
	int pk = 0, start = -1, stop = -1;

	for (int g = 0; g < 32; g++) {
		G[g] = abs_peak(f5 + 4 * g, 4);
		if (G[g] > loudest) {
			loudest = G[g];
			pk = g;
		}
	}
	for (int g = 0; g < 32; g++)
		PR[g] = fmaxf(G[g & ~1], G[g | 1]);
	if (after > loudest)
		pk = 32;
	m = before;
	for (int g = 0; g < 32; g++) {
		float following = g < 31 ? G[g + 1] : next;

		m = fmaxf(m, G[g]);
		/* A start needs a candidate before the loudest group. */
		if (following > 4 * m && loudest > 0 && G[g] > 0 && g < pk)
			start = g;
	}
	if (before > loudest)
		pk = 0;
	m = after;
	for (int g = 31; g >= pk; g--) {
		m = fmaxf(m, PR[g]);
		if (loudest > 0 && PR[g] > 0 && (g ? PR[g - 1] : tail) > 2 * m)
			stop = g;
	}
	*env = env_none;
	if (start >= 0) {
		env->has_start = 1;
		env->start_pos = start + 2 > 31 ? 31 : start + 2;   /* 30, 31: 31 */
	}
	if (stop >= 0) {
		env->has_stop = 1;
		env->stop_pos = stop >= 30 ? 31 : stop;
	}
}

/* --- the wave search --- */

typedef struct {
	int freq;
	double amp, phase;          /* phase at window sample 128, 1/2048 turns */
	double resid;
} Fit;

/* Least squares a sin + c cos at frequency f over [p0, p1). */
static Fit fit_at(const float *s, int p0, int p1, int f)
{
	double ss = 0, cc = 0, sc = 0, xs = 0, xc = 0, xx = 0, a = 0, c = 0, det;
	Fit r = { f, 0, 0, 0 };

	for (int j = p0; j < p1; j++) {
		int t = f * j & 2047;

		xx += (double)s[j] * s[j];
		ss += dsin[t] * dsin[t];
		cc += dcos[t] * dcos[t];
		sc += dsin[t] * dcos[t];
		xs += s[j] * dsin[t];
		xc += s[j] * dcos[t];
	}
	det = ss * cc - sc * sc;
	if (f == 0 && p1 > p0) {
		c = xc / (p1 - p0);
	} else if (det > 1e-9 * (ss + cc) * (ss + cc)) {
		a = (xs * cc - xc * sc) / det;
		c = (xc * ss - xs * sc) / det;
	}
	r.resid = xx - a * xs - c * xc;
	r.amp = sqrt(a * a + c * c);
	r.phase = fmod(floor(atan2(c, a) * 2048 / (2 * M_PI) + 0.5) + 128.0 * f, 2048);
	if (r.phase < 0)
		r.phase += 2048;
	return r;
}

/* The fit at peak bin k: the best of the even frequencies around 8k, then
 * an odd neighbour. */
static Fit fit_peak(const float *s, int p0, int p1, int k)
{
	Fit best = { -1, 0, 0, INFINITY }, second = best, odd;
	int top = -1;

	for (int f = 8 * k - 4; f <= 8 * k + 2; f += 2) {
		Fit r;

		if (f < 0 || f > 1023)
			continue;
		r = fit_at(s, p0, p1, f);
		top = f;
		if (r.resid < best.resid) {
			second = best;
			best = r;
		} else if (r.resid < second.resid) {
			second = r;
		}
	}
	/* never a negative frequency */
	if (second.freq >= 0) {
		int f = second.freq > best.freq ? best.freq + 1 : best.freq - 1;

		if (f >= 0 && f <= 1023 && (odd = fit_at(s, p0, p1, f)).resid < best.resid)
			best = odd;
	}
	if (best.freq == top && top + 1 <= 1023 && best.freq % 2 == 0) {
		odd = fit_at(s, p0, p1, top + 1);
		if (odd.resid < best.resid)
			best = odd;
	}
	return best;
}

/* Mode 1 quantisation, and the dequantised wave subtracted from s. */
static A3pWave quantise(const Fit *r)
{
	A3pWave w = { r->freq, 0, 0, (int)floor(r->phase / 64 + 0.5) & 31 };

	while (w.amp_sf < 63 && amp_sf_tab[w.amp_sf] < a3p_tone_amp_factor * r->amp)
		w.amp_sf++;
	return w;
}

static void subtract(float *s, int p0, int p1, const A3pWave *w)
{
	for (int j = p0; j < p1; j++)
		s[j] -= amp_sf_tab[w->amp_sf] * sine_table[(w->phase * 64 + (j - 128) * w->freq + 2048 * 64) & 2047];
}

static double restricted_energy(const float *s, int p0, int p1)
{
	return energy(s + p0, p1 - p0);
}

typedef struct {
	int decision, stereo, rate_class;
	const double *pl, *pr;      /* a shared band's channels' powers */
	const float *band;          /* the band's samples, not restricted */
} SearchCtx;

/* Up to n waves of s (256 samples, zero outside [p0, p1)) into tb. */
static void search(const SearchCtx *sc, int b, float *s, int p0, int p1, int n, A3pToneBand *tb)
{
	double pw[BINS], e = restricted_energy(s, p0, p1);
	float weight[BINS], ref[8], *wp = NULL, tmp[W];
	int k, loudest = 0, weighted = sc->decision == 3;
	double q = (sc->stereo ? sc->rate_class < 23 : sc->rate_class < 19) ? 0.3 : 0.9;

	tb->num_wavs = 0;
	if (weighted) {
		static const int len[5] = { 256, 224, 192, 160, 128 };
		int i = 0;
		float g;

		while (i < 5 && p1 - p0 < len[i])
			i++;
		g = a3p_tone_atten[i];
		for (int j = 0; j < 8; j++) {
			/* the band's whole samples, also outside the envelope: the
			 * reference encodes' first frames show it */
			ref[j] = abs_peak(sc->band + 32 * j, 32);
			if (ref[j] > ref[loudest])
				loudest = j;
		}
		for (int j = 0; j < W; j++)
			s[j] *= g;
		e = restricted_energy(s, p0, p1);
		for (int i2 = 0; i2 < BINS; i2++)
			weight[i2] = !sc->pl || (sc->pl[i2] > 0.25 * sc->pr[i2] && sc->pl[i2] < 4 * sc->pr[i2]);
		power(s, pw);
		if (b == 0) {
			double lo = 0, hi = 0;

			for (int i2 = 0; i2 < 64; i2++) {
				lo += pw[i2];
				hi += pw[64 + i2];
			}
			if (lo > 0 && hi > 0 && lo > 16 * hi)
				for (int i2 = 64; i2 < BINS; i2++)
					weight[i2] = 0;
		}
		wp = weight;
	} else {
		power(s, pw);
	}
	k = peak_bin(pw, wp);
	while (tb->num_wavs < n && k >= 0) {
		Fit r = fit_peak(s, p0, p1, k);
		A3pWave w = quantise(&r);
		double e2;
		int bad = 0;

		memcpy(tmp, s, sizeof(tmp));
		subtract(s, p0, p1, &w);
		e2 = restricted_energy(s, p0, p1);
		for (int j = 0; weighted && j < loudest; j++)
			bad |= abs_peak(s + 32 * j, 32) > 1.75f * ref[j];
		if (bad || e2 > e) {
			memcpy(s, tmp, sizeof(tmp));
			break;
		}
		tb->wav[tb->num_wavs++] = w;
		if (weighted && e > 0 && e2 / e > q)
			break;
		e = e2;
		power(s, pw);
		k = peak_bin(pw, wp);
	}
	/* by frequency, lowest first, equal ones in found order */
	for (int i = 1; i < tb->num_wavs; i++)
		for (int j = i; j > 0 && tb->wav[j - 1].freq > tb->wav[j].freq; j--) {
			A3pWave t = tb->wav[j];

			tb->wav[j] = tb->wav[j - 1];
			tb->wav[j - 1] = t;
		}
}

/* --- measurements, the decision, the budgets --- */

static void sort_desc(const double *v, int *order)
{
	for (int i = 0; i < 16; i++) {
		int j = i;

		for (; j > 0 && v[i] > v[order[j - 1]]; j--)
			order[j] = order[j - 1];
		order[j] = i;
	}
}

/* A channel's subband energies, their order and its kind. The subbands'
 * spectra are made when something looks at them (spectrum). */
static void measure(const float (*hist)[A3P_HISTORY][128], A3pToneMeasures *m)
{
	m->total = 0;
	for (int b = 0; b < 16; b++) {
		m->e[b] = energy(hist[b][4], W) / W;
		m->total += m->e[b];
		m->has_pw[b] = 0;
	}
	sort_desc(m->e, m->order);
	m->kind = NEITHER;
	/* zero or invalid energy: no tones */
	if (!(m->total > 0) || !isfinite(m->total))
		return;
	if (m->e[m->order[0]] + m->e[m->order[1]] > a3p_tone_concentrated * m->total)
		m->kind = CONCENTRATED;
	else if (4 * m->e[m->order[15]] > m->e[m->order[0]])
		m->kind = FLAT;
}

/* Subband b's power spectrum and peak, unless the frame has them already. Most
 * frames need none, or those of a shared band. */
static void spectrum(const float (*hist)[A3P_HISTORY][128], A3pToneMeasures *m, int b)
{
	double sum = 0, max = 0;

	if (m->has_pw[b])
		return;
	m->has_pw[b] = 1;
	power(hist[b][4], m->pw[b]);
	m->pk[b] = peak_bin(m->pw[b], NULL);
	for (int k = 0; k < BINS; k++) {
		sum += m->pw[b][k];
		max = fmax(max, m->pw[b][k]);
	}
	m->pk_power[b] = max;
	m->peakiness[b] = sum > 0 ? max / (sum / BINS) : 0;
}

/* Step 3: a channel's result, 0..3. */
static int verify(const float (*hist)[A3P_HISTORY][128], A3pToneMeasures *m, int relaxed)
{
	double thr = relaxed ? 6 : 30, loud;

	if (m->total < 1 || m->kind == NEITHER)
		return m->total < 1 || !isfinite(m->total) ? 0 : 3;
	for (int b = 0; b < 16; b++)
		spectrum(hist, m, b);
	loud = m->pk_power[m->order[0]];
	/* loudest first, stopping at the first failure; within 8 bins includes 8 */
	if (m->kind == CONCENTRATED) {
		for (int i = 0; i < 16; i++) {
			int b = m->order[i];

			if (m->pk[b] < 0)
				return 0;
			if (i < 2 && (!(m->peakiness[b] > thr) ||
			              (!relaxed && abs(m->pk[b] - m->pk[m->order[0]]) > 8)))
				return 3;
		}
		return 1;
	}
	for (int b = 0; b < 16; b++)
		if (m->pk[b] < 0)
			return 0;
	for (int b = 0; b < 16; b++)
		if (!(m->peakiness[b] > thr) || fabs(20 * log10(m->pk_power[b] / loud)) > 24)
			return 3;
	return 2;
}

void atrac3plus_tones(A3pAnalysis *a)
{
	A3pToneMeasures *cm = a->tone_measures;
	A3pToneFrame *now = &a->tones[0], *prev = &a->tones[1];
	A3pToneSet *ts = &now->set;
	int nch = a->cfg.channels, c = a->cfg.rate_class, stereo = nch == 2, t = a->cfg.t;
	int decision = 3, order[16], n[2][16] = { { 0 } }, total = 0;
	double lv[16], sum = 0;

	init_tables();
	memmove(&a->tones[1], &a->tones[0], 4 * sizeof(A3pToneFrame));
	memset(now, 0, sizeof(*now));
	for (int ch = 0; ch < 2; ch++)
		for (int b = 0; b < 16; b++)
			ts->band[ch][b].env = env_none;
	ts->amp_mode = 1;   /* mode 0 never carries waves: see below */
	ts->num_bands = 1;
	for (int b = 0; b < 16; b++)
		order[b] = b;
	if (a->cfg.mode == A3P_MODE_LFE)
		goto subtract;

	/* measurements and the decision */
	for (int ch = 0; ch < nch; ch++)
		measure((const float (*)[A3P_HISTORY][128])a->hist[ch], &cm[ch]);
	if (stereo ? c >= 12 : c >= 10) {
		int stop = 0, res = 0;

		for (int ch = 0; ch < nch; ch++)
			stop |= cm[ch].kind == NEITHER && cm[ch].total > 0 && !t;
		if (!stop) {
			for (int b = 0; stereo && b < 16; b++) {
				const float *l = a->hist[0][b][4], *r = a->hist[1][b][4];
				double el = energy(l, W), er = energy(r, W), s = 0, d;

				if (!env_equal(&prev->set.band[0][b].env, &prev->set.band[1][b].env))
					continue;
				for (int i = 0; i < W; i++)
					s += (double)(l[i] - r[i]) * (l[i] - r[i]);
				/* the side level */
				if ((el == 0 && er == 0) || s == 0)
					d = 60;
				else if (el == 0 || er == 0)
					d = 0;
				else
					d = fmin(60, -20 * log10(s / fmax(el, er)));
				ts->sharing[b] = d >= 20 || d < -11;
				ts->invert[b] = d < -11;
			}
			for (int ch = 0; ch < nch; ch++)
				res |= verify((const float (*)[A3P_HISTORY][128])a->hist[ch], &cm[ch], a->flags & 2);
			decision = res;
			if (decision == 1 || decision == 2)
				ts->num_bands = 16;
			else if (t)
				ts->num_bands = (stereo ? c < 25 : c < 19) ? 1 : 2;
		}
	}
	if (decision == 1)
		a->flags |= 1;
	ts->present = decision == 1 || decision == 2 || t;
	/* A decision of 0 searches nothing, with or without T; with T the tones are
	 * present with no waves. */
	if (!ts->present || decision == 0)
		goto subtract;
	{
		double e[16];

		for (int b = 0; b < 16; b++)
			e[b] = cm[0].e[b] + (stereo ? cm[1].e[b] : 0);
		sort_desc(e, order);
		/* keep the tone bands, in that order */
		for (int i = 0, j = 0; i < 16; i++)
			if (order[i] < ts->num_bands)
				order[j++] = order[i];
	}

	/* coded envelopes (decision 3); a shared band needs equal ones */
	for (int i = 0; decision == 3 && i < ts->num_bands; i++) {
		int b = order[i];

		for (int ch = 0; ch < nch; ch++)
			coded_envelope(a->hist[ch][b][4], &ts->band[ch][b].env);
		if (stereo && !env_equal(&ts->band[0][b].env, &ts->band[1][b].env))
			ts->sharing[b] = ts->invert[b] = 0;
	}

	/* wave counts */
	for (int i = 0; i < ts->num_bands; i++) {
		int b = order[i];
		double s = (double)cm[0].e[b] + (stereo ? cm[1].e[b] : 0);

		lv[b] = s < 1 ? 0 : 20 * log10(s);
		sum += lv[b];
	}
	if (sum > 0) {
		int N, rem, want[16];

		if (decision != 3) {
			N = c < 11 ? 0 : c < 13 ? 12 : 48;
			for (int i = 0; i < ts->num_bands; i++)
				want[order[i]] = imax_(1, (int)lround(N * lv[order[i]] / sum));
		} else {
			int spare, got = 0;

			N = c < 5 ? 3 : c < 11 ? 6 : c < 13 ? 12 : c < 15 ? 24 : 48;
			spare = N - (4 * ts->num_bands + 4);
			for (int i = 0; i < ts->num_bands; i++) {
				int b = order[i], k = (int)lround(spare * lv[b] / sum) + 4;

				k = k < 4 ? 4 : k;
				/* subbands 0 and 1, whatever the band grouping */
				if (b <= 1)
					k += 2;
				want[b] = k & ~1;
				got += want[b];
			}
			if (N - got >= 2)
				want[0] += N - got;
		}
		rem = N;
		for (int i = 0; i < ts->num_bands; i++) {
			int b = order[i], k = want[b] < rem ? want[b] : rem;
			int shared = stereo && ts->sharing[b];

			if (!stereo)
				n[0][b] = k;
			else if (shared && decision != 3)
				n[0][b] = k;
			else {
				n[0][b] = k - k / 2;
				n[1][b] = shared ? 0 : k / 2;
			}
			for (int ch = 0; ch < nch; ch++) {
				int *v = &n[ch][b];

				if (decision == 2)
					*v = *v > 3 ? 3 : *v;
				else if (decision == 1 && c >= 15)
					*v = *v > 15 ? 15 : *v;
				else if (decision == 1) {
					int cap = c >= 13 ? 8 : 3;

					*v = i >= 3 ? 0 : *v > cap ? cap : *v;
					if (*v == 1)
						*v = 0;
				} else
					*v = *v > 15 ? 15 : *v < 0 ? 0 : *v;
			}
			rem -= n[0][b] + n[1][b];
		}
	}

	/* the searches, bands in order, channel 0 then 1 */
	for (int ch = 0; ch < nch; ch++)
		for (int b = 0; b < 16; b++)
			synth_envelope(&prev->set.band[ch][b].env, &ts->band[ch][b].env, &now->synth[ch][b]);
	for (int i = 0; i < ts->num_bands; i++) {
		int b = order[i];

		for (int ch = 0; ch < nch; ch++) {
			const A3pEnvelope *se = &now->synth[ch][b];
			int p0 = se->has_start ? se->start_pos * 4 : 0;
			int p1 = se->has_stop ? se->stop_pos * 4 + 4 : 256;
			int shared = stereo && ts->sharing[b];
			float s[W], band[W];
			SearchCtx sc = { decision, stereo, c, NULL, NULL, band };

			if (shared && ch == 1) {
				ts->band[1][b] = ts->band[0][b];
				continue;
			}
			/* the window F4-F5 runs on from F4's row, as in measure() */
			const float *x = a->hist[ch][b][4], *r = a->hist[1][b][4];

			p1 = p1 > 256 ? 256 : p1;
			for (int j = 0; j < W; j++) {
				float l = x[j];

				if (shared)
					l = ts->invert[b] ? (l - r[j]) / 2 : (l + r[j]) / 2;
				band[j] = l;
				s[j] = j >= p0 && j < p1 ? l : 0;
			}
			if (shared) {
				for (int k = 0; k < 2; k++)
					spectrum((const float (*)[A3P_HISTORY][128])a->hist[k], &cm[k], b);
				sc.pl = cm[0].pw[b];
				sc.pr = cm[1].pw[b];
			}
			search(&sc, b, s, p0, p1, n[ch][b], &ts->band[ch][b]);
			total += ts->band[ch][b].num_wavs;
		}
	}
	if (total > 48)
		for (int ch = 0; ch < 2; ch++)
			for (int b = 0; b < 16; b++)
				ts->band[ch][b].num_wavs = 0;

subtract:
	if (!ts->present)
		memset(ts->sharing, 0, sizeof(ts->sharing)), memset(ts->invert, 0, sizeof(ts->invert));
	for (int b = ts->num_bands; b < 16; b++)
		ts->sharing[b] = ts->invert[b] = 0;
	/* F4 less the previous frame's tones and this frame's */
	for (int ch = 0; ch < nch; ch++)
		for (int b = 0; b < 16; b++) {
			float y[128];

			synth_envelope(&prev->set.band[ch][b].env, &ts->band[ch][b].env, &now->synth[ch][b]);
			if (!prev->set.band[ch][b].num_wavs && !ts->band[ch][b].num_wavs)
				continue;
			atrac3plus_tones_synth(prev, now, ch, b, y);
			for (int i = 0; i < 128; i++)
				a->hist[ch][b][4][i] -= y[i];
		}
}
