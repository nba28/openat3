/*
 * openat3 — the contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * The .oma (OpenMG audio) container, unencrypted, as network Walkmans that
 * take files without DRM play it.
 */

#ifndef OPENAT3_OMA_H
#define OPENAT3_OMA_H

#include <stdint.h>
#include <stdio.h>

#include "riff.h"

typedef struct {
	const char *title, *artist, *album, *genre;   /* UTF-8; NULL is empty */
	long track;                                    /* 0: none */
} OmaTags;

/* Whether a format can go in .oma: ATRAC3 only in stereo. */
int oma_format_ok(const At3Format *fmt);

/* Whether every tag is valid UTF-8. */
int oma_tags_ok(const OmaTags *tags);

/* Writes everything before the frames: the "ea3" tag block, then the 96-byte
 * EA3 header. samples gives the tags' length. Returns 0, or -1 on a write
 * error, a format .oma can't hold or a tag that isn't valid UTF-8. */
int oma_write_header(FILE *f, const At3Format *fmt, uint32_t samples, const OmaTags *tags);

#endif
