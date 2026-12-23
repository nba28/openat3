/*
 * openat3 — the contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * openat3 -e [-br KBPS] [-loop START END | -wholeloop] in.wav out.at3
 * openat3 -e [-br KBPS] [-title T] [-artist A] [-album A] [-genre G] [-track N] in.wav out.oma
 *
 * The command line, the encoders' lead-in and flush, and loops.
 */

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "atrac3.h"
#include "atrac3plus.h"
#include "oma.h"
#include "riff.h"

static int fail(const char *fmt, ...)
{
	va_list ap;

	fprintf(stderr, "openat3: ");
	va_start(ap, fmt);
	vfprintf(stderr, fmt, ap);
	va_end(ap);
	fprintf(stderr, "\n\nopenat3, an ATRAC3 / ATRAC3plus encoder\n"
	        "usage: openat3 -e [-br KBPS] [-loop START END | -wholeloop] in.wav out.at3\n"
	        "       openat3 -e [-br KBPS] [-title T] [-artist A] [-album A] [-genre G] [-track N] in.wav out.oma\n"
	        "  -br KBPS         bitrate (default 128)\n"
	        "  -loop START END  loop from sample START to sample END (inclusive; .at3 only)\n"
	        "  -wholeloop       loop the whole file (.at3 only)\n"
	        "  -title ...       tags, UTF-8 (.oma only)\n"
	        "an output file named .oma gets the OpenMG container (no ATRAC3 mono), else .at3\n"
	        "formats:\n");
	at3_print_formats(stderr);
	return 1;
}

static int number(const char *s, long *v)
{
	char *end;

	*v = strtol(s, &end, 10);
	return *end || end == s;
}

/* What the encoder is fed: z zeros, the WAV, then (a loop that runs to the
 * end of a long enough WAV) the loop again from its start, else zeros. */
typedef struct {
	const Wav *wav;
	long z, start, len;   /* loop start and length when it fills */
} Stream;

static float sample(const Stream *st, long t, int ch)
{
	long i = t - st->z;

	if (i < 0)
		return 0;
	if (i >= st->wav->frames) {
		if (!st->len)
			return 0;
		i = st->start + (i - st->wav->frames) % st->len;
	}
	return st->wav->samples[i * st->wav->channels + ch];
}

/* Returns the frames written, or -1. */
static long encode_atrac3(const At3Format *fmt, const Stream *st, long leadin, uint8_t **data)
{
	long total = st->z + st->wav->frames, blocks = (total + 1023) / 1024;
	long r = total - (blocks - 1) * 1024, extra = st->len ? 2 : r >= 886 ? 3 : 2;
	int dropped = leadin - ATRAC3_OFFSET < 1024, nch = fmt->channels;
	long frames = blocks + extra - 1 - dropped, n = 0;
	Atrac3Enc *e = atrac3_enc_new(fmt);
	static float in[2][1024];
	const float *pin[2] = { in[0], in[1] };

	*data = malloc((size_t)frames * fmt->block_align);
	if (!e || !*data) {
		atrac3_enc_free(e);
		return -1;
	}
	for (long k = 0; k < blocks + extra; k++) {
		for (int ch = 0; ch < nch; ch++)
			for (int i = 0; i < 1024; i++)
				in[ch][i] = 32768 * sample(st, k * 1024 + i, ch);
		if (atrac3_enc_block(e, pin, *data + n * fmt->block_align)) {
			if (dropped)   /* the lead block's own frame */
				dropped = 0;
			else
				n++;
		}
	}
	atrac3_enc_free(e);
	return n == frames ? frames : -1;
}

/* The encoder takes the signal in decoder-output time. */
static long encode_atrac3plus(const At3Format *fmt, const Stream *st, uint8_t **data)
{
	long total = st->z + st->wav->frames, blocks = (total + 2047) / 2048;
	long r = total - (blocks - 1) * 2048, flush = st->len ? 8 : (14336 + 367 + r) / 2048 + 1;
	long frames = blocks - 7 + flush, len = (frames + 9) * 2048;   /* its analysis looks ahead */
	float *x[2] = { NULL, NULL };
	int err = 0;

	*data = malloc((size_t)frames * fmt->block_align);
	for (int ch = 0; ch < fmt->channels; ch++)
		if ((x[ch] = malloc(len * sizeof(float))))
			for (long i = 0; i < len; i++)
				x[ch][i] = sample(st, i - ATRAC3P_DELAY, ch);
	err = !*data || !x[0] || (fmt->channels == 2 && !x[1]) ||
	      atrac3plus_encode(fmt, (const float *const *)x, frames, *data);
	free(x[0]);
	free(x[1]);
	return err ? -1 : frames;
}

