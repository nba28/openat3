/*
 * openat3 — the contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * ATRAC3plus frame parser. The reading order and every coding mode follow
 * FFmpeg's decoder, libavcodec/atrac3plus.c (LGPL-2.1-or-later),
 * Copyright (c) 2010-2013 Maxim Poliakovski.
 */

#include <string.h>

#include "atrac3plus.h"
#include "atrac3plus_tab.h"

#define FAIL(cond) do { if (cond) return -1; } while (0)

static int log2i(unsigned v)
{
	int n = 0;

	while (v >>= 1)
		n++;
	return n;
}

static int vlc(BitReader *br, const Huff *h)
{
	int s = oa3_huff_get(br, h);

	return s < 0 ? 0 : s;
}

static int num_coded_units(BitReader *br, A3pUnit *u, int ch)
{
	A3pChannel *c = &u->ch[ch];

	c->fill_mode = oa3_br_get(br, 2);
	if (!c->fill_mode)
		c->num_coded_vals = u->nq;
	else {
		c->num_coded_vals = oa3_br_get(br, 5);
		FAIL(c->num_coded_vals > u->nq);
		if (c->fill_mode == 3)
			c->split_point = oa3_br_get(br, 2) + (ch << 1) + 1;
	}
	return 0;
}

static void unpack_vq_shape(int start, const int8_t *shape, int *dst, int n)
{
	if (n) {
		dst[0] = dst[1] = dst[2] = start;
		for (int i = 3; i < n; i++)
			dst[i] = start - shape[atrac3p_qu_num_to_seg[i] - 1];
	}
}

static void unpack_sf_vq_shape(BitReader *br, int *dst, int n)
{
	int start = oa3_br_get(br, 6);

	unpack_vq_shape(start, atrac3p_sf_shapes[oa3_br_get(br, 6)], dst, n);
}

static int decode_wordlen(BitReader *br, A3pUnit *u, int ch)
{
	A3pChannel *c = &u->ch[ch], *ref = &u->ch[0];
	int weight = 0, pos, delta_bits, min_val, flag, start;
	const Huff *h;

	c->fill_mode = 0;
	c->wl_mode = oa3_br_get(br, 2);
	switch (c->wl_mode) {
	case 0:
		for (int i = 0; i < u->nq; i++)
			c->wl[i] = oa3_br_get(br, 3);
		break;
	case 1:
		if (ch) {
			FAIL(num_coded_units(br, u, ch));
			if (c->num_coded_vals) {
				h = &atrac3p_wl_huff[oa3_br_get(br, 2)];
				for (int i = 0; i < c->num_coded_vals; i++)
					c->wl[i] = (ref->wl[i] + vlc(br, h)) & 7;
			}
		} else {
			weight = oa3_br_get(br, 2);
			FAIL(num_coded_units(br, u, ch));
			if (c->num_coded_vals) {
				pos = oa3_br_get(br, 5);
				FAIL(pos > c->num_coded_vals);
				delta_bits = oa3_br_get(br, 2);
				min_val = oa3_br_get(br, 3);
				for (int i = 0; i < pos; i++)
					c->wl[i] = oa3_br_get(br, 3);
				for (int i = pos; i < c->num_coded_vals; i++)
					c->wl[i] = (min_val + oa3_br_get(br, delta_bits)) & 7;
			}
		}
		break;
	case 2:
		FAIL(num_coded_units(br, u, ch));
		if (ch && c->num_coded_vals) {
			h = &atrac3p_wl_huff[oa3_br_get(br, 2)];
			c->wl[0] = (ref->wl[0] + vlc(br, h)) & 7;
			for (int i = 1; i < c->num_coded_vals; i++) {
				int diff = ref->wl[i] - ref->wl[i - 1];
				c->wl[i] = (c->wl[i - 1] + diff + vlc(br, h)) & 7;
			}
		} else if (c->num_coded_vals) {
			flag = oa3_br_get(br, 1);
			h = &atrac3p_wl_huff[oa3_br_get(br, 1)];
			start = oa3_br_get(br, 3);
			unpack_vq_shape(start, atrac3p_wl_shapes[start][oa3_br_get(br, 4)],
			                c->wl, c->num_coded_vals);
			if (!flag) {
				for (int i = 0; i < c->num_coded_vals; i++)
					c->wl[i] = (c->wl[i] + vlc(br, h)) & 7;
			} else {
				int i;

				for (i = 0; i < (c->num_coded_vals & -2); i += 2)
					if (!oa3_br_get(br, 1)) {
						c->wl[i] = (c->wl[i] + vlc(br, h)) & 7;
						c->wl[i + 1] = (c->wl[i + 1] + vlc(br, h)) & 7;
					}
				if (c->num_coded_vals & 1)
					c->wl[i] = (c->wl[i] + vlc(br, h)) & 7;
			}
		}
		break;
	case 3:
		weight = oa3_br_get(br, 2);
		FAIL(num_coded_units(br, u, ch));
		if (c->num_coded_vals) {
			h = &atrac3p_wl_huff[oa3_br_get(br, 2)];
			c->wl[0] = oa3_br_get(br, 3);
			for (int i = 1; i < c->num_coded_vals; i++)
				c->wl[i] = (c->wl[i - 1] + vlc(br, h)) & 7;
		}
		break;
	}

	if (c->fill_mode == 2) {
		for (int i = c->num_coded_vals; i < u->nq; i++)
			c->wl[i] = ch ? (int)oa3_br_get(br, 1) : 1;
	} else if (c->fill_mode == 3) {
		pos = ch ? c->num_coded_vals + c->split_point : u->nq - c->split_point;
		if (pos > 32)
			pos = 32;
		for (int i = c->num_coded_vals; i < pos; i++)
			c->wl[i] = 1;
	}

	if (weight)
		for (int i = 0; i < u->nq; i++) {
			c->wl[i] += atrac3p_wl_weights[ch * 3 + weight - 1][i];
			FAIL(c->wl[i] < 0 || c->wl[i] > 7);
		}
	return 0;
}

