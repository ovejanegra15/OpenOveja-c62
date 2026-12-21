/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <string.h>
#include "protocols/P25/P25Mod.h"

/*
 * The filter's centre and one side (it is symmetric), at 48 kHz: the raised
 * cosine's response times x / sin(x), x = pi f / 4800, summed over 0.5 to
 * 2879.5 Hz in 1 Hz steps and scaled so that the centre is 1 (as the
 * receiver's tests make their C4FM signal, tests/unit/p25_rx.cpp)
 */
static const float taps[P25_MOD_HALF + 1] = {
    1.00000000e+00f,  9.80955832e-01f,  9.25078121e-01f,  8.36032471e-01f,
    7.19607550e-01f,  5.83263311e-01f,  4.35554171e-01f,  2.85476596e-01f,
    1.41796430e-01f,  1.24122160e-02f,  -9.61934680e-02f, -1.79371408e-01f,
    -2.34561117e-01f, -2.61368376e-01f, -2.61465151e-01f, -2.38327616e-01f,
    -1.96841626e-01f, -1.42815475e-01f, -8.24462893e-02f, -2.17884092e-02f,
    3.37303564e-02f,  7.97053060e-02f,  1.13034858e-01f,  1.32066745e-01f,
    1.36606293e-01f,  1.27795494e-01f,  1.07882959e-01f,  7.99135856e-02f,
    4.73723995e-02f,  1.38189495e-02f,  -1.74529723e-02f, -4.37003846e-02f,
    -6.29384805e-02f, -7.40569511e-02f, -7.68417219e-02f, -7.19080205e-02f,
    -6.05589048e-02f, -4.45895989e-02f, -2.60617108e-02f, -7.07244260e-03f,
    1.04576737e-02f,  2.49588281e-02f,  3.53336344e-02f,  4.10189124e-02f,
    4.19867961e-02f,  3.86907581e-02f,  3.19673792e-02f,  2.29083534e-02f,
    1.27190501e-02f,  2.57988670e-03f,  -6.47502689e-03f, -1.36507091e-02f,
    -1.84484636e-02f, -2.06847937e-02f, -2.04739237e-02f, -1.81796070e-02f,
    -1.43447570e-02f, -9.60908499e-03f, -4.62528033e-03f, 1.65999519e-05f,
    3.84875833e-03f,  6.56413289e-03f,  8.03152087e-03f,  8.28809445e-03f,
    7.51264289e-03f,  5.98483199e-03f,  4.03692166e-03f,  2.00465707e-03f,
    1.83489646e-04f,  -1.20496995e-03f, -2.03310475e-03f, -2.27286165e-03f,
    -1.98749661e-03f, -1.31193486e-03f, -4.25418543e-04f, 4.79221299e-04f,
    1.22527133e-03f,  1.67692972e-03f,  1.75625915e-03f,  1.45063573e-03f,
    8.10413509e-04f,
};

static float tap(int i)
{
    return taps[(i < 0) ? -i : i];
}

void p25Mod_init(struct p25Mod *m, float outer)
{
    memset(m, 0, sizeof(*m));
    /* A sustained symbol s gives s times the sum of every 10th tap */
    float dc = 0;
    for (int i = -P25_MOD_HALF; i <= P25_MOD_HALF; i += P25_MOD_SPS)
        dc += tap(i);
    m->gain = outer / (3.0f * dc);
}

void p25Mod_period(struct p25Mod *m, const uint8_t *dibits, int16_t *out)
{
    static const int8_t level[4] = { 1, 3, -1, -3 };
    int8_t s[16 + P25_MOD_PERIOD_SYMBOLS];

    memcpy(s, m->hist, 16);
    for (int k = 0; k < P25_MOD_PERIOD_SYMBOLS; k++)
        s[16 + k] = level[dibits[k] & 3];
    memcpy(m->hist, &s[P25_MOD_PERIOD_SYMBOLS], 16);

    /*
     * The symbols as impulses every 10 samples through the filter: output
     * sample n is the filter centred 80 samples (8 symbols) before input
     * n + 160, which the 17 symbols around it reach
     */
    for (int n = 0; n < P25_MOD_PERIOD_SAMPLES; n++) {
        int x = n + 2 * P25_MOD_HALF;
        float y = 0;
        for (int i = x % P25_MOD_SPS; i <= 2 * P25_MOD_HALF; i += P25_MOD_SPS)
            y += tap(i - P25_MOD_HALF) * (float)s[(x - i) / P25_MOD_SPS];
        y *= m->gain;
        out[n] = (int16_t)(y > 32767.0f  ? 32767 :
                           y < -32768.0f ? -32768 :
                                           (int)y);
    }
}
