/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * OpenRTX: included first in every mbelib-neo and PFFFT source on the C62
 * (platform/targets/c62/CMakeLists.txt). Their allocations, the FFT plans
 * made once on first use (about 8 kB), come from a pool of their own in
 * PSRAM (openrtx_alloc.c), not from the small heap in RAM; and their large
 * state is in PSRAM too. The pool needs nothing done at boot: the HAL's
 * private PSRAM heap (csk_malloc) did, and with it the radio did not start.
 */

#ifndef MBELIB_NEO_OPENRTX_ALLOC_H
#define MBELIB_NEO_OPENRTX_ALLOC_H

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

void *mbe_openrtx_malloc(size_t n);
void *mbe_openrtx_calloc(size_t n, size_t size);
void *mbe_openrtx_realloc(void *p, size_t n);
void mbe_openrtx_free(void *p);

#define malloc(n) mbe_openrtx_malloc(n)
#define calloc(n, s) mbe_openrtx_calloc(n, s)
#define realloc(p, n) mbe_openrtx_realloc(p, n)
#define free(p) mbe_openrtx_free(p)

/* Zephyr builds with _ANSI_SOURCE, which hides these from math.h */
#include <math.h>
#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif
#ifndef M_SQRT2
#define M_SQRT2 1.41421356237309504880
#endif

/* Large state: in PSRAM, not initialised at boot; mbe_openrtxReset() before
 * decoding (src/ambe/ambe3600x2450.c) */
#define MBE_OPENRTX_LARGE __attribute__((section(".psram_section")))

#endif /* MBELIB_NEO_OPENRTX_ALLOC_H */
