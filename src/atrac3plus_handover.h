/*
 * openat3 — the contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * The interface between the ATRAC3plus analysis and the coding side: what the
 * analysis hands over per block and frame, and the coding side's entry.
 *
 * The coding side keeps its own history (previous scale indexes, crests, power
 * levels); the analysis keeps everything else and gives this frame's values.
 * The previous frame's tones are not needed here.
 */

#ifndef OPENAT3_ATRAC3PLUS_HANDOVER_H
#define OPENAT3_ATRAC3PLUS_HANDOVER_H

#include <stdint.h>

#include "atrac3plus.h"

enum { A3P_MODE_MONO, A3P_MODE_JOINT, A3P_MODE_STEREO, A3P_MODE_LFE };

typedef struct {
	A3pEnvelope env;
	int num_wavs;              /* 0..15 */
	A3pWave wav[16];           /* by frequency index, lowest first */
} A3pToneBand;

typedef struct {
	int present;
	/* Amplitude mode: 1 always. The coding side never writes mode 0 (its
	 * VLCs are not public); a block handed over in mode 0 has each wave's
	 * amplitude, amp_sf_tab[amp_sf] (amp_index + 1) / 15.13, requantised to
	 * the nearest mode-1 amp_sf. */
	int amp_mode;
	int num_bands;             /* tone bands = subbands 0..num_bands-1 */
	int sharing[16];           /* stereo: channel 1 shares channel 0's waves */
	int invert[16];            /* stereo: shared waves with inverted phase */
	A3pToneBand band[2][16];   /* [channel][band] */
} A3pToneSet;

typedef struct {
	float spec[2048];          /* spectrum B: with gain compensation; coded */
	float plain[2048];         /* spectrum A: window shapes only, no gain */
	int wnd_shape[16], wnd_shape_prev[16];
	A3pGain gain[16], gain_prev[16];   /* this frame's are written */
} A3pChannelAnalysis;

typedef struct {
	int mode;                  /* A3P_MODE_* */
	int channels;              /* 1 or 2 */
	int sample_rate;           /* 44100 or 48000 */
	int rate_class;            /* 0..31 */
	int reduced;               /* reduced analysis (allocation profile R) */
	int units;                 /* quantisation units: the format's, or 32
	                            * in a frame with the tonal flag */
	unsigned tone_history;     /* bit k: tone decision k frames ago was 1 */

	/* stereo blocks */
	int intensity_start;       /* subband; 16 = none (plain stereo) */
	int swap[16];              /* channel 1 is the louder; coded swapped */
	float side[16];            /* D of the coded block (F0-F1), dB */
	float side_newer[16];      /* D_ahead of F1, the newer half, dB */
	float energy[2][16];       /* each channel's energy, coded block */
	int gain_shared[16];       /* both channels' gain points equal */

	A3pToneSet tones;          /* describing the coded block (found 4 frames ago) */
	A3pChannelAnalysis ch[2];
} A3pBlockAnalysis;

/* The coding side's state across frames, one per stream. */
typedef struct A3pCoder A3pCoder;

A3pCoder *atrac3plus_coder_new(void);
void atrac3plus_coder_free(A3pCoder *c);

/* Codes one frame: the blocks in the frame's order (stereo, mono, ...,
 * LFE last), into frame_bytes bytes. Returns 0. */
int atrac3plus_code_frame(A3pCoder *c, const A3pBlockAnalysis *blocks, int nblocks,
                          uint8_t *frame, int frame_bytes);

#endif
