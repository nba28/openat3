/*
 * openat3 — the contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * A frame's parameters as named integer lists: what the frame dumper prints
 * and what two encodings are compared by.
 */

#ifndef OPENAT3_PARAMS_H
#define OPENAT3_PARAMS_H

#include <stdio.h>

#define PARAMS_MAX 256
#define PARAMS_POOL 16384

typedef struct {
	char name[24];
	int n;
	int off;    /* into the pool */
} Param;

typedef struct {
	int n, used;
	Param p[PARAMS_MAX];
	int pool[PARAMS_POOL];
} Params;

void oa3_params_clear(Params *ps);
/* name is printf-style; the list is copied. */
void oa3_params_add(Params *ps, const int *v, int n, const char *name, ...);
void oa3_params_print(FILE *f, const Params *ps);

typedef struct {
	char name[24];
	long match, total;
} Agree;

typedef struct {
	int n;
	Agree a[512];
} Agreement;

/* Counts equal entries of same-named lists; a list missing on one side,
 * or a shorter one, counts as disagreeing. */
void oa3_agree_frame(Agreement *ag, const Params *a, const Params *b);

#endif
