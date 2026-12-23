/*
 * openat3 — the contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * Every chunk's size is checked against the file before it is read; chunks
 * not needed are skipped by their declared size, padded to even.
 */

/* fseeko, and files over 2 GB */
#define _POSIX_C_SOURCE 200809L
#define _FILE_OFFSET_BITS 64

#include <limits.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "riff.h"

#define MAX_CHUNKS 64

typedef struct {
	char id[5];
	uint8_t data[64];     /* its first bytes; 0 past the end */
	int64_t pos;          /* in the file */
	uint32_t size;
} Chunk;

static const uint8_t guid_tail[14] = {   /* KSDATAFORMAT_SUBTYPE_PCM/IEEE_FLOAT after the tag */
	0x00, 0x00, 0x00, 0x00, 0x10, 0x00, 0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71
};
static const uint8_t guid_atrac3plus[16] = {   /* as libavformat/riff.c names it */
	0xBF, 0xAA, 0x23, 0xE9, 0x58, 0xCB, 0x71, 0x44, 0xA1, 0x19, 0xFF, 0xFA, 0x01, 0xE4, 0xCE, 0x62
};

static uint32_t rd16(const uint8_t *p) { return p[0] | p[1] << 8; }
static uint32_t rd32(const uint8_t *p) { return rd16(p) | (uint32_t)rd16(p + 2) << 16; }

/* Opens a RIFF/WAVE file and lists its chunks. A data chunk cut short by the
 * end of the file is kept with what is there, *cut set to the bytes it lacks;
 * any other chunk past the end refuses the file. */
static const char *open_chunks(const char *path, FILE **file, Chunk *out, int *count, uint32_t *cut)
{
	uint8_t h[12];
	int64_t size, end, pos = 12;
	FILE *f = *file = fopen(path, "rb");

	*count = 0;
	*cut = 0;
	if (!f)
		return "cannot open file";
	if (fseeko(f, 0, SEEK_END) || (size = ftello(f)) < 0 || fseeko(f, 0, SEEK_SET))
		return "cannot seek file";
	if (size < 12)
		return "not a RIFF/WAVE file";
	if (fread(h, 1, 12, f) != 12)
		return "cannot read file";
	if (memcmp(h, "RIFF", 4) || memcmp(h + 8, "WAVE", 4))
		return "not a RIFF/WAVE file";
	end = (int64_t)rd32(h + 4) + 8;
	while (pos + 8 <= end && pos + 8 <= size) {
		Chunk *c = &out[*count];
		int64_t n;
		size_t head;

		if (*count == MAX_CHUNKS)
			return "too many chunks";
		if (fseeko(f, pos, SEEK_SET) || fread(h, 1, 8, f) != 8)
			return "cannot read file";
		n = rd32(h + 4);
		memset(c, 0, sizeof(*c));
		memcpy(c->id, h, 4);
		c->pos = pos + 8;
		c->size = (uint32_t)n;
		(*count)++;
		if (n > end - pos - 8 || n > size - pos - 8) {
			if (strcmp(c->id, "data") || n <= size - pos - 8)
				return "truncated file (chunk beyond the end)";
			c->size = (uint32_t)(size - pos - 8);
			*cut = (uint32_t)n - c->size;
			return NULL;
		}
		head = n < (int64_t)sizeof(c->data) ? (size_t)n : sizeof(c->data);
		if (fread(c->data, 1, head, f) != head)
			return "cannot read file";
		pos += 8 + n + (n & 1);
	}
	if (end > size)
		return "truncated file (RIFF size beyond the end)";
	return NULL;
}

static const Chunk *find(const Chunk *c, int count, const char *id, int *dup)
{
	const Chunk *found = NULL;

	*dup = 0;
	for (int i = 0; i < count; i++)
		if (!memcmp(c[i].id, id, 4)) {
			if (found)
				*dup = 1;
			found = &c[i];
		}
	return found;
}

