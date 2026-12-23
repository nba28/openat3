/*
 * openat3 — the contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * openat3 -e [-br KBPS] [-loop START END | -wholeloop] in.wav out.at3
 * openat3 -e [-br KBPS] [-title T] [-artist A] [-album A] [-genre G] [-track N] in.wav out.oma
 *
 * The command line, on the library's interface.
 */

#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#ifndef _WIN32
#include <sys/stat.h>
#endif

#include "openat3.h"
#include "riff.h"

static int fail(const char *fmt, ...)
{
	const openat3_format *all;
	va_list ap;
	int n;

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
	all = openat3_formats(&n);
	for (int i = 0; i < n; i++)
		fprintf(stderr, "  %-10s %3d kbps, %s, 44100 Hz\n", all[i].atrac3plus ? "ATRAC3plus" : "ATRAC3",
		        all[i].kbps, all[i].channels == 2 ? "stereo" : "mono");
	return 1;
}

static int number(const char *s, long long *v)
{
	char *end;

	*v = strtoll(s, &end, 10);
	return *end || end == s;
}

/* The input, kept from being overwritten: it is still read while the output is
 * written. */
static int same_file(const char *in, const char *out)
{
#ifdef _WIN32
	char a[4096], b[4096];

	return _fullpath(a, in, sizeof(a)) && _fullpath(b, out, sizeof(b)) && !_stricmp(a, b);
#else
	struct stat a, b;

	return !stat(in, &a) && !stat(out, &b) && a.st_dev == b.st_dev && a.st_ino == b.st_ino;
#endif
}

/* Everything from the open WAV into f. Returns 0, or an error. */
enum { READ_FAILED = 1, WRITE_FAILED };
static int encode(Wav *wav, FILE *f, openat3_container container, int kbps, const openat3_options *opt)
{
	enum { CHUNK = 16384 };
	openat3_encoder *e = NULL;
	const openat3_format *fmt = openat3_find_format(kbps, wav->channels);
	float *pcm = malloc(sizeof(float) * CHUNK * wav->channels);
	uint8_t *out = NULL;
	size_t size;
	long n, frames;
	int err = openat3_header(container, kbps, wav->channels, opt, (uint64_t)wav->frames, &out, &size);

	if (!err && fwrite(out, 1, size, f) != size)
		err = WRITE_FAILED;
	openat3_free(out);
	out = NULL;
	if (!err && (e = openat3_open(kbps, wav->channels, opt, &err))) {
		size = openat3_out_size(e, CHUNK);
		out = malloc(size);
		if (!pcm || !out)
			err = OPENAT3_ERR_MEMORY;
	}
	while (!err) {
		if ((n = oa3_wav_next(wav, pcm, CHUNK)) < 0) {
			err = READ_FAILED;
			break;
		}
		frames = n ? openat3_encode_f32(e, pcm, n, out, size) : openat3_finish(e, out, size);
		if (frames < 0)
			err = (int)frames;
		else if (fwrite(out, fmt->frame_bytes, frames, f) != (size_t)frames)
			err = WRITE_FAILED;
		if (!n)
			break;
	}
	openat3_close(e);
	free(out);
	free(pcm);
	return err;
}

int main(int argc, char **argv)
{
	const char *path[2] = { NULL, NULL };
	long long kbps = 128, start = 0, end = 0, track = 0;
	int encode_it = 0, files = 0, loop = 0, whole = 0, oma, tagged = 0, bad;
	openat3_options opt = { 0 };
	size_t n;
	Wav wav;
	const char *err;
	FILE *f;

	for (int i = 1; i < argc; i++) {
		const char *a = argv[i];

		if (!strcmp(a, "-e"))
			encode_it = 1;
		else if (!strcmp(a, "-d"))
			return fail("decoding (-d) is not supported");
		else if (!strcmp(a, "-br") || !strcmp(a, "-repeat")) {
			long long v;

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
				if (number(argv[++i], &track) || track < 0 || track > INT_MAX)
					return fail("-track: not a number of at least 0: %s", argv[i]);
			} else
				*(a[1] == 't' ? &opt.title : a[2] == 'r' ? &opt.artist :
				  a[1] == 'a' ? &opt.album : &opt.genre) = argv[++i];
		} else if (files == 2)
			return fail("more than two file names");
		else
			path[files++] = a;
	}
	if (!encode_it)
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
	if (same_file(path[0], path[1]))
		return fail("the output would overwrite the input");

	if ((err = oa3_wav_open(path[0], &wav)))
		return fail("%s: %s", path[0], err);
	if (wav.rate != 44100 || kbps < 0 || kbps > 1000 || !openat3_find_format((int)kbps, wav.channels))
		return fail("no format for %lld kbps, %d channel(s), %d Hz", kbps, wav.channels, wav.rate);
	if (wav.frames < OPENAT3_MIN_SAMPLES)
		return fail("%s: under 6144 samples", path[0]);
	if (wav.missing)
		fprintf(stderr, "openat3: incomplete wav file, %lld samples missing\n", (long long)wav.missing);
	if (wav.smpl_loops > 1)
		fprintf(stderr, "openat3: %d smpl chunks, the first one is used\n", wav.smpl_loops);
	if (oma && wav.channels == 1 && !openat3_find_format((int)kbps, 1)->atrac3plus)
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
		return fail("loop %lld-%lld is not inside the %lld samples", start, end, (long long)wav.frames);
	if (loop && end - start + 1 < 6144)
		return fail("too short loop length (%lld, at least 6144)", end - start + 1);

	opt.loop = loop;
	opt.loop_start = (uint32_t)start;
	opt.loop_end = (uint32_t)end;
	opt.track = (long)track;

	/* a dry run of the header: nothing is written for an input it refuses */
	{
		openat3_container container = oma ? OPENAT3_OMA : OPENAT3_AT3;
		uint8_t *header;

		if ((bad = openat3_header(container, (int)kbps, wav.channels, &opt, (uint64_t)wav.frames, &header, &n)))
			return fail("%s", openat3_strerror(bad));
		openat3_free(header);
		if (!(f = fopen(path[1], "wb")))
			return fail("cannot open %s for writing", path[1]);
		bad = encode(&wav, f, container, (int)kbps, &opt);
	}
	if (fclose(f) && !bad)
		bad = WRITE_FAILED;
	oa3_wav_free(&wav);
	if (bad) {
		remove(path[1]);   /* no partial file */
		return bad == READ_FAILED ? fail("cannot read %s", path[0]) :
		       bad == WRITE_FAILED ? fail("cannot write %s", path[1]) :
		       fail("encoding failed: %s", openat3_strerror(bad));
	}
	return 0;
}
