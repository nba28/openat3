/*
 * openat3 — the contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * ATRAC3plus analysis: the tuning values. Only tuning lives here, no format
 * facts, so another tuning can replace this file.
 */

#include "atrac3plus_analysis.h"

/* the formats. Frame sizes are format facts; bandwidths and modes are the
 * encoder's choice. */
const A3pFormatRow a3p_format_rows[A3P_FORMAT_ROWS] = {
	{ 44100, 1,  32,  192, 11025, 'M' }, { 44100, 1,  48,  280, 13781, 'M' },
	{ 44100, 1,  64,  376, 15159, 'M' }, { 44100, 1,  96,  560, 16537, 'M' },
	{ 44100, 1, 128,  744, 22050, 'M' },
	{ 44100, 2,  24,  144,  6890, 'J' }, { 44100, 2,  48,  280, 13781, 'J' },
	{ 44100, 2,  64,  376, 15159, 'J' }, { 44100, 2,  96,  560, 15159, 'J' },
	{ 44100, 2, 128,  744, 15159, 'J' }, { 44100, 2, 160,  936, 16537, 'J' },
	{ 44100, 2, 192, 1120, 17915, 'J' }, { 44100, 2, 256, 1488, 22050, 'J' },
	{ 44100, 2, 320, 1864, 22050, 'S' }, { 44100, 2, 352, 2048, 22050, 'S' },
	{ 44100, 6, 192, 1120, 13781, 'J' }, { 44100, 6, 256, 1488, 15159, 'J' },
	{ 44100, 6, 320, 1864, 15159, 'J' }, { 44100, 6, 384, 2232, 16537, 'J' },
	{ 44100, 6, 512, 2976, 16537, 'J' },
	{ 44100, 8, 384, 2232, 15159, 'J' }, { 44100, 8, 768, 4464, 16537, 'J' },
	{ 48000, 1,  32,  176, 10500, 'M' }, { 48000, 1,  48,  256, 13500, 'M' },
	{ 48000, 1,  64,  344, 15000, 'M' }, { 48000, 1,  96,  512, 16500, 'M' },
	{ 48000, 1, 128,  688, 24000, 'M' },
	{ 48000, 2,  64,  344, 15000, 'J' }, { 48000, 2,  96,  512, 15000, 'J' },
	{ 48000, 2, 128,  688, 15000, 'J' }, { 48000, 2, 160,  856, 16500, 'J' },
	{ 48000, 2, 192, 1024, 16500, 'J' }, { 48000, 2, 256, 1368, 21000, 'J' },
	{ 48000, 2, 320, 1712, 24000, 'S' },
	{ 48000, 6, 192, 1024, 13500, 'J' }, { 48000, 6, 256, 1368, 15000, 'J' },
	{ 48000, 6, 320, 1712, 15000, 'J' }, { 48000, 6, 384, 2048, 16500, 'J' },
	{ 48000, 6, 512, 2736, 16500, 'J' },
	{ 48000, 8, 384, 2048, 15000, 'J' }, { 48000, 8, 768, 4096, 16500, 'J' },
};

/* rate class of a block's bit rate: the first row whose threshold
 * (bits per second) it reaches; none: class 0. */
const int a3p_class_thresholds[A3P_CLASS_ROWS][2] = {
	{ 380000, 31 }, { 350000, 30 }, { 300000, 29 }, { 250000, 27 }, { 180000, 25 },
	{ 150000, 24 }, { 120000, 23 }, { 110000, 21 }, { 100000, 20 }, { 90000, 19 },
	{ 86000, 18 }, { 76000, 17 }, { 70000, 16 }, { 60000, 15 }, { 55000, 14 },
	{ 45000, 13 }, { 35000, 12 }, { 30000, 11 }, { 26000, 10 }, { 22000, 9 },
	{ 19000, 8 }, { 15000, 7 }, { 13500, 6 }, { 11500, 5 }, { 9500, 4 },
	{ 7500, 3 }, { 5500, 2 }, { 3500, 1 },
};

