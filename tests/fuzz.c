/*
 * openat3 — the contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * make fuzz: mutated WAV and .at3 files through openat3, wavcmp and at3dump,
 * which the Makefile builds with the sanitizers. Seeds are WAVs of every
 * sample format the reader takes and .at3 files of every ATRAC3 row (encoded)
 * and two ATRAC3plus rows (a header and random frames). A case truncates,
 * flips bytes, gives a chunk an absurd size, or sets the sample size,
 * channel count, block align, format tag or rate to odd values, one to three
 * times. Every run must exit 0 or 1 (processed or refused); the first that
 * does not stops the loop and its input stays in fuzz's own directory, where
 * the tools and the files are.
 *
 * fuzz [CASES [SEED]]: CASES of each kind (default 300). Deterministic.
 */

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>

#include "riff.h"

/* sanitizer reports exit 99, not 1, so that they are not taken for a refusal */
#define ENV "ASAN_OPTIONS=detect_leaks=0:exitcode=99 UBSAN_OPTIONS=halt_on_error=1:exitcode=99:print_stacktrace=1 "

enum { FRAMES = 7000, MAX = FRAMES * 2 * 8 + 1024, MAX_CHUNKS = 8 };

typedef struct {
	uint8_t b[MAX];
	size_t n;
	size_t chunk[MAX_CHUNKS];   /* chunk header offsets, the fmt chunk's first */
	int nchunk;
} File;

static uint32_t seed = 1;

static uint32_t rnd(uint32_t n)
{
	seed = seed * 1103515245 + 12345;
	return n ? (seed >> 8) % n : 0;
}

static void put16(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void put32(uint8_t *p, uint32_t v) { put16(p, v); put16(p + 2, v >> 16); }
static uint32_t rd32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }

static void save(const char *path, const File *f)
{
	FILE *out = fopen(path, "wb");

	if (!out || fwrite(f->b, 1, f->n, out) != f->n || fclose(out)) {
		fprintf(stderr, "fuzz: cannot write %s\n", path);
		exit(1);
	}
}

static int load(const char *path, File *f)
{
	FILE *in = fopen(path, "rb");

	if (!in)
		return -1;
	f->n = fread(f->b, 1, MAX, in);
	fclose(in);
	f->nchunk = 0;
	for (size_t pos = 12; pos + 8 <= f->n && f->nchunk < MAX_CHUNKS; pos += 8 + rd32(f->b + pos + 4) + (rd32(f->b + pos + 4) & 1))
		f->chunk[f->nchunk++] = pos;
	return f->nchunk && !memcmp(f->b + f->chunk[0], "fmt ", 4) ? 0 : -1;
}

/* Runs a command; returns 1 if it exited 0. Anything but exit 0 or 1 ends
 * the fuzzing. */
static int run(const char *cmd, long c)
{
	int st = system(cmd);

	if (WIFEXITED(st) && WEXITSTATUS(st) <= 1)
		return !WEXITSTATUS(st);
	fprintf(stderr, "fuzz: case %ld: \"%s\" did not exit 0 or 1 (status %d)\n", c, cmd, st);
	exit(1);
}

typedef struct { int tag, bits, ch, ext, smpl, kbps; } WavSeed;

static const WavSeed wav_seeds[] = {
	{ 1, 16, 2, 0, 0, 105 }, { 1, 16, 1, 0, 1, 66 }, { 1, 8, 1, 0, 0, 52 }, { 1, 24, 2, 1, 0, 132 },
	{ 1, 32, 2, 0, 1, 66 }, { 3, 32, 1, 0, 0, 66 }, { 3, 64, 2, 1, 1, 105 },
};
#define NWAV (int)(sizeof(wav_seeds) / sizeof(wav_seeds[0]))

/* A WAV of FRAMES samples a channel (a tone over noise): fmt, an odd-sized
 * LIST chunk, perhaps a smpl chunk with a loop, data. */