const char *oa3_wav_open(const char *path, Wav *wav)
{
	Chunk c[MAX_CHUNKS];
	const Chunk *fmt, *data, *fact, *smpl = NULL;
	uint32_t cut;
	int count, dup1, dup2, dup3, tag, bits, align, is_float;
	const char *err;

	memset(wav, 0, sizeof(*wav));
	if ((err = open_chunks(path, &wav->f, c, &count, &cut)))
		goto out;
	fmt = find(c, count, "fmt ", &dup1);
	data = find(c, count, "data", &dup2);
	fact = find(c, count, "fact", &dup3);
	for (int i = 0; i < count; i++)
		if (!memcmp(c[i].id, "smpl", 4) && !wav->smpl_loops++)
			smpl = &c[i];
	err = "no fmt chunk";
	if (!fmt)
		goto out;
	err = "no data chunk";
	if (!data)
		goto out;
	err = "more than one fmt, data or fact chunk";
	if (dup1 || dup2 || dup3)
		goto out;
	/* PCM input ignores fact, but a broken one is still a broken file */
	err = "fact chunk under 4 bytes";
	if (fact && fact->size < 4)
		goto out;
	err = "fmt chunk under 16 bytes";
	if (fmt->size < 16)
		goto out;

	tag = rd16(fmt->data);
	wav->channels = rd16(fmt->data + 2);
	wav->rate = rd32(fmt->data + 4);
	align = rd16(fmt->data + 12);
	bits = rd16(fmt->data + 14);
	if (tag == 0xFFFE) {
		err = "WAVE_FORMAT_EXTENSIBLE fmt chunk under 40 bytes";
		if (fmt->size < 40 || rd16(fmt->data + 16) < 22)
			goto out;
		err = "unsupported WAVE_FORMAT_EXTENSIBLE subformat";
		if (memcmp(fmt->data + 26, guid_tail, 14))
			goto out;
		tag = rd16(fmt->data + 24);
		err = "valid bits a sample over the container size";
		if ((int)rd16(fmt->data + 18) > bits)
			goto out;
	}
	is_float = tag == 3;
	err = "not PCM or IEEE float";
	if (tag != 1 && tag != 3)
		goto out;
	err = "unsupported sample size (8, 16, 24 or 32-bit integer, 32 or 64-bit float)";
	if (is_float ? bits != 32 && bits != 64 : bits != 8 && bits != 16 && bits != 24 && bits != 32)
		goto out;
	err = "no channels";
	if (wav->channels < 1)
		goto out;
	err = "block align does not match channels and sample size";
	if (align != wav->channels * bits / 8)
		goto out;

	if (smpl) {
		err = "smpl chunk under 36 bytes";
		if (smpl->size < 36)
			goto out;
		if (rd32(smpl->data + 28)) {   /* loops: the first one's start and end */
			err = "smpl chunk shorter than its loop";
			if (smpl->size < 52)
				goto out;
			wav->loop = 1;
			wav->loop_start = rd32(smpl->data + 44);
			wav->loop_end = rd32(smpl->data + 48);
			err = "smpl loop ends before it starts";
			if (wav->loop_end < wav->loop_start)
				goto out;
		}
	}

	/* a part sample at the end is dropped */
	wav->frames = wav->left = data->size / align;
	wav->missing = ((int64_t)data->size + cut) / align - wav->frames;
	wav->bits = bits;
	wav->is_float = is_float;
	err = fseeko(wav->f, data->pos, SEEK_SET) ? "cannot seek file" : NULL;
out:
	if (err)
		oa3_wav_free(wav);
	return err;
}

static float convert(const uint8_t *p, int bits, int is_float)
{
	double v;

	if (is_float) {
		uint64_t u = bits == 32 ? rd32(p) : rd32(p) | (uint64_t)rd32(p + 4) << 32;

		if (bits == 32) {
			float x;
			uint32_t u32 = (uint32_t)u;

			memcpy(&x, &u32, 4);
			v = x;
		} else
			memcpy(&v, &u, 8);
		if (!isfinite(v))
			v = 0;
		v = v > 32767 / 32768.0 ? 32767 / 32768.0 : v < -1 ? -1 : v;
	} else if (bits == 8)
		v = (p[0] - 128) / 128.0;
	else if (bits == 16)
		v = (int16_t)rd16(p) / 32768.0;
	else if (bits == 24)
		v = (int32_t)((uint32_t)rd16(p) << 8 | (uint32_t)p[2] << 24) / 2147483648.0;
	else
		v = (int32_t)rd32(p) / 2147483648.0;
	return (float)v;
}

long oa3_wav_next(Wav *wav, float *out, long n)
{
	int bytes = wav->bits / 8;
	uint8_t buf[6144];   /* whole samples of every size */
	size_t values;

	if (n > wav->left)
		n = (long)wav->left;
	values = (size_t)n * wav->channels;
	while (values) {
		size_t now = sizeof(buf) / bytes;

		if (now > values)
			now = values;
		if (fread(buf, bytes, now, wav->f) != now)
			return -1;
		for (size_t i = 0; i < now; i++)
			*out++ = convert(buf + i * bytes, wav->bits, wav->is_float);
		values -= now;
	}
	wav->left -= n;
	return n;
}

const char *oa3_wav_read(const char *path, Wav *wav)
{
	const char *err = oa3_wav_open(path, wav);

	if (err)
		return err;
	if ((uint64_t)wav->frames > (SIZE_MAX / sizeof(float) - 1) / wav->channels || wav->frames > LONG_MAX ||
	    !(wav->samples = malloc(((size_t)wav->frames * wav->channels + 1) * sizeof(float))))
		err = "out of memory";
	else if (oa3_wav_next(wav, wav->samples, (long)wav->frames) != wav->frames)
		err = "cannot read file";
	if (err)
		oa3_wav_free(wav);
	return err;
}

