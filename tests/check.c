/*
 * openat3 — the contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * make check: a few runnable checks per module. The decoder-side transforms
 * below follow FFmpeg's libavcodec/atrac.c, atrac3.c and atrac3plusdsp.c
 * (LGPL-2.1-or-later) and stand in for a decoder.
 */

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>

#include "atrac3_enc.h"
#include "atrac3plus.h"
#include "atrac3plus_analysis.h"
#include "atrac3plus_tab.h"
#include "dsp.h"
#include "oma.h"
#include "riff.h"

static int failed;

int check_coding(void);

#define CHECK(cond) do { if (!(cond)) { failed++; \
	fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #cond); } } while (0)

static const char *tmp = "build/check.tmp";

static void check_bits(void)
{
	uint8_t buf[8];
	BitWriter bw;
	BitReader br;

	bw_init(&bw, buf, sizeof(buf));
	bw_put(&bw, 5, 3);
	bw_put(&bw, 0x1234, 16);
	bw_put(&bw, 0x7FFFFFFF, 31);
	CHECK(!bw.overflow && bw.pos == 50);
	br_init(&br, buf, sizeof(buf));
	CHECK(br_get(&br, 3) == 5);
	CHECK(br_get(&br, 16) == 0x1234);
	CHECK(br_get(&br, 31) == 0x7FFFFFFF);
	CHECK(br_sget(&br, 4) == 0 && !br.overrun);
	br_get(&br, 20);
	CHECK(br.overrun);
	CHECK(sign_extend(0xF, 4) == -1 && sign_extend(7, 4) == 7 && sign_extend(8, 4) == -8);
	bw_put(&bw, 0, 20);
	CHECK(bw.overflow);
}

/* Every symbol of a code reads back as itself. */
static void roundtrip(const Huff *h)
{
	uint8_t buf[1024];
	BitWriter bw;
	BitReader br;

	bw_init(&bw, buf, sizeof(buf));
	for (int i = 0; i < h->n; i++)
		CHECK(huff_put(&bw, h, h->sym[i]) == h->len[i]);
	br_init(&br, buf, sizeof(buf));
	for (int i = 0; i < h->n; i++)
		CHECK(huff_get(&br, h) == h->sym[i]);
}

static void check_huff(void)
{
	atrac3_init_tables();
	atrac3p_init_tables();
	for (int i = 0; i < 7; i++)
		roundtrip(&atrac3_huff[i]);
	for (int i = 0; i < 4; i++) {
		roundtrip(&atrac3p_wl_huff[i]);
		roundtrip(&atrac3p_ct_huff[i]);
	}
	for (int i = 0; i < 8; i++)
		roundtrip(&atrac3p_sf_huff[i]);
	for (int i = 0; i < 112; i++)
		roundtrip(&atrac3p_spec_huff[i]);
	for (int i = 0; i < 11; i++)
		roundtrip(&atrac3p_gain_huff[i]);
	for (int i = 0; i < 7; i++)
		roundtrip(&atrac3p_tone_huff[i]);
	/* ATRAC3's selector 1 code: 9 symbols, lengths 1, 3, 3, 4, 4, 5, 5, 5, 5 */
	CHECK(atrac3_huff[0].n == 9 && atrac3_huff[0].code[0] == 0 && atrac3_huff[0].code[1] == 4);
}

/* Writes a WAV file: fmt chunk fields, an optional extra chunk, data. */
static void write_wav(int tag, int ch, int rate, int bits, int fmt_size, const char *extra,
                      int extra_size, int data_size, int riff_extra)
{
	FILE *f = fopen(tmp, "wb");
	uint8_t h[64] = { 0 };
	int riff = 4 + 8 + fmt_size + (extra ? 8 + extra_size : 0) + 8 + data_size + riff_extra;

#define LE(p, v, n) for (int i_ = 0; i_ < (n); i_++) (p)[i_] = (uint8_t)((unsigned)(v) >> 8 * i_)
	fwrite("RIFF", 1, 4, f);
	LE(h, riff, 4); fwrite(h, 1, 4, f);
	fwrite("WAVEfmt ", 1, 8, f);
	LE(h, fmt_size, 4); fwrite(h, 1, 4, f);
	memset(h, 0, sizeof(h));
	LE(h, tag, 2); LE(h + 2, ch, 2); LE(h + 4, rate, 4); LE(h + 8, rate * ch * bits / 8, 4);
	LE(h + 12, ch * bits / 8, 2); LE(h + 14, bits, 2);
	fwrite(h, 1, fmt_size, f);
	if (extra) {
		fwrite(extra, 1, 4, f);
		LE(h, extra_size, 4); fwrite(h, 1, 4, f);
		memset(h, 0, sizeof(h));
		fwrite(h, 1, extra_size + (extra_size & 1), f);
	}
	fwrite("data", 1, 4, f);
	LE(h, data_size, 4); fwrite(h, 1, 4, f);
	for (int i = 0; i < data_size; i++)
		fputc(i & 1 ? 0x40 : 0x00, f);
	fclose(f);
}

