/*
 * openat3 — the contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * ATRAC3 frame parser. The reading order follows FFmpeg's decoder,
 * libavcodec/atrac3.c (LGPL-2.1-or-later), Copyright (c) 2006-2008 Maxim
 * Poliakovski, Copyright (c) 2006-2008 Benjamin Larsson.
 */

#include <string.h>

#include "atrac3.h"
#include "once.h"

Huff atrac3_huff[7];

static void build_tables(void)
{
	const uint8_t (*t)[2] = (const uint8_t (*)[2])atrac3_hufftabs;

	for (int i = 0; i < 7; i++) {
		oa3_huff_from_lens(&atrac3_huff[i], atrac3_huff_tab_sizes[i], &t[0][1], 2, &t[0][0], 2);
		t += atrac3_huff_tab_sizes[i];
	}
}

void atrac3_init_tables(void)
{
	RUN_ONCE(build_tables);
}

/* Reads num_codes quantised values; symbols are stored with an offset of 31. */
static void read_mantissas(BitReader *br, int sel, int clc, int *m, int num_codes)
{
	if (sel == 1)
		num_codes /= 2;
	for (int i = 0; i < num_codes; i++) {
		if (clc) {
			int bits = atrac3_clc_length_tab[sel];

			if (sel > 1)
				m[i] = oa3_br_sget(br, bits);
			else {
				int code = oa3_br_get(br, bits);
				m[2 * i] = atrac3_mantissa_clc_tab[code >> 2];
				m[2 * i + 1] = atrac3_mantissa_clc_tab[code & 3];
			}
		} else {
			int s = oa3_huff_get(br, &atrac3_huff[sel - 1]) - 31;

			if (sel > 1)
				m[i] = s;
			else {
				s = s < 0 || s > 8 ? 0 : s;
				m[2 * i] = atrac3_mantissa_vlc_tab[2 * s];
				m[2 * i + 1] = atrac3_mantissa_vlc_tab[2 * s + 1];
			}
		}
	}
}

