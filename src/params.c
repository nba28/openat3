/*
 * openat3 — the contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include <stdarg.h>
#include <string.h>

#include "params.h"

void oa3_params_clear(Params *ps)
{
	ps->n = ps->used = 0;
}

void oa3_params_add(Params *ps, const int *v, int n, const char *name, ...)
{
	Param *p;
	va_list ap;

	if (ps->n == PARAMS_MAX || ps->used + n > PARAMS_POOL)
		return;
	p = &ps->p[ps->n++];
	va_start(ap, name);
	vsnprintf(p->name, sizeof(p->name), name, ap);
	va_end(ap);
	p->n = n;
	p->off = ps->used;
	memcpy(ps->pool + ps->used, v, n * sizeof(int));
	ps->used += n;
}

void oa3_params_print(FILE *f, const Params *ps)
{
	for (int i = 0; i < ps->n; i++) {
		const Param *p = &ps->p[i];

		fprintf(f, "  %s:", p->name);
		for (int j = 0; j < p->n; j++)
			fprintf(f, " %d", ps->pool[p->off + j]);
		fputc('\n', f);
	}
}

static const Param *lookup(const Params *ps, const char *name)
{
	for (int i = 0; i < ps->n; i++)
		if (!strcmp(ps->p[i].name, name))
			return &ps->p[i];
	return NULL;
}

static Agree *slot(Agreement *ag, const char *name)
{
	for (int i = 0; i < ag->n; i++)
		if (!strcmp(ag->a[i].name, name))
			return &ag->a[i];
	if (ag->n == (int)(sizeof(ag->a) / sizeof(ag->a[0])))
		return NULL;
	memset(&ag->a[ag->n], 0, sizeof(Agree));
	strcpy(ag->a[ag->n].name, name);
	return &ag->a[ag->n++];
}

static void count(Agreement *ag, const Params *a, const Param *pa, const Params *b)
{
	const Param *pb = lookup(b, pa->name);
	Agree *s = slot(ag, pa->name);
	int n = pb && pb->n > pa->n ? pb->n : pa->n;

	if (!s)
		return;
	s->total += n;
	if (pb)
		for (int j = 0; j < pa->n && j < pb->n; j++)
			s->match += a->pool[pa->off + j] == b->pool[pb->off + j];
}

void oa3_agree_frame(Agreement *ag, const Params *a, const Params *b)
{
	for (int i = 0; i < a->n; i++)
		count(ag, a, &a->p[i], b);
	for (int i = 0; i < b->n; i++)
		if (!lookup(a, b->p[i].name))
			count(ag, b, &b->p[i], a);
}
