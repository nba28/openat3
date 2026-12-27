/*
 * openat3 — the contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * make check, the ATRAC3plus coding side: random blocks written by the
 * section writers read back by the frame parser unchanged; the allocation
 * fits its budget.
 */

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "atrac3plus_analysis.h"
#include "atrac3plus_code.h"

int check_coding(void);

static int failed;

#define CHECK(cond) do { if (!(cond)) { failed++; \
	fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #cond); } } while (0)

static unsigned seed = 1;

static int rnd(int n)
{
	seed = seed * 1103515245 + 12345;
	return (int)((seed >> 8) % (unsigned)n);
}

static const int max_q[8] = { 0, 1, 2, 3, 5, 7, 15, 31 };

static void random_gain(A3pGain *g)
{
	int n = rnd(3) ? 0 : rnd(8), loc = -1;

	memset(g, 0, sizeof(*g));
	for (int i = 0; i < n && loc < 31 - (n - i - 1); i++) {
		loc += 1 + rnd(rnd(2) ? 3 : 31 - loc - (n - i - 1));
		if (loc > 31)
			break;
		g->loc[g->num_points] = loc;
		g->lev[g->num_points++] = rnd(4) ? 4 + rnd(6) : rnd(16);
	}
}

static void random_block(A3pBlockCode *b)
{
	static const int nqs[] = { 1, 2, 3, 12, 20, 24, 26, 27, 28, 32 };

	memset(b, 0, sizeof(*b));
	b->nch = 1 + rnd(2);
	b->nq = nqs[rnd(10)];
	b->full_table = rnd(4) != 0;
	b->profile_r = !b->full_table;
	b->tonal = !rnd(8);
	for (int ch = 0; ch < b->nch; ch++) {
		A3pChanCode *c = &b->ch[ch];
		int top = rnd(b->nq + 1), base = rnd(8), sf = 10 + rnd(40);

		c->table_set = rnd(2);
		for (int u = 0; u < b->nq; u++) {
			if (rnd(3)) /* smooth */
				c->wl[u] = u < top ? (base + 7 - u / 4 + rnd(2)) % 8 : rnd(4) ? 0 : 1;
			else
				c->wl[u] = rnd(8);
			if (ch && rnd(3) == 0)
				c->wl[u] = b->ch[0].wl[u];
			sf += rnd(5) - 2;
			c->sf[u] = rnd(6) ? (sf < 0 ? 0 : sf > 63 ? 63 : sf) : rnd(64);
			if (ch && rnd(4) == 0)
				c->sf[u] = b->ch[0].sf[u];
		}
		for (int i = 0; i < 5; i++)
			c->power[i] = rnd(16);
		for (int sb = 0; sb < 16; sb++) {
			c->wnd[sb] = rnd(2);
			random_gain(&c->gain[sb]);
			if (ch && rnd(2))
				c->gain[sb] = b->ch[0].gain[sb];
		}
	}
	a3p_block_set_used(b);
	for (int ch = 0; ch < b->nch; ch++) {
		A3pChanCode *c = &b->ch[ch];

		for (int u = 0; u < b->used; u++) {
			int first = atrac3p_qu_to_spec_pos[u], n = atrac3p_qu_to_spec_pos[u + 1] - first;
			int w = c->wl[u];

			if (!w) {
				c->ct[u] = ch && b->ch[0].wl[u] ? rnd(2) : 0;
				continue;
			}
			c->ct[u] = rnd(b->full_table ? 8 : 4);
			for (int i = 0; i < n; i++)
				c->q[first + i] = rnd(3) ? 0 : rnd(2 * max_q[w] + 1) - max_q[w];
			while (a3p_put_unit_spectrum(&(BitWriter){ 0 }, a3p_spec_table(b, ch, u),
			                             c->q + first, n) < 0)
				c->q[first + rnd(n)] /= 2;
		}
	}
	for (int sb = 0; sb < 16; sb++) {
		b->swap[sb] = rnd(2);
		b->negate[sb] = rnd(2);
	}
	if ((b->tones.present = rnd(2))) {
		int left = 48;

		b->tones.amp_mode = 1;
		b->tones.num_bands = 1 + rnd(16);
		for (int sb = 0; sb < b->tones.num_bands; sb++) {
			b->tones.sharing[sb] = b->nch == 2 && rnd(3) == 0;
			b->tones.invert[sb] = b->nch == 2 && rnd(2);
			for (int ch = 0; ch < b->nch; ch++) {
				A3pToneBand *t = &b->tones.band[ch][sb];
				int f = rnd(1024);

				if (ch && b->tones.sharing[sb])
					continue;
				if (ch && rnd(2))
					*t = b->tones.band[0][sb];
				else {
					t->env.has_start = rnd(2);
					t->env.start_pos = t->env.has_start ? rnd(32) : 0;
					t->env.has_stop = rnd(2);
					t->env.stop_pos = t->env.has_stop ? rnd(32) : 0;
					t->num_wavs = rnd(4);
					for (int i = 0; i < t->num_wavs; i++) {
						f = f + rnd(rnd(2) ? 8 : 300);
						t->wav[i].freq = f > 1023 ? 1023 : f;
						t->wav[i].amp_sf = rnd(2) ? 20 + rnd(30) : rnd(64);
						t->wav[i].phase = rnd(32);
					}
				}
				if (t->num_wavs > left)
					t->num_wavs = left;
				left -= t->num_wavs;
			}
		}
	}
}

