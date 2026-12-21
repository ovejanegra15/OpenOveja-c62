/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenOveja-c62 Contributors
 * SPDX-FileCopyrightText: Copyright 2010 DSD Author (interleave schedule)
 *
 * SPDX-License-Identifier: GPL-3.0-or-later AND ISC
 */

#include <string.h>
#include "protocols/DMR/DmrVoice.h"

/*
 * The AMBE interleave schedule of DMR, from DSD's dmr_const.h (ISC): dibit i
 * of a frame puts its high bit at code word rW[i], bit rX[i], and its low
 * bit at code word rY[i], bit rZ[i].
 */
static const uint8_t rW[36] = { 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1,
                                0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 2,
                                0, 2, 0, 2, 0, 2, 0, 2, 0, 2, 0, 2 };
static const uint8_t rX[36] = { 23, 10, 22, 9, 21, 8, 20, 7, 19, 6, 18, 5,
                                17, 4,  16, 3, 15, 2, 14, 1, 13, 0, 12, 10,
                                11, 9,  10, 8, 9,  7, 8,  6, 7,  5, 6,  4 };
static const uint8_t rY[36] = { 0, 2, 0, 2, 0, 2, 0, 2, 0, 3, 0, 3,
                                1, 3, 1, 3, 1, 3, 1, 3, 1, 3, 1, 3,
                                1, 3, 1, 3, 1, 3, 1, 3, 1, 3, 1, 3 };
static const uint8_t rZ[36] = { 5,  3,  4,  2,  3,  1, 2,  0, 1,  13, 0,  12,
                                22, 11, 21, 10, 20, 9, 19, 8, 18, 7,  17, 6,
                                16, 5,  15, 4,  14, 3, 13, 2, 12, 1,  11, 0 };

/** Start of each frame's two halves in the burst */
static const uint16_t half[DMR_VOICE_FRAMES][2] = {
    { 0, 36 },
    { 72, 156 },
    { 192, 228 },
};

void dmrVoice_frames(const uint8_t *bits, dmrAmbeFrame frames[DMR_VOICE_FRAMES])
{
    for (int f = 0; f < DMR_VOICE_FRAMES; f++) {
        memset(frames[f], 0, sizeof(dmrAmbeFrame));
        for (int i = 0; i < 36; i++) {
            /* Dibits 0 to 17 in the first half, 18 to 35 in the second */
            const uint8_t *d = &bits[half[f][i / 18] + 2 * (i % 18)];
            frames[f][rW[i]][rX[i]] = (char)(d[0] & 1);
            frames[f][rY[i]][rZ[i]] = (char)(d[1] & 1);
        }
    }
}

void dmrVoice_softFrames(const uint8_t *bits, const uint8_t *soft,
                         dmrAmbeSoftFrame frames[DMR_VOICE_FRAMES])
{
    for (int f = 0; f < DMR_VOICE_FRAMES; f++) {
        memset(frames[f], 0, sizeof(dmrAmbeSoftFrame));
        for (int i = 0; i < 36; i++) {
            unsigned p = half[f][i / 18] + 2 * (i % 18);
            dmrSoftBit *hi = &frames[f][rW[i]][rX[i]];
            dmrSoftBit *lo = &frames[f][rY[i]][rZ[i]];
            hi->bit = bits[p] & 1;
            hi->reliability = (soft != NULL) ? soft[p] : 255;
            lo->bit = bits[p + 1] & 1;
            lo->reliability = (soft != NULL) ? soft[p + 1] : 255;
        }
    }
}

void dmrVoice_softFrame(const uint8_t *bits, const uint8_t *soft,
                        dmrAmbeSoftFrame frame)
{
    memset(frame, 0, sizeof(dmrAmbeSoftFrame));
    for (int i = 0; i < 36; i++) {
        dmrSoftBit *hi = &frame[rW[i]][rX[i]];
        dmrSoftBit *lo = &frame[rY[i]][rZ[i]];
        hi->bit = bits[2 * i] & 1;
        hi->reliability = (soft != NULL) ? soft[2 * i] : 255;
        lo->bit = bits[2 * i + 1] & 1;
        lo->reliability = (soft != NULL) ? soft[2 * i + 1] : 255;
    }
}

void dmrVoice_packFrame(const dmrAmbeFrame frame, uint8_t *bits)
{
    for (int i = 0; i < 36; i++) {
        bits[2 * i] = (uint8_t)(frame[rW[i]][rX[i]] & 1);
        bits[2 * i + 1] = (uint8_t)(frame[rY[i]][rZ[i]] & 1);
    }
}

void dmrVoice_pack(const dmrAmbeFrame frames[DMR_VOICE_FRAMES], uint8_t *speech)
{
    for (int f = 0; f < DMR_VOICE_FRAMES; f++) {
        for (int i = 0; i < 36; i++) {
            /* Burst bit p, without the 48 bits of sync in the middle */
            unsigned p = half[f][i / 18] + 2 * (i % 18);
            uint8_t *d = &speech[(p < 108) ? p : p - 48];
            d[0] = (uint8_t)(frames[f][rW[i]][rX[i]] & 1);
            d[1] = (uint8_t)(frames[f][rY[i]][rZ[i]] & 1);
        }
    }
}