static void check_wav(void)
{
	Wav w;

	write_wav(1, 2, 44100, 16, 16, "LIST", 5, 400, 1);
	CHECK(!wav_read(tmp, &w) && w.frames == 100 && w.channels == 2 &&
	      fabsf(w.samples[0] - 0.5f) < 1e-6f);
	wav_free(&w);
	write_wav(1, 1, 44100, 8, 16, NULL, 0, 10, 0);
	CHECK(!wav_read(tmp, &w) && w.frames == 10);
	wav_free(&w);
	write_wav(1, 1, 44100, 24, 16, NULL, 0, 30, 0);
	CHECK(!wav_read(tmp, &w) && w.frames == 10);
	wav_free(&w);
	write_wav(3, 1, 44100, 32, 16, NULL, 0, 40, 0);
	CHECK(!wav_read(tmp, &w) && w.frames == 10);
	wav_free(&w);

	write_wav(1, 1, 44100, 4, 16, NULL, 0, 10, 0);       /* under 8 bits */
	CHECK(wav_read(tmp, &w));
	write_wav(1, 1, 48000, 16, 16, NULL, 0, 10, 0);      /* read; the tool has no row for it */
	CHECK(!wav_read(tmp, &w) && w.rate == 48000);
	wav_free(&w);
	write_wav(1, 1, 44100, 16, 14, NULL, 0, 10, 0);      /* fmt too short */
	CHECK(wav_read(tmp, &w));
	write_wav(1, 1, 44100, 16, 16, "fact", 2, 10, 0);    /* fact under 4 bytes */
	CHECK(wav_read(tmp, &w));
	write_wav(1, 1, 44100, 16, 16, NULL, 0, 11, 0);      /* half a sample: dropped */
	CHECK(!wav_read(tmp, &w) && w.frames == 5 && !w.missing);
	wav_free(&w);
	write_wav(1, 1, 44100, 16, 16, NULL, 0, 10, 100);    /* RIFF size past the end */
	CHECK(wav_read(tmp, &w));
	write_wav(0xFFFE, 1, 44100, 16, 18, NULL, 0, 10, 0); /* extensible, fmt too short */
	CHECK(wav_read(tmp, &w));
	{   /* a chunk other than data claiming more than the file holds */
		FILE *f;

		write_wav(1, 1, 44100, 16, 16, "LIST", 4, 10, 0);
		f = fopen(tmp, "r+b");
		fseek(f, 40, SEEK_SET);
		fputc(0xFF, f);
		fclose(f);
		CHECK(wav_read(tmp, &w));
	}
	{   /* no fmt chunk */
		FILE *f = fopen(tmp, "wb");
		fwrite("RIFF\x10\0\0\0WAVEdata\x04\0\0\0\0\0\0\0", 1, 24, f);
		fclose(f);
		CHECK(wav_read(tmp, &w));
	}
	{   /* a data chunk cut short by the end of the file: what is there */
		FILE *f;

		write_wav(1, 1, 44100, 16, 16, NULL, 0, 10, 0);
		f = fopen(tmp, "r+b");
		fseek(f, 4, SEEK_SET);
		fputc(36 + 20, f);        /* RIFF and data sizes say 20 bytes */
		fseek(f, 40, SEEK_SET);
		fputc(20, f);
		fclose(f);
		CHECK(!wav_read(tmp, &w) && w.frames == 5 && w.missing == 5);
		wav_free(&w);
	}
	{   /* a smpl chunk's first loop */
		uint8_t smpl[60] = { 0 };
		FILE *f;

		smpl[28] = 1;
		smpl[44] = 3;
		smpl[48] = 7;
		write_wav(1, 1, 44100, 16, 16, "smpl", 60, 20, 0);
		f = fopen(tmp, "r+b");
		fseek(f, 44, SEEK_SET);
		fwrite(smpl, 1, 60, f);
		fclose(f);
		CHECK(!wav_read(tmp, &w) && w.loop && w.loop_start == 3 && w.loop_end == 7 &&
		      w.smpl_loops == 1);
		wav_free(&w);
		smpl[44] = 8;             /* ends before it starts */
		f = fopen(tmp, "r+b");
		fseek(f, 44, SEEK_SET);
		fwrite(smpl, 1, 60, f);
		fclose(f);
		CHECK(wav_read(tmp, &w));
	}
}

static int hex(const char *s, uint8_t *out)
{
	int n = 0;

	for (; s[0] && s[1]; s += 2)
		out[n++] = (uint8_t)strtol((char[3]){ s[0], s[1], 0 }, NULL, 16);
	return n;
}

/* Headers as Sony's files have them, 220500 samples. */
static void check_header(const char *expect, int kbps, int ch, uint32_t frames)
{
	uint8_t want[128], got[128];
	int n = hex(expect, want);
	At3Format fmt;
	At3File at3;
	FILE *f = fopen(tmp, "wb");

	CHECK(!at3_format(kbps, ch, &fmt));
	CHECK(!at3_write_header(f, &fmt, 220500, frames, fmt.atrac3plus ? 2048 : 1024, NULL));
	for (uint32_t i = 0; i < frames * fmt.block_align; i++)
		fputc(0, f);
	fclose(f);
	f = fopen(tmp, "rb");
	CHECK(fread(got, 1, n, f) == (size_t)n);
	fclose(f);
	CHECK(!memcmp(want, got, n));
	CHECK(!at3_read(tmp, &at3));
	CHECK(at3.fmt.kbps == kbps && at3.fmt.channels == ch && at3.frames == frames &&
	      at3.samples == 220500 && at3.fmt.joint_stereo == fmt.joint_stereo);
	at3_free(&at3);
}

/* .oma: the tag block's synchsafe size and padding, the EA3 header's codec
 * parameters (as FFmpeg reads them), tags that aren't UTF-8 refused. */