static int gain_same(const A3pGain *a, const A3pGain *b)
{
	if (a->num_points != b->num_points)
		return 0;
	for (int i = 0; i < a->num_points; i++)
		if (a->lev[i] != b->lev[i] || a->loc[i] != b->loc[i])
			return 0;
	return 1;
}

/* Every section written reads back as written, in the bits it claims. */
static void check_writer(void)
{
	static A3pBlockCode b;
	static A3pUnit u;
	static uint8_t buf[8192];
	int bad = 0, masters = 0;

	for (int trial = 0; trial < 3000; trial++) {
		BitWriter bw, cnt = a3p_counter();
		BitReader br;
		int bits, ncs, ok = 1;

		random_block(&b);
		oa3_bw_init(&bw, buf, sizeof(buf));
		bits = a3p_put_block(&bw, &b);
		a3p_put_block(&cnt, &b);
		ok &= !bw.overflow && bits == (int)bw.pos && cnt.pos == bw.pos;
		oa3_br_init(&br, buf, sizeof(buf));
		ok &= !atrac3plus_parse_unit(&br, b.nch, &u) && (int)br.pos == bits;
		ok &= u.nq == b.nq && u.used_qu == b.used && (!b.used || u.use_full_table == b.full_table);
		ncs = a3p_subbands(b.used);
		for (int ch = 0; ch < b.nch && ok; ch++) {
			const A3pChanCode *c = &b.ch[ch];
			const A3pChannel *p = &u.ch[ch];

			for (int q = 0; q < b.nq; q++)
				ok &= p->wl[q] == c->wl[q];
			for (int q = 0; q < b.used; q++) {
				ok &= p->sf[q] == c->sf[q];
				if (c->wl[q] || (ch && b.ch[0].wl[q]))
					ok &= p->ct[q] == c->ct[q];
				for (int i = atrac3p_qu_to_spec_pos[q]; c->wl[q] && i < atrac3p_qu_to_spec_pos[q + 1]; i++)
					ok &= p->spec[i] == c->q[i];
			}
			ok &= !b.used || p->table_type == c->table_set;
			for (int i = 0; b.used > 2 && i < atrac3p_subband_to_num_powgrps[ncs - 1]; i++)
				ok &= p->power_levs[i] == c->power[i];
			for (int sb = 0; sb < a3p_subbands(b.nq); sb++)
				ok &= p->wnd_shape[sb] == c->wnd[sb];
			for (int sb = 0; sb < 16; sb++)
				ok &= gain_same(&p->gain[sb], &c->gain[sb]);
		}
		for (int sb = 0; sb < ncs && b.nch == 2; sb++)
			ok &= u.swap[sb] == b.swap[sb] && u.negate[sb] == b.negate[sb];
		ok &= u.tones_present == b.tones.present;
		if (b.tones.present && ok) {
			static A3pToneSet x;    /* as coded: the parser does not swap back */
			int master[16];

			x = b.tones;
			a3p_tone_master(&x, b.nch, master);
			ok &= u.num_tone_bands == b.tones.num_bands;
			for (int sb = 0; sb < b.tones.num_bands && ok; sb++) {
				masters += master[sb];
				if (b.nch == 2)
					ok &= u.tone_sharing[sb] == b.tones.sharing[sb] &&
					      u.tone_master[sb] == master[sb] &&
					      u.invert_phase[sb] == b.tones.invert[sb];
				for (int ch = 0; ch < b.nch; ch++) {
					const A3pToneBand *t = &x.band[ch][sb];
					const A3pTones *p = &u.ch[ch].tones[sb];

					if (ch && b.tones.sharing[sb])
						continue;
					ok &= p->num_wavs == t->num_wavs && p->env.has_start == t->env.has_start &&
					      p->env.has_stop == t->env.has_stop &&
					      (!t->env.has_start || p->env.start_pos == t->env.start_pos) &&
					      (!t->env.has_stop || p->env.stop_pos == t->env.stop_pos);
					for (int i = 0; i < t->num_wavs && ok; i++) {
						const A3pWave *w = &u.waves[p->start_index + i];

						ok &= w->freq == t->wav[i].freq && w->amp_sf == t->wav[i].amp_sf &&
						      w->phase == t->wav[i].phase;
					}
				}
			}
		}
		if (!ok && bad++ < 5)
			fprintf(stderr, "writer round trip failed: trial %d nch %d nq %d\n", trial, b.nch, b.nq);
	}
	CHECK(bad == 0 && masters > 0);
}

