/*
 * openat3 — the contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * Runs the code of docs/INTEGRATING.md, which the Makefile puts in docs.inc:
 * its two ways must give the same frames.
 */

#include <math.h>
#include <string.h>

#include "docs.inc"

enum { N = 100000 };
static uint8_t got[1 << 20];
static size_t used;

static void collect(const uint8_t *frames, size_t bytes)
{
	memcpy(got + used, frames, bytes);
	used += bytes;
}

int main(int argc, char **argv)
{
	static int16_t pcm[2 * N];
	static uint8_t file[1 << 20];
	size_t size;
	FILE *f;

	if (argc != 2)
		return 2;
	for (int i = 0; i < N; i++)
		pcm[2 * i] = pcm[2 * i + 1] = (int16_t)(8000 * sin(i * 0.0627));
	if (save_lp2(argv[1], pcm, N) || stream_lp2(pcm, N, collect) || !(f = fopen(argv[1], "rb")))
		return 1;
	size = fread(file, 1, sizeof(file), f);
	fclose(f);
	if (!used || size < used || memcmp(file + size - used, got, used)) {
		fprintf(stderr, "docs: the two examples differ\n");
		return 1;
	}
	printf("docs: the guide's examples work\n");
	return 0;
}
