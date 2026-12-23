/*
 * openat3 — the contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * RIFF/WAVE files: PCM input, and the .at3 container for ATRAC3 / ATRAC3plus.
 */

#ifndef OPENAT3_RIFF_H
#define OPENAT3_RIFF_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "openat3.h"

typedef struct {
	int channels;
	int rate;
	int64_t frames;       /* samples per channel */
	int64_t missing;      /* samples a truncated data chunk lacks */
	int smpl_loops;       /* smpl chunks found (only the first counts) */
	int loop;             /* the first smpl chunk has a loop: */
	uint32_t loop_start, loop_end;   /* its first loop, end inclusive */
	float *samples;       /* oa3_wav_read: all of them, interleaved */
	/* for oa3_wav_next */
	FILE *f;
	int64_t left;
	int bits, is_float;
} Wav;

/* Opens a PCM WAV file (8/16/24/32-bit integer or 32/64-bit float), leaving
 * wav->f at its samples. Returns NULL, or an error message. */
const char *oa3_wav_open(const char *path, Wav *wav);
/* The next samples, at most n, interleaved, in [-1, 1) (16-bit full scale is
 * 1). Returns how many: 0 at the end, -1 on a read error. */
long oa3_wav_next(Wav *wav, float *out, long n);
/* oa3_wav_open, and all the samples in wav->samples. */
const char *oa3_wav_read(const char *path, Wav *wav);
void oa3_wav_free(Wav *wav);

typedef openat3_format At3Format;

/* The format for a bitrate and channel count; returns -1 if unsupported. */
int at3_format(int kbps, int channels, At3Format *fmt);

typedef struct {
	int on;
	uint32_t start, end;  /* sample positions, end inclusive */
} At3Loop;

/* Makes the RIFF header up to the data chunk's payload in hdr and returns its
 * size. leadin is the fact chunk's second value; loop points are written as
 * leadin + start / end. */
#define AT3_HEADER_MAX 256
size_t at3_header(uint8_t *hdr, const At3Format *fmt, uint32_t samples,
                  uint32_t frames, uint32_t leadin, const At3Loop *loop);

typedef struct {
	At3Format fmt;
	uint32_t samples;     /* from the fact chunk */
	uint32_t fact_delay;  /* the fact chunk's second value (the lead-in) */
	At3Loop loop;
	uint8_t *data;        /* frames */
	uint32_t frames;
} At3File;

/* Reads an .at3 file. Returns NULL, or an error message. */
const char *at3_read(const char *path, At3File *at3);
void at3_free(At3File *at3);

#endif
