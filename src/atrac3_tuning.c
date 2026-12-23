/*
 * openat3 — the contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * ATRAC3 encoder tuning: the values the encoder's decisions use. Nothing else
 * lives here, so the set can be swapped as a whole.
 */

#include "atrac3_enc.h"

/* per subband, the sum of group scale indexes under which a subband counts
 * as silent; also the residual sum a tonal-affected subband needs for a
 * selector. */
const int atrac3_t1_quiet[32] = {
	7, 5, 5, 4, 4, 4, 4, 3, 3, 3, 3, 4, 5, 5, 5, 6,
	6, 7, 7, 8, 10, 13, 17, 22, 28, 35, 49, 74, 109, 155, 250, 441,
};

/* estimated cost per line by selector, tenths of a bit (entry 0 unused). */
const int atrac3_t2_line_cost[8] = { 100, 15, 20, 25, 29, 35, 45, 55 };

/* rebate per quiet group of 4 lines by selector, tenths of a bit. */
const int atrac3_t3_quiet_rebate[8] = { 6, 40, 40, 60, 76, 60, 60, 100 };

/* how many scale steps under the subband's scale a group counts as quiet. */
const int atrac3_t4_quiet_margin[8] = { 55, 3, 5, 7, 9, 12, 15, 18 };

/* tonal margin in scale steps, by width class (8/16, 32, 64, 128 lines)
 * and selector column (0 for an allocation under 1280, else the selector). */
const int atrac3_t5_tonal_margin[4][8] = {
	{ 11, 9, 9, 9, 9, 9, 10, 13 },
	{ 9, 8, 8, 8, 8, 9, 10, 13 },
	{ 8, 7, 7, 7, 8, 9, 10, 13 },
	{ 7, 7, 7, 7, 8, 9, 9, 9 },
};

/* allocation cut per scale step a subband's tonal components took, by
 * r = min((lines - 1) / 2, 4). Used as magnitudes. */
const int atrac3_t6_tonal_cut[5] = { -225, -266, -307, -317, -1024 };

/* T8 (algorithm 1): weight of a subband's scale over the mean, for subbands
 * under 8, 12, 16, 18, 26, 28, 30, and 30..31. */
const double atrac3_t8_level_weight[8] = {
	0.3333333333333333, 0.30303030303030304, 0.29411764705882354, 0.2857142857142857,
	0.2777777777777778, 0.2631578947368421, 0.25, 0.23809523809523808,
};

/* T9 (algorithm 1): damping of a negative level offset for subbands 0, 1,
 * 2..7, 8..17 and 18 up. */
const double atrac3_t9_offset_damping[5] = { 0.2, 0.3, 0.4, 0.6, 1 };
