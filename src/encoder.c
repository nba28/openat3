/*
 * openat3 — the contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * The library's interface (include/openat3.h): lead-in, flush and loops around
 * the two codecs, and the containers.
 */

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "atrac3.h"
#include "atrac3plus.h"
#include "atrac3plus_analysis.h"
#include "oma.h"
#include "openat3.h"
#include "riff.h"

/* What a looped input is followed by: its loop's first samples, at most this
 * many. A shorter loop is followed by silence. */
#define LOOP_FILL(fmt) ((fmt)->atrac3plus ? 18432 : 3072)
#define FINISH_FRAMES 12   /* more than openat3_finish ever writes */

/* The stream the codec takes: zeros zero samples, the input, tail more. */
typedef struct {
	int leadin;        /* as the .at3 header states it */
	int zeros;
	int skip;          /* the codec's first blocks, which give no frame */
	int loop_fills;    /* the tail is the loop's start, not silence */
	uint64_t tail, frames;
} Plan;

struct openat3_encoder {
	const At3Format *fmt;
	int loop, skip, fill, done;
	uint32_t loop_start, loop_end;
	uint64_t n;                /* input samples taken */
	float in[2][2048];         /* the block being filled, 16-bit range */
	float *loop_head;          /* the loop's first samples, interleaved */
	Atrac3Enc *atrac3;
	A3pAnalysis *analysis;
	A3pCoder *coder;
};

const char *openat3_version(void)
{
	return OPENAT3_VERSION;
}

const char *openat3_strerror(int err)
{
	switch (err) {
	case OPENAT3_OK: return "no error";
	case OPENAT3_ERR_ARG: return "bad argument, or a call after the end";
	case OPENAT3_ERR_FORMAT: return "no such bitrate for this channel count";
	case OPENAT3_ERR_MEMORY: return "out of memory";
	case OPENAT3_ERR_SPACE: return "output buffer too small";
	case OPENAT3_ERR_SHORT: return "input under 6144 samples";
	case OPENAT3_ERR_LONG: return "input too long for one file";
	case OPENAT3_ERR_LOOP: return "loop under 6144 samples or outside the input";
	case OPENAT3_ERR_CONTAINER: return "the container can't hold this format, loop or tags";
	case OPENAT3_ERR_TAG: return "a tag is not valid UTF-8, or is too long";
	case OPENAT3_ERR_INTERNAL: return "internal error";
	}
	return "unknown error";
}

/* The lead-in puts a loop's end at a frame's end. */
static void lead_in(Plan *p, const At3Format *fmt, int loop, uint32_t end)
{
	if (fmt->atrac3plus) {
		p->leadin = loop ? 4095 - (int)((ATRAC3P_DELAY + (uint64_t)end) % 2048) : 2048;
		p->zeros = p->leadin - 2048;
		p->skip = A3P_ANALYSIS_DELAY;
	} else {
		p->leadin = loop ? 2047 - (int)((ATRAC3_DELAY + (uint64_t)end) % 1024) : 1024;
		p->zeros = (p->leadin - ATRAC3_OFFSET) % 1024;
		p->skip = 1 + (p->leadin - ATRAC3_OFFSET < 1024);
	}
}

static int make_plan(Plan *p, const At3Format *fmt, int loop, uint32_t start, uint32_t end, uint64_t n)
{
	uint64_t total, blocks, last, more;

	if (n < OPENAT3_MIN_SAMPLES)
		return OPENAT3_ERR_SHORT;
	if (loop && end >= n)
		return OPENAT3_ERR_LOOP;
	if (n > UINT32_MAX)
		return OPENAT3_ERR_LONG;
	lead_in(p, fmt, loop, end);
	p->loop_fills = loop && end == n - 1 && (uint64_t)end - start + 1 > (uint64_t)LOOP_FILL(fmt);
	total = p->zeros + n;
	blocks = (total + fmt->frame_samples - 1) / fmt->frame_samples;
	last = total - (blocks - 1) * fmt->frame_samples;
	if (fmt->atrac3plus)
		more = p->loop_fills ? 8 : (14336 + 367 + last) / 2048 + 1;
	else
		more = p->loop_fills ? 2 : last >= 886 ? 3 : 2;
	p->tail = (blocks + more) * fmt->frame_samples - total;
	p->frames = blocks + more - p->skip;
	if (p->frames * fmt->frame_bytes > UINT32_MAX - 1024)   /* RIFF sizes are 32-bit */
		return OPENAT3_ERR_LONG;
	return 0;
}

static int check_loop(const openat3_options *opt)
{
	if (opt && opt->loop &&
	    (opt->loop_end < opt->loop_start || opt->loop_end - opt->loop_start < OPENAT3_MIN_SAMPLES - 1))
		return OPENAT3_ERR_LOOP;
	return 0;
}

static openat3_encoder *fail_open(openat3_encoder *e, int why, int *err)
{
	openat3_close(e);
	if (err)
		*err = why;
	return NULL;
}