static int decode_sf(BitReader *br, A3pUnit *u, int ch)
{
	A3pChannel *c = &u->ch[ch], *ref = &u->ch[0];
	int weight = 0, n = u->used_qu, num_long, delta_bits, min_val, diff;
	const Huff *h;

	c->sf_mode = oa3_br_get(br, 2);
	switch (c->sf_mode) {
	case 0:
		for (int i = 0; i < n; i++)
			c->sf[i] = oa3_br_get(br, 6);
		break;
	case 1:
		if (ch) {
			h = &atrac3p_sf_huff[oa3_br_get(br, 2)];
			for (int i = 0; i < n; i++)
				c->sf[i] = (ref->sf[i] + vlc(br, h)) & 0x3F;
		} else {
			weight = oa3_br_get(br, 2);
			if (weight == 3) {
				unpack_sf_vq_shape(br, c->sf, n);
				num_long = oa3_br_get(br, 5);
				delta_bits = oa3_br_get(br, 2);
				min_val = (int)oa3_br_get(br, 4) - 7;
				for (int i = 0; i < num_long; i++)
					c->sf[i] = (c->sf[i] + (int)oa3_br_get(br, 4) - 7) & 0x3F;
				for (int i = num_long; i < n; i++)
					c->sf[i] = (c->sf[i] + min_val + (int)oa3_br_get(br, delta_bits)) & 0x3F;
			} else {
				num_long = oa3_br_get(br, 5);
				delta_bits = oa3_br_get(br, 3);
				min_val = oa3_br_get(br, 6);
				FAIL(num_long > n || delta_bits == 7);
				for (int i = 0; i < num_long; i++)
					c->sf[i] = oa3_br_get(br, 6);
				for (int i = num_long; i < n; i++)
					c->sf[i] = (min_val + (int)oa3_br_get(br, delta_bits)) & 0x3F;
			}
		}
		break;
	case 2:
		if (ch) {
			h = &atrac3p_sf_huff[oa3_br_get(br, 2)];
			c->sf[0] = (ref->sf[0] + vlc(br, h)) & 0x3F;
			for (int i = 1; i < n; i++) {
				diff = ref->sf[i] - ref->sf[i - 1];
				c->sf[i] = (c->sf[i - 1] + diff + vlc(br, h)) & 0x3F;
			}
		} else {
			h = &atrac3p_sf_huff[oa3_br_get(br, 2) + 4];
			unpack_sf_vq_shape(br, c->sf, n);
			for (int i = 0; i < n; i++)
				c->sf[i] = (c->sf[i] + sign_extend(vlc(br, h), 4)) & 0x3F;
		}
		break;
	case 3:
		if (ch) {
			for (int i = 0; i < n; i++)
				c->sf[i] = ref->sf[i];
		} else {
			int sel;

			weight = oa3_br_get(br, 2);
			sel = oa3_br_get(br, 2);
			h = &atrac3p_sf_huff[sel];
			if (weight == 3) {
				h = &atrac3p_sf_huff[sel + 4];
				unpack_sf_vq_shape(br, c->sf, n);
				diff = (oa3_br_get(br, 4) + 56) & 0x3F;
				c->sf[0] = (c->sf[0] + diff) & 0x3F;
				for (int i = 1; i < n; i++) {
					diff = (diff + sign_extend(vlc(br, h), 4)) & 0x3F;
					c->sf[i] = (diff + c->sf[i]) & 0x3F;
				}
			} else {
				c->sf[0] = oa3_br_get(br, 6);
				for (int i = 1; i < n; i++)
					c->sf[i] = (c->sf[i - 1] + vlc(br, h)) & 0x3F;
			}
		}
		break;
	}

	if (weight && weight < 3)
		for (int i = 0; i < n; i++) {
			c->sf[i] -= atrac3p_sf_weights[weight - 1][i];
			FAIL(c->sf[i] < 0 || c->sf[i] > 63);
		}
	return 0;
}

