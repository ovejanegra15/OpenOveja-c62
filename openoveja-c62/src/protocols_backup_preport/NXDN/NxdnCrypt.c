/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "protocols/NXDN/NxdnCrypt.h"
#include <stddef.h>

/*
 * One step of the 15-bit scrambler LFSR. Bit 0 is the output; bit 0 XOR
 * bit 1 is shifted into bit 14 (NXDN TS 1-D figure 5.3-1).
 */
static uint16_t step(uint16_t state)
{
    return (uint16_t)((state >> 1) | (((state ^ (state >> 1)) & 1u) << 14));
}

void nxdnCrypt_frame(uint16_t key, unsigned pos, char ambeD[49])
{
    if (key == 0 || key > NXDN_SCRAMBLER_KEY_MAX || pos > 15)
        return;

    uint16_t state = key;
    for (unsigned skip = pos * 49u; skip != 0; skip--)
        state = step(state);
    for (unsigned i = 0; i < 49; i++) {
        ambeD[i] ^= (char)(state & 1u);
        state = step(state);
    }
}

bool nxdnCrypt_parseKey(const char *text, uint16_t *key)
{
    if (text == NULL || *text == '\0')
        return false;

    uint32_t v = 0;
    bool hex = (text[0] == '0' && (text[1] == 'x' || text[1] == 'X'));
    const char *p = hex ? text + 2 : text;

    if (*p == '\0')
        return false;
    for (; *p != '\0'; p++) {
        int d;
        if (*p >= '0' && *p <= '9')
            d = *p - '0';
        else if (hex && *p >= 'a' && *p <= 'f')
            d = *p - 'a' + 10;
        else if (hex && *p >= 'A' && *p <= 'F')
            d = *p - 'A' + 10;
        else
            return false;
        v = v * (hex ? 16u : 10u) + (uint32_t)d;
        if (v > NXDN_SCRAMBLER_KEY_MAX)
            return false;
    }
    *key = (uint16_t)v;
    return true;
}
