/*
 * openat3 — the contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * Inside the ATRAC3 encoder: what its parts share (and the tests look at).
 */

#ifndef OPENAT3_ATRAC3_ENC_H
#define OPENAT3_ATRAC3_ENC_H

#include "atrac3.h"

#define A3_BAND 256        /* samples a QMF band gets a frame */

/* atrac3_tuning.c */
extern const int atrac3_t1_quiet[32];
extern const int atrac3_t2_line_cost[8];
extern const int atrac3_t3_quiet_rebate[8];
extern const int atrac3_t4_quiet_margin[8];
extern const int atrac3_t5_tonal_margin[4][8];
extern const int atrac3_t6_tonal_cut[5];
extern const double atrac3_t8_level_weight[8];
extern const double atrac3_t9_offset_damping[5];

/* Gain points of one QMF band's block. */
typedef struct {
	int n;
	int lev[7], loc[7];
} A3Gain;

/* A tonal component: values at its own scale, added back by the decoder. */
typedef struct {
	int pos;               /* first line */
	int group;             /* tonal group 0 or 1 */
	int sf;
	int i0;                /* scale index of its lines when taken */
	int m[4];
} A3Tone;

/* A sound unit, as the bitstream has it. */
typedef struct {
	int bands;             /* coded QMF bands, 1..4 */
	A3Gain gain[4];
	int ngroups;           /* tonal groups, 0..2 */
	int tonal_clc;         /* tonal values: 0 VLC, 1 CLC */
	int gsel[2], gvals[2]; /* a group's selector and values a component */
	int bandflag[2][4];    /* bands a group flags besides those of its components */
	int ntones;
	A3Tone tone[64];       /* in the order they are written within a cell */
	int nsub;              /* coded subbands, 1..32 */
	int spec_clc;          /* spectrum: 0 VLC, 1 CLC */
	int sel[32], sf[32];
	int mant[1024];
} A3Unit;

/* What algorithm 0's allocation needs of a channel. */
typedef struct {
	int budget;            /* B: bits after the unit's fixed 19 */
	int nsub0;             /* N0, from the bandwidth */
	int side;              /* the joint-stereo side unit */
	int trim_bands;        /* QMF band trimming allowed */
	int band0_gain_prev;   /* band 0 had gain points the previous frame */
	A3Gain gain[4];        /* this frame's points */
} A3AllocIn;

/* atrac3_alloc.c: codes spec (modified: tonal components are taken out). */
void atrac3_alloc0(A3Unit *u, float *spec, const A3AllocIn *in);

/* atrac3_alloc1.c: algorithm 1's channel (192 bytes) from its coded spectrum
 * (modified) and plain spectrum; returns the unit's bits as it counted them. */
int atrac3_alloc1(A3Unit *u, float *spec, const float *pspec, const A3Gain gain[4],
                  const A3Gain gain_prev[4]);

/* Shared helpers (atrac3_alloc.c). */
extern float atrac3_sf[64];            /* ff_atrac_sf_table */
extern const int atrac3_levels[8];     /* largest mantissa a selector */
void atrac3_enc_init_tables(void);
int atrac3_scale_index(float max);
int atrac3_quant0(float x, int sel, int sf);  /* round to nearest, clamped */
int atrac3_value_bits(int sel, int clc, const int *m, int n);
void atrac3_put_values(BitWriter *bw, int sel, int clc, const int *m, int n);

/* atrac3.c */
void atrac3_put_unit(BitWriter *bw, const A3Unit *u, int side);
int atrac3_unit_bits(const A3Unit *u, int side);

/* The per-channel state of the analysis. */
typedef struct {
	float qmf[3][46];      /* histories: first split, its low half, its high half */
	float blk[4][A3_BAND]; /* block n - 1, matrixed, before gain */
	float gp[4][A3_BAND];  /* block n - 2, gain processed */
	float pk1[4][32];      /* group peaks of block n - 1 */
	float pk2[4][32];      /* group peaks of block n - 2 */
	A3Gain gain[4];        /* points for block n - 1, this frame */
	A3Gain gain_prev[4];   /* the previous frame's */
	float spec[1024];      /* this frame's MDCT */
	float raw[4][A3_BAND]; /* algorithm 1: block n - 2 as is, for the plain MDCT */
	float pspec[1024];     /* algorithm 1: the plain MDCT (no gain) */
} A3Chan;

struct Atrac3Enc {
	At3Format fmt;
	int alg;               /* 0 or 1 */
	int nch;               /* channels coded */
	int unit_bytes;        /* non-joint: bytes a channel's unit */
	int frame;             /* blocks seen */
	A3Chan ch[2];
	/* joint stereo, per QMF band */
	int mode[4];           /* signed mode of block n: 0, 1, +3, -3 */
	int code[4];           /* the codes written this frame (block n - 1) */
	int wcode;             /* weight code of block n */
	int wcode_written;     /* written this frame (block n - 1) */
	float t[4];            /* the joint bands' side scale */
	Mdct mdct;
	float window[512];
};

#endif