static int decode_code_tables(BitReader *br, A3pUnit *u, int ch)
{
	A3pChannel *c = &u->ch[ch], *ref = &u->ch[0];
	int mask = u->use_full_table ? 7 : 3, num_vals, pred = 0;
	const Huff *h = NULL, *delta = NULL;

	c->table_type = oa3_br_get(br, 1);
	c->ct_mode = oa3_br_get(br, 2);
	if (c->ct_mode == 3 && !ch)
		return 0;
	if (oa3_br_get(br, 1)) {
		num_vals = oa3_br_get(br, 5);
		FAIL(num_vals > u->used_qu);
	} else
		num_vals = u->used_qu;

	switch (c->ct_mode) {
	case 1:
		h = u->use_full_table ? &atrac3p_ct_huff[1] : &atrac3p_ct_huff[0];
		break;
	case 2:
		h = u->use_full_table ? &atrac3p_ct_huff[1] : &atrac3p_ct_huff[0];
		delta = u->use_full_table ? &atrac3p_ct_huff[2] : &atrac3p_ct_huff[0];
		break;
	case 3:
		h = u->use_full_table ? &atrac3p_ct_huff[3] : &atrac3p_ct_huff[0];
		break;
	}
	for (int i = 0; i < num_vals; i++) {
		if (c->wl[i]) {
			switch (c->ct_mode) {
			case 0:
				c->ct[i] = oa3_br_get(br, u->use_full_table + 2);
				break;
			case 1:
				c->ct[i] = vlc(br, h);
				break;
			case 2:
				c->ct[i] = !i ? vlc(br, h) : (pred + vlc(br, delta)) & mask;
				pred = c->ct[i];
				break;
			case 3:
				c->ct[i] = (ref->ct[i] + vlc(br, h)) & mask;
				break;
			}
		} else if (ch && ref->wl[i])
			c->ct[i] = oa3_br_get(br, 1);   /* 0: copy the master's spectrum */
	}
	return 0;
}

static void decode_qu_spectrum(BitReader *br, const Atrac3pSpecCodeTab *tab,
                               const Huff *h, int16_t *out, int num_specs)
{
	for (int pos = 0; pos < num_specs;) {
		if (tab->group_size == 1 || oa3_br_get(br, 1)) {
			for (int j = 0; j < tab->group_size; j++) {
				unsigned val = vlc(br, h);

				for (int i = 0; i < tab->num_coeffs; i++) {
					int cf = val & ((1 << tab->bits) - 1);

					if (tab->is_signed)
						cf = sign_extend(cf, tab->bits);
					else if (cf && oa3_br_get(br, 1))
						cf = -cf;
					if (pos < num_specs)
						out[pos] = cf;
					pos++;
					val >>= tab->bits;
				}
			}
		} else
			pos += tab->group_size * tab->num_coeffs;
	}
}

static void decode_spectrum(BitReader *br, A3pUnit *u, int nch)
{
	for (int ch = 0; ch < nch; ch++) {
		A3pChannel *c = &u->ch[ch];

		memset(c->spec, 0, sizeof(c->spec));
		for (int i = 0; i < 5; i++)
			c->power_levs[i] = 15;
		for (int qu = 0; qu < u->used_qu; qu++) {
			int pos = atrac3p_qu_to_spec_pos[qu];
			int n = atrac3p_qu_to_spec_pos[qu + 1] - pos;
			int wl = c->wl[qu], ct = c->ct[qu];

			if (wl) {
				int t;

				if (!u->use_full_table)
					ct = atrac3p_ct_restricted_to_full[c->table_type][wl - 1][ct];
				t = (c->table_type * 8 + ct) * 7 + wl - 1;
				decode_qu_spectrum(br, &atrac3p_spectra_tabs[t], &atrac3p_spec_huff[t],
				                   c->spec + pos, n);
			} else if (ch && u->ch[0].wl[qu] && !ct)
				memcpy(c->spec + pos, u->ch[0].spec + pos, n * sizeof(c->spec[0]));
		}
		if (u->used_qu > 2)
			for (int i = 0; i < atrac3p_subband_to_num_powgrps[u->coded_subbands - 1]; i++)
				c->power_levs[i] = oa3_br_get(br, 4);
	}
}

static int subband_flags(BitReader *br, int *out, int n)
{
	int any = oa3_br_get(br, 1);

	for (int i = 0; i < n; i++)
		out[i] = 0;
	if (any) {
		if (oa3_br_get(br, 1))
			for (int i = 0; i < n; i++)
				out[i] = oa3_br_get(br, 1);
		else
			for (int i = 0; i < n; i++)
				out[i] = 1;
	}
	return any;
}

static int decode_gain_npoints(BitReader *br, A3pUnit *u, int ch, int n)
{
	A3pChannel *c = &u->ch[ch], *ref = &u->ch[0];
	int delta_bits, min_val;

	switch (oa3_br_get(br, 2)) {
	case 0:
		for (int i = 0; i < n; i++)
			c->gain[i].num_points = oa3_br_get(br, 3);
		break;
	case 1:
		for (int i = 0; i < n; i++)
			c->gain[i].num_points = vlc(br, &atrac3p_gain_huff[0]);
		break;
	case 2:
		if (ch) {
			for (int i = 0; i < n; i++)
				c->gain[i].num_points =
					(ref->gain[i].num_points + vlc(br, &atrac3p_gain_huff[1])) & 7;
		} else {
			c->gain[0].num_points = vlc(br, &atrac3p_gain_huff[0]);
			for (int i = 1; i < n; i++)
				c->gain[i].num_points =
					(c->gain[i - 1].num_points + vlc(br, &atrac3p_gain_huff[1])) & 7;
		}
		break;
	case 3:
		if (ch) {
			for (int i = 0; i < n; i++)
				c->gain[i].num_points = ref->gain[i].num_points;
		} else {
			delta_bits = oa3_br_get(br, 2);
			min_val = oa3_br_get(br, 3);
			for (int i = 0; i < n; i++) {
				c->gain[i].num_points = min_val + oa3_br_get(br, delta_bits);
				FAIL(c->gain[i].num_points > 7);
			}
		}
		break;
	}
	return 0;
}

