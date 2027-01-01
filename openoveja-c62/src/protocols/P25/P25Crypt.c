/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenOveja-c62 Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <string.h>
#include "protocols/P25/P25Crypt.h"
#include "core/aes.h"

/* The P25 LFSR feedback bit; C(x) = x^64 + x^62 + x^46 + x^38 + x^27 + x^15 + 1
 * (taps at bit positions 63, 61, 45, 37, 26, 14 of the 64-bit register) */
static uint64_t p25LfsrBit(uint64_t lfsr)
{
    return ((lfsr >> 63) ^ (lfsr >> 61) ^ (lfsr >> 45) ^ (lfsr >> 37)
            ^ (lfsr >> 26) ^ (lfsr >> 14))
           & 1u;
}

uint64_t p25Crypt_nextMi(uint64_t mi)
{
    for (int i = 0; i < 64; i++)
        mi = (mi << 1) | p25LfsrBit(mi);
    return mi;
}

void p25Crypt_keystream(const uint8_t *key, size_t keyBytes, uint64_t mi,
                        uint8_t ks[P25_CRYPT_OCTETS])
{
    uint8_t iv[16];

    /* iv[0..7] = MI, big-endian */
    for (int i = 0; i < 8; i++)
        iv[i] = (uint8_t)(mi >> (56 - 8 * i));
    /* iv[8..15] = the MI advanced 64 LFSR steps, the bits shifted in MSB
     * first (identical to running the LFSR and storing the new register) */
    for (int i = 8; i < 16; i++)
        iv[i] = 0;
    {
        uint64_t lfsr = mi;
        for (int x = 64; x < 128; x++) {
            uint64_t bit = p25LfsrBit(lfsr);
            lfsr = (lfsr << 1) | bit;
            iv[x / 8] = (uint8_t)((iv[x / 8] << 1) | bit);
        }
    }

    aes_ofbKeystream(key, keyBytes, iv, ks, P25_CRYPT_BLOCKS);
}

unsigned p25Crypt_frameOctet(unsigned frame)
{
    /* LDU1 frames 0..8, LDU2 frames 9..17; an LSD gap of 2 octets before the
     * last LDU2 frame. Start offset 27 (16 discard + 8 LC + 3 reserved). */
    if (frame <= 8)
        return 27u + 11u * frame;
    if (frame <= 16)
        return 126u + 11u * (frame - 9u);
    return 216u;
}

void p25Crypt_applyFrame(const uint8_t ks[P25_CRYPT_OCTETS], unsigned frame,
                         uint8_t imbe[88])
{
    unsigned off = p25Crypt_frameOctet(frame);

    if (frame > 17 || off + 11u > P25_CRYPT_OCTETS)
        return;
    for (unsigned i = 0; i < 88; i++)
        imbe[i] ^= (uint8_t)((ks[off + i / 8] >> (7 - i % 8)) & 1u);
}
