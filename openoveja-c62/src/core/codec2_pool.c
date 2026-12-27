/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenOveja-c62 Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "hwconfig.h"
#include "core/codec2_pool.h"
#include "interfaces/delays.h"
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
// codec2 system library has a weird include prefix
#if defined(PLATFORM_LINUX)
#include <codec2/codec2.h>
#else
#include "codec2.h"
#endif

#ifdef CONFIG_CODEC2_POOL_SECTION

/* The pool is waited for in steps of this, ms */
#define WAIT_STEP_MS 5

/* Before each block: its size, keeping blocks aligned to 8 bytes */
#define HEADER 8
#define NO_BLOCK UINT32_MAX

/*
 * Blocks one after the other. Codec2 allocates its state once, then one
 * block a frame that it frees at once: a free of the last block gives its
 * room back, any other one waits until all are free.
 */
static uint8_t pool[CODEC2_POOL_SIZE]
    __attribute__((section(CONFIG_CODEC2_POOL_SECTION), aligned(8)));
static uint32_t top;
static uint32_t live;
static bool taken;

void *codec2Pool_malloc(size_t n)
{
    if (n > CODEC2_POOL_SIZE)
        return NULL;
    uint32_t size = HEADER + (((uint32_t)n + 7) & ~7u);
    if (size > CODEC2_POOL_SIZE - top)
        return NULL;
    uint8_t *block = &pool[top];
    memcpy(block, &size, sizeof(size));
    top += size;
    live++;
    return block + HEADER;
}

void *codec2Pool_calloc(size_t n, size_t size)
{
    if (size != 0 && n > CODEC2_POOL_SIZE / size)
        return NULL;
    void *p = codec2Pool_malloc(n * size);
    if (p != NULL)
        memset(p, 0, n * size);
    return p;
}

void codec2Pool_free(void *p)
{
    if (p == NULL)
        return;
    uint8_t *block = (uint8_t *)p - HEADER;
    uint32_t size;
    memcpy(&size, block, sizeof(size));
    if (block + size == &pool[top])
        top -= size;
    if (--live == 0)
        top = 0;
}

struct CODEC2 *codec2Pool_open(unsigned waitMs)
{
    while (__atomic_test_and_set(&taken, __ATOMIC_ACQUIRE)) {
        if (waitMs == 0)
            return NULL;
        unsigned step = (waitMs < WAIT_STEP_MS) ? waitMs : WAIT_STEP_MS;
        sleepFor(0, step);
        waitMs -= step;
    }
    top = 0;
    live = 0;
    struct CODEC2 *codec2 = codec2_create(CODEC2_MODE_3200);
    if (codec2 == NULL)
        __atomic_clear(&taken, __ATOMIC_RELEASE);
    return codec2;
}

void codec2Pool_close(struct CODEC2 *codec2)
{
    if (codec2 == NULL)
        return;
    codec2_destroy(codec2);
    __atomic_clear(&taken, __ATOMIC_RELEASE);
}

#else

struct CODEC2 *codec2Pool_open(unsigned waitMs)
{
    (void)waitMs;
    return codec2_create(CODEC2_MODE_3200);
}

void codec2Pool_close(struct CODEC2 *codec2)
{
    if (codec2 != NULL)
        codec2_destroy(codec2);
}

#endif