static void gain_lev_copy(A3pGain *dst, const A3pGain *ref)
{
	for (int i = 0; i < dst->num_points; i++)
		dst->lev[i] = i >= ref->num_points ? 7 : ref->lev[i];
}

static void gain_lev_delta(BitReader *br, A3pGain *dst)
{
	if (dst->num_points > 0)
		dst->lev[0] = vlc(br, &atrac3p_gain_huff[2]);
	for (int i = 1; i < dst->num_points; i++)
		dst->lev[i] = (dst->lev[i - 1] + vlc(br, &atrac3p_gain_huff[3])) & 0xF;
}

static int decode_gain_levels(BitReader *br, A3pUnit *u, int ch, int n)
{
	A3pChannel *c = &u->ch[ch], *ref = &u->ch[0];
	int delta_bits, min_val, pred;

	switch (oa3_br_get(br, 2)) {
	case 0:
		for (int sb = 0; sb < n; sb++)
			for (int i = 0; i < c->gain[sb].num_points; i++)
				c->gain[sb].lev[i] = oa3_br_get(br, 4);
		break;
	case 1:
		if (ch) {
			for (int sb = 0; sb < n; sb++)
				for (int i = 0; i < c->gain[sb].num_points; i++) {
					pred = i >= ref->gain[sb].num_points ? 7 : ref->gain[sb].lev[i];
					c->gain[sb].lev[i] = (pred + vlc(br, &atrac3p_gain_huff[5])) & 0xF;
				}
		} else
			for (int sb = 0; sb < n; sb++)
				gain_lev_delta(br, &c->gain[sb]);
		break;
	case 2:
		if (ch) {
			for (int sb = 0; sb < n; sb++)
				if (c->gain[sb].num_points > 0) {
					if (oa3_br_get(br, 1))
						gain_lev_delta(br, &c->gain[sb]);
					else
						gain_lev_copy(&c->gain[sb], &ref->gain[sb]);
				}
		} else {
			if (c->gain[0].num_points > 0)
				gain_lev_delta(br, &c->gain[0]);
			for (int sb = 1; sb < n; sb++)
				for (int i = 0; i < c->gain[sb].num_points; i++) {
					pred = i >= c->gain[sb - 1].num_points ? 7 : c->gain[sb - 1].lev[i];
					c->gain[sb].lev[i] = (pred + vlc(br, &atrac3p_gain_huff[4])) & 0xF;
				}
		}
		break;
	case 3:
		if (ch) {
			for (int sb = 0; sb < n; sb++)
				gain_lev_copy(&c->gain[sb], &ref->gain[sb]);
		} else {
			delta_bits = oa3_br_get(br, 2);
			min_val = oa3_br_get(br, 4);
			for (int sb = 0; sb < n; sb++)
				for (int i = 0; i < c->gain[sb].num_points; i++) {
					c->gain[sb].lev[i] = min_val + oa3_br_get(br, delta_bits);
					FAIL(c->gain[sb].lev[i] > 15);
				}
		}
		break;
	}
	return 0;
}

static void gain_loc_direct(BitReader *br, A3pGain *dst, int pos)
{
	if (!pos || dst->loc[pos - 1] < 15)
		dst->loc[pos] = oa3_br_get(br, 5);
	else if (dst->loc[pos - 1] >= 30)
		dst->loc[pos] = 31;
	else
		dst->loc[pos] = dst->loc[pos - 1] + oa3_br_get(br, log2i(30 - dst->loc[pos - 1]) + 1) + 1;
}

static void gain_loc_delta(BitReader *br, A3pGain *dst)
{
	if (dst->num_points > 0) {
		dst->loc[0] = oa3_br_get(br, 5);
		for (int i = 1; i < dst->num_points; i++) {
			const Huff *h = dst->lev[i] <= dst->lev[i - 1] ? &atrac3p_gain_huff[7]
			                                               : &atrac3p_gain_huff[9];
			dst->loc[i] = dst->loc[i - 1] + vlc(br, h);
		}
	}
}

