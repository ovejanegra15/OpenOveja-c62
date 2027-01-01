/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef OPENRTX_CONV_H
#define OPENRTX_CONV_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Rate 1/2 convolutional codes with constraint length 3 to 5 (D-STAR's
 * header, YSF's FICH and data channel): an encoder, and a hard decision
 * Viterbi decoder.
 *
 * A generator is a bit mask over the input bit and the K-1 before it, the
 * input bit highest: for K = 3, 1 + D + D^2 is 0x7 and 1 + D^2 is 0x5. Each
 * input bit gives two output bits, g1's first. The encoder starts from
 * zero, and a message ends with K-1 zero bits to bring it back there.
 */

#define CONV_MAX_STEPS 360 /**< Input bits, tail included, at most */

struct convCode {
    uint8_t k;  /**< Constraint length, 3 to 5 */
    uint8_t g1; /**< First output's generator */
    uint8_t g2; /**< Second output's generator */
};

/**
 * Encode.
 *
 * @param c: code.
 * @param in: n input bits, one a byte (the tail included).
 * @param n: number of input bits.
 * @param out: 2n output bits, one a byte.
 */
void conv_encode(const struct convCode *c, const uint8_t *in, unsigned n,
                 uint8_t *out);

/**
 * Decode.
 *
 * @param c: code.
 * @param in: 2n received bits, one a byte.
 * @param n: number of input bits sent (tail included), CONV_MAX_STEPS at
 * most.
 * @param out: n decoded bits, one a byte (the tail included).
 * @return the Hamming distance of the path taken from what was received
 * (the bit errors corrected), -1 if n is too large.
 */
int conv_decode(const struct convCode *c, const uint8_t *in, unsigned n,
                uint8_t *out);

#ifdef __cplusplus
}
#endif

#endif /* OPENRTX_CONV_H */