/* The spectrum's price is what the writer writes, in every table, also for
 * values a table cannot code. */
static void check_spectrum_price(void)
{
	int bad = 0, none = 0;

	for (int trial = 0; trial < 20000; trial++) {
		int q[128], n = 16 << rnd(4), w = 1 + rnd(7), range = rnd(4) ? max_q[w] : 1 + rnd(40);
		A3pUnitValues v;

		for (int i = 0; i < n; i++)
			q[i] = rnd(3) ? 0 : rnd(2 * range + 1) - range;
		a3p_unit_values(&v, q, n);
		for (int k = 0; k < 16; k++) {
			BitWriter cnt = a3p_counter();
			int t = (rnd(2) ? k : rnd(16)) * 7 + w - 1;
			int bits = a3p_put_unit_spectrum(&cnt, t, q, n);

			bad += a3p_unit_spectrum_bits(&v, t) != bits;
			none += bits < 0;
		}
	}
	CHECK(bad == 0 && none > 0);
}

static float gauss(void)
{
	float s = 0;

	for (int i = 0; i < 4; i++)
		s += rnd(2001) / 1000.0f - 1;
	return s;
}

/* A random block of a format: noise falling with frequency, some peaks,
 * sometimes gain points and tones. */
static void random_analysis(A3pBlockAnalysis *a, int mode, int cls, int units, int is,
                            int rate, int reduced)
{
	int nsb = atrac3p_qu_to_subband[units - 1] + 1;

	for (int ch = 0; ch < 2; ch++) {
		memcpy(a->ch[ch].gain_prev, a->ch[ch].gain, sizeof(a->ch[ch].gain));
		memcpy(a->ch[ch].wnd_shape_prev, a->ch[ch].wnd_shape, sizeof(a->ch[ch].wnd_shape));
	}
	a->mode = mode;
	a->channels = mode == A3P_MODE_JOINT || mode == A3P_MODE_STEREO ? 2 : 1;
	a->sample_rate = rate;
	a->reduced = reduced;
	a->rate_class = cls;
	a->units = units;
	a->intensity_start = is;
	a->tone_history = cls < 30 ? (a->tone_history << 1 | !rnd(6)) & 0x7F : 0;
	for (int ch = 0; ch < a->channels; ch++)
		for (int k = 0; k < 2048; k++) {
			float v = k < nsb * 128 ? 300 * expf(-k / 300.0f) * gauss() : 0;

			if (k < nsb * 128 && !rnd(97))
				v *= 20;
			a->ch[ch].spec[k] = ch ? 0.6f * a->ch[0].spec[k] + 0.4f * v : v;
		}
	for (int ch = 0; ch < a->channels; ch++) {
		memcpy(a->ch[ch].plain, a->ch[ch].spec, sizeof(a->ch[ch].plain));
		for (int sb = 0; sb < 16; sb++) {
			a->ch[ch].wnd_shape[sb] = !rnd(5);
			if (sb < nsb && !rnd(4) && mode != A3P_MODE_LFE)
				random_gain(&a->ch[ch].gain[sb]);
			else
				memset(&a->ch[ch].gain[sb], 0, sizeof(A3pGain));
		}
	}
	for (int sb = 0; sb < 16; sb++) {
		a->side[sb] = (float)(rnd(90) - 25);
		a->side_newer[sb] = (float)(rnd(90) - 25);
		a->energy[0][sb] = a->energy[1][sb] = sb < nsb;
		a->swap[sb] = 0;
		a->gain_shared[sb] = !rnd(2);
	}
	memset(&a->tones, 0, sizeof(a->tones));
	if (mode != A3P_MODE_LFE && (a->tones.present = !rnd(3))) {
		a->tones.amp_mode = rnd(2);
		a->tones.num_bands = 1 + rnd(3);
		for (int sb = 0; sb < a->tones.num_bands; sb++)
			for (int ch = 0; ch < a->channels; ch++) {
				A3pToneBand *t = &a->tones.band[ch][sb];

				t->num_wavs = rnd(4);
				for (int i = 0; i < t->num_wavs; i++) {
					t->wav[i].freq = 100 * i + rnd(90);
					t->wav[i].amp_sf = 20 + rnd(20);
					t->wav[i].amp_index = rnd(16);
					t->wav[i].phase = rnd(32);
				}
			}
	}
}