/* Intensity start by rate class, [0] 44.1 kHz, [1] 48 kHz. 16: none. */
const int a3p_intensity_start[2][32] = {
	{ 0, 0, 0, 0, 0, 0, 0, 1, 1, 2, 2, 2, 3, 3, 4, 4, 6, 7, 7, 7, 8, 8, 9, 9, 10, 11, 12, 14, 15, 15, 16, 16 },
	{ 0, 0, 0, 0, 0, 0, 0, 1, 1, 2, 2, 2, 3, 3, 4, 4, 6, 6, 6, 6, 7, 7, 8, 8, 9, 10, 11, 11, 13, 14, 15, 16 },
};

/* spectral peakiness under which a subband takes the steep window,
 * [0] rate classes below 19, [1] from 19. */
const float a3p_shape_limit[2][16] = {
	{ 1.8f, 1.8f, 2.0f, 2.1f, 2.2f, 2.3f, 2.4f, 2.5f, 2.6f, 2.7f, 2.8f, 2.9f, 3.0f, 3.0f, 3.0f, 3.0f },
	{ 2.5f, 2.5f, 2.5f, 2.5f, 2.5f, 2.5f, 2.5f, 2.5f, 2.5f, 2.5f, 2.5f, 2.5f, 2.5f, 2.5f, 2.5f, 2.5f },
};

/* Stereo blend: beta = 0.5 + scale atan(10 (0.5 - r)), 0 above r_high, 1 below
 * r_low. */
const double a3p_blend_atan_scale = 0.3640597937863373;
const float a3p_blend_r_high = 0.9999695f;
const float a3p_blend_r_low = 3.0517578e-05f;

/* Tones: the share of a channel's energy in its two loudest subbands that makes
 * it "concentrated"; the factor on a wave's amplitude before its scale factor
 * is looked up; the weighted search's attenuation by synthesis envelope length
 * (256, >= 224, >= 192, >= 160, >= 128, below). */
const double a3p_tone_concentrated = 0.99999f;
const double a3p_tone_amp_factor = 0.9169922f;
const float a3p_tone_atten[6] = { 1.0f, 0.9f, 0.8f, 0.7f, 0.6f, 0.5f };

/* Look-ahead gain search: how far over the late peak the rest level may be, per
 * subband (times sigma); the second pass's insertion factor; the run limit of a
 * segment left by a change (times sigma). */
const float a3p_rest_limit[16] = {
	2.0f, 1.9f, 1.9f, 1.75f, 1.65f, 1.65f, 1.65f, 1.65f,
	1.65f, 1.65f, 1.65f, 1.65f, 1.65f, 1.65f, 1.65f, 1.65f,
};
const double a3p_insert_factor = 1.414f;
const double a3p_run_limit = 1.65f;

/* Valley search: the bias added to a step's log2, at the root's start, at its
 * end (and for 16+ groups inside), for 8+ and for 32+. */
const double a3p_valley_bias_start = 0.4150375f;
const double a3p_valley_bias_end = 0.19264507f;
const double a3p_valley_bias_8 = 0.07400058f;
const double a3p_valley_bias_32 = 0.32192808f;

/* Gain sharing and smoothing: the side level over which a subband shares with
 * its neighbours' marks; the second pass's share of the limit; the stereo peak
 * factors and the lower gained-peak factor. */
const float a3p_share_diff[16] = {
	10.0f, 10.0f, 10.0f, 10.0f, 12.0f, 16.0f, 16.0f, 16.0f,
	16.0f, 16.0f, 16.0f, 16.0f, 16.0f, 16.0f, 16.0f, 16.0f,
};
const double a3p_share_second = 0.6f;
const double a3p_peak_factor = 1.05f;
const double a3p_gained_low = 0.95f;