static void make_wav(File *f, const WavSeed *s)
{
	static const uint8_t guid_tail[14] = {
		0x00, 0x00, 0x00, 0x00, 0x10, 0x00, 0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71
	};
	int bps = s->bits / 8, align = s->ch * bps, size = s->ext ? 40 : 16;
	uint8_t *p = f->b + 12, *d;

	memset(f->b, 0, sizeof(f->b));
	memcpy(f->b, "RIFFxxxxWAVE", 12);
	f->nchunk = 0;
	f->chunk[f->nchunk++] = 12;
	memcpy(p, "fmt ", 4);
	put32(p + 4, size);
	p += 8;
	put16(p, s->ext ? 0xFFFE : s->tag);
	put16(p + 2, s->ch);
	put32(p + 4, 44100);
	put32(p + 8, 44100 * align);
	put16(p + 12, align);
	put16(p + 14, s->bits);
	if (s->ext) {
		put16(p + 16, 22);
		put16(p + 18, s->bits);
		put32(p + 20, s->ch == 2 ? 3 : 4);
		put16(p + 24, s->tag);
		memcpy(p + 26, guid_tail, 14);
	}
	p += size;
	f->chunk[f->nchunk++] = p - f->b;
	memcpy(p, "LIST\5\0\0\0INFO!\0", 14);
	p += 14;
	if (s->smpl) {
		f->chunk[f->nchunk++] = p - f->b;
		memcpy(p, "smpl", 4);
		put32(p + 4, 60);
		put32(p + 8 + 28, 1);      /* one loop, */
		put32(p + 8 + 44, 200);    /* 200 to 6600 */
		put32(p + 8 + 48, 6600);
		p += 68;
	}
	f->chunk[f->nchunk++] = p - f->b;
	memcpy(p, "data", 4);
	put32(p + 4, FRAMES * align);
	d = p + 8;
	for (int i = 0; i < FRAMES * s->ch; i++, d += bps) {
		double x = 0.5 * sin(i * 0.05) + 0.1 * ((int)rnd(2001) - 1000) / 1000.0;
		double full = ldexp(1, s->bits - 1) - 1;
		long v = lrint(x * full);

		if (s->tag == 3 && s->bits == 32) {
			float y = (float)x;
			uint32_t u;

			memcpy(&u, &y, 4);
			put32(d, u);
		} else if (s->tag == 3) {
			uint64_t u;

			memcpy(&u, &x, 8);
			put32(d, (uint32_t)u);
			put32(d + 4, (uint32_t)(u >> 32));
		} else
			for (int k = 0; k < bps; k++)
				d[k] = (uint8_t)((s->bits == 8 ? v + 128 : v) >> 8 * k);
	}
	f->n = d - f->b;
	put32(f->b + 4, (uint32_t)(f->n - 8));
}

/* An .at3 header of a format and random frames (each with the unit start a
 * parser looks for first). */
static void make_at3(const char *path, int kbps, int channels)
{
	uint8_t h[AT3_HEADER_MAX];
	At3Format fmt;
	FILE *out = fopen(path, "wb");

	if (!out || at3_format(kbps, channels, &fmt)) {
		fprintf(stderr, "fuzz: cannot write %s\n", path);
		exit(1);
	}
	fwrite(h, 1, at3_header(h, &fmt, 8 * 2048, 8, 2048, NULL), out);
	for (int i = 0; i < 8 * fmt.frame_bytes; i++)
		fputc(i % fmt.frame_bytes ? (int)rnd(256) : (channels == 2) << 5 | (int)rnd(32), out);
	fclose(out);
}

static void mutate(File *f)
{
	static const uint32_t sizes[] = {
		0, 1, 2, 3, 4, 7, 8, 14, 16, 17, 18, 22, 31, 32, 36, 40, 51, 52, 59, 60,
		0x7FFFFFFF, 0x80000000, 0xFFFFFFF0, 0xFFFFFFF7, 0xFFFFFFFE, 0xFFFFFFFF,
	};
	static const uint32_t channels[] = { 0, 1, 2, 3, 6, 8, 255, 256, 4096, 65535 };
	static const uint32_t tags[] = { 0, 1, 2, 3, 0x0270, 0xFFFE, 0xFFFF };
	uint8_t *fmt = f->b + f->chunk[0] + 8;   /* the seed's fmt fields */

	for (int k = 1 + (int)rnd(3); k > 0; k--) {
		uint32_t v;
		size_t at;

		switch (rnd(9)) {
		case 0:   /* truncated */
			f->n = rnd((uint32_t)f->n + 1);
			break;
		case 1:   /* bytes flipped */
			for (int i = 1 + (int)rnd(8); i > 0 && f->n; i--)
				f->b[rnd((uint32_t)f->n)] ^= (uint8_t)(1 + rnd(255));
			break;
		case 2:   /* a chunk's size, or RIFF's */
			at = rnd(f->nchunk + 1);
			at = at == (size_t)f->nchunk ? 4 : f->chunk[at] + 4;
			v = rd32(f->b + at);
			put32(f->b + at, rnd(3) ? sizes[rnd(sizeof(sizes) / 4)] : v + rnd(9) - 4);
			break;
		case 3:   /* sample size 1-7, 64 or odd, block align to match */
			v = rnd(3) ? 1 + rnd(7) : rnd(2) ? 64 : rnd(70);
			put16(fmt + 14, v);
			put16(fmt + 12, (fmt[2] | fmt[3] << 8) * v / 8);
			if (rnd(2))
				put16(fmt + 18, v);   /* extensible: valid bits */
			break;
		case 4:   /* channels, block align sometimes to match */
			v = rnd(4) ? channels[rnd(sizeof(channels) / 4)] : rnd(65536);
			put16(fmt + 2, v);
			if (rnd(2))
				put16(fmt + 12, v * (fmt[14] | fmt[15] << 8) / 8);
			break;
		case 5:   /* block align */
			put16(fmt + 12, rnd(2) ? rnd(4) : rnd(65536));
			break;
		case 6:   /* format tag, or the extensible subformat's */
			put16(fmt + (rnd(3) ? 0 : 24), tags[rnd(sizeof(tags) / 4)]);
			break;
		case 7:   /* rate */
			put32(fmt + 4, rnd(2) ? 48000 : rnd(2) ? 0 : 0xFFFFFFFF);
			break;
		case 8:   /* a run of bytes overwritten */
			if (f->n) {
				size_t from = rnd((uint32_t)f->n), len = 1 + rnd(64);

				memset(f->b + from, rnd(2) ? 0xFF : 0, from + len < f->n ? len : f->n - from);
			}
			break;
		}
	}
}