static void check_oma(void)
{
	static const struct { int kbps, ch; uint32_t params; } row[] = {
		{ 66, 2, 0x00022018 },    /* ATRAC3, joint stereo, 44.1 kHz, 192 bytes */
		{ 132, 2, 0x00002030 },   /* ATRAC3, 384 bytes */
		{ 64, 2, 0x0100282e },    /* ATRAC3plus, stereo, 376 bytes */
		{ 32, 1, 0x01002417 },    /* ATRAC3plus, mono, 192 bytes */
	};
	OmaTags tags = { "T\xc3\xa9st \xf0\x9f\x8e\xb5", "A", NULL, "G", 3 };
	uint8_t h[512];
	At3Format fmt;
	FILE *f;

	for (size_t i = 0; i < sizeof(row) / sizeof(row[0]); i++) {
		long n, size;

		CHECK(!at3_format(row[i].kbps, row[i].ch, &fmt));
		f = fopen(tmp, "w+b");
		CHECK(f && !oma_write_header(f, &fmt, 441000, &tags));
		n = ftell(f);
		rewind(f);
		CHECK(n <= (long)sizeof(h) && fread(h, 1, n, f) == (size_t)n);
		fclose(f);
		size = h[6] << 21 | h[7] << 14 | h[8] << 7 | h[9];
		CHECK(!memcmp(h, "ea3\3\0\0", 6) && !((h[6] | h[7] | h[8] | h[9]) & 0x80));
		CHECK(size % 16 == 6 && n == 10 + size + 96);
		CHECK(!memcmp(h + 10, "TIT2\0\0\0\x0f\0\0\2\0T\0\xe9", 16));
		CHECK(!memcmp(h + 10 + size, "EA3\1\0\x60\xff\xff", 8));
		CHECK((uint32_t)(h[size + 42] << 24 | h[size + 43] << 16 | h[size + 44] << 8 | h[size + 45]) ==
		      row[i].params);
	}
	CHECK(!at3_format(66, 1, &fmt) && !oma_format_ok(&fmt));
	tags.album = "\xc0\xaf";   /* overlong */
	CHECK(!oma_tags_ok(&tags));
	tags.album = "\xed\xa0\x80";   /* a surrogate */
	CHECK(!oma_tags_ok(&tags));
	tags.album = "\xe2\x82";   /* cut short */
	CHECK(!oma_tags_ok(&tags));
	tags.album = "\xe2\x82\xac";
	CHECK(oma_tags_ok(&tags));
	CHECK(!at3_format(64, 2, &fmt) && (f = fopen(tmp, "wb")));
	tags.genre = "\xff";
	CHECK(oma_write_header(f, &fmt, 1, &tags) == -1);
	fclose(f);
}

static void check_container(void)
{
	At3Format fmt;
	At3Loop loop = { 1, 100, 199 };
	At3File at3;
	FILE *f;

	check_header("5249464604a3000057415645666d7420200000007002020044ac00004d200000c000"
	             "00000e0001000010000001000100010000006661637408000000545d030000040000"
	             "64617461c0a20000", 66, 2, 217);
	check_header("52494646c445010057415645666d7420200000007002020044ac00009a4000008001"
	             "00000e0001000010000000000000010000006661637408000000545d030000040000"
	             "6461746180450100", 132, 2, 217);
	check_header("524946461852000057415645666d742034000000feff010044ac000026100000c000"
	             "00002200000801000000bfaa23e958cb7144a119fffa01e4ce62010024170000000000"
	             "0000006661637408000000545d03000008000064617461c0510000", 32, 1, 109);
	check_header("5249464670a0000057415645666d742034000000feff020044ac0000a01f00007801"
	             "00002200000803000000bfaa23e958cb7144a119fffa01e4ce620100282e0000000000"
	             "0000006661637408000000545d0300000800006461746118a00000", 64, 2, 109);
	CHECK(at3_format(64, 2, &fmt) == 0 && fmt.atrac3plus && fmt.block_align == 376);
	CHECK(at3_format(66, 1, &fmt) == 0 && !fmt.atrac3plus && fmt.block_align == 192);
	CHECK(at3_format(105, 1, &fmt) < 0);

	/* a loop goes in a smpl chunk, at the lead-in's offset */
	at3_format(132, 2, &fmt);
	f = fopen(tmp, "wb");
	at3_write_header(f, &fmt, 1000, 2, 1500, &loop);
	for (int i = 0; i < 2 * 384; i++)
		fputc(0, f);
	fclose(f);
	CHECK(!at3_read(tmp, &at3) && at3.loop.on && at3.loop.start == 1600 && at3.loop.end == 1699 &&
	      at3.fact_delay == 1500);
	at3_free(&at3);
	/* a second smpl chunk (the fact chunk renamed) is refused */
	f = fopen(tmp, "r+b");
	fseek(f, 52, SEEK_SET);
	fwrite("smpl", 1, 4, f);
	fflush(f);
	CHECK(at3_read(tmp, &at3));
	fseek(f, 52, SEEK_SET);
	fwrite("fact", 1, 4, f);
	fclose(f);
	/* formats outside the table are refused */
	f = fopen(tmp, "r+b");
	fseek(f, 32, SEEK_SET);
	fputc(0x20, f);           /* block align 0x1020 */
	fputc(0x10, f);
	fclose(f);
	CHECK(at3_read(tmp, &at3));
}

/* --- decoder-side transforms --- */

static void iqmf(const float *lo, const float *hi, int n, float *out, float *delay)
{
	float w[48], temp[46 + 1024];

	for (int i = 0; i < 24; i++)
		w[i] = w[47 - i] = 2 * atrac3_qmf_48tap_half[i];
	memcpy(temp, delay, 46 * sizeof(float));
	for (int i = 0; i < n; i++) {
		temp[46 + 2 * i] = lo[i] + hi[i];
		temp[46 + 2 * i + 1] = lo[i] - hi[i];
	}
	for (int j = 0; j < n; j++) {
		float s1 = 0, s2 = 0;

		for (int i = 0; i < 48; i += 2) {
			s1 += temp[2 * j + i] * w[i];
			s2 += temp[2 * j + i + 1] * w[i + 1];
		}
		out[2 * j] = s2;
		out[2 * j + 1] = s1;
	}
	memcpy(delay, temp + 2 * n, 46 * sizeof(float));
}

static double snr(const float *ref, const float *x, long n)
{
	double s = 0, e = 0;

	for (long i = 0; i < n; i++) {
		s += (double)ref[i] * ref[i];
		e += (double)(x[i] - ref[i]) * (x[i] - ref[i]);
	}
	return 10 * log10(s / e);
}

static float *noise(long n, unsigned seed)
{
	float *x = malloc(n * sizeof(float));

	for (long i = 0; i < n; i++) {
		seed = seed * 1103515245 + 12345;
		x[i] = ((int)(seed >> 8 & 0xFFFF) - 32768) / 65536.0f;   /* -0.5 .. 0.5 */
	}
	return x;
}

/* FFmpeg's ff_atrac_gain_compensation for ATRAC3: now = the previous frame's
 * points, next = this frame's. */