openat3_encoder *openat3_open(int kbps, int channels, const openat3_options *opt, int *err)
{
	const At3Format *fmt = openat3_find_format(kbps, channels);
	openat3_encoder *e;
	A3pConfig cfg;
	Plan p;

	if (err)
		*err = OPENAT3_OK;
	if (!fmt)
		return fail_open(NULL, OPENAT3_ERR_FORMAT, err);
	if (check_loop(opt))
		return fail_open(NULL, OPENAT3_ERR_LOOP, err);
	if (!(e = calloc(1, sizeof(*e))))
		return fail_open(NULL, OPENAT3_ERR_MEMORY, err);
	e->fmt = fmt;
	if (opt && opt->loop) {
		e->loop = 1;
		e->loop_start = opt->loop_start;
		e->loop_end = opt->loop_end;
		if (!(e->loop_head = malloc((size_t)LOOP_FILL(fmt) * channels * sizeof(float))))
			return fail_open(e, OPENAT3_ERR_MEMORY, err);
	}
	lead_in(&p, fmt, e->loop, e->loop_end);
	e->fill = p.zeros;
	e->skip = p.skip;
	if (fmt->atrac3plus) {
		e->analysis = malloc(sizeof(*e->analysis));
		e->coder = atrac3plus_coder_new();
		if (!e->analysis || !e->coder)
			return fail_open(e, OPENAT3_ERR_MEMORY, err);
		if (atrac3plus_config(44100, channels, kbps, 0, &cfg))
			return fail_open(e, OPENAT3_ERR_INTERNAL, err);
		atrac3plus_analysis_init(e->analysis, &cfg, 0);
	} else if (!(e->atrac3 = atrac3_enc_new(fmt)))
		return fail_open(e, OPENAT3_ERR_MEMORY, err);
	return e;
}

void openat3_close(openat3_encoder *e)
{
	if (!e)
		return;
	free(e->loop_head);
	atrac3_enc_free(e->atrac3);
	free(e->analysis);
	atrac3plus_coder_free(e->coder);
	free(e);
}

/* Codes the full block; what the codec's delay gives goes nowhere. */
static int code_block(openat3_encoder *e, uint8_t **out)
{
	const float *in[2] = { e->in[0], e->in[1] };
	uint8_t nowhere[2048], *to = e->skip ? nowhere : *out;

	if (e->fmt->atrac3plus) {
		atrac3plus_analysis_frame(e->analysis, in);
		if (atrac3plus_code_frame(e->coder, &e->analysis->out, 1, to, e->fmt->frame_bytes))
			return OPENAT3_ERR_INTERNAL;
	} else
		atrac3_enc_block(e->atrac3, in, to);
	if (e->skip)
		e->skip--;
	else
		*out += e->fmt->frame_bytes;
	e->fill = 0;
	return 0;
}

/* Frames that taking n more samples would give. */
static uint64_t ready(const openat3_encoder *e, uint64_t n)
{
	uint64_t blocks = (e->fill + n) / e->fmt->frame_samples;

	return blocks > (uint64_t)e->skip ? blocks - e->skip : 0;
}

size_t openat3_out_size(const openat3_encoder *e, size_t n)
{
	return (n / e->fmt->frame_samples + 1 + FINISH_FRAMES) * e->fmt->frame_bytes;
}

/* A float sample as the 16-bit range the codecs take. */
static float from_float(float v)
{
	if (!isfinite(v))
		return 0;
	return 32768 * (v > 1 ? 1 : v < -1 ? -1 : v);
}

/* n samples from s, f or (neither) silence. fresh: input, not the tail. */
static int take(openat3_encoder *e, const int16_t *s, const float *f, uint64_t n, int fresh, uint8_t **out)
{
	int nch = e->fmt->channels, err;

	for (uint64_t i = 0; i < n; i++) {
		for (int ch = 0; ch < nch; ch++) {
			float v = s ? s[i * nch + ch] : !f ? 0 : fresh ? from_float(f[i * nch + ch]) : f[i * nch + ch];

			e->in[ch][e->fill] = v;
			if (fresh && e->loop && e->n + i >= e->loop_start &&
			    e->n + i - e->loop_start < (uint64_t)LOOP_FILL(e->fmt))
				e->loop_head[(e->n + i - e->loop_start) * nch + ch] = v;
		}
		if (++e->fill == e->fmt->frame_samples && (err = code_block(e, out)))
			return err;
	}
	if (fresh)
		e->n += n;
	return 0;
}

static long encode(openat3_encoder *e, const int16_t *s, const float *f, size_t n, uint8_t *out, size_t out_size)
{
	uint8_t *p = out;
	uint64_t frames;
	int err;

	if (!e || e->done || (n && !s && !f))
		return OPENAT3_ERR_ARG;
	if (n > UINT32_MAX || e->n + n > UINT32_MAX)
		return OPENAT3_ERR_LONG;
	frames = ready(e, n);
	if (frames * e->fmt->frame_bytes > out_size)
		return OPENAT3_ERR_SPACE;
	if (frames && !out)
		return OPENAT3_ERR_ARG;
	if ((err = take(e, s, f, n, 1, &p))) {
		e->done = 1;
		return err;
	}
	return (long)frames;
}

