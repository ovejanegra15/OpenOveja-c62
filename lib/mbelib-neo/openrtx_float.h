/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * OpenRTX: mbelib-neo in single precision on the C62, included before each
 * of its sources (after openrtx_alloc.h). Its double arithmetic, there for
 * bit-exact parity with DVSI's decoders, runs in software on the C62's
 * single-precision FPU: profiled on the radio (2026-12-04), about 70% of the
 * decoder's samples were in libgcc's __adddf3, __aeabi_dmul and
 * __aeabi_ddiv, and a frame took 10 ms. Here every double is a float and
 * the double maths functions are their float twins; together with
 * -fsingle-precision-constant for the constants.
 *
 * The system headers come first, so that their prototypes keep their real
 * types (libm's double functions stay callable with the right ABI); every
 * mbelib-neo header and source after this sees float. The whole library is
 * compiled so, or the double parameters of its internal headers would
 * differ between files.
 *
 * The speech differs from DVSI's in the last bits of rounding, not
 * audibly; the comments in the sources about double still describe the
 * library as it is elsewhere.
 */

#ifndef OPENRTX_FLOAT_H
#define OPENRTX_FLOAT_H

#include <float.h>
#include <limits.h>
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define double float

/* The classification macros, as builtins: a libc's may name long double,
 * which the definition above would make "long float" */
#undef isnan
#define isnan(x) __builtin_isnan(x)
#undef isinf
#define isinf(x) __builtin_isinf(x)
#undef isfinite
#define isfinite(x) __builtin_isfinite(x)
#undef isnormal
#define isnormal(x) __builtin_isnormal(x)
#undef signbit
#define signbit(x) __builtin_signbit(x)
#undef fpclassify
#define fpclassify(x)                                                      \
    __builtin_fpclassify(FP_NAN, FP_INFINITE, FP_NORMAL, FP_SUBNORMAL,     \
                         FP_ZERO, (x))

#undef DBL_MAX
#define DBL_MAX FLT_MAX
#undef DBL_MIN
#define DBL_MIN FLT_MIN
#undef DBL_EPSILON
#define DBL_EPSILON FLT_EPSILON

#define acos acosf
#define atan atanf
#define atan2 atan2f
#define ceil ceilf
#define cos cosf
#define exp expf
#define exp2 exp2f
#define fabs fabsf
#define floor floorf
#define fmax fmaxf
#define fmin fminf
#define frexp frexpf
#define hypot hypotf
#define ldexp ldexpf
#define log logf
#define log10 log10f
#define log2 log2f
#define lround lroundf
#define pow powf
#define round roundf
#define sin sinf
#define sqrt sqrtf
#define tan tanf
#define trunc truncf

#endif /* OPENRTX_FLOAT_H */