static void atrac3_gain_compensation(const float *in, float *prev, const A3Gain *now,
                              const A3Gain *next, float *out)
{
	float scale = next->n ? exp2f((float)(4 - next->lev[0])) : 1;
	int pos = 0;

	for (int i = 0; i < now->n; i++) {
		float lev = exp2f((float)(4 - now->lev[i]));
		float inc = exp2f(-((i + 1 < now->n ? now->lev[i + 1] : 4) - now->lev[i]) / 8.0f);
		int last = now->loc[i] * 8;

		for (; pos < last; pos++)
			out[pos] = (in[pos] * scale + prev[pos]) * lev;
		for (; pos < last + 8; pos++) {
			out[pos] = (in[pos] * scale + prev[pos]) * lev;
			lev *= inc;
		}
	}
	for (; pos < 256; pos++)
		out[pos] = in[pos] * scale + prev[pos];
	memcpy(prev, in + 256, 256 * sizeof(float));
}

/* ATRAC3's analysis (QMF, gain control, MDCT) followed by the decoder's
 * synthesis gives the input back, 1162 samples later counted from the first
 * frame (lead-in 1093 + offset 69, less the lead block's frame). */
static void check_atrac3_transform(void)
{
	enum { FRAMES = 24, DELAY = 1024 + 138 };
	At3Format fmt;
	Atrac3Enc *e;
	float *x = noise((FRAMES + 1) * 1024, 1), *out = calloc(FRAMES * 1024, sizeof(float));
	float d[512], prev[4][512] = { { 0 } }, delay[3][46] = { { 0 } };
	A3Gain gprev[4] = { { 0 } };
	uint8_t frame[384];
	Mdct m;
	int points = 0;

	for (long i = 0; i < (FRAMES + 1) * 1024; i++)   /* bursts, for gain control */
		x[i] *= (i / 700) % 5 == 4 ? 30000 : 300;
	at3_format(52, 1, &fmt);
	e = atrac3_enc_new(&fmt);
	mdct_init(&m, 256);
	for (int i = 0, j = 255; i < 128; i++, j--) {   /* FFmpeg's mdct_window */
		float wi = (float)(sin(((i + 0.5) / 256.0 - 0.5) * M_PI) + 1.0);
		float wj = (float)(sin(((j + 0.5) / 256.0 - 0.5) * M_PI) + 1.0);
		float w = 0.5f * (wi * wi + wj * wj);
		d[i] = d[511 - i] = wi / w;
		d[j] = d[511 - j] = wj / w;
	}
	for (int f = 0; f <= FRAMES; f++) {
		const float *in[1] = { x + f * 1024 };
		float bands[4][256], lo[512], hi[512];

		if (!atrac3_enc_block(e, in, frame))
			continue;
		for (int b = 0; b < 4; b++) {
			float c[256], y[512];

			points += e->ch[0].gain[b].n;
			for (int k = 0; k < 256; k++)
				c[k] = e->ch[0].spec[b * 256 + (b & 1 ? 255 - k : k)];
			mdct_inverse(&m, c, 1.0, y);
			for (int j = 0; j < 512; j++)
				y[j] *= d[j];
			atrac3_gain_compensation(y, prev[b], &gprev[b], &e->ch[0].gain[b], bands[b]);
			gprev[b] = e->ch[0].gain[b];
		}
		iqmf(bands[0], bands[1], 256, lo, delay[0]);
		iqmf(bands[3], bands[2], 256, hi, delay[1]);
		iqmf(lo, hi, 512, out + (f - 1) * 1024, delay[2]);
	}
	CHECK(points > 0);
	/* algorithm 0's 0.99987 scale limits this to ~78 dB */
	CHECK(snr(x + 1024, out + DELAY + 1024, (FRAMES - 3) * 1024) > 60);
	atrac3_enc_free(e);
	free(x);
	free(out);
}

/* FFmpeg's ff_atrac_gain_compensation (libavcodec/atrac.c) with ATRAC3plus'
 * offset 6 and location scale 2, for 128 samples. */
static void gain_compensation(const float *in, float *prev, const A3pGain *now, const A3pGain *next,
                              float *out)
{
	float scale = next->num_points ? exp2f(6 - next->lev[0]) : 1.0f;
	int pos = 0;

	for (int i = 0; i < now->num_points; i++) {
		float lev = exp2f(6 - now->lev[i]);
		float inc = exp2f(-((i + 1 < now->num_points ? now->lev[i + 1] : 6) - now->lev[i]) / 4.0f);

		for (; pos < now->loc[i] * 4; pos++)
			out[pos] = (in[pos] * scale + prev[pos]) * lev;
		for (; pos < now->loc[i] * 4 + 4; pos++, lev *= inc)
			out[pos] = (in[pos] * scale + prev[pos]) * lev;
	}
	for (; pos < 128; pos++)
		out[pos] = in[pos] * scale + prev[pos];
	memcpy(prev, in + 128, 128 * sizeof(float));
}

/* The analysis' spectra through the decoder's IMDCT, windows, gain
 * compensation, tones and IPQF: the input again, 2416 samples later, scaled
 * by 1/32768. The block is made to code all 16 subbands. Mono 48 kbps has
 * window shapes, the look-ahead gain search and plain tone searches; stereo
 * 320 kbps (no joint stereo) the valley search and enveloped tones. */
