/*
 * openat3 — the contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * ATRAC3plus analysis: from PCM to what the bit allocation starts from
 * (atrac3plus_handover.h). Per block, a history of 9 subband frames per
 * channel, F0 (oldest) to F8 (newest); the coded MDCT block is F0-F1, F2-F8 are
 * look-ahead.
 *
 * The steps: configuration, framing, filter bank, stereo blend / intensity /
 * side levels / swaps (atrac3plus_analysis.c), tones (atrac3plus_tones.c),
 * window shapes, gain control (atrac3plus_gain.c: the look-ahead search,
 * sharing and smoothing; atrac3plus_valley.c: the valley search), MDCT.
 */

#ifndef OPENAT3_ATRAC3PLUS_ANALYSIS_H
#define OPENAT3_ATRAC3PLUS_ANALYSIS_H

#include "atrac3plus_handover.h"

/* Frames the analysis takes before its first coded block (a delay of
 * 14336 samples): the first 7 frames' hand-overs are not coded. */
#define A3P_ANALYSIS_DELAY 7
#define A3P_HISTORY 9

/* --- tuning (atrac3plus_tuning_analysis.c) --- */

typedef struct {
	int rate, channels, kbps, frame_bytes, bandwidth;
	char mode;                 /* 'M' mono, 'J' joint stereo, 'S' stereo */
} A3pFormatRow;

#define A3P_FORMAT_ROWS 41
#define A3P_CLASS_ROWS 28
extern const A3pFormatRow a3p_format_rows[A3P_FORMAT_ROWS];
extern const int a3p_class_thresholds[A3P_CLASS_ROWS][2];
extern const int a3p_intensity_start[2][32];
extern const float a3p_shape_limit[2][16];
extern const double a3p_blend_atan_scale;
extern const float a3p_blend_r_high, a3p_blend_r_low;
extern const float a3p_rest_limit[16], a3p_share_diff[16], a3p_tone_atten[6];
extern const double a3p_tone_concentrated, a3p_tone_amp_factor;
extern const double a3p_valley_bias_start, a3p_valley_bias_end, a3p_valley_bias_8,
                    a3p_valley_bias_32;
extern const double a3p_insert_factor, a3p_run_limit, a3p_peak_factor, a3p_gained_low,
                    a3p_share_second;

/* --- configuration --- */

typedef struct {
	int mode;                  /* A3P_MODE_* */
	int channels;              /* 1 or 2 */
	int src[2];                /* the input (WAV) channels it takes */
	int bits;                  /* its share of the frame, for the rate class */
	int rate_class;
	int units, coded_subbands;
	int intensity_start;       /* 16: none */
	int h, t;                  /* switches H (history gain control), T (tone envelopes) */
} A3pBlockConfig;

typedef struct {
	int rate, channels, kbps, frame_bytes, reduced;
	int nblocks;
	A3pBlockConfig block[5];
} A3pConfig;

/* The configuration of a format (input channels 1, 2, 6 or 8). reduced
 * selects the reduced analysis (44.1 kHz stereo only). Returns -1 if there
 * is no such format. */
int atrac3plus_config(int rate, int channels, int kbps, int reduced, A3pConfig *cfg);

/* --- the analysis of one block --- */

/* One frame's tones and their synthesis envelopes: FFmpeg's curr_env, in groups
 * of the 256-sample window (start 0..63, stop 0..64). */
typedef struct {
	A3pToneSet set;
	A3pEnvelope synth[2][16];
} A3pToneFrame;

/* A subband's gain control state of a channel: this frame's points and what the
 * look-ahead search carries to the next frame. Sharing and smoothing give it
 * whole from one channel to the other. */
typedef struct {
	A3pGain pts;
	float top;                  /* T: top gained peak */
	float rest, rest2;          /* rho, and the second pass's */
	int rest_flag;              /* rest from a raise (reduced analysis) */
	int att_total, rel_total, att_total2, rel_total2;
	int att_count, att_first, rel_last;
	int swings[2];              /* swing counts of the last two frames */
	float phi, phi_prev;        /* frame peak, this frame's and the last */
	double sums[2];             /* F2's group-peak sums (plain, differences),
	                             * subband 0's F1 sums next frame */
} A3pGainState;