static int decode_gain_locations(BitReader *br, A3pUnit *u, int ch, int n)
{
	A3pChannel *c = &u->ch[ch], *ref = &u->ch[0];
	int delta_bits, min_val, pred, more;

	switch (oa3_br_get(br, 2)) {
	case 0:
		for (int sb = 0; sb < n; sb++)
			for (int i = 0; i < c->gain[sb].num_points; i++)
				gain_loc_direct(br, &c->gain[sb], i);
		break;
	case 1:
		if (ch) {
			for (int sb = 0; sb < n; sb++) {
				A3pGain *dst = &c->gain[sb], *r = &ref->gain[sb];

				if (dst->num_points <= 0)
					continue;
				pred = r->num_points > 0 ? r->loc[0] : 0;
				dst->loc[0] = (pred + vlc(br, &atrac3p_gain_huff[10])) & 0x1F;
				for (int i = 1; i < dst->num_points; i++) {
					more = i >= r->num_points;
					if (dst->lev[i] > dst->lev[i - 1]) {
						if (more)
							dst->loc[i] = dst->loc[i - 1] + vlc(br, &atrac3p_gain_huff[9]);
						else if (oa3_br_get(br, 1))
							gain_loc_direct(br, dst, i);
						else
							dst->loc[i] = r->loc[i];
					} else {
						int d = vlc(br, more ? &atrac3p_gain_huff[7] : &atrac3p_gain_huff[10]);
						dst->loc[i] = more ? dst->loc[i - 1] + d : (r->loc[i] + d) & 0x1F;
					}
				}
			}
		} else
			for (int sb = 0; sb < n; sb++)
				gain_loc_delta(br, &c->gain[sb]);
		break;
	case 2:
		if (ch) {
			for (int sb = 0; sb < n; sb++) {
				A3pGain *dst = &c->gain[sb], *r = &ref->gain[sb];

				if (dst->num_points <= 0)
					continue;
				if (dst->num_points > r->num_points || oa3_br_get(br, 1))
					gain_loc_delta(br, dst);
				else
					for (int i = 0; i < dst->num_points; i++)
						dst->loc[i] = r->loc[i];
			}
		} else {
			for (int i = 0; i < c->gain[0].num_points; i++)
				gain_loc_direct(br, &c->gain[0], i);
			for (int sb = 1; sb < n; sb++) {
				A3pGain *dst = &c->gain[sb], *prev = &c->gain[sb - 1];

				if (dst->num_points <= 0)
					continue;
				pred = prev->num_points > 0 ? prev->loc[0] : 0;
				dst->loc[0] = (pred + vlc(br, &atrac3p_gain_huff[6])) & 0x1F;
				for (int i = 1; i < dst->num_points; i++) {
					int d;

					more = i >= prev->num_points;
					d = vlc(br, &atrac3p_gain_huff[(dst->lev[i] > dst->lev[i - 1]) * 2 + more + 6]);
					dst->loc[i] = more ? dst->loc[i - 1] + d : (prev->loc[i] + d) & 0x1F;
				}
			}
		}
		break;
	case 3:
		if (ch) {
			for (int sb = 0; sb < n; sb++)
				for (int i = 0; i < c->gain[sb].num_points; i++) {
					if (i >= ref->gain[sb].num_points)
						gain_loc_direct(br, &c->gain[sb], i);
					else
						c->gain[sb].loc[i] = ref->gain[sb].loc[i];
				}
		} else {
			delta_bits = oa3_br_get(br, 2) + 1;
			min_val = oa3_br_get(br, 5);
			for (int sb = 0; sb < n; sb++)
				for (int i = 0; i < c->gain[sb].num_points; i++)
					c->gain[sb].loc[i] = min_val + i + oa3_br_get(br, delta_bits);
		}
		break;
	}

	for (int sb = 0; sb < n; sb++)
		for (int i = 0; i < c->gain[sb].num_points; i++)
			FAIL(c->gain[sb].loc[i] < 0 || c->gain[sb].loc[i] > 31 ||
			     (i && c->gain[sb].loc[i] <= c->gain[sb].loc[i - 1]));
	return 0;
}

static int decode_gain(BitReader *br, A3pUnit *u, int nch)
{
	for (int ch = 0; ch < nch; ch++) {
		A3pChannel *c = &u->ch[ch];

		memset(c->gain, 0, sizeof(c->gain));
		c->gain_present = oa3_br_get(br, 1);
		c->gain_coded = c->num_gain_subbands = 0;
		if (!c->gain_present)
			continue;
		c->gain_coded = oa3_br_get(br, 4) + 1;
		c->num_gain_subbands = oa3_br_get(br, 1) ? (int)oa3_br_get(br, 4) + 1 : c->gain_coded;
		FAIL(decode_gain_npoints(br, u, ch, c->gain_coded) ||
		     decode_gain_levels(br, u, ch, c->gain_coded) ||
		     decode_gain_locations(br, u, ch, c->gain_coded));
		for (int sb = c->gain_coded; sb < c->num_gain_subbands; sb++)
			c->gain[sb] = c->gain[sb - 1];
	}
	return 0;
}

static void decode_tones_envelope(BitReader *br, A3pUnit *u, int ch, const int *has)
{
	A3pTones *dst = u->ch[ch].tones, *ref = u->ch[0].tones;

	if (!ch || !oa3_br_get(br, 1)) {
		for (int sb = 0; sb < u->num_tone_bands; sb++) {
			if (!has[sb])
				continue;
			dst[sb].env.has_start = oa3_br_get(br, 1);
			dst[sb].env.start_pos = dst[sb].env.has_start ? (int)oa3_br_get(br, 5) : -1;
			dst[sb].env.has_stop = oa3_br_get(br, 1);
			dst[sb].env.stop_pos = dst[sb].env.has_stop ? (int)oa3_br_get(br, 5) : 32;
		}
	} else
		for (int sb = 0; sb < u->num_tone_bands; sb++)
			if (has[sb])
				dst[sb].env = ref[sb].env;
}

