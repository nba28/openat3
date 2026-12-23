/*
 * openat3 — the contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * ATRAC3plus allocation tuning tables (atrac3plus_tuning_coding.c).
 * Sets [2] are [mono/LFE, stereo].
 */

#ifndef OPENAT3_ATRAC3PLUS_TUNING_H
#define OPENAT3_ATRAC3PLUS_TUNING_H

#include <stdint.h>

extern const uint8_t a3p_tune_raise_most[2][32];   /* [set][class] */
extern const uint8_t a3p_tune_raise_from[2][32];   /* [set][class] */
extern const uint8_t a3p_tune_deadzone[2][32][32]; /* [set][class][unit] */
extern const uint8_t a3p_tune_wl_div[4][32];       /* [row][unit] */
extern const float a3p_tune_shift_down[2][32];     /* [row][unit] */
extern const float a3p_tune_shift_up[32];          /* [unit] */
extern const float a3p_tune_js_threshold[4][16];   /* [row][subband], dB */
extern const uint8_t a3p_tune_js_margin[4][32];    /* [row][unit] */
extern const uint8_t a3p_tune_wl_floor[2][32];     /* [set][class] */
extern const uint8_t a3p_tune_power_first[32];     /* [class] */
extern const uint8_t a3p_tune_refit_first[32];     /* [class] */
extern const uint8_t a3p_tune_est_row_stereo[32];  /* [class] */
extern const uint8_t a3p_tune_est_row_mono[32];    /* [class] */
extern const uint8_t a3p_tune_js_row[32];          /* [class] */

#endif
