/*
 * openat3 — the contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * .oma: an ID3v2.3 tag block under the magic "ea3" (text in UTF-16BE,
 * encoding byte 2, as existing .oma files have it), then the EA3 header:
 * "EA3", version 1, its size (96), the encryption field (0xFFFF: none), and
 * at byte 32 the codec ID and its 24-bit parameters, big-endian. Frames
 * follow as in .at3. The header follows FFmpeg's OMA muxer.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "oma.h"

typedef struct {
	uint8_t *p;
	size_t n, cap;
	int bad;
} Buf;

static void add(Buf *b, const void *s, size_t n)
{
	if (b->bad)
		return;
	if (b->n + n > b->cap) {
		size_t cap = 2 * (b->n + n);
		uint8_t *p = realloc(b->p, cap);

		if (!p) {
			b->bad = 1;
			return;
		}
		b->p = p;
		b->cap = cap;
	}
	memcpy(b->p + b->n, s, n);
	b->n += n;
}

static void add16(Buf *b, unsigned u)
{
	uint8_t c[2] = { (uint8_t)(u >> 8), (uint8_t)u };

	add(b, c, 2);
}

/* UTF-8 to UTF-16BE; anything but valid UTF-8 marks the buffer bad. */
static void add_utf16(Buf *b, const char *str)
{
	const uint8_t *s = (const uint8_t *)str;

	while (*s && !b->bad) {
		unsigned c = *s++, n = c < 0x80 ? 0 : c >= 0xC2 && c < 0xE0 ? 1 : c >= 0xE0 && c < 0xF0 ? 2 :
		                       c >= 0xF0 && c < 0xF5 ? 3 : 4;
		unsigned min = n == 2 ? 0x800 : 0x10000;

		if (n == 4) {
			b->bad = 1;
			return;
		}
		c &= 0x7F >> n;
		for (unsigned i = 0; i < n; i++, s++) {
			if ((*s & 0xC0) != 0x80) {
				b->bad = 1;
				return;
			}
			c = c << 6 | (*s & 0x3F);
		}
		if ((n >= 2 && c < min) || (c >= 0xD800 && c < 0xE000) || c > 0x10FFFF) {
			b->bad = 1;
			return;
		}
		if (c >= 0x10000) {
			c -= 0x10000;
			add16(b, 0xD800 | c >> 10);
			add16(b, 0xDC00 | (c & 0x3FF));
		} else
			add16(b, c);
	}
}

/* A text frame, or with desc a TXXX frame: encoding 2, desc, 0x0000, text. */
static void frame(Buf *b, const char *id, const char *desc, const char *text)
{
	size_t at = b->n, n;

	add(b, id, 4);
	add(b, "\0\0\0\0\0\0\2", 7);   /* size, flags, encoding */
	if (desc) {
		add_utf16(b, desc);
		add16(b, 0);
	}
	add_utf16(b, text ? text : "");
	if (b->bad)
		return;
	n = b->n - at - 10;
	b->p[at + 4] = (uint8_t)(n >> 24);
	b->p[at + 5] = (uint8_t)(n >> 16);
	b->p[at + 6] = (uint8_t)(n >> 8);
	b->p[at + 7] = (uint8_t)n;
}

int oma_format_ok(const At3Format *fmt)
{
	return fmt->atrac3plus || fmt->channels == 2;
}

int oma_tags_ok(const OmaTags *tags)
{
	Buf b = { NULL, 0, 0, 0 };
	const char *t[4] = { tags->title, tags->artist, tags->album, tags->genre };

	for (int i = 0; i < 4; i++)
		if (t[i])
			add_utf16(&b, t[i]);
	free(b.p);
	return !b.bad;
}

uint8_t *oma_header(const At3Format *fmt, uint32_t samples, const OmaTags *tags, size_t *out_size)
{
	static const OmaTags none;
	Buf b = { NULL, 0, 0, 0 };
	char num[24];
	uint8_t ea3[96] = { 'E', 'A', '3', 1, 0, 96, 0xFF, 0xFF };
	uint32_t params, size;

	if (!oma_format_ok(fmt))
		return NULL;
	if (!tags)
		tags = &none;

	add(&b, "ea3\3\0\0\0\0\0\0", 10);   /* version 3.0, flags, size */
	frame(&b, "TIT2", NULL, tags->title);
	frame(&b, "TPE1", NULL, tags->artist);
	frame(&b, "TALB", NULL, tags->album);
	frame(&b, "TCON", NULL, tags->genre);
	/* Sony's own fields: sort artist, track, sort album, sort title */
	frame(&b, "TXXX", "OMG_TPE1S", tags->artist);
	snprintf(num, sizeof(num), "%ld", tags->track > 0 ? tags->track : 0);
	frame(&b, "TXXX", "OMG_TRACK", num);
	frame(&b, "TXXX", "OMG_ALBMS", tags->album);
	frame(&b, "TXXX", "OMG_TIT2S", tags->title);
	snprintf(num, sizeof(num), "%lu", (unsigned long)((uint64_t)samples * 1000 / 44100));
	frame(&b, "TLEN", NULL, num);
	while (!b.bad && b.n % 16)   /* the block padded to 16 bytes, as existing files */
		add(&b, "", 1);
	size = (uint32_t)(b.n - 10);
	if (b.bad || size >= 1u << 28) {   /* the size field is 28 bits */
		free(b.p);
		return NULL;
	}
	for (int i = 0; i < 4; i++)   /* synchsafe: 7 bits a byte */
		b.p[6 + i] = (size >> (21 - 7 * i)) & 0x7F;

	if (fmt->atrac3plus)   /* sample rate code 1: 44.1 kHz */
		params = 1u << 24 | 1u << 13 | (uint32_t)fmt->channels << 10 | (uint32_t)(fmt->frame_bytes / 8 - 1);
	else
		params = 0u << 24 | (uint32_t)fmt->joint_stereo << 17 | 1u << 13 | (uint32_t)(fmt->frame_bytes / 8);
	for (int i = 0; i < 4; i++)
		ea3[32 + i] = (uint8_t)(params >> (24 - 8 * i));

	add(&b, ea3, sizeof(ea3));
	if (b.bad) {
		free(b.p);
		return NULL;
	}
	*out_size = b.n;
	return b.p;
}
