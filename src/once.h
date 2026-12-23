/*
 * openat3 — the contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * Tables are built when first needed, by one thread; any other that needs
 * them meanwhile waits.
 */

#ifndef OPENAT3_ONCE_H
#define OPENAT3_ONCE_H

#include <stdatomic.h>

/* Runs build() the first time execution gets here in the process. Each use is
 * its own "here": give a table one init function, and call that. */
#define RUN_ONCE(build) \
	do { \
		static atomic_int state;   /* 0, 1 while building, 2 built */ \
		int zero = 0; \
		if (atomic_load_explicit(&state, memory_order_acquire) == 2) \
			break; \
		if (atomic_compare_exchange_strong(&state, &zero, 1)) { \
			build(); \
			atomic_store_explicit(&state, 2, memory_order_release); \
		} else \
			while (atomic_load_explicit(&state, memory_order_acquire) != 2) \
				; \
	} while (0)

#endif
