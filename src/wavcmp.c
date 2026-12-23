/*
 * openat3 — the contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * wavcmp ref.wav test.wav [LAG [SCALE]]
 * SNR in dB of test (from sample LAG on, times SCALE) against ref, over all
 * channels.
 */

#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#include "riff.h"

int main(int argc, char **argv)
{
	Wav a, b;
	const char *err;
	long lag = argc > 3 ? strtol(argv[3], NULL, 10) : 0, n;
	double scale = argc > 4 ? atof(argv[4]) : 1;
	double sig = 0, noise = 0;

	if (argc < 3 || argc > 5) {
		fprintf(stderr, "usage: wavcmp ref.wav test.wav [LAG [SCALE]]\n");
		return 2;
	}
	if ((err = oa3_wav_read(argv[1], &a)) || (err = oa3_wav_read(argv[2], &b))) {
		fprintf(stderr, "wavcmp: %s\n", err);
		return 1;
	}
	if (a.channels != b.channels) {
		fprintf(stderr, "wavcmp: channel counts differ\n");
		return 1;
	}
	if (lag < 0 || lag > b.frames) {
		fprintf(stderr, "wavcmp: LAG must be 0..%lld\n", (long long)b.frames);
		return 1;
	}
	n = (long)(b.frames - lag < a.frames ? b.frames - lag : a.frames);
	if (n < 0)
		n = 0;
	for (long i = 0; i < n * a.channels; i++) {
		double r = a.samples[i], d = b.samples[i + lag * a.channels] * scale - r;

		sig += r * r;
		noise += d * d;
	}
	if (noise == 0)
		printf("inf\n");
	else if (sig == 0)
		printf("-inf\n");
	else
		printf("%.2f\n", 10 * log10(sig / noise));
	return 0;
}
