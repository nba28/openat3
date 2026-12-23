/*
 * openat3 — the contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * a3pmeasure [-v] in.wav ref.at3: runs the ATRAC3plus analysis on in.wav at
 * ref.at3's format and compares its gain points and tones, frame by frame, with
 * those parsed from ref.at3. Tones are compared as coded: ours with the
 * writer's tone master exchanges. gain.set.frame0.*: the first coded frame's
 * subbands, per channel.
 *
 * Prints counts "name agree of": one line per measure. -v: each differing
 * subband's gain points (level code@location) to stderr.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "atrac3plus.h"
#include "atrac3plus_analysis.h"
#include "atrac3plus_code.h"
#include "atrac3plus_tab.h"
#include "params.h"
#include "riff.h"

static const int *get(const Params *ps, int *n, const char *name)
{
	for (int i = 0; i < ps->n; i++)
		if (!strcmp(ps->p[i].name, name)) {
			*n = ps->p[i].n;
			return ps->pool + ps->p[i].off;
		}
	*n = 0;
	return NULL;
}

static const int *getf(const Params *ps, int *n, const char *fmt, int ch)
{
	char name[32];

	snprintf(name, sizeof(name), fmt, ch);
	return get(ps, n, name);
}

enum { GAIN_SET, GAIN_FRAME0_CH0, GAIN_FRAME0_CH1, GAIN_ANY_OURS, GAIN_ANY_REF, GAIN_N, GAIN_LOCS_LEVS_GIVEN_N,
       TONE_PRESENT, TONE_BANDS, TONE_BAND_N, TONE_FREQ, TONE_AMP1, TONE_PHASE1, M };
static const char *names[M] = {
	"gain.set", "gain.set.frame0.ch0", "gain.set.frame0.ch1", "gain.any.ours", "gain.any.ref", "gain.n", "gain.set|n",
	"tones.present", "tones.mode+bands", "tones.band.n", "tones.freq", "tones.amp+-1",
	"tones.phase+-1",
};
static long agree[M], total[M];

static void count(int m, int ok)
{
	agree[m] += ok != 0;
	total[m]++;
}

/* The reference's waves of each channel and band, in bitstream order. */
static void ref_waves(const Params *ps, int nch, int bands, A3pWave w[2][16][16], int n[2][16])
{
	int nf, na, np, k, ns;
	const int *fr = get(ps, &nf, "tones.freq"), *amp = get(ps, &na, "tones.amp");
	const int *ph = get(ps, &np, "tones.phase"), *sh = get(ps, &ns, "tones.sharing");

	k = 0;
	for (int ch = 0; ch < nch; ch++) {
		int cnt;
		const int *num = getf(ps, &cnt, "ch%d.tones.n", ch);

		for (int b = 0; b < bands; b++) {
			n[ch][b] = num ? num[b] : 0;
			if (ch && sh && sh[b]) {    /* the parser leaves a shared band's channel 1 empty */
				n[1][b] = n[0][b];
				memcpy(w[1][b], w[0][b], sizeof(w[0][b]));
				continue;
			}
			for (int i = 0; i < n[ch][b] && k < nf; i++, k++)
				w[ch][b][i] = (A3pWave){ fr[k], amp[k], 0, ph[k] };
		}
	}
}

