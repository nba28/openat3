/*
 * openat3 — the contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * The public interface, through openat3.h and the library alone: frame counts,
 * pieces against the whole, errors, and several encoders on several threads.
 */

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef _WIN32
#include <pthread.h>
#endif

#include "openat3.h"

static int failed;

#define CHECK(cond) do { if (!(cond)) { failed++; \
	fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #cond); } } while (0)

enum { N = 40000 };
static int16_t pcm[N * 2];
static float fpcm[N * 2];

static void make_input(void)
{
	uint32_t r = 1;

	for (int i = 0; i < N * 2; i++) {
		double t = i / 2;

		r = r * 1664525 + 1013904223;
		pcm[i] = (int16_t)(9000 * sin(t * 0.05) + 6000 * sin(t * 0.31) * ((i / 1800) % 7 == 3) +
		                   (int)(r >> 20) - 2048);
		if (i > N * 3 / 2)
			pcm[i] = 0;
		fpcm[i] = pcm[i] / 32768.0f;
	}
}

/* The same input in pieces of changing sizes; returns the frames' bytes. */
static size_t pieces(const openat3_format *f, const openat3_options *opt, size_t n, int floats, uint8_t *out)
{
	openat3_encoder *e = openat3_open(f->kbps, f->channels, opt, NULL);
	size_t used = 0, step = 1;
	long got;

	CHECK(e);
	if (!e)
		return 0;
	for (size_t at = 0; at < n; at += step) {
		step = step * 5 % 9973 + 1;
		if (step > n - at)
			step = n - at;
		got = floats ? openat3_encode_f32(e, fpcm + at * f->channels, step, out + used, openat3_out_size(e, step))
		             : openat3_encode_s16(e, pcm + at * f->channels, step, out + used, openat3_out_size(e, step));
		CHECK(got >= 0);
		if (got > 0)
			used += got * f->frame_bytes;
	}
	got = openat3_finish(e, out + used, openat3_out_size(e, 0));
	CHECK(got > 0);
	used += got * f->frame_bytes;
	CHECK(openat3_finish(e, out, 100000) == OPENAT3_ERR_ARG);
	CHECK(openat3_encode_s16(e, pcm, 1, out, 100000) == OPENAT3_ERR_ARG);
	openat3_close(e);
	return used;
}

static void check_formats(void)
{
	static const size_t lengths[] = { 6144, 7000, 20480, 30001 };
	int count;
	const openat3_format *f = openat3_formats(&count);

	CHECK(count == 19);
	for (int i = 0; i < count; i++, f++) {
		CHECK(openat3_find_format(f->kbps, f->channels) == f);
		for (int l = 0; l < 4; l++)
			for (int loop = 0; loop < 3; loop++) {
				size_t n = lengths[l], size = 0, fsize, hsize, used;
				openat3_options opt = { 0 };
				uint8_t *whole = NULL, *file, *header, *parts = malloc(200 * f->frame_bytes);

				if (loop) {   /* to the end, or short of it */
					opt.loop = 1;
					opt.loop_start = (uint32_t)(n > 7000 ? 777 : 0);
					opt.loop_end = (uint32_t)(n > 7000 && loop == 2 ? n - 500 : n - 1);
				}
				CHECK(!openat3_encode_buffer_s16(OPENAT3_RAW, f->kbps, f->channels, &opt, pcm, n, &whole, &size));
				CHECK(size && size % f->frame_bytes == 0);
				CHECK(size / f->frame_bytes * f->frame_samples >= n);
				CHECK(size / f->frame_bytes < 200);
				used = pieces(f, &opt, n, loop == 1, parts);
				CHECK(used == size && !memcmp(parts, whole, size));
				CHECK(!openat3_encode_buffer_f32(OPENAT3_AT3, f->kbps, f->channels, &opt, fpcm, n, &file, &fsize));
				CHECK(!openat3_header(OPENAT3_AT3, f->kbps, f->channels, &opt, n, &header, &hsize));
				CHECK(fsize == hsize + size && !memcmp(file, header, hsize) && !memcmp(file + hsize, whole, size));
				/* the RIFF and data sizes, and the loop chunk */
				CHECK((file[4] | file[5] << 8 | file[6] << 16) + 8 == (int)fsize);
				CHECK((file[hsize - 4] | file[hsize - 3] << 8 | file[hsize - 2] << 16) == (int)size);
				openat3_free(whole);
				openat3_free(file);
				openat3_free(header);
				free(parts);
			}
	}
}