void oa3_wav_free(Wav *wav)
{
	if (wav->f)
		fclose(wav->f);
	free(wav->samples);
	wav->f = NULL;
	wav->samples = NULL;
}

/* Bitrates and frame sizes, as existing files have them. */
static const At3Format formats[] = {
	/* ATRAC3plus, channels, kbps, frame bytes, joint stereo, frame samples, delay */
	{ 0, 2,  66,  192, 1, 1024, 1093 },
	{ 0, 2, 105,  304, 0, 1024, 1093 },
	{ 0, 2, 132,  384, 0, 1024, 1093 },
	{ 0, 1,  52,  152, 0, 1024, 1093 },
	{ 0, 1,  66,  192, 0, 1024, 1093 },
	{ 1, 2,  48,  280, 0, 2048, 2416 },
	{ 1, 2,  64,  376, 0, 2048, 2416 },
	{ 1, 2,  96,  560, 0, 2048, 2416 },
	{ 1, 2, 128,  744, 0, 2048, 2416 },
	{ 1, 2, 160,  936, 0, 2048, 2416 },
	{ 1, 2, 192, 1120, 0, 2048, 2416 },
	{ 1, 2, 256, 1488, 0, 2048, 2416 },
	{ 1, 2, 320, 1864, 0, 2048, 2416 },
	{ 1, 2, 352, 2048, 0, 2048, 2416 },
	{ 1, 1,  32,  192, 0, 2048, 2416 },
	{ 1, 1,  48,  280, 0, 2048, 2416 },
	{ 1, 1,  64,  376, 0, 2048, 2416 },
	{ 1, 1,  96,  560, 0, 2048, 2416 },
	{ 1, 1, 128,  744, 0, 2048, 2416 },
};
#define NFORMATS (int)(sizeof(formats) / sizeof(formats[0]))

const openat3_format *openat3_formats(int *count)
{
	if (count)
		*count = NFORMATS;
	return formats;
}

const openat3_format *openat3_find_format(int kbps, int channels)
{
	for (int i = 0; i < NFORMATS; i++)
		if (formats[i].kbps == kbps && formats[i].channels == channels)
			return &formats[i];
	return NULL;
}

int at3_format(int kbps, int channels, At3Format *fmt)
{
	const At3Format *f = openat3_find_format(kbps, channels);

	if (!f)
		return -1;
	*fmt = *f;
	return 0;
}

static void put16(uint8_t **p, uint32_t v) { *(*p)++ = v; *(*p)++ = v >> 8; }
static void put32(uint8_t **p, uint32_t v) { put16(p, v); put16(p, v >> 16); }
static void putid(uint8_t **p, const char *id) { memcpy(*p, id, 4); *p += 4; }

size_t at3_header(uint8_t *hdr, const At3Format *fmt, uint32_t samples,
                  uint32_t frames, uint32_t leadin, const At3Loop *loop)
{
	uint8_t *p = hdr;
	uint32_t data_size = frames * fmt->frame_bytes;
	int frame = fmt->frame_samples;
	int fmt_size = fmt->atrac3plus ? 52 : 32;
	int smpl_size = loop && loop->on ? 60 : 0;

	putid(&p, "RIFF");
	put32(&p, 4 + 8 + fmt_size + 16 + (smpl_size ? 8 + smpl_size : 0) + 8 + data_size);
	putid(&p, "WAVE");

	putid(&p, "fmt ");
	put32(&p, fmt_size);
	put16(&p, fmt->atrac3plus ? 0xFFFE : 0x0270);
	put16(&p, fmt->channels);
	put32(&p, 44100);
	put32(&p, (uint32_t)floor(fmt->frame_bytes * 44100.0 / frame + 0.5));
	put16(&p, fmt->frame_bytes);
	put16(&p, 0);                                 /* bits a sample */
	if (fmt->atrac3plus) {
		put16(&p, 34);                            /* cbSize */
		put16(&p, frame);                         /* samples a block */
		put32(&p, fmt->channels == 2 ? 3 : 1);    /* channel mask */
		memcpy(p, guid_atrac3plus, 16);
		p += 16;
		put16(&p, 1);                             /* version */
		/* frame header, big-endian: sample rate code 1 (44.1 kHz),
		 * channel layout (1 mono, 2 stereo), frame size / 8 - 1 */
		*p++ = 1 << 5 | fmt->channels << 2 | (fmt->frame_bytes / 8 - 1) >> 8;
		*p++ = (fmt->frame_bytes / 8 - 1) & 0xFF;
		memset(p, 0, 8);
		p += 8;
	} else {
		put16(&p, 14);                            /* cbSize */
		put16(&p, 1);
		put32(&p, frame * 2 * fmt->channels);     /* bytes of 16-bit PCM a frame */
		put16(&p, fmt->joint_stereo);             /* coding mode */
		put16(&p, fmt->joint_stereo);
		put16(&p, 1);                             /* frame factor */
		put16(&p, 0);
	}

	putid(&p, "fact");
	put32(&p, 8);
	put32(&p, samples);
	put32(&p, leadin);

	if (smpl_size) {
		putid(&p, "smpl");
		put32(&p, smpl_size);
		put32(&p, 0);                             /* manufacturer */
		put32(&p, 0);                             /* product */
		put32(&p, 22676);                         /* sample period, ns */
		put32(&p, 60);                            /* MIDI unity note */
		put32(&p, 0);                             /* pitch fraction */
		put32(&p, 0);                             /* SMPTE format */
		put32(&p, 0);                             /* SMPTE offset */
		put32(&p, 1);                             /* loops */
		put32(&p, 24);                            /* sampler data size, as existing files (none follows) */
		put32(&p, 0);                             /* cue point ID */
		put32(&p, 0);                             /* type: forward */
		put32(&p, leadin + loop->start);          /* in the decoded stream, less the */
		put32(&p, leadin + loop->end);            /* decoder's fixed offset */
		put32(&p, 0);                             /* fraction */
		put32(&p, 0);                             /* play count: infinite */
	}

	putid(&p, "data");
	put32(&p, data_size);
	return p - hdr;
}