/* Random spectra through the allocation: every frame reads back, within its
 * bytes; at a high rate the coded spectrum follows the input. */
static void check_alloc(void)
{
	static const struct {
		int nblocks, bytes, mode[5], cls[5], units[5], is[5];
	} cases[] = {
		{ 1, 192, { A3P_MODE_MONO }, { 11 }, { 24 }, { 16 } },
		{ 1, 280, { A3P_MODE_JOINT }, { 13 }, { 26 }, { 3 } },
		{ 1, 1120, { A3P_MODE_JOINT }, { 25 }, { 29 }, { 11 } },
		{ 1, 2048, { A3P_MODE_STEREO }, { 30 }, { 32 }, { 16 } },
		{ 4, 1488, { A3P_MODE_JOINT, A3P_MODE_MONO, A3P_MODE_JOINT, A3P_MODE_LFE },
		  { 19, 15, 19, 0 }, { 27, 27, 27, 1 }, { 7, 16, 7, 16 } },
	};
	static A3pBlockAnalysis a[5];
	static A3pUnit u;
	static uint8_t frame[4096];
	int bad = 0;
	double snr_sig = 0, snr_err = 0;

	for (size_t n = 0; n < sizeof(cases) / sizeof(cases[0]); n++) {
		A3pCoder *coder = atrac3plus_coder_new();

		memset(a, 0, sizeof(a));
		for (int f = 0; f < 12; f++) {
			BitReader br;
			int ok;

			for (int i = 0; i < cases[n].nblocks; i++)
				random_analysis(&a[i], cases[n].mode[i], cases[n].cls[i], cases[n].units[i],
				                cases[n].is[i], 44100, 0);
			ok = !atrac3plus_code_frame(coder, a, cases[n].nblocks, frame, cases[n].bytes);
			oa3_br_init(&br, frame, cases[n].bytes);
			ok &= oa3_br_get(&br, 1) == 0;
			for (int i = 0; i < cases[n].nblocks && ok; i++) {
				ok &= (int)oa3_br_get(&br, 2) == a[i].channels - 1;
				ok &= !atrac3plus_parse_unit(&br, a[i].channels, &u) && !u.mute;
				if (n == 3 && f > 1)
					for (int k = 0; k < 2048; k++) {
						int q = 0;
						double v;

						while (atrac3p_qu_to_spec_pos[q + 1] <= k)
							q++;
						v = u.ch[0].spec[k] * atrac3p_sf_tab[u.ch[0].sf[q]] *
						    atrac3p_mant_tab[u.ch[0].wl[q]];
						snr_sig += (double)a[i].ch[0].spec[k] * a[i].ch[0].spec[k];
						snr_err += (v - a[i].ch[0].spec[k]) * (v - a[i].ch[0].spec[k]);
					}
			}
			ok &= oa3_br_get(&br, 2) == 3 && !br.overrun;
			if (!ok && bad++ < 5)
				fprintf(stderr, "allocation check failed: case %zu frame %d\n", n, f);
		}
		atrac3plus_coder_free(coder);
	}
	CHECK(bad == 0);
	/* 352 kbps stereo: the coded spectrum within 25 dB */
	CHECK(10 * log10(snr_sig / snr_err) > 25);
}