static void check_atrac3plus_transform(int channels, int kbps)
{
	enum { FRAMES = 24 };
	long n = (FRAMES + A3P_ANALYSIS_DELAY) * 2048;
	float *x[2] = { noise(n, 2), noise(n, 7) }, *out[2];
	static float prev[2][2048];
	static A3pAnalysis a;
	static A3pToneFrame tones_prev;
	A3pConfig cfg;
	Ipqf h[2];
	Mdct m;
	int steep = 0, points = 0, waves = 0;

	/* noise, with two sines (mid subbands 0 and 1, both at bin 64) in some
	 * stretches; the right channel's noise is louder */
	for (long i = 0; i < n; i++)
		for (int ch = 0; ch < channels; ch++)
			x[ch][i] = i / 8192 % 3 ? x[ch][i] * (ch ? 0.3f : 0.1f) * (float)(i / 512 % 7 == 3 ? 8 : 1)
			                        : 0.3f * (float)sin(i * 0.0982) + 0.2f * (float)sin(i * 0.2945);
	memset(h, 0, sizeof(h));
	memset(prev, 0, sizeof(prev));
	memset(&tones_prev, 0, sizeof(tones_prev));
	CHECK(!atrac3plus_config(44100, channels, kbps, 0, &cfg));
	cfg.block[0].coded_subbands = 16;
	atrac3plus_analysis_init(&a, &cfg, 0);
	mdct_init(&m, 128);
	for (int ch = 0; ch < channels; ch++)
		out[ch] = calloc(n, sizeof(float));
	for (int f = 0; f < FRAMES + A3P_ANALYSIS_DELAY; f++) {
		float in[2][2048], t[2048];
		const float *ip[2] = { in[0], in[1] };

		for (int ch = 0; ch < channels; ch++)
			for (int i = 0; i < 2048; i++)
				in[ch][i] = x[ch][f * 2048 + i] * 32768;
		atrac3plus_analysis_frame(&a, ip);
		if (f < A3P_ANALYSIS_DELAY)
			continue;
		for (int ch = 0; ch < channels; ch++) {
			const A3pChannelAnalysis *c = &a.out.ch[ch];

			for (int sb = 0; sb < 16; sb++) {
				int w0 = c->wnd_shape_prev[sb], w1 = c->wnd_shape[sb];
				float co[128], y[256];

				steep += w1;
				for (int k = 0; k < 128; k++)
					co[k] = c->spec[sb * 128 + (sb & 1 ? 127 - k : k)];
				mdct_inverse(&m, co, 1.0, y);
				for (int j = 0; j < 128; j++) {   /* FFmpeg's ff_atrac3p_imdct windows */
					float s0 = (float)sin(M_PI * (j + 0.5) / 256), s1 = (float)sin(M_PI * (j - 32 + 0.5) / 128);

					y[j] *= w0 ? (j < 32 ? 0 : j >= 96 ? 1 : s1) : s0;
					y[255 - j] *= w1 ? (j < 32 ? 0 : j >= 96 ? 1 : s1) : s0;
				}
				gain_compensation(y, prev[ch] + sb * 128, &c->gain_prev[sb], &c->gain[sb], t + sb * 128);
				points += c->gain[sb].num_points;
				waves += a.tones[4].set.band[ch][sb].num_wavs;
				atrac3plus_tones_synth(&tones_prev, &a.tones[4], ch, sb, y);
				for (int j = 0; j < 128; j++)
					t[sb * 128 + j] += y[j];
			}
			atrac3p_ipqf(&h[ch], t, out[ch] + (f - A3P_ANALYSIS_DELAY) * 2048);
		}
		tones_prev = a.tones[4];
	}
	CHECK(steep >= 0 && steep < FRAMES * 16 * channels && points > 0 && waves > 0);
	CHECK(cfg.block[0].h ? steep == 0 : steep > 0);
	for (int ch = 0; ch < channels; ch++) {
		CHECK(snr(x[ch] + 2048, out[ch] + 2048 + ATRAC3P_DELAY, (FRAMES - 3) * 2048) > 60);
		free(out[ch]);
	}
	free(x[0]);
	free(x[1]);
}

/* The valley search's step records stay within 64 a frame: F3 is given 63
 * records before each search, so that F2 starts full but one and the search's
 * parts (both records of one may go to F2) meet the limit. Group peaks spread
 * over 2^0..2^14 make many valleys. Every frame's list holds each of its
 * records once. */
static void check_atrac3plus_valley_limit(void)
{
	static A3pAnalysis a;
	A3pConfig cfg;
	unsigned seed = 1;
	int shape[2][16] = { { 0 } }, full = 0, bounded = 1, lists = 1;

	CHECK(!atrac3plus_config(44100, 2, 320, 0, &cfg) && cfg.block[0].h);
	atrac3plus_analysis_init(&a, &cfg, 0);
	for (int f = 0; f < 50; f++) {
		for (int ch = 0; ch < 2; ch++)
			for (int b = 0; b < 16; b++) {
				A3pStepRecords *f3 = &a.steps[ch][b][2];

				for (int g = 0; g < 4 * 32; g++) {
					float v;

					seed = seed * 1103515245 + 12345;
					v = ldexpf(1, (int)(seed >> 16) % 15);
					for (int i = 0; i < 4; i++)
						a.hist[ch][b][1 + g / 32][4 * (g % 32) + i] = i == 1 ? v : 0;
				}
				f3->n = A3P_STEP_RECORDS - 1;
				for (int i = 0; i < f3->n; i++) {    /* by location, highest first */
					f3->r[i] = (A3pStepRecord){ 31 - i / 2, i & 1 ? 1 : -1, 100, -1, -1, 0, 1, 1, i };
					f3->list[i] = i;
				}
			}
		atrac3plus_valley(&a, 16, shape);
		for (int ch = 0; ch < 2; ch++)
			for (int b = 0; b < 16; b++)
				for (int k = 0; k < 3; k++) {
					const A3pStepRecords *r = &a.steps[ch][b][k];
					int seen[A3P_STEP_RECORDS] = { 0 };

					bounded &= r->n <= A3P_STEP_RECORDS;
					full += k == 1 && r->n == A3P_STEP_RECORDS;
					for (int i = 0; i < r->n && r->n <= A3P_STEP_RECORDS; i++)
						lists &= r->list[i] >= 0 && r->list[i] < r->n && !seen[r->list[i]]++;
				}
	}
	CHECK(bounded && lists && full > 0);
}

/* The formats' configuration, some rows: block 0 (and the mono block) class /
 * units / coded subbands, intensity start, H. */