static int decode_tones_numwavs(BitReader *br, A3pUnit *u, int ch, const int *has)
{
	A3pTones *dst = u->ch[ch].tones, *ref = u->ch[0].tones;

	switch (oa3_br_get(br, ch + 1)) {
	case 0:
		for (int sb = 0; sb < u->num_tone_bands; sb++)
			if (has[sb])
				dst[sb].num_wavs = oa3_br_get(br, 4);
		break;
	case 1:
		for (int sb = 0; sb < u->num_tone_bands; sb++)
			if (has[sb])
				dst[sb].num_wavs = vlc(br, &atrac3p_tone_huff[1]);
		break;
	case 2:
		for (int sb = 0; sb < u->num_tone_bands; sb++)
			if (has[sb])
				dst[sb].num_wavs = (ref[sb].num_wavs +
				                    sign_extend(vlc(br, &atrac3p_tone_huff[2]), 3)) & 0xF;
		break;
	case 3:
		for (int sb = 0; sb < u->num_tone_bands; sb++)
			if (has[sb])
				dst[sb].num_wavs = ref[sb].num_wavs;
		break;
	}
	for (int sb = 0; sb < u->num_tone_bands; sb++)
		if (has[sb]) {
			FAIL(u->tones_index + dst[sb].num_wavs > 48);
			dst[sb].start_index = u->tones_index;
			u->tones_index += dst[sb].num_wavs;
		}
	return 0;
}

static void decode_tones_frequency(BitReader *br, A3pUnit *u, int ch, const int *has)
{
	A3pTones *dst = u->ch[ch].tones, *ref = u->ch[0].tones;

	if (!ch || !oa3_br_get(br, 1)) {
		for (int sb = 0; sb < u->num_tone_bands; sb++) {
			A3pWave *w = &u->waves[dst[sb].start_index];
			int n = dst[sb].num_wavs;

			if (!has[sb] || !n)
				continue;
			if (n > 1 && oa3_br_get(br, 1)) {   /* descending order */
				w[n - 1].freq = oa3_br_get(br, 10);
				for (int i = n - 2; i >= 0; i--)
					w[i].freq = oa3_br_get(br, log2i(w[i + 1].freq) + 1);
			} else
				for (int i = 0; i < n; i++) {
					if (!i || w[i - 1].freq < 512)
						w[i].freq = oa3_br_get(br, 10);
					else {
						int bits = log2i(1023 - w[i - 1].freq) + 1;
						w[i].freq = oa3_br_get(br, bits) + 1024 - (1 << bits);
					}
				}
		}
	} else
		for (int sb = 0; sb < u->num_tone_bands; sb++) {
			A3pWave *iw = &u->waves[ref[sb].start_index];
			A3pWave *ow = &u->waves[dst[sb].start_index];

			if (!has[sb] || !dst[sb].num_wavs)
				continue;
			for (int i = 0; i < dst[sb].num_wavs; i++) {
				int d = sign_extend(vlc(br, &atrac3p_tone_huff[6]), 8);
				int pred = i < ref[sb].num_wavs ? iw[i].freq
				         : ref[sb].num_wavs ? iw[ref[sb].num_wavs - 1].freq : 0;
				ow[i].freq = (pred + d) & 0x3FF;
			}
		}
}

static void decode_tones_amplitude(BitReader *br, A3pUnit *u, int ch, const int *has)
{
	A3pTones *dst = u->ch[ch].tones, *ref = u->ch[0].tones;
	int refwaves[48] = { 0 };

	if (ch)
		for (int sb = 0; sb < u->num_tone_bands; sb++) {
			A3pWave *ws = &u->waves[dst[sb].start_index];
			A3pWave *wr = &u->waves[ref[sb].start_index];

			if (!has[sb] || !dst[sb].num_wavs)
				continue;
			for (int j = 0; j < dst[sb].num_wavs; j++) {
				int fi = 0, maxdiff = 1024;

				for (int i = 0; i < ref[sb].num_wavs; i++) {
					int d = ws[j].freq - wr[i].freq;
					d = d < 0 ? -d : d;
					if (d < maxdiff) {
						maxdiff = d;
						fi = i;
					}
				}
				refwaves[dst[sb].start_index + j] =
					maxdiff < 8 ? fi + ref[sb].start_index
					: j < ref[sb].num_wavs ? j + ref[sb].start_index : -1;
			}
		}

	switch (oa3_br_get(br, ch + 1)) {
	case 0:
		for (int sb = 0; sb < u->num_tone_bands; sb++) {
			if (!has[sb] || !dst[sb].num_wavs)
				continue;
			for (int i = 0; i < (u->amp_mode ? dst[sb].num_wavs : 1); i++)
				u->waves[dst[sb].start_index + i].amp_sf = oa3_br_get(br, 6);
		}
		break;
	case 1:
		for (int sb = 0; sb < u->num_tone_bands; sb++) {
			if (!has[sb] || !dst[sb].num_wavs)
				continue;
			if (u->amp_mode)
				for (int i = 0; i < dst[sb].num_wavs; i++)
					u->waves[dst[sb].start_index + i].amp_sf =
						vlc(br, &atrac3p_tone_huff[3]) + 20;
			else
				u->waves[dst[sb].start_index].amp_sf = vlc(br, &atrac3p_tone_huff[4]) + 24;
		}
		break;
	case 2:
		for (int sb = 0; sb < u->num_tone_bands; sb++) {
			if (!has[sb] || !dst[sb].num_wavs)
				continue;
			for (int i = 0; i < dst[sb].num_wavs; i++) {
				int r = refwaves[dst[sb].start_index + i];
				int d = sign_extend(vlc(br, &atrac3p_tone_huff[5]), 5);
				int pred = r >= 0 ? u->waves[r].amp_sf : 34;
				u->waves[dst[sb].start_index + i].amp_sf = (pred + d) & 0x3F;
			}
		}
		break;
	case 3:
		for (int sb = 0; sb < u->num_tone_bands; sb++) {
			if (!has[sb])
				continue;
			for (int i = 0; i < dst[sb].num_wavs; i++) {
				int r = refwaves[dst[sb].start_index + i];
				u->waves[dst[sb].start_index + i].amp_sf = r >= 0 ? u->waves[r].amp_sf : 32;
			}
		}
		break;
	}
}