static int parse_unit(BitReader *br, int js_second, const char *pre, Params *ps)
{
	int bands, nsub, clc, n, ncomp, mode_sel, mode;
	int gn[4] = { 0 }, glev[28], gloc[28], ng = 0;
	int sel[32] = { 0 }, sf[32], mant[1024];
	int tsf[64], tpos[64], tstep[64], tmode[64], nt = 0;

	if (js_second ? oa3_br_get(br, 2) != 3 : oa3_br_get(br, 6) != 0x28)
		return -1;
	bands = oa3_br_get(br, 2);
	oa3_params_add(ps, &bands, 1, "%sbands", pre);

	for (int b = 0; b <= bands; b++) {
		gn[b] = oa3_br_get(br, 3);
		for (int j = 0; j < gn[b]; j++, ng++) {
			glev[ng] = oa3_br_get(br, 4);
			gloc[ng] = oa3_br_get(br, 5);
		}
	}
	oa3_params_add(ps, gn, 4, "%sgain.n", pre);
	oa3_params_add(ps, glev, ng, "%sgain.lev", pre);
	oa3_params_add(ps, gloc, ng, "%sgain.loc", pre);

	ncomp = oa3_br_get(br, 5);
	oa3_params_add(ps, &ncomp, 1, "%stonal.n", pre);
	if (ncomp) {
		mode_sel = oa3_br_get(br, 2);
		if (mode_sel == 2)
			return -1;
		mode = mode_sel & 1;
		oa3_params_add(ps, &mode_sel, 1, "%stonal.mode", pre);
		for (int i = 0; i < ncomp; i++) {
			int flags[4], cvals, step;

			for (int b = 0; b <= bands; b++)
				flags[b] = oa3_br_get(br, 1);
			cvals = oa3_br_get(br, 3);
			step = oa3_br_get(br, 3);
			if (step <= 1)
				return -1;
			if (mode_sel == 3)
				mode = oa3_br_get(br, 1);
			for (int b = 0; b < (bands + 1) * 4; b++) {
				if (!flags[b >> 2])
					continue;
				for (int c = oa3_br_get(br, 3); c > 0; c--) {
					int m[8], pos;

					if (nt == 64)
						return -1;
					tsf[nt] = oa3_br_get(br, 6);
					pos = b * 64 + oa3_br_get(br, 6);
					tpos[nt] = pos;
					tstep[nt] = step;
					tmode[nt] = mode;
					n = cvals + 1 < 1024 - pos ? cvals + 1 : 1024 - pos;
					read_mantissas(br, step, mode, m, n);
					oa3_params_add(ps, m, n, "%stonal%d.mant", pre, nt);
					nt++;
				}
			}
		}
		oa3_params_add(ps, tsf, nt, "%stonal.sf", pre);
		oa3_params_add(ps, tpos, nt, "%stonal.pos", pre);
		oa3_params_add(ps, tstep, nt, "%stonal.step", pre);
		oa3_params_add(ps, tmode, nt, "%stonal.clc", pre);
	}

	nsub = oa3_br_get(br, 5);
	clc = oa3_br_get(br, 1);
	oa3_params_add(ps, &nsub, 1, "%snsub", pre);
	oa3_params_add(ps, &clc, 1, "%sclc", pre);
	for (int i = 0; i <= nsub; i++)
		sel[i] = oa3_br_get(br, 3);
	for (int i = 0; i <= nsub; i++)
		sf[i] = sel[i] ? (int)oa3_br_get(br, 6) : -1;
	for (int i = nsub + 1; i < 32; i++)
		sf[i] = -1;
	oa3_params_add(ps, sel, 32, "%ssel", pre);
	oa3_params_add(ps, sf, 32, "%ssf", pre);

	memset(mant, 0, sizeof(mant));
	for (int i = 0; i <= nsub; i++)
		if (sel[i])
			read_mantissas(br, sel[i], clc, mant + atrac3_subband_tab[i],
			               atrac3_subband_tab[i + 1] - atrac3_subband_tab[i]);
	oa3_params_add(ps, mant, 1024, "%smant", pre);
	return br->overrun ? -1 : 0;
}

int atrac3_parse_frame(const uint8_t *frame, const At3Format *fmt, Params *ps)
{
	BitReader br;
	int size = fmt->frame_bytes;

	atrac3_init_tables();
	oa3_params_clear(ps);
	if (!fmt->joint_stereo) {
		for (int ch = 0; ch < fmt->channels; ch++) {
			int n = size / fmt->channels;
			char pre[16];

			snprintf(pre, sizeof(pre), "ch%d.", ch);
			oa3_br_init(&br, frame + ch * n, n);
			if (parse_unit(&br, 0, pre, ps))
				return -1;
		}
		return 0;
	} else {
		uint8_t rev[4096];
		int skip = 0, weight[2], matrix[4];

		if (size > (int)sizeof(rev))
			return -1;
		oa3_br_init(&br, frame, size);
		if (parse_unit(&br, 0, "ch0.", ps))
			return -1;
		skip = (int)(br.pos + 7) / 8;
		oa3_params_add(ps, &skip, 1, "js.mid_bytes");
		skip = 0;
		/* the second unit is stored backwards from the end of the frame */
		for (int i = 0; i < size; i++)
			rev[i] = frame[size - 1 - i];
		while (skip < size - 4 && rev[skip] == 0xF8)
			skip++;
		oa3_br_init(&br, rev + skip, size - skip);
		weight[0] = oa3_br_get(&br, 1);
		weight[1] = oa3_br_get(&br, 3);
		for (int i = 0; i < 4; i++)
			matrix[i] = oa3_br_get(&br, 2);
		oa3_params_add(ps, weight, 2, "js.weight");
		oa3_params_add(ps, matrix, 4, "js.matrix");
		return parse_unit(&br, 1, "ch1.", ps);
	}
}