int main(int argc, char **argv)
{
	const char *path[2] = { NULL, NULL };
	long kbps = 128, start = 0, end = 0, frames, leadin;
	int encode = 0, files = 0, loop = 0, whole = 0, oma, tagged = 0, bad;
	OmaTags tags = { NULL, NULL, NULL, NULL, 0 };
	size_t n;
	Wav wav;
	At3Format fmt;
	At3Loop at3loop = { 0, 0, 0 };
	Stream st;
	uint8_t *data = NULL;
	const char *err;
	FILE *f;

	for (int i = 1; i < argc; i++) {
		const char *a = argv[i];

		if (!strcmp(a, "-e"))
			encode = 1;
		else if (!strcmp(a, "-d"))
			return fail("decoding (-d) is not supported");
		else if (!strcmp(a, "-br") || !strcmp(a, "-repeat")) {
			long v;

			if (i + 1 >= argc)
				return fail("%s needs a value", a);
			if (number(argv[++i], &v))
				return fail("%s: not a number: %s", a, argv[i]);
			if (a[1] == 'b')
				kbps = v;
			else if (v < 0)   /* -repeat belongs to decoding: checked, ignored */
				return fail("-repeat needs a value of at least 0");
		} else if (!strcmp(a, "-loop") || !strcmp(a, "-wholeloop")) {
			if (loop || whole)
				return fail("loop information set twice");
			if (a[1] == 'w')
				whole = 1;
			else {
				if (i + 2 >= argc)
					return fail("-loop needs a start and an end");
				if (number(argv[i + 1], &start) || number(argv[i + 2], &end) || start < 0 || end < 0)
					return fail("-loop: start and end must be integers of at least 0");
				loop = 1;
				i += 2;
			}
		} else if (!strcmp(a, "-title") || !strcmp(a, "-artist") || !strcmp(a, "-album") ||
		           !strcmp(a, "-genre") || !strcmp(a, "-track")) {
			if (i + 1 >= argc)
				return fail("%s needs a value", a);
			tagged = 1;
			if (a[1] == 't' && a[2] == 'r') {
				if (number(argv[++i], &tags.track) || tags.track < 0)
					return fail("-track: not a number of at least 0: %s", argv[i]);
			} else
				*(a[1] == 't' ? &tags.title : a[2] == 'r' ? &tags.artist :
				  a[1] == 'a' ? &tags.album : &tags.genre) = argv[++i];
		} else if (files == 2)
			return fail("more than two file names");
		else
			path[files++] = a;
	}
	if (!encode)
		return fail("no command (-e)");
	if (files == 1)
		return 0;   /* nothing to do */
	if (files == 0)
		return fail("no input and output files");

	n = strlen(path[1]);
	oma = n >= 4 && !strcasecmp(path[1] + n - 4, ".oma");
	if (oma && (loop || whole))
		return fail(".oma has no loop points: -loop and -wholeloop are for .at3");
	if (!oma && tagged)
		return fail("tags are written to .oma files only");
	if (!oma_tags_ok(&tags))
		return fail("a tag is not valid UTF-8");

	if ((err = wav_read(path[0], &wav)))
		return fail("%s: %s", path[0], err);
	if (wav.rate != 44100 || at3_format((int)kbps, wav.channels, &fmt))
		return fail("no format for %ld kbps, %d channel(s), %d Hz", kbps, wav.channels, wav.rate);
	if (wav.frames < 6144)
		return fail("%s: under 6144 samples", path[0]);
	if (wav.missing)
		fprintf(stderr, "openat3: incomplete wav file, %ld samples missing\n", wav.missing);
	if (wav.smpl_loops > 1)
		fprintf(stderr, "openat3: %d smpl chunks, the first one is used\n", wav.smpl_loops);
	if (oma && !oma_format_ok(&fmt))
		return fail("ATRAC3 in .oma is stereo only (mono: ATRAC3plus, or .at3)");
	if (oma && wav.loop) {
		fprintf(stderr, "openat3: .oma has no loop points: the WAV's loop is not kept\n");
		wav.loop = 0;
	}
	if ((loop || whole) && wav.loop)
		fprintf(stderr, "openat3: the command line's loop overrides the smpl chunk's\n");
	if (whole) {
		loop = 1;
		start = 0;
		end = wav.frames - 1;
	} else if (!loop && wav.loop) {
		loop = 1;
		start = wav.loop_start;
		end = wav.loop_end;
	}
	if (loop && (end < start || end >= wav.frames))
		return fail("loop %ld-%ld is not inside the %ld samples", start, end, wav.frames);
	if (loop && end - start + 1 < 6144)
		return fail("too short loop length (%ld, at least 6144)", end - start + 1);

	/* the lead-in puts a loop's end at a frame's end */
	if (!fmt.atrac3plus)
		leadin = loop ? 2047 - (ATRAC3_DELAY + end) % 1024 : 1024;
	else
		leadin = loop ? 4095 - (ATRAC3P_DELAY + end) % 2048 : 2048;
	st.wav = &wav;
	st.z = fmt.atrac3plus ? leadin - 2048 : (leadin - ATRAC3_OFFSET) % 1024;
	st.start = start;
	st.len = 0;
	if (loop && end == wav.frames - 1 && end - start + 1 > (fmt.atrac3plus ? 18432 : 3072))
		st.len = end - start + 1;   /* filled from the loop's start */
	at3loop.on = loop;
	at3loop.start = (uint32_t)start;
	at3loop.end = (uint32_t)end;

	frames = fmt.atrac3plus ? encode_atrac3plus(&fmt, &st, &data)
	                        : encode_atrac3(&fmt, &st, leadin, &data);
	if (frames < 0)
		return fail("encoding failed (out of memory?)");
	if (!(f = fopen(path[1], "wb")))
		return fail("cannot open %s for writing", path[1]);
	bad = (oma ? oma_write_header(f, &fmt, (uint32_t)wav.frames, &tags)
	           : at3_write_header(f, &fmt, (uint32_t)wav.frames, (uint32_t)frames, (uint32_t)leadin, &at3loop)) ||
	      fwrite(data, fmt.block_align, frames, f) != (size_t)frames;
	if (fclose(f) || bad) {
		remove(path[1]);   /* no partial file */
		return fail("cannot write %s", path[1]);
	}
	free(data);
	wav_free(&wav);
	return 0;
}
