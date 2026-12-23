/*
 * openat3 — the contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * at3dump file.at3                 every frame's parameters
 * at3dump -cmp a.at3 b.at3          how often the two files' parameters agree
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "atrac3.h"
#include "atrac3plus.h"
#include "params.h"
#include "riff.h"

static int parse(const At3File *f, uint32_t i, Params *ps)
{
	const uint8_t *frame = f->data + (size_t)i * f->fmt.frame_bytes;

	return f->fmt.atrac3plus ? atrac3plus_parse_frame(frame, &f->fmt, ps)
	                         : atrac3_parse_frame(frame, &f->fmt, ps);
}

static int open_at3(const char *path, At3File *f)
{
	const char *err = at3_read(path, f);

	if (err)
		fprintf(stderr, "at3dump: %s: %s\n", path, err);
	return err != NULL;
}

static int dump(const char *path)
{
	static Params ps;
	At3File f;
	int bad = 0;

	if (open_at3(path, &f))
		return 1;
	printf("%s: %s, %d channel(s), %d kbps, %d bytes a frame%s, %u frames, %u samples (fact %u)",
	       path, f.fmt.atrac3plus ? "ATRAC3plus" : "ATRAC3", f.fmt.channels, f.fmt.kbps,
	       f.fmt.frame_bytes, f.fmt.joint_stereo ? ", joint stereo" : "", f.frames,
	       f.samples, f.fact_delay);
	if (f.loop.on)
		printf(", loop %u-%u", f.loop.start, f.loop.end);
	printf("\n");
	for (uint32_t i = 0; i < f.frames; i++) {
		int r = parse(&f, i, &ps);

		printf("frame %u%s\n", i, r ? " INVALID" : "");
		oa3_params_print(stdout, &ps);
		bad += r != 0;
	}
	at3_free(&f);
	return bad != 0;
}

static int compare(const char *pa, const char *pb)
{
	static Params a, b;
	static Agreement ag;
	At3File fa, fb;
	long match = 0, total = 0;
	uint32_t n;
	int bad = 0;

	if (open_at3(pa, &fa) || open_at3(pb, &fb))
		return 1;
	if (fa.fmt.atrac3plus != fb.fmt.atrac3plus || fa.fmt.channels != fb.fmt.channels ||
	    fa.fmt.frame_bytes != fb.fmt.frame_bytes) {
		fprintf(stderr, "at3dump: %s and %s differ in format\n", pa, pb);
		return 1;
	}
	n = fa.frames < fb.frames ? fa.frames : fb.frames;
	for (uint32_t i = 0; i < n; i++) {
		int ra = parse(&fa, i, &a), rb = parse(&fb, i, &b);

		bad += ra || rb;
		oa3_agree_frame(&ag, &a, &b);
	}
	printf("%-22s %10s %10s %7s\n", "parameter", "agree", "of", "%");
	for (int i = 0; i < ag.n; i++) {
		printf("%-22s %10ld %10ld %7.2f\n", ag.a[i].name, ag.a[i].match, ag.a[i].total,
		       ag.a[i].total ? 100.0 * ag.a[i].match / ag.a[i].total : 100.0);
		if (!strstr(ag.a[i].name, "mant") && !strstr(ag.a[i].name, "spec")) {
			match += ag.a[i].match;
			total += ag.a[i].total;
		}
	}
	printf("%-22s %10ld %10ld %7.2f\n", "all-but-spectrum", match, total,
	       total ? 100.0 * match / total : 100.0);
	printf("frames %u and %u, %d invalid\n", fa.frames, fb.frames, bad);
	at3_free(&fa);
	at3_free(&fb);
	return 0;
}

int main(int argc, char **argv)
{
	if (argc == 2)
		return dump(argv[1]);
	if (argc == 4 && !strcmp(argv[1], "-cmp"))
		return compare(argv[2], argv[3]);
	fprintf(stderr, "usage: at3dump file.at3 | at3dump -cmp a.at3 b.at3\n");
	return 2;
}
