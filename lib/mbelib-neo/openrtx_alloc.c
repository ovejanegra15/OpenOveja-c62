/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * OpenRTX: the allocator of mbelib-neo and PFFFT on the C62 (openrtx_alloc.h).
 * They allocate their FFT plans once, on first use, and keep them: a pool
 * handed out in order is enough, and free() does nothing. The pool is in
 * PSRAM, not cleared at boot: calloc() clears what it hands out.
 */

#include <string.h>
#include <stdint.h>
#include <stddef.h>

/* The decoder's plans take about 8 kB, the encoder's context about 38 kB */
#if defined(MBE_OPENRTX_ENCODER)
/* With IMBE (P25 transmit) and D-STAR's AMBE (D-STAR transmit) as well,
 * 37 kB or so each, with room */
#if defined(MBE_OPENRTX_ENCODER_P25)
#define POOL_P25 48
#else
#define POOL_P25 0
#endif
#if defined(MBE_OPENRTX_ENCODER_DV)
#define POOL_DV 48
#else
#define POOL_DV 0
#endif
#define POOL_BYTES ((64 + POOL_P25 + POOL_DV) * 1024)
#else
#define POOL_BYTES (16 * 1024)
#endif
#define ALIGN 16

static uint8_t pool[POOL_BYTES] __attribute__((section(".psram_section"),
                                               aligned(ALIGN)));
static size_t used;

void *mbe_openrtx_malloc(size_t n)
{
    size_t size = (n + ALIGN - 1) & ~(size_t)(ALIGN - 1);
    if (n == 0 || size > POOL_BYTES - used)
        return NULL;
    void *p = &pool[used];
    used += size;
    return p;
}

void *mbe_openrtx_calloc(size_t n, size_t size)
{
    if (size != 0 && n > (size_t)-1 / size)
        return NULL;
    void *p = mbe_openrtx_malloc(n * size);
    if (p != NULL)
        memset(p, 0, n * size);
    return p;
}

void *mbe_openrtx_realloc(void *p, size_t n)
{
    /* Not used by the decoder or encoder: a new block, the old one left */
    void *q = mbe_openrtx_malloc(n);
    if (q != NULL && p != NULL)
        memcpy(q, p, n);
    return q;
}

void mbe_openrtx_free(void *p)
{
    (void)p;
}
