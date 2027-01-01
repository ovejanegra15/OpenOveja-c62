/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenOveja-c62 Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <math.h>
#include <string.h>
#include "protocols/DMR/DmrMod.h"

#define PI_F 3.14159265f
#define ALPHA 0.2f
#define BURST_SYMBOLS 132

/** Root raised cosine pulse at t symbols */
static float rrc(float t)
{
    const float a = ALPHA;
    if (fabsf(t) < 1e-6f)
        return 1.0f - a + 4.0f * a / PI_F;
    if (fabsf(fabsf(t) - 1.0f / (4.0f * a)) < 1e-6f)
        return a / sqrtf(2.0f)
             * ((1.0f + 2.0f / PI_F) * sinf(PI_F / (4.0f * a))
                + (1.0f - 2.0f / PI_F) * cosf(PI_F / (4.0f * a)));
    return (sinf(PI_F * t * (1.0f - a))
            + 4.0f * a * t * cosf(PI_F * t * (1.0f + a)))
         / (PI_F * t * (1.0f - (4.0f * a * t) * (4.0f * a * t)));
}

void dmrMod_init(struct dmrMod *m, float outer)
{
    memset(m, 0, sizeof(*m));
    /* A sustained symbol s gives s times the sum of every 10th tap */
    float dc = 0;
    for (int i = 0; i < DMR_MOD_TAPS; i++) {
        m->h[i] = rrc((float)(i - DMR_MOD_TAPS / 2) / DMR_MOD_SPS);
        if (i % DMR_MOD_SPS == 0)
            dc += m->h[i];
    }
    m->gain = outer / (3.0f * dc);
    m->prbs = 0x1ffu;
}

/** A dibit to its symbol: 01 +3, 00 +1, 10 -1, 11 -3 */
static int8_t symbol(uint8_t hi, uint8_t lo)
{
    int8_t v = lo ? 3 : 1;
    return hi ? (int8_t)-v : v;
}

static void filter(struct dmrMod *m, const int8_t *s, int16_t *out);

void dmrMod_period(struct dmrMod *m, const uint8_t *bits, int16_t *out)
{
    int8_t s[8 + DMR_MOD_PERIOD_SYMBOLS];

    memcpy(s, m->hist, 8);
    for (int k = 0; k < BURST_SYMBOLS; k++)
        s[8 + k] = symbol(bits[2 * k] & 1, bits[2 * k + 1] & 1);
    /* Filler: PRBS9 dibits, which carry no sync */
    for (int k = BURST_SYMBOLS; k < DMR_MOD_PERIOD_SYMBOLS; k++) {
        uint8_t d[2];
        if (m->pulsed) {
            s[8 + k] = 0;
            continue;
        }
        for (int j = 0; j < 2; j++) {
            uint32_t b = ((m->prbs >> 8) ^ (m->prbs >> 4)) & 1;
            m->prbs = ((m->prbs << 1) | b) & 0x1ff;
            d[j] = (uint8_t)b;
        }
        s[8 + k] = symbol(d[0], d[1]);
    }
    memcpy(m->hist, &s[DMR_MOD_PERIOD_SYMBOLS], 8);
    filter(m, s, out);
}

static void filter(struct dmrMod *m, const int8_t *s, int16_t *out)
{
    /*
     * The symbols as impulses every 10 samples through the filter: output
     * sample n is input index n + 80, which the 9 symbols around it reach
     */
    for (int n = 0; n < DMR_MOD_PERIOD_SAMPLES; n++) {
        int x = n + DMR_MOD_TAPS - 1;
        float y = 0;
        for (int i = x % DMR_MOD_SPS; i < DMR_MOD_TAPS; i += DMR_MOD_SPS)
            y += m->h[i] * (float)s[(x - i) / DMR_MOD_SPS];
        y *= m->gain;
        out[n] = (int16_t)(y > 32767.0f  ? 32767 :
                           y < -32768.0f ? -32768 :
                                           (int)y);
    }
}