static void check_atrac3plus_config(void)
{
	static const int rows[][11] = {
		/* rate, channels, kbps, class, units, subbands, IS, H, mono class, units, H */
		{ 44100, 1, 32, 11, 24, 8, 16, 0 }, { 44100, 1, 64, 15, 27, 11, 16, 1 },
		{ 44100, 1, 128, 23, 32, 16, 16, 1 }, { 44100, 2, 24, 9, 20, 5, 2, 0 },
		{ 44100, 2, 64, 15, 27, 11, 4, 0 }, { 44100, 2, 96, 19, 27, 11, 7, 1 },
		{ 44100, 2, 192, 25, 29, 13, 11, 1 }, { 44100, 2, 256, 27, 32, 16, 14, 1 },
		{ 44100, 2, 320, 29, 32, 16, 16, 1 }, { 44100, 2, 352, 30, 32, 16, 16, 1 },
		{ 44100, 6, 192, 16, 26, 10, 6, 0, 12, 26, 0 }, { 44100, 6, 256, 19, 27, 11, 7, 1, 15, 27, 1 },
		{ 44100, 6, 512, 25, 28, 12, 11, 1, 20, 28, 1 }, { 44100, 8, 384, 20, 27, 11, 8, 1, 15, 27, 1 },
		{ 44100, 8, 768, 25, 28, 12, 11, 1, 20, 28, 1 }, { 48000, 1, 32, 11, 23, 7, 16, 0 },
		{ 48000, 2, 256, 27, 30, 14, 11, 1 }, { 48000, 6, 192, 16, 25, 9, 6, 0, 12, 25, 0 },
		{ 48000, 8, 768, 25, 27, 11, 10, 1, 20, 27, 1 },
	};
	A3pConfig c;

	for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); i++) {
		const int *r = rows[i];
		const A3pBlockConfig *b = c.block;

		CHECK(!atrac3plus_config(r[0], r[1], r[2], 0, &c));
		CHECK(b->rate_class == r[3] && b->units == r[4] && b->coded_subbands == r[5] &&
		      b->intensity_start == r[6] && b->h == r[7] && b->t == b->h);
		if (r[1] > 2) {
			const A3pBlockConfig *lfe = &c.block[c.nblocks - 1];

			CHECK(b[1].mode == A3P_MODE_MONO && b[1].rate_class == r[8] && b[1].units == r[9] &&
			      b[1].h == r[10]);
			CHECK(lfe->mode == A3P_MODE_LFE && lfe->rate_class == 0 && lfe->units == 1 &&
			      lfe->coded_subbands == 1 && !lfe->h && lfe->src[0] == 3);
		}
	}
	CHECK(atrac3plus_config(44100, 2, 100, 0, &c) == -1);
	CHECK(!atrac3plus_config(44100, 2, 192, 1, &c) && !c.block[0].h && c.block[0].t);
	CHECK(!atrac3plus_config(44100, 2, 96, 1, &c) && !c.block[0].t);
}

/* The gain compensation window, example values. */
static void check_atrac3plus_gain_window(void)
{
	A3pGain none = { 0 }, now = { 1, { 8 }, { 10 } }, prev = { 1, { 4 }, { 5 } };
	float w[256];

	CHECK(!atrac3plus_gain_window(&none, &none, w));
	CHECK(atrac3plus_gain_window(&none, &now, w));
	CHECK(w[0] == 4 && w[167] == 4 && fabsf(w[169] - (float)exp2(1.5)) < 1e-6f && w[172] == 1);
	CHECK(atrac3plus_gain_window(&prev, &none, w));
	CHECK(w[0] == 0.25f && w[19] == 0.25f && fabsf(w[22] - 0.5f) < 1e-6f && w[24] == 1 && w[255] == 1);
}

/* Points from cumulative levels, and their tidying. */
static void check_atrac3plus_gain_points(void)
{
	int lev[33] = { 0 }, many[33] = { 0 };
	A3pGain g;

	for (int i = 0; i <= 5; i++)
		lev[i] = 3;
	lev[6] = lev[7] = -2;
	CHECK(atrac3plus_gain_points(lev, &g) == 2 && g.loc[0] == 5 && g.lev[0] == 9 &&
	      g.loc[1] == 7 && g.lev[1] == 4);
	for (int i = 0; i < 16; i += 2)
		many[i] = 1;
	CHECK(atrac3plus_gain_points(many, &g) == -1 && g.num_points == 0);
	/* equal neighbours, a last level 6, a repeated location */
	g = (A3pGain){ 5, { 9, 9, 4, 4, 6 }, { 1, 3, 5, 5, 9 } };
	atrac3plus_gain_tidy(&g);
	CHECK(g.num_points == 2 && g.lev[0] == 9 && g.loc[0] == 3 && g.lev[1] == 4 && g.loc[1] == 5);
}

/* Stereo measures: a louder right channel is swapped; above the intensity
 * start both channels carry the sum (their spectra are proportional). */
static void check_atrac3plus_stereo(void)
{
	enum { FRAMES = 12 };
	float *l = noise(FRAMES * 2048, 5), *r = noise(FRAMES * 2048, 6);
	static A3pAnalysis a;
	A3pConfig cfg;
	double corr[2] = { 0, 0 };

	for (int pass = 0; pass < 2; pass++) {
		CHECK(!atrac3plus_config(44100, 2, pass ? 128 : 320, 0, &cfg));
		atrac3plus_analysis_init(&a, &cfg, 0);
		for (int f = 0; f < FRAMES; f++) {
			float x[2][2048];
			const float *xp[2] = { x[0], x[1] };

			for (int i = 0; i < 2048; i++) {
				x[0][i] = l[f * 2048 + i] * 3000;
				x[1][i] = r[f * 2048 + i] * (pass ? 3000 : 12000) + x[0][i] * 2;
			}
			atrac3plus_analysis_frame(&a, xp);
		}
		if (!pass) {
			for (int b = 0; b < 16; b++)
				CHECK(a.out.swap[b] == 1 && a.out.side[b] > 0 && a.out.side[b] < 20);
			continue;
		}
		/* subband 3 lies below the intensity start 9, subband 10 above */
		for (int k = 0; k < 2; k++) {
			const float *s0 = a.out.ch[0].spec + (k ? 10 : 3) * 128, *s1 = a.out.ch[1].spec + (k ? 10 : 3) * 128;
			double xy = 0, xx = 0, yy = 0;

			for (int i = 0; i < 128; i++) {
				xy += s0[i] * s1[i];
				xx += s0[i] * s0[i];
				yy += s1[i] * s1[i];
			}
			corr[k] = xy / sqrt(xx * yy);
		}
	}
	CHECK(a.cfg.intensity_start == 9 && corr[0] < 0.99 && corr[1] > 0.999);
	free(l);
	free(r);
}

