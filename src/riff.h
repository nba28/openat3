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

typedef struct {
	int channels;
	int rate;
	long frames;          /* samples per channel */
	float *samples;       /* interleaved, in [-1, 1) (16-bit full scale is 1) */
	long missing;         /* samples a truncated data chunk lacks */
	int smpl_loops;       /* smpl chunks found (only the first counts) */
	int loop;             /* the first smpl chunk has a loop: */
	uint32_t loop_start, loop_end;   /* its first loop, end inclusive */
} Wav;

/* Reads a PCM WAV file (8/16/24/32-bit integer or 32/64-bit float).
 * Returns NULL, or an error message. */
const char *wav_read(const char *path, Wav *wav);
void wav_free(Wav *wav);

typedef struct {
	int atrac3plus;       /* 0: ATRAC3, 1: ATRAC3plus */
	int channels;
	int kbps;
	int block_align;      /* bytes a frame */
	int joint_stereo;     /* ATRAC3 only */
} At3Format;

/* The format for a bitrate and channel count; returns -1 if unsupported. */
int at3_format(int kbps, int channels, At3Format *fmt);
int at3_frame_samples(const At3Format *fmt);

typedef struct {
	int on;
	uint32_t start, end;  /* sample positions, end inclusive */
} At3Loop;

/* Writes the RIFF header up to the data chunk's payload. leadin is the fact
 * chunk's second value; loop points are written as leadin + start / end. */
int at3_write_header(FILE *f, const At3Format *fmt, uint32_t samples,
                     uint32_t frames, uint32_t leadin, const At3Loop *loop);

/* Lists the supported rows, one per line. */
void at3_print_formats(FILE *f);

typedef struct {
	At3Format fmt;
	uint32_t samples;     /* from the fact chunk */
	uint32_t fact_delay;  /* the fact chunk's second value (the lead-in) */
	At3Loop loop;
	uint8_t *file;        /* the whole file */
	const uint8_t *data;  /* frames */
	uint32_t frames;
} At3File;

/* Reads an .at3 file. Returns NULL, or an error message. */
const char *at3_read(const char *path, At3File *at3);
void at3_free(At3File *at3);

#endif