int main(int argc, char **argv)
{
	static Params ps;
	static A3pAnalysis a;
	Wav wav;
	At3File ref;
	A3pConfig cfg;
	const char *err;
	long frames;
	int verbose = argc == 4 && !strcmp(argv[1], "-v");

	argv += verbose;
	argc -= verbose;
	if (argc != 3) {
		fprintf(stderr, "usage: a3pmeasure [-v] in.wav ref.at3\n");
		return 2;
	}
	if ((err = oa3_wav_read(argv[1], &wav)) || (err = at3_read(argv[2], &ref))) {
		fprintf(stderr, "a3pmeasure: %s\n", err);
		return 1;
	}
	if (!ref.fmt.atrac3plus || ref.fmt.channels != wav.channels ||
	    atrac3plus_config(44100, wav.channels, ref.fmt.kbps, 0, &cfg)) {
		fprintf(stderr, "a3pmeasure: not an ATRAC3plus file of this input\n");
		return 1;
	}
	atrac3plus_analysis_init(&a, &cfg, 0);
	frames = ref.frames;
	for (long j = 0; j < frames + A3P_ANALYSIS_DELAY; j++) {
		float x[2][2048];
		const float *xp[2] = { x[0], x[1] };
		const A3pBlockAnalysis *o = &a.out;
		int nch = wav.channels, n, coded, units;
		const int *nq;

		for (int ch = 0; ch < nch; ch++)
			for (int i = 0; i < 2048; i++) {
				long s = j * 2048 + i;

				x[ch][i] = s < wav.frames ? wav.samples[s * nch + ch] * 32768 : 0;
			}
		atrac3plus_analysis_frame(&a, xp);
		if (j < A3P_ANALYSIS_DELAY ||
		    atrac3plus_parse_frame(ref.data + (j - A3P_ANALYSIS_DELAY) * ref.fmt.frame_bytes,
		                           &ref.fmt, &ps))
			continue;
		nq = get(&ps, &n, "nq");
		units = nq ? *nq : 32;
		coded = atrac3p_qu_to_subband[units - 1] + 1;

		/* gain points over the reference's coded subbands */
		for (int ch = 0; ch < nch; ch++) {
			int nn, nl, nc, k = 0;
			const int *rn = getf(&ps, &nn, "ch%d.gain.n", ch);
			const int *rl = getf(&ps, &nl, "ch%d.gain.lev", ch);
			const int *rc = getf(&ps, &nc, "ch%d.gain.loc", ch);
			const int *rs = getf(&ps, &nn, "ch%d.gain.subbands", ch);

			for (int b = 0; b < coded; b++) {
				const A3pGain *g = &o->ch[ch].gain[b];
				int rcount = rn && (!rs || b < *rs) ? rn[b] : 0, same = rcount == g->num_points;

				for (int i = 0; i < rcount; i++, k++)
					if (same && (k >= nl || rl[k] != g->lev[i] || rc[k] != g->loc[i]))
						same = 0;
				count(GAIN_SET, same);
				if (j == A3P_ANALYSIS_DELAY)
					count(GAIN_FRAME0_CH0 + ch, same);
				if (!same && verbose) {
					fprintf(stderr, "frame %ld ch %d subband %d: ref", j - A3P_ANALYSIS_DELAY, ch, b);
					for (int i = k - rcount; i < k; i++)
						fprintf(stderr, " %d@%d", rl[i], rc[i]);
					fprintf(stderr, ", ours");
					for (int i = 0; i < g->num_points; i++)
						fprintf(stderr, " %d@%d", g->lev[i], g->loc[i]);
					fprintf(stderr, "\n");
				}
				count(GAIN_N, rcount == g->num_points);
				if (rcount == g->num_points && rcount)
					count(GAIN_LOCS_LEVS_GIVEN_N, same);
				agree[GAIN_ANY_OURS] += g->num_points > 0;
				agree[GAIN_ANY_REF] += rcount > 0;
				total[GAIN_ANY_OURS]++;
				total[GAIN_ANY_REF]++;
			}
		}

		/* tones */
		{
			int np, nb, present, bands, n_ref[2][16], master[16];
			const int *rp = get(&ps, &np, "tones"), *rb = get(&ps, &nb, "tones.bands");
			static A3pWave w[2][16][16];
			static A3pToneSet coded;    /* ours as the writer codes them */

			coded = o->tones;
			a3p_tone_master(&coded, nch, master);

			present = rp ? *rp : 0;
			bands = present && rb ? *rb : 0;
			count(TONE_PRESENT, present == o->tones.present);
			if (!present && !o->tones.present)
				continue;
			count(TONE_BANDS, present == o->tones.present &&
			                  (!present || bands == o->tones.num_bands));
			if (!present)
				continue;
			ref_waves(&ps, nch, bands, w, n_ref);
			for (int ch = 0; ch < nch; ch++)
				for (int b = 0; b < bands; b++) {
					const A3pToneBand *tb = &coded.band[ch][b];
					int ours = o->tones.present && b < o->tones.num_bands ? tb->num_wavs : 0, fsame = 1;

					if (!n_ref[ch][b] && !ours)
						continue;
					count(TONE_BAND_N, n_ref[ch][b] == ours);
					if (n_ref[ch][b] != ours)
						continue;
					for (int i = 0; i < ours; i++)
						fsame &= w[ch][b][i].freq == tb->wav[i].freq;
					count(TONE_FREQ, fsame);
					for (int i = 0; fsame && i < ours; i++) {
						int dp = (w[ch][b][i].phase - tb->wav[i].phase + 32) % 32;

						count(TONE_AMP1, abs(w[ch][b][i].amp_sf - tb->wav[i].amp_sf) <= 1);
						count(TONE_PHASE1, dp <= 1 || dp == 31);
					}
				}
		}
	}
	for (int m = 0; m < M; m++)
		printf("%-18s %8ld %8ld\n", names[m], agree[m], total[m]);
	oa3_wav_free(&wav);
	at3_free(&ref);
	return 0;
}
