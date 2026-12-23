/*
 * openat3 — the contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * ATRAC3plus: 2048 samples a frame per channel, split by a 16-band PQF into
 * subbands of 128 samples, each transformed by a 256-point MDCT. Its spectrum
 * is coded in up to 32 quantisation units.
 */

#ifndef OPENAT3_ATRAC3PLUS_H
#define OPENAT3_ATRAC3PLUS_H

#include <stdint.h>

#include "bits.h"
#include "params.h"
#include "riff.h"

#define ATRAC3P_FRAME 2048
#define ATRAC3P_SUBBANDS 16
/* Samples from an input sample to the same sample in ffmpeg's decoder output:
 * one frame plus the PQF's 368. */
#define ATRAC3P_DELAY 2416

enum { A3P_UNIT_MONO, A3P_UNIT_STEREO, A3P_UNIT_EXT, A3P_UNIT_END };

typedef struct {
	int num_points;
	int lev[7], loc[7];
} A3pGain;

typedef struct {
	int has_start, has_stop;
	int start_pos, stop_pos;
} A3pEnvelope;

typedef struct {
	A3pEnvelope env;
	int num_wavs;
	int start_index;
} A3pTones;

typedef struct {
	int freq, amp_sf, amp_index, phase;
} A3pWave;

typedef struct {
	int wl_mode, sf_mode, ct_mode;
	int fill_mode, num_coded_vals, split_point;
	int table_type;
	int wl[32], sf[32], ct[32];
	int16_t spec[2048];
	int power_levs[5];
	int wnd_shape[16];
	int gain_present, gain_coded, num_gain_subbands;
	A3pGain gain[16];
	A3pTones tones[16];
} A3pChannel;

typedef struct {
	int type;                        /* A3P_UNIT_MONO or _STEREO */
	int nq;                          /* quantisation units */
	int mute;
	int used_qu;                     /* units with a coded spectrum */
	int num_subbands, coded_subbands;
	int use_full_table;
	int swap[16], negate[16];
	int tones_present, amp_mode, num_tone_bands;
	int tone_sharing[16], tone_master[16], invert_phase[16];
	int tones_index;
	A3pWave waves[48];
	int noise_present, noise_level, noise_table;
	A3pChannel ch[2];
} A3pUnit;

/* Parses one frame into its parameters. Returns 0, or -1 if invalid. */
int atrac3plus_parse_frame(const uint8_t *frame, const At3Format *fmt, Params *ps);

/* Parses one channel unit, after its unit type. Returns 0, or -1 if invalid. */
int atrac3plus_parse_unit(BitReader *br, int nch, A3pUnit *u);

/* The decoder's PQF synthesis, FFmpeg's ff_atrac3p_ipqf: in[sb * 128 + s]
 * gives 2048 samples. */
typedef struct {
	float buf1[24][8], buf2[24][8];
	int pos;
} Ipqf;
void atrac3p_ipqf(Ipqf *h, const float *in, float *out);

/* As atrac3_encode() for ATRAC3plus: in[ch] starts ATRAC3P_DELAY samples
 * early and must extend 9 frames past the last (the analysis looks ahead). */
int atrac3plus_encode(const At3Format *fmt, const float *const *in, long frames,
                      uint8_t *out);

#endif