int main(int argc, char **argv)
{
	static File f, wav[NWAV], at3[8];
	static const struct { int wav; int kbps; } enc[] = { { 0, 105 }, { 0, 66 }, { 3, 132 }, { 2, 52 }, { 1, 66 } };
	long cases = argc > 1 ? atol(argv[1]) : 300;
	const char *slash = argc ? strrchr(argv[0], '/') : NULL;
	char cmd[1024], path[512], d[256] = ".", wavf[300], at3f[300];
	int nat3 = 0;
	long encoded = 0, parsed = 0;

	if (slash && (size_t)(slash - argv[0]) < sizeof(d))
		snprintf(d, sizeof(d), "%.*s", (int)(slash - argv[0]), argv[0]);
	snprintf(wavf, sizeof(wavf), "%s/fuzz.wav", d);
	snprintf(at3f, sizeof(at3f), "%s/fuzz.at3", d);
	seed = argc > 2 ? (uint32_t)atol(argv[2]) : 1;
	for (int s = 0; s < NWAV; s++) {
		make_wav(&f, &wav_seeds[s]);
		snprintf(path, sizeof(path), "%s/fuzz-seed%d.wav", d, s);
		save(path, &f);
		wav[s] = f;
	}
	for (int i = 0; i < (int)(sizeof(enc) / sizeof(enc[0])); i++) {
		snprintf(cmd, sizeof(cmd), ENV "%s/openat3 -e -br %d %s/fuzz-seed%d.wav %s/fuzz-seed%d.at3",
		         d, enc[i].kbps, d, enc[i].wav, d, nat3);
		if (system(cmd)) {
			fprintf(stderr, "fuzz: seed encode failed: %s\n", cmd);
			return 1;
		}
		nat3++;
	}
	snprintf(path, sizeof(path), "%s/fuzz-seed%d.at3", d, nat3++);
	make_at3(path, 64, 2);
	snprintf(path, sizeof(path), "%s/fuzz-seed%d.at3", d, nat3++);
	make_at3(path, 32, 1);
	for (int i = 0; i < nat3; i++) {
		snprintf(path, sizeof(path), "%s/fuzz-seed%d.at3", d, i);
		if (load(path, &at3[i])) {
			fprintf(stderr, "fuzz: cannot read %s\n", path);
			return 1;
		}
	}

	for (long c = 0; c < cases; c++) {
		int s = (int)(c % NWAV), a = (int)(c % nat3);

		f = wav[s];
		mutate(&f);
		save(wavf, &f);
		snprintf(cmd, sizeof(cmd), ENV "%s/openat3 -e -br %d %s %s/fuzz-out.at3 2>/dev/null",
		         d, wav_seeds[s].kbps, wavf, d);
		encoded += run(cmd, c);
		snprintf(cmd, sizeof(cmd), ENV "%s/wavcmp %s/fuzz-seed%d.wav %s >/dev/null 2>&1", d, d, s, wavf);
		run(cmd, c);

		f = at3[a];
		mutate(&f);
		save(at3f, &f);
		if (c & 1)
			snprintf(cmd, sizeof(cmd), ENV "%s/at3dump -cmp %s/fuzz-seed%d.at3 %s >/dev/null 2>&1", d, d, a, at3f);
		else
			snprintf(cmd, sizeof(cmd), ENV "%s/at3dump %s >/dev/null 2>&1", d, at3f);
		parsed += run(cmd, c);
	}
	printf("fuzz: %ld WAV and %ld .at3 cases, every one refused or processed (%ld WAVs encoded, "
	       "%ld .at3 files without an invalid frame)\n", cases, cases, encoded, parsed);
	return 0;
}
