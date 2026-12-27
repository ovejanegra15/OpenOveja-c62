/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenOveja-c62 Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef CODEC2_POOL_H
#define CODEC2_POOL_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Codec2's state, 31 kB and 4 kB more during each frame. Where the target
 * sets CONFIG_CODEC2_POOL_SECTION (the C62: PSRAM) it lives in a pool of its
 * own there, not in the heap in RAM, which has no room for it. The pool
 * holds one Codec2 at a time: the microphone's or the received speech's
 * (audio_codec.c), or a saved call's (TetraCallRec.c).
 */

/** Room for one Codec2 at 3200 bit/s: 35.5 kB at most, measured */
#define CODEC2_POOL_SIZE (40 * 1024)

struct CODEC2;

/**
 * Create a Codec2 at 3200 bit/s.
 *
 * @param waitMs: how long to wait for another one to be closed, ms.
 * @return the codec, NULL if the other one is still open.
 */
struct CODEC2 *codec2Pool_open(unsigned waitMs);

/**
 * Destroy a codec from codec2Pool_open().
 *
 * @param codec2: the codec, NULL does nothing.
 */
void codec2Pool_close(struct CODEC2 *codec2);

/* What Codec2's own sources allocate with (core/codec2_pool_alloc.h): only
 * by the thread that has the pool open */
void *codec2Pool_malloc(size_t n);
void *codec2Pool_calloc(size_t n, size_t size);
void codec2Pool_free(void *p);

#ifdef __cplusplus
}
#endif

#endif /* CODEC2_POOL_H */