/* The formats' own blocks (the analysis' configuration) through the
 * allocation: 48 kHz, and profile R at 44.1 kHz stereo (4 code tables, no
 * channel 0 word-length modes 1 and 2). Every frame reads back. */
static void check_formats(void)
{
	static const struct {
		int rate, channels, kbps, reduced;
	} fmts[] = {
		{ 48000, 1, 32, 0 }, { 48000, 1, 128, 0 }, { 48000, 2, 64, 0 }, { 48000, 2, 192, 0 },
		{ 48000, 2, 320, 0 }, { 48000, 6, 384, 0 },
		{ 44100, 2, 64, 1 }, { 44100, 2, 128, 1 }, { 44100, 2, 256, 1 }, { 44100, 2, 352, 1 },
	};
	static A3pBlockAnalysis a[5];
	static A3pUnit u;
	static uint8_t frame[4096];
	int bad = 0, restricted = 1;

	for (size_t n = 0; n < sizeof(fmts) / sizeof(fmts[0]); n++) {
		A3pCoder *coder = atrac3plus_coder_new();
		A3pConfig cfg;

		if (atrac3plus_config(fmts[n].rate, fmts[n].channels, fmts[n].kbps, fmts[n].reduced, &cfg)) {
			bad++;
			continue;
		}
		memset(a, 0, sizeof(a));
		for (int f = 0; f < 12; f++) {
			BitReader br;
			int ok;

			for (int i = 0; i < cfg.nblocks; i++) {
				const A3pBlockConfig *bc = &cfg.block[i];

				random_analysis(&a[i], bc->mode, bc->rate_class, bc->units, bc->intensity_start,
				                fmts[n].rate, fmts[n].reduced);
			}
			ok = !atrac3plus_code_frame(coder, a, cfg.nblocks, frame, cfg.frame_bytes);
			oa3_br_init(&br, frame, cfg.frame_bytes);
			ok &= oa3_br_get(&br, 1) == 0;
			for (int i = 0; i < cfg.nblocks && ok; i++) {
				ok &= (int)oa3_br_get(&br, 2) == a[i].channels - 1;
				ok &= !atrac3plus_parse_unit(&br, a[i].channels, &u) && !u.mute;
				if (fmts[n].reduced)
					restricted &= !u.use_full_table && u.ch[0].wl_mode != 1 && u.ch[0].wl_mode != 2;
			}
			ok &= oa3_br_get(&br, 2) == 3 && !br.overrun;
			if (!ok && bad++ < 5)
				fprintf(stderr, "format check failed: %d Hz %d ch %d kbps%s, frame %d\n",
				        fmts[n].rate, fmts[n].channels, fmts[n].kbps, fmts[n].reduced ? " R" : "", f);
		}
		atrac3plus_coder_free(coder);
	}
	CHECK(bad == 0);
	CHECK(restricted);
}

int check_coding(void)
{
	atrac3p_init_tables();
	check_writer();
	check_spectrum_price();
	check_alloc();
	check_formats();
	return failed;
}
