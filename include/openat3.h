/*
 * openat3 — the contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * An ATRAC3 / ATRAC3plus encoder. PCM in, bare ATRAC frames or a whole .at3 or
 * .oma file out, all in memory. docs/INTEGRATING.md has a walkthrough.
 *
 * Input is always 44,100 Hz, 1 or 2 channels, interleaved. A "sample" below is
 * one sample of every channel.
 *
 * Encoders are independent: use as many as you like, on any threads, but each
 * from one thread at a time. Nothing here prints, exits or opens files.
 */

#ifndef OPENAT3_H
#define OPENAT3_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OPENAT3_VERSION "0.1.0"
const char *openat3_version(void);   /* of the library linked in */

/* --- formats: the bitrate and channel count choose one --- */

typedef struct openat3_format {
	int atrac3plus;      /* 0: ATRAC3, 1: ATRAC3plus */
	int channels;
	int kbps;
	int frame_bytes;     /* every frame has this size */
	int joint_stereo;    /* ATRAC3 only */
	int frame_samples;   /* samples a frame stands for: 1024 or 2048 */
	int delay;           /* samples a decoder gives before the first input
	                      * sample, without a loop */
} openat3_format;

/* MiniDisc: 132 kbps stereo is LP2, 66 kbps stereo is LP4. */
const openat3_format *openat3_formats(int *count);                      /* all of them */
const openat3_format *openat3_find_format(int kbps, int channels);      /* NULL: none */

/* --- errors: every function that can fail returns one of these, all < 0 --- */

enum {
	OPENAT3_OK = 0,
	OPENAT3_ERR_ARG = -1,         /* bad argument, or a call after openat3_finish */
	OPENAT3_ERR_FORMAT = -2,      /* no such bitrate for this channel count */
	OPENAT3_ERR_MEMORY = -3,
	OPENAT3_ERR_SPACE = -4,       /* out is too small; nothing was consumed */
	OPENAT3_ERR_SHORT = -5,       /* under OPENAT3_MIN_SAMPLES samples */
	OPENAT3_ERR_LONG = -6,        /* more than a file can hold */
	OPENAT3_ERR_LOOP = -7,        /* loop too short or outside the input */
	OPENAT3_ERR_CONTAINER = -8,   /* the container can't hold this: see below */
	OPENAT3_ERR_TAG = -9,         /* a tag is not valid UTF-8, or is too long */
	OPENAT3_ERR_INTERNAL = -10    /* a bug: please report it */
};
const char *openat3_strerror(int err);

#define OPENAT3_MIN_SAMPLES 6144      /* the shortest input, and the shortest loop */

/* --- options: pass NULL for none, and zero what you don't use --- */

typedef struct openat3_options {
	int loop;                          /* loop_start and loop_end are set */
	uint32_t loop_start, loop_end;     /* samples of the input, both played */
	const char *title, *artist, *album, *genre;   /* .oma tags: UTF-8 or NULL */
	long track;                        /* .oma tag: 0 is none */
} openat3_options;

typedef enum {
	OPENAT3_RAW,      /* bare frames */
	OPENAT3_AT3,      /* .at3, a RIFF/WAVE file: loops, no tags */
	OPENAT3_OMA       /* .oma: tags, no loops, no mono ATRAC3 */
} openat3_container;

/* --- the easy way: everything at once --- */

/* Encodes n samples into a new buffer, *out, of *out_size bytes: free it with
 * openat3_free. Returns OPENAT3_OK or an error. */
int openat3_encode_buffer_s16(openat3_container container, int kbps, int channels,
                              const openat3_options *opt, const int16_t *pcm, size_t n,
                              uint8_t **out, size_t *out_size);
/* The same from floats, clipped to [-1, 1]. */
int openat3_encode_buffer_f32(openat3_container container, int kbps, int channels,
                              const openat3_options *opt, const float *pcm, size_t n,
                              uint8_t **out, size_t *out_size);
void openat3_free(void *p);

/* --- piece by piece: for long input, or to show progress --- */

typedef struct openat3_encoder openat3_encoder;

/* Only the loop of opt matters here. Returns NULL on error, with the reason in
 * *err unless err is NULL. */
openat3_encoder *openat3_open(int kbps, int channels, const openat3_options *opt, int *err);

/* A size for out that is enough for a call with n samples (0 for
 * openat3_finish). */
size_t openat3_out_size(const openat3_encoder *e, size_t n);

/* Takes n samples, any number, and writes the bare frames that are ready.
 * Returns how many frames, possibly 0, or an error. */
long openat3_encode_s16(openat3_encoder *e, const int16_t *pcm, size_t n,
                        uint8_t *out, size_t out_size);
long openat3_encode_f32(openat3_encoder *e, const float *pcm, size_t n,
                        uint8_t *out, size_t out_size);
/* Writes the last frames. Only openat3_close may follow. */
long openat3_finish(openat3_encoder *e, uint8_t *out, size_t out_size);
void openat3_close(openat3_encoder *e);   /* NULL is fine */

/* The bytes an .at3 or .oma file has before its frames, for an input of
 * samples samples in all. The result is a new buffer: openat3_free. */
int openat3_header(openat3_container container, int kbps, int channels,
                   const openat3_options *opt, uint64_t samples,
                   uint8_t **out, size_t *out_size);

#ifdef __cplusplus
}
#endif

#endif