const char *at3_read(const char *path, At3File *at3)
{
	Chunk c[MAX_CHUNKS];
	const Chunk *fmt, *data, *fact, *smpl;
	uint32_t cut;
	int count, dup[4], tag, known = 0;
	const char *err;
	FILE *f;

	memset(at3, 0, sizeof(*at3));
	if ((err = open_chunks(path, &f, c, &count, &cut)))
		goto out;
	fmt = find(c, count, "fmt ", &dup[0]);
	data = find(c, count, "data", &dup[1]);
	fact = find(c, count, "fact", &dup[2]);
	smpl = find(c, count, "smpl", &dup[3]);
	err = "no fmt or data chunk";
	if (!fmt || !data)
		goto out;
	err = "more than one fmt, data, fact or smpl chunk";
	if (dup[0] || dup[1] || dup[2] || dup[3])
		goto out;
	err = "fmt chunk under 18 bytes";
	if (fmt->size < 18)
		goto out;
	tag = rd16(fmt->data);
	at3->fmt.channels = rd16(fmt->data + 2);
	at3->fmt.frame_bytes = rd16(fmt->data + 12);
	if (tag == 0x0270) {
		err = "ATRAC3 fmt chunk under 32 bytes";
		if (fmt->size < 32)
			goto out;
		at3->fmt.joint_stereo = rd16(fmt->data + 24) != 0;
	} else if (tag == 0xFFFE) {
		err = "ATRAC3plus fmt chunk under 52 bytes";
		if (fmt->size < 52)
			goto out;
		err = "not ATRAC3plus";
		if (memcmp(fmt->data + 24, guid_atrac3plus, 16))
			goto out;
		at3->fmt.atrac3plus = 1;
	} else {
		err = "not ATRAC3 or ATRAC3plus";
		goto out;
	}
	/* only the rows of the formats table: the parsers rely on their frame sizes */
	for (int i = 0; i < NFORMATS; i++)
		if (formats[i].atrac3plus == at3->fmt.atrac3plus &&
		    formats[i].channels == at3->fmt.channels &&
		    formats[i].frame_bytes == at3->fmt.frame_bytes &&
		    formats[i].joint_stereo == at3->fmt.joint_stereo) {
			at3->fmt = formats[i];
			known = 1;
		}
	err = "unknown codec, channel count and block align";
	if (!known)
		goto out;
	if (fact && fact->size >= 8) {
		at3->samples = rd32(fact->data);
		at3->fact_delay = rd32(fact->data + 4);
	}
	if (smpl && smpl->size >= 52 && rd32(smpl->data + 28)) {
		at3->loop.on = 1;
		at3->loop.start = rd32(smpl->data + 44);
		at3->loop.end = rd32(smpl->data + 48);
	}
	at3->frames = data->size / at3->fmt.frame_bytes;
	err = "cannot read file";
	if (!(at3->data = malloc((size_t)data->size + 1)) || fseeko(f, data->pos, SEEK_SET) ||
	    fread(at3->data, 1, data->size, f) != data->size)
		goto out;
	err = NULL;
out:
	if (f)
		fclose(f);
	if (err)
		at3_free(at3);
	return err;
}

void at3_free(At3File *at3)
{
	free(at3->data);
	at3->data = NULL;
}