static void decode_tones_phase(BitReader *br, A3pUnit *u, int ch, const int *has)
{
	A3pTones *dst = u->ch[ch].tones;

	for (int sb = 0; sb < u->num_tone_bands; sb++)
		if (has[sb])
			for (int i = 0; i < dst[sb].num_wavs; i++)
				u->waves[dst[sb].start_index + i].phase = oa3_br_get(br, 5);
}

static int decode_tones(BitReader *br, A3pUnit *u, int nch)
{
	int has[16];

	for (int ch = 0; ch < nch; ch++)
		memset(u->ch[ch].tones, 0, sizeof(u->ch[ch].tones));
	u->tones_present = oa3_br_get(br, 1);
	if (!u->tones_present)
		return 0;
	memset(u->waves, 0, sizeof(u->waves));
	u->amp_mode = oa3_br_get(br, 1);
	FAIL(!u->amp_mode);    /* mode 0 is unknown to FFmpeg too */
	u->num_tone_bands = vlc(br, &atrac3p_tone_huff[0]) + 1;
	if (nch == 2) {
		subband_flags(br, u->tone_sharing, u->num_tone_bands);
		subband_flags(br, u->tone_master, u->num_tone_bands);
		subband_flags(br, u->invert_phase, u->num_tone_bands);
	}
	u->tones_index = 0;
	for (int ch = 0; ch < nch; ch++) {
		for (int i = 0; i < u->num_tone_bands; i++)
			has[i] = !ch || !u->tone_sharing[i];
		decode_tones_envelope(br, u, ch, has);
		FAIL(decode_tones_numwavs(br, u, ch, has));
		decode_tones_frequency(br, u, ch, has);
		decode_tones_amplitude(br, u, ch, has);
		decode_tones_phase(br, u, ch, has);
	}
	return 0;
}

static int decode_unit(BitReader *br, A3pUnit *u, int nch)
{
	u->nq = oa3_br_get(br, 5) + 1;
	FAIL(u->nq > 28 && u->nq < 32);
	u->mute = oa3_br_get(br, 1);

	for (int ch = 0; ch < nch; ch++) {
		memset(u->ch[ch].wl, 0, sizeof(u->ch[ch].wl));
		FAIL(decode_wordlen(br, u, ch));
	}
	for (u->used_qu = u->nq; u->used_qu > 0; u->used_qu--)
		if (u->ch[0].wl[u->used_qu - 1] || (nch == 2 && u->ch[1].wl[u->used_qu - 1]))
			break;
	u->num_subbands = atrac3p_qu_to_subband[u->nq - 1] + 1;
	u->coded_subbands = u->used_qu ? atrac3p_qu_to_subband[u->used_qu - 1] + 1 : 0;

	for (int ch = 0; ch < nch; ch++) {
		memset(u->ch[ch].sf, 0, sizeof(u->ch[ch].sf));
		memset(u->ch[ch].ct, 0, sizeof(u->ch[ch].ct));
	}
	if (u->used_qu) {
		for (int ch = 0; ch < nch; ch++)
			FAIL(decode_sf(br, u, ch));
		u->use_full_table = oa3_br_get(br, 1);
		for (int ch = 0; ch < nch; ch++)
			FAIL(decode_code_tables(br, u, ch));
	}
	decode_spectrum(br, u, nch);
	if (nch == 2) {
		subband_flags(br, u->swap, u->coded_subbands);
		subband_flags(br, u->negate, u->coded_subbands);
	}
	for (int ch = 0; ch < nch; ch++)
		subband_flags(br, u->ch[ch].wnd_shape, u->num_subbands);
	FAIL(decode_gain(br, u, nch));
	FAIL(decode_tones(br, u, nch));
	u->noise_present = oa3_br_get(br, 1);
	if (u->noise_present) {
		u->noise_level = oa3_br_get(br, 4);
		u->noise_table = oa3_br_get(br, 4);
	}
	return br->overrun ? -1 : 0;
}

