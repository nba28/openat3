/*
 * openat3 — the contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * ATRAC3plus coding side, internal: a block's coded values and the section
 * writers (atrac3plus_write.c). Each writer picks the section's cheapest coding
 * mode and writes it; given a counting BitWriter (size 0) it prices the
 * section.
 */

#ifndef OPENAT3_ATRAC3PLUS_CODE_H
#define OPENAT3_ATRAC3PLUS_CODE_H

#include "atrac3plus_handover.h"
#include "atrac3plus_tab.h"
#include "bits.h"

typedef struct {
	int wl[32];          /* word lengths 0..7 */
	int sf[32];          /* scale factor indexes 0..63; units past the
	                      * block's units 0 (shape coding's means) */
	int ct[32];          /* code table; channel 1 without a word length
	                      * where channel 0 has one: 0 copy, 1 silent */
	int table_set;       /* FFmpeg's table_type */
	int q[2048];         /* quantised lines */
	int power[5];        /* power compensation levels, 15 = off */
	int wnd[16];
	A3pGain gain[16];
} A3pChanCode;

typedef struct {
	int nch;
	int nq;              /* units coded: 1..28 or 32 */
	int used;            /* units with a word length in either channel */
	int full_table;      /* 1: 8 code tables (profile F), 0: 4 (profile R) */
	int profile_r;       /* profile R: no word-length modes 1, 2 for channel 0 */
	int tonal;           /* pure-tone frame: word lengths in mode 0 */
	int mute;
	int swap[16], negate[16];
	A3pToneSet tones;    /* amplitude mode 1; the writer sets the master flags */
	A3pChanCode ch[2];
} A3pBlockCode;

/* Subbands of the first n units. */
static inline int a3p_subbands(int n)
{
	return n ? atrac3p_qu_to_subband[n - 1] + 1 : 0;
}

/* used from the word lengths */
void a3p_block_set_used(A3pBlockCode *b);

/* The spectrum table a unit's code table selects. */
int a3p_spec_table(const A3pBlockCode *b, int ch, int u);
/* Writes a unit's n quantised values with spectrum table t; returns the
 * bits, or -1 if the table cannot code them. */
int a3p_put_unit_spectrum(BitWriter *bw, int t, const int *q, int n);

/* A unit's values for pricing them in several tables. Tables whose symbols
 * have the same form (values a symbol, bits a value, signed or not) take the
 * same symbols; a table set has at most A3P_UNIT_FORMS forms for a word length. */
#define A3P_UNIT_FORMS 3
typedef struct {
	const int *v;
	int n;
	int lo, hi, nonzero;       /* smallest, largest, how many are not 0 */
	int forms;                 /* made so far */
	struct {
		int num_coeffs, bits, is_signed;
		uint8_t sym[128];
	} form[A3P_UNIT_FORMS];
} A3pUnitValues;
void a3p_unit_values(A3pUnitValues *s, const int *q, int n);
/* The bits a3p_put_unit_spectrum would write with table t, or its -1. */
int a3p_unit_spectrum_bits(A3pUnitValues *s, int t);

int a3p_put_flags(BitWriter *bw, const int *f, int n);
int a3p_put_wordlens(BitWriter *bw, const A3pBlockCode *b, int ch);
int a3p_put_scalefactors(BitWriter *bw, const A3pBlockCode *b, int ch);
int a3p_put_codetables(BitWriter *bw, const A3pBlockCode *b);
int a3p_put_spectrum(BitWriter *bw, const A3pBlockCode *b, int ch);
int a3p_put_gain(BitWriter *bw, const A3pBlockCode *b, int ch);
int a3p_put_tones(BitWriter *bw, const A3pBlockCode *b);
/* The tone master flags: a stereo band whose channel 0 has no waves and channel
 * 1 some is coded with the two channels' data exchanged, flag set. Exchanges
 * t's bands, sets master[]. */
void a3p_tone_master(A3pToneSet *t, int nch, int master[16]);
/* The whole channel unit, after its unit type. */
int a3p_put_block(BitWriter *bw, const A3pBlockCode *b);

/* A writer that only counts bits. */
static inline BitWriter a3p_counter(void)
{
	BitWriter bw;

	oa3_bw_init(&bw, NULL, 0);
	return bw;
}

#endif