static void check_errors(void)
{
	openat3_options opt = { 0 };
	openat3_encoder *e;
	uint8_t *out, small[8];
	size_t size;
	int err = 0;

	CHECK(!strcmp(openat3_version(), OPENAT3_VERSION));
	CHECK(!openat3_open(105, 1, NULL, &err) && err == OPENAT3_ERR_FORMAT);
	CHECK(!openat3_open(128, 3, NULL, NULL));
	CHECK(openat3_encode_buffer_s16(OPENAT3_AT3, 133, 2, NULL, pcm, N, &out, &size) == OPENAT3_ERR_FORMAT && !out);
	CHECK(openat3_encode_buffer_s16(OPENAT3_AT3, 132, 2, NULL, pcm, 6143, &out, &size) == OPENAT3_ERR_SHORT && !out);
	CHECK(openat3_encode_buffer_s16(OPENAT3_AT3, 132, 2, NULL, NULL, N, &out, &size) == OPENAT3_ERR_ARG);
	CHECK(openat3_header(OPENAT3_AT3, 352, 2, NULL, 0xFFFFFFFFu, &out, &size) == OPENAT3_ERR_LONG);
	CHECK(openat3_header(OPENAT3_AT3, 132, 2, NULL, 0x100000000, &out, &size) == OPENAT3_ERR_LONG);
	CHECK(openat3_encode_buffer_s16(OPENAT3_OMA, 66, 1, NULL, pcm, N, &out, &size) == OPENAT3_ERR_CONTAINER);
	opt.title = "T";
	CHECK(openat3_encode_buffer_s16(OPENAT3_AT3, 132, 2, &opt, pcm, N, &out, &size) == OPENAT3_ERR_CONTAINER);
	CHECK(!openat3_encode_buffer_s16(OPENAT3_OMA, 132, 2, &opt, pcm, N, &out, &size) && !memcmp(out, "ea3\3", 4));
	openat3_free(out);
	opt.title = "\xff";
	CHECK(openat3_encode_buffer_s16(OPENAT3_OMA, 132, 2, &opt, pcm, N, &out, &size) == OPENAT3_ERR_TAG);
	opt.title = NULL;
	opt.loop = 1;
	opt.loop_end = N;
	CHECK(openat3_encode_buffer_s16(OPENAT3_AT3, 132, 2, &opt, pcm, N, &out, &size) == OPENAT3_ERR_LOOP);
	opt.loop_end = 6142;
	CHECK(!openat3_open(132, 2, &opt, &err) && err == OPENAT3_ERR_LOOP);
	opt.loop_end = 6143;
	CHECK(openat3_encode_buffer_s16(OPENAT3_OMA, 132, 2, &opt, pcm, N, &out, &size) == OPENAT3_ERR_CONTAINER);

	/* too small a buffer consumes nothing */
	e = openat3_open(132, 2, NULL, &err);
	CHECK(e && !err);
	CHECK(openat3_encode_s16(e, pcm, 1000, small, sizeof(small)) == 0);
	CHECK(openat3_encode_s16(e, pcm, 4000, small, sizeof(small)) == OPENAT3_ERR_SPACE);
	CHECK(openat3_finish(e, small, sizeof(small)) == OPENAT3_ERR_SHORT);
	openat3_close(e);
	openat3_close(NULL);
	openat3_free(NULL);
	for (err = 0; err >= -10; err--)
		CHECK(strcmp(openat3_strerror(err), "unknown error"));
}

#ifndef _WIN32
/* Each thread encodes ATRAC3 and ATRAC3plus; all start with no table built. */
typedef struct {
	uint8_t *out[3];
	size_t size[3];
	int err;
} Job;
enum { THREADS = 4 };

static void *work(void *arg)
{
	static const int kbps[3] = { 132, 66, 64 };
	Job *j = arg;

	for (int k = 0; k < 3; k++)
		j->err |= openat3_encode_buffer_s16(OPENAT3_RAW, kbps[k], 2, NULL, pcm, N, &j->out[k], &j->size[k]);
	return NULL;
}

static void check_threads(void)
{
	Job j[THREADS] = { { { 0 }, { 0 }, 0 } };
	pthread_t t[THREADS];

	for (int i = 0; i < THREADS; i++)
		CHECK(!pthread_create(&t[i], NULL, work, &j[i]));
	for (int i = 0; i < THREADS; i++)
		pthread_join(t[i], NULL);
	for (int i = 0; i < THREADS; i++) {
		CHECK(!j[i].err);
		for (int k = 0; k < 3 && !j[i].err; k++)
			CHECK(j[i].size[k] == j[0].size[k] && !memcmp(j[i].out[k], j[0].out[k], j[0].size[k]));
	}
	for (int i = 0; i < THREADS; i++)
		for (int k = 0; k < 3; k++)
			openat3_free(j[i].out[k]);
}
#endif

int main(void)
{
	make_input();
#ifndef _WIN32
	check_threads();
#endif
	check_formats();
	check_errors();
	if (failed) {
		fprintf(stderr, "api: %d check(s) failed\n", failed);
		return 1;
	}
	printf("api: all checks passed\n");
	return 0;
}