static void export(const A3pUnit *u, int nch, Params *ps)
{
	int v[2048];

	oa3_params_add(ps, &u->nq, 1, "nq");
	oa3_params_add(ps, &u->mute, 1, "mute");
	oa3_params_add(ps, &u->used_qu, 1, "used_qu");
	oa3_params_add(ps, &u->use_full_table, 1, "full_table");
	for (int ch = 0; ch < nch; ch++) {
		const A3pChannel *c = &u->ch[ch];
		int gn[16], glev[112], gloc[112], ng = 0;

		oa3_params_add(ps, &c->wl_mode, 1, "ch%d.wl_mode", ch);
		oa3_params_add(ps, c->wl, 32, "ch%d.wl", ch);
		oa3_params_add(ps, &c->sf_mode, 1, "ch%d.sf_mode", ch);
		oa3_params_add(ps, c->sf, u->used_qu, "ch%d.sf", ch);
		oa3_params_add(ps, &c->table_type, 1, "ch%d.table_type", ch);
		oa3_params_add(ps, &c->ct_mode, 1, "ch%d.ct_mode", ch);
		oa3_params_add(ps, c->ct, u->used_qu, "ch%d.ct", ch);
		for (int i = 0; i < 2048; i++)
			v[i] = c->spec[i];
		oa3_params_add(ps, v, 2048, "ch%d.spec", ch);
		oa3_params_add(ps, c->power_levs, 5, "ch%d.power", ch);
		oa3_params_add(ps, c->wnd_shape, 16, "ch%d.window", ch);
		for (int sb = 0; sb < 16; sb++) {
			gn[sb] = c->gain[sb].num_points;
			for (int i = 0; i < gn[sb]; i++, ng++) {
				glev[ng] = c->gain[sb].lev[i];
				gloc[ng] = c->gain[sb].loc[i];
			}
		}
		oa3_params_add(ps, &c->num_gain_subbands, 1, "ch%d.gain.subbands", ch);
		oa3_params_add(ps, gn, 16, "ch%d.gain.n", ch);
		oa3_params_add(ps, glev, ng, "ch%d.gain.lev", ch);
		oa3_params_add(ps, gloc, ng, "ch%d.gain.loc", ch);
		for (int sb = 0; sb < 16; sb++)
			v[sb] = u->tones_present && sb < u->num_tone_bands ? c->tones[sb].num_wavs : 0;
		oa3_params_add(ps, v, 16, "ch%d.tones.n", ch);
	}
	if (nch == 2) {
		oa3_params_add(ps, u->swap, 16, "swap");
		oa3_params_add(ps, u->negate, 16, "negate");
	}
	oa3_params_add(ps, &u->tones_present, 1, "tones");
	if (u->tones_present) {
		int fr[48], amp[48], ph[48];

		for (int i = 0; i < u->tones_index; i++) {
			fr[i] = u->waves[i].freq;
			amp[i] = u->waves[i].amp_sf;
			ph[i] = u->waves[i].phase;
		}
		oa3_params_add(ps, &u->num_tone_bands, 1, "tones.bands");
		oa3_params_add(ps, fr, u->tones_index, "tones.freq");
		oa3_params_add(ps, amp, u->tones_index, "tones.amp");
		oa3_params_add(ps, ph, u->tones_index, "tones.phase");
		if (nch == 2) {
			oa3_params_add(ps, u->tone_sharing, 16, "tones.sharing");
			oa3_params_add(ps, u->tone_master, 16, "tones.master");
			oa3_params_add(ps, u->invert_phase, 16, "tones.invert");
		}
	}
	oa3_params_add(ps, &u->noise_present, 1, "noise");
	if (u->noise_present) {
		oa3_params_add(ps, &u->noise_level, 1, "noise.level");
		oa3_params_add(ps, &u->noise_table, 1, "noise.table");
	}
}

int atrac3plus_parse_unit(BitReader *br, int nch, A3pUnit *u)
{
	atrac3p_init_tables();
	memset(u, 0, sizeof(*u));
	u->type = nch - 1;
	FAIL(decode_unit(br, u, nch));
	return br->overrun ? -1 : 0;
}

int atrac3plus_parse_frame(const uint8_t *frame, const At3Format *fmt, Params *ps)
{
	static A3pUnit u;
	BitReader br;
	int type;

	atrac3p_init_tables();
	oa3_params_clear(ps);
	oa3_br_init(&br, frame, fmt->frame_bytes);
	FAIL(oa3_br_get(&br, 1));
	type = oa3_br_get(&br, 2);
	FAIL(type != (fmt->channels == 2 ? A3P_UNIT_STEREO : A3P_UNIT_MONO));
	memset(&u, 0, sizeof(u));
	u.type = type;
	FAIL(decode_unit(&br, &u, type + 1));
	export(&u, type + 1, ps);
	FAIL(oa3_br_get(&br, 2) != A3P_UNIT_END);
	return br.overrun ? -1 : 0;
}
