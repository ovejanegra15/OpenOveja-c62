/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenOveja-c62 Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * Included first in every Codec2 source (CMakeLists.txt): their allocations
 * come from the pool of core/codec2_pool.h.
 */

#ifndef CODEC2_POOL_ALLOC_H
#define CODEC2_POOL_ALLOC_H

#include <stdlib.h>
#include "core/codec2_pool.h"

#define malloc(n) codec2Pool_malloc(n)
#define calloc(n, s) codec2Pool_calloc(n, s)
#define free(p) codec2Pool_free(p)

#endif /* CODEC2_POOL_ALLOC_H */
