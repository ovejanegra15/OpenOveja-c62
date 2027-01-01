/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <string.h>
#include "protocols/conv.h"

static inline uint8_t parity(unsigned v)
{
    v ^= v >> 4;
    v ^= v >> 2;
    v ^= v >> 1;
    return v & 1;
}

void conv_encode(const struct convCode *c, const uint8_t *in, unsigned n,
                 uint8_t *out)
{
    unsigned state = 0; /* The K-1 bits before, the newest highest */

    for (unsigned i = 0; i < n; i++) {
        unsigned r = ((unsigned)(in[i] & 1) << (c->k - 1)) | state;
        out[2 * i] = parity(r & c->g1);
        out[2 * i + 1] = parity(r & c->g2);
        state = r >> 1;
    }
}

/* Decisions: for each step and state, which of the two states before */
static uint16_t decisions[CONV_MAX_STEPS];

int conv_decode(const struct convCode *c, const uint8_t *in, unsigned n,
                uint8_t *out)
{
    const unsigned states = 1u << (c->k - 1);
    const unsigned top = c->k - 2; /* The newest bit's place in a state */
    uint16_t metric[16], next[16];

    if (n > CONV_MAX_STEPS || c->k < 3 || c->k > 5)
        return -1;

    for (unsigned s = 0; s < states; s++)
        metric[s] = (s == 0) ? 0 : 0x3fff;

    for (unsigned i = 0; i < n; i++) {
        uint8_t r0 = in[2 * i] & 1, r1 = in[2 * i + 1] & 1;
        uint16_t d = 0;
        for (unsigned ns = 0; ns < states; ns++) {
            unsigned bit = ns >> top;
            uint16_t best = 0xffff;
            unsigned choice = 0;
            for (unsigned b = 0; b < 2; b++) {
                unsigned ps = ((ns << 1) & (states - 1)) | b;
                unsigned r = (bit << (c->k - 1)) | ps;
                uint16_t m = (uint16_t)(metric[ps]
                                        + (parity(r & c->g1) != r0)
                                        + (parity(r & c->g2) != r1));
                if (m < best) {
                    best = m;
                    choice = b;
                }
            }
            next[ns] = best;
            d |= (uint16_t)(choice << ns);
        }
        decisions[i] = d;
        memcpy(metric, next, sizeof(metric));
    }

    /* The tail brings the encoder back to zero */
    unsigned s = 0;
    int dist = metric[0];
    for (unsigned i = n; i-- > 0;) {
        out[i] = (uint8_t)(s >> top);
        unsigned b = (decisions[i] >> s) & 1;
        s = ((s << 1) & (states - 1)) | b;
    }
    return dist;
}