/* The valley search's step records of one frame of a subband. */
typedef struct {
	int loc, step, cost;
	int pair_frame, pair;       /* the pair: frame slot and record, -1 none */
	int moved, alive;
	int depth;                  /* of the part that made it (the root's parts: 1) */
	long order;                 /* when made */
} A3pStepRecord;

/* at most 64 records a frame */
#define A3P_STEP_RECORDS 64

typedef struct {
	int n;
	A3pStepRecord r[A3P_STEP_RECORDS];  /* in the order made */
	int list[A3P_STEP_RECORDS];         /* r's indexes in list order */
} A3pStepRecords;

/* A channel's tone measurements over one window. */
#define A3P_TONE_BINS 129
typedef struct {
	double e[16], pk_power[16], peakiness[16], pw[16][A3P_TONE_BINS], total;
	int pk[16], order[16], kind;
	int has_pw[16];            /* the subband's pw, pk, pk_power and peakiness are made */
} A3pToneMeasures;

typedef struct {
	A3pBlockConfig cfg;
	int rate, reduced;
	long frame;                             /* frames analysed */
	float pqf[2][368 + 2048];               /* the filter bank's input history */
	float hist[2][16][A3P_HISTORY][128];    /* [ch][subband][F0..F8][sample] */

	/* stereo */
	float d_ahead[6][16];       /* side levels of F6, by frame mod 6 */
	float d_next[16], e_next[2][16];        /* of F1-F2, for the next frame */
	float d[16], d_prev[16];    /* of the coded block and the one before */
	int swap_next[16];
	float beta[2][16];          /* blend amounts one and two frames ago */
	float gamma[2][2][16];      /* intensity gains [frames ago - 1][ch][subband] */

	/* window shapes, the coded block's F1 */
	float kappa[2][16];         /* spectral peakiness */
	float sigma[2][16];         /* threshold scale for the gain search */

	unsigned flags;             /* tone decision history */

	/* tones: [k] found k frames ago; [4] describes the coded block */
	A3pToneFrame tones[5];
	A3pToneMeasures tone_measures[2];       /* this frame's */

	/* gain control */
	A3pGainState gain[2][16];
	int gain_marks[16];         /* last frame's gain-shared marks */
	A3pStepRecords steps[2][16][3];     /* valley search: F1, F2, F3 */
	long step_order;
	float valley_change[16], valley_energy[2][16];

	A3pBlockAnalysis out;
} A3pAnalysis;

void atrac3plus_analysis_init(A3pAnalysis *a, const A3pConfig *cfg, int block);

/* Analyses one frame: in[c] holds the block's channel c's next 2048 samples in
 * the 16-bit range (+-32768). Then a->out describes the coded block, which is
 * the input of A3P_ANALYSIS_DELAY frames ago (and earlier); a->d_prev is the
 * previous coded block's side level (not in the hand-over). */
void atrac3plus_analysis_frame(A3pAnalysis *a, const float *const *in);

/* The gain compensation window w[256] of a subband's F0-F1 from last frame's
 * points and this frame's: the reciprocal of the decoder's. Returns 0, leaving
 * w unset, when neither has points (all 1). */
int atrac3plus_gain_window(const A3pGain *prev, const A3pGain *now, float *w);

/* --- the steps in other files --- */

/* Tones on F4 (F4-F6), tones[0] made; then F4 has them subtracted. */
void atrac3plus_tones(A3pAnalysis *a);
/* FFmpeg's ff_atrac3p_generate_tones: the 128 samples of a subband's tones
 * the decoder adds, from the previous frame's tones and this frame's. */
void atrac3plus_tones_synth(const A3pToneFrame *prev, const A3pToneFrame *now, int ch, int b,
                            float *out);

/* Gain control for the coded subbands: this frame's gain points into
 * a->gain[][].pts; shape[][] (the window shapes) may be given between channels
 * with the points. The valley search is atrac3plus_valley.c. */
void atrac3plus_gain(A3pAnalysis *a, int coded, int shape[2][16]);
void atrac3plus_valley(A3pAnalysis *a, int coded, int shape[2][16]);
/* Points from cumulative levels lev[0..32]; -1 if more than 7 changes. */
int atrac3plus_gain_points(const int *lev, A3pGain *g);
void atrac3plus_gain_tidy(A3pGain *g);

#endif
