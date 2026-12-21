/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenOveja-c62 Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <string.h>
#include "protocols/DMR/DmrAlias.h"

#define ALIAS_BITS (4 * 56)

void dmrAlias_reset(struct dmrAlias *a)
{
    memset(a, 0, sizeof(*a));
}

bool dmrAlias_isAlias(const uint8_t lc[9])
{
    uint8_t flco = lc[0] & 0x3f;

    return flco >= DMR_FLCO_ALIAS_HEADER && flco <= DMR_FLCO_ALIAS_BLOCK3
        && lc[1] == 0;
}

/** Bit i of the header and blocks, the header's first data bit 0 */
static unsigned bitAt(const struct dmrAlias *a, unsigned i)
{
    const uint8_t *b = &a->data[0][0];

    return (b[i / 8] >> (7 - (i % 8))) & 1;
}

static unsigned bitsAt(const struct dmrAlias *a, unsigned i, unsigned n)
{
    unsigned v = 0;

    for (unsigned k = 0; k < n; k++)
        v = (v << 1) | bitAt(a, i + k);
    return v;
}

/** Bits the text takes, from the start of the header's data */
static unsigned endBit(uint8_t format, uint8_t length)
{
    switch (format) {
        case 0:
            return 7 + 7u * length;
        case 3:
            return 8 + 16u * length;
        default:
            return 8 + 8u * length;
    }
}

static void put(char *out, unsigned *n, unsigned c)
{
    if (c == 0 || *n >= DMR_ALIAS_LEN - 1)
        return; /* Zeros pad the last part */
    out[(*n)++] = (c >= 0x20 && c < 0x7f) ? (char)c : '?';
}

static void decode(const struct dmrAlias *a, char out[DMR_ALIAS_LEN])
{
    unsigned n = 0;
    unsigned end = endBit(a->format, a->length);

    if (end > ALIAS_BITS)
        end = ALIAS_BITS;

    if (a->format == 0) {
        for (unsigned i = 7; i + 7 <= end; i += 7)
            put(out, &n, bitsAt(a, i, 7));
    } else if (a->format == 3) {
        for (unsigned i = 8; i + 16 <= end; i += 16)
            put(out, &n, bitsAt(a, i, 16));
    } else if (a->format == 1) {
        for (unsigned i = 8; i + 8 <= end; i += 8)
            put(out, &n, bitsAt(a, i, 8));
    } else {
        /* UTF-8: one '?' for each character past ASCII */
        for (unsigned i = 8; i + 8 <= end; i += 8) {
            unsigned c = bitsAt(a, i, 8);
            if ((c & 0xc0) == 0x80)
                continue; /* Continuation byte */
            put(out, &n, c);
        }
    }

    /* Spaces around it */
    while (n > 0 && out[n - 1] == ' ')
        n--;
    unsigned first = 0;
    while (first < n && out[first] == ' ')
        first++;
    memmove(out, &out[first], n - first);
    out[n - first] = '\0';
}

bool dmrAlias_take(struct dmrAlias *a, const uint8_t lc[9],
                   char out[DMR_ALIAS_LEN])
{
    if (!dmrAlias_isAlias(lc))
        return false;

    unsigned idx = (lc[0] & 0x3f) - DMR_FLCO_ALIAS_HEADER;

    if (idx == 0) {
        uint8_t format = lc[2] >> 6;
        uint8_t length = (lc[2] >> 1) & 0x1f;
        if ((a->have & 1) && (format != a->format || length != a->length)) {
            /* Another alias */
            a->have = 0;
            a->done = false;
        }
        a->format = format;
        a->length = length;
    }

    if ((a->have & (1u << idx)) && memcmp(a->data[idx], &lc[2], 7) != 0) {
        /* The same part, changed: another alias */
        a->have = 0;
        a->done = false;
        if (idx == 0) {
            a->format = lc[2] >> 6;
            a->length = (lc[2] >> 1) & 0x1f;
        }
    }
    memcpy(a->data[idx], &lc[2], 7);
    a->have |= (uint8_t)(1u << idx);

    if (!(a->have & 1) || a->done || a->length == 0)
        return false;

    unsigned end = endBit(a->format, a->length);
    unsigned parts = (end + 55) / 56;
    if (parts > 4)
        parts = 4;
    uint8_t need = (uint8_t)((1u << parts) - 1);
    if ((a->have & need) != need)
        return false;

    decode(a, out);
    a->done = true;
    return out[0] != '\0';
}