/* Algorithm 1's allocation counts the unit's bits exactly and stays within
 * its 192 bytes: noise at several levels (dead zones, selectors down), one
 * isolated tone (peak tonals), several loud tones (the more-tonals passes). */
static void check_atrac3_alloc1(void)
{
	atrac3_enc_init_tables();
	for (int kind = 0; kind < 6; kind++) {
		float spec[1024], pspec[1024];
		A3Gain gain[4] = { { 0 } }, prev[4] = { { 0 } };
		A3Unit u;
		int used;

		for (int i = 0; i < 1024; i++) {
			float level = kind < 3 ? (float)pow(30, kind) * 20 : 0.5f;

			spec[i] = level * (float)sin(0.7 * i * i) / (1 + i / 64);
			if (kind == 3 && i >= 40 && i < 44)
				spec[i] += 20000 * (i == 41 ? 1 : 0.2f);
			if (kind == 4 && i % 97 == 5)
				spec[i] += 15000;
		}
		if (kind == 5) {   /* gain points in two bands */
			gain[0].n = gain[1].n = 2;
			gain[0].lev[0] = gain[1].lev[0] = 8;
			gain[0].lev[1] = gain[1].lev[1] = 2;
			gain[0].loc[0] = gain[1].loc[0] = 3;
			gain[0].loc[1] = gain[1].loc[1] = 20;
		}
		memcpy(pspec, spec, sizeof(spec));
		used = atrac3_alloc1(&u, spec, pspec, gain, prev);
		CHECK(used == atrac3_unit_bits(&u, 0) && used <= 1536);
		CHECK(kind != 3 || (u.ngroups > 0 && u.ntones > 0));
		CHECK(kind != 4 || u.ngroups > 0);
		CHECK(kind != 0 || used > 1500);
	}
}

/* Every format's encoder writes frames the parsers accept. */
static void check_encoders(void)
{
	static const int rates[][2] = {
		{ 66, 2 }, { 105, 2 }, { 132, 2 }, { 52, 1 }, { 66, 1 },
		{ 48, 2 }, { 64, 2 }, { 352, 2 }, { 32, 1 }, { 128, 1 },
	};
	enum { FRAMES = 12 };
	static Params ps;

	for (size_t r = 0; r < sizeof(rates) / sizeof(rates[0]); r++) {
		At3Format fmt;
		long len = (FRAMES + 9) * 2048;
		float *x[2] = { noise(len, 3), noise(len, 4) };
		uint8_t *out;
		int bad = 0, n = 0;

		at3_format(rates[r][0], rates[r][1], &fmt);
		out = malloc((FRAMES + 1) * fmt.block_align);
		for (long i = 0; i < len; i++) {   /* tones over noise, a burst, then silence */
			x[0][i] = i > len / 2 ? 0 : x[0][i] * 0.1f + 0.5f * (float)sin(i * 0.05) +
			          0.3f * (float)sin(i * 0.31) * ((i / 900) % 7 == 3);
			x[1][i] = i > len / 3 ? 0 : x[1][i] * 0.2f;
		}
		if (fmt.atrac3plus) {
			CHECK(!atrac3plus_encode(&fmt, (const float *const *)x, FRAMES, out));
			n = FRAMES;
		} else {
			Atrac3Enc *e = atrac3_enc_new(&fmt);

			for (int f = 0; f <= FRAMES; f++) {
				float in[2][1024];
				const float *pin[2] = { in[0], in[1] };

				for (int ch = 0; ch < 2; ch++)
					for (int i = 0; i < 1024; i++)
						in[ch][i] = 32768 * x[ch][f * 1024 + i];
				n += atrac3_enc_block(e, pin, out + n * fmt.block_align);
			}
			atrac3_enc_free(e);
		}
		CHECK(n == FRAMES);
		for (int f = 0; f < n; f++)
			bad += (fmt.atrac3plus ? atrac3plus_parse_frame : atrac3_parse_frame)(
				out + f * fmt.block_align, &fmt, &ps) != 0;
		CHECK(bad == 0);
		free(out);
		free(x[0]);
		free(x[1]);
	}
}

/* Runs the tool; returns its exit status (-1 if it did not exit). */
static char bindir[256] = "build";    /* where check is: the openat3 to run */

static int run(const char *args)
{
	char cmd[768];
	int st;

	snprintf(cmd, sizeof(cmd), "%s/openat3 %s 2>/dev/null", bindir, args);
	st = system(cmd);
	return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}

static int exists(const char *path)
{
	FILE *f = fopen(path, "rb");

	if (f)
		fclose(f);
	return f != NULL;
}