long openat3_encode_s16(openat3_encoder *e, const int16_t *pcm, size_t n, uint8_t *out, size_t out_size)
{
	return encode(e, pcm, NULL, n, out, out_size);
}

long openat3_encode_f32(openat3_encoder *e, const float *pcm, size_t n, uint8_t *out, size_t out_size)
{
	return encode(e, NULL, pcm, n, out, out_size);
}

long openat3_finish(openat3_encoder *e, uint8_t *out, size_t out_size)
{
	uint8_t *p = out;
	uint64_t frames;
	Plan plan;
	int err;

	if (!e || e->done || !out)
		return OPENAT3_ERR_ARG;
	if ((err = make_plan(&plan, e->fmt, e->loop, e->loop_start, e->loop_end, e->n)))
		return err;
	frames = ready(e, plan.tail);
	if (frames * e->fmt->frame_bytes > out_size)
		return OPENAT3_ERR_SPACE;
	e->done = 1;
	if ((err = take(e, NULL, plan.loop_fills ? e->loop_head : NULL, plan.tail, 0, &p)))
		return err;
	return (long)frames;
}

int openat3_header(openat3_container container, int kbps, int channels, const openat3_options *opt,
                   uint64_t samples, uint8_t **out, size_t *out_size)
{
	static const openat3_options none;
	const At3Format *fmt = openat3_find_format(kbps, channels);
	OmaTags tags;
	Plan p;
	int err;

	if (!out || !out_size)
		return OPENAT3_ERR_ARG;
	*out = NULL;
	*out_size = 0;
	if (!opt)
		opt = &none;
	if (!fmt)
		return OPENAT3_ERR_FORMAT;
	if (opt->track < 0 || (container != OPENAT3_RAW && container != OPENAT3_AT3 && container != OPENAT3_OMA))
		return OPENAT3_ERR_ARG;
	tags = (OmaTags){ opt->title, opt->artist, opt->album, opt->genre, opt->track };
	if (container == OPENAT3_OMA ? opt->loop || !oma_format_ok(fmt)
	                             : tags.title || tags.artist || tags.album || tags.genre || tags.track)
		return OPENAT3_ERR_CONTAINER;
	if ((err = check_loop(opt)) ||
	    (err = make_plan(&p, fmt, opt->loop, opt->loop_start, opt->loop_end, samples)))
		return err;
	if (container == OPENAT3_OMA) {
		if (!oma_tags_ok(&tags))
			return OPENAT3_ERR_TAG;
		if (!(*out = oma_header(fmt, (uint32_t)samples, &tags, out_size)))
			return OPENAT3_ERR_MEMORY;
	} else {
		At3Loop loop = { opt->loop, opt->loop_start, opt->loop_end };

		if (!(*out = malloc(AT3_HEADER_MAX)))
			return OPENAT3_ERR_MEMORY;
		if (container == OPENAT3_AT3)
			*out_size = at3_header(*out, fmt, (uint32_t)samples, (uint32_t)p.frames, (uint32_t)p.leadin, &loop);
	}
	return 0;
}

static int encode_buffer(openat3_container container, int kbps, int channels, const openat3_options *opt,
                         const int16_t *s, const float *f, size_t n, uint8_t **out, size_t *out_size)
{
	openat3_encoder *e;
	uint8_t *p;
	size_t header, room;
	long a, b;
	int err;

	if (out)
		*out = NULL;
	if (!s && !f)
		return OPENAT3_ERR_ARG;
	if ((err = openat3_header(container, kbps, channels, opt, n, out, out_size)))
		return err;
	header = *out_size;
	*out_size = 0;
	e = openat3_open(kbps, channels, opt, &err);
	if (e) {
		room = openat3_out_size(e, n);
		err = OPENAT3_ERR_MEMORY;
		if ((p = realloc(*out, header + room))) {
			*out = p;
			a = b = encode(e, s, f, n, p + header, room);
			if (a >= 0) {
				size_t used = (size_t)a * e->fmt->frame_bytes;

				b = openat3_finish(e, p + header + used, room - used);
			}
			err = b < 0 ? (int)b : 0;
			if (!err)
				*out_size = header + (size_t)(a + b) * e->fmt->frame_bytes;
		}
		openat3_close(e);
	}
	if (err) {
		free(*out);
		*out = NULL;
	}
	return err;
}

int openat3_encode_buffer_s16(openat3_container container, int kbps, int channels, const openat3_options *opt,
                              const int16_t *pcm, size_t n, uint8_t **out, size_t *out_size)
{
	return encode_buffer(container, kbps, channels, opt, pcm, NULL, n, out, out_size);
}

int openat3_encode_buffer_f32(openat3_container container, int kbps, int channels, const openat3_options *opt,
                              const float *pcm, size_t n, uint8_t **out, size_t *out_size)
{
	return encode_buffer(container, kbps, channels, opt, NULL, pcm, n, out, out_size);
}

void openat3_free(void *p)
{
	free(p);
}