/* Options and refusals exit 1 and leave no output. */
static void check_tool(void)
{
	static const char *in = "build/check.wav", *out = "build/check.at3";
	static const struct { const char *args; int status; } cases[] = {
		{ "-br 105 build/check.wav build/check.at3", 1 },                       /* no -e */
		{ "-e -br 105 -wholeloop -wholeloop build/check.wav build/check.at3", 1 },
		{ "-e -br 105 -loop 0 7000 -wholeloop build/check.wav build/check.at3", 1 },
		{ "-e -br 105 -loop 0 build/check.wav build/check.at3", 1 },             /* missing value */
		{ "-e -br 105 -loop -1 7000 build/check.wav build/check.at3", 1 },
		{ "-e -br 105 -loop 0 6000 build/check.wav build/check.at3", 1 },        /* too short */
		{ "-e -br 105 -loop 100 50 build/check.wav build/check.at3", 1 },        /* E < S */
		{ "-e -br 105 -loop 0 8000 build/check.wav build/check.at3", 1 },        /* E past the end */
		{ "-e -br 99 build/check.wav build/check.at3", 1 },                      /* no row */
		{ "-e -br 105 build/check.wav build/check.at3 extra", 1 },
		{ "-e -br", 1 },
		{ "-d build/check.wav build/check.at3", 1 },
		{ "-e -br 105 build/check.wav", 0 },                                     /* nothing to do */
		{ "-e -br 105 build/missing.wav build/check.at3", 1 },
	};
	At3File at3;

	write_wav(1, 2, 44100, 16, 16, NULL, 0, 8000 * 4, 0);
	rename(tmp, in);
	for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		remove(out);
		CHECK(run(cases[i].args) == cases[i].status);
		CHECK(!exists(out));
	}
	/* a loop: header and frames */
	CHECK(run("-e -br 105 -loop 0 7000 build/check.wav build/check.at3") == 0);
	CHECK(!at3_read(out, &at3) && at3.fact_delay == 2047 - (1093 + 7000) % 1024 &&
	      at3.loop.start == at3.fact_delay && at3.loop.end == at3.fact_delay + 7000);
	at3_free(&at3);
	CHECK(run("-e build/check.wav build/check.at3") == 0 && !at3_read(out, &at3) &&
	      at3.fmt.atrac3plus && at3.fmt.kbps == 128);                         /* -br 128 by default */
	at3_free(&at3);
	CHECK(run("-e -br 256 -wholeloop build/check.wav build/check.at3") == 0);
	CHECK(!at3_read(out, &at3) && at3.loop.start == at3.fact_delay && at3.loop.end ==
	      at3.fact_delay + 7999 && at3.fact_delay == 4095 - (2416 + 7999) % 2048);
	at3_free(&at3);

	/* refused files */
	write_wav(1, 2, 44100, 16, 16, "fact", 2, 8000 * 4, 0);
	rename(tmp, in);
	remove(out);
	CHECK(run("-e -br 105 build/check.wav build/check.at3") == 1 && !exists(out));
	write_wav(1, 2, 44100, 16, 16, NULL, 0, 6000 * 4, 0);                     /* under 6144 */
	rename(tmp, in);
	CHECK(run("-e -br 105 build/check.wav build/check.at3") == 1 && !exists(out));
	/* wavcmp: a lag outside the file is refused */
	write_wav(1, 2, 44100, 16, 16, NULL, 0, 400, 0);
	rename(tmp, in);
	CHECK(system("build/wavcmp build/check.wav build/check.wav 0 >/dev/null") == 0);
	CHECK(system("build/wavcmp build/check.wav build/check.wav -5 2>/dev/null") != 0);
	CHECK(system("build/wavcmp build/check.wav build/check.wav 101 2>/dev/null") != 0);
	remove(in);
	remove(out);
}

/* The fast MDCT against its definition, both ways. */
static void check_mdct(void)
{
	for (int n = 128; n <= 256; n *= 2) {
		float x[512], w[512], y[256], z[512];
		double worst = 0;
		Mdct m;

		mdct_init(&m, n);
		for (int j = 0; j < 2 * n; j++) {
			x[j] = (float)(1000 * sin(j * j * 0.37));
			w[j] = (float)sin(M_PI * (j + 0.5) / (2 * n));
		}
		mdct_forward(&m, x, w, 1.0 / 64, y);
		mdct_inverse(&m, x, 1.0 / 64, z);
		for (int k = 0; k < n; k++) {
			double s = 0;

			for (int j = 0; j < 2 * n; j++)
				s += (double)x[j] * w[j] * cos(M_PI / n * (j + 0.5 + n / 2.0) * (k + 0.5));
			worst = fmax(worst, fabs(s / 64 - y[k]));
		}
		for (int j = 0; j < 2 * n; j++) {
			double s = 0;

			for (int k = 0; k < n; k++)
				s += x[k] * cos(M_PI / n * (j + 0.5 + n / 2.0) * (k + 0.5));
			worst = fmax(worst, fabs(s / 64 - z[j]));
		}
		CHECK(worst < 1e-4);
	}
}

/* A joint-stereo frame larger than the parser's buffer is refused. */
static void check_parser_bounds(void)
{
	static uint8_t frame[8192];
	static Params ps;
	At3Format fmt;

	at3_format(66, 2, &fmt);
	fmt.block_align = sizeof(frame);
	frame[0] = 0xA0;   /* unit id 0x28 */
	CHECK(atrac3_parse_frame(frame, &fmt, &ps) == -1);
}

int main(int argc, char **argv)
{
	const char *slash = argc ? strrchr(argv[0], '/') : NULL;

	if (slash && (size_t)(slash - argv[0]) < sizeof(bindir))
		snprintf(bindir, sizeof(bindir), "%.*s", (int)(slash - argv[0]), argv[0]);
	check_bits();
	check_huff();
	check_wav();
	check_container();
	check_oma();
	check_mdct();
	check_atrac3_transform();
	check_atrac3plus_transform(1, 48);
	check_atrac3plus_transform(2, 320);
	check_atrac3plus_valley_limit();
	check_atrac3plus_config();
	check_atrac3plus_gain_window();
	check_atrac3plus_gain_points();
	check_atrac3plus_stereo();
	check_atrac3_alloc1();
	check_encoders();
	check_tool();
	check_parser_bounds();
	failed += check_coding();
	remove(tmp);
	if (failed) {
		fprintf(stderr, "%d check(s) failed\n", failed);
		return 1;
	}
	printf("all checks passed\n");
	return 0;
}
