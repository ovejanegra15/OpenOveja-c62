/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenOveja-c62 Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef OPENRTX_P25_MOD_H
#define OPENRTX_P25_MOD_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * P25 Phase 1 C4FM modulator: 4800 symbols/s through the raised cosine
 * (roll-off 0.2) and the 1/sinc shaping filter of TIA-102.BAAA, to 48 kHz
 * samples for the transmitter's modulation input. The frames follow one
 * another with no gap (P25Tx.h builds them), so each period is just the
 * next 192 symbols.
 */

#define P25_MOD_RATE 48000
#define P25_MOD_SPS 10
#define P25_MOD_PERIOD_SYMBOLS 192 /* 40 ms */
#define P25_MOD_PERIOD_SAMPLES (P25_MOD_PERIOD_SYMBOLS * P25_MOD_SPS)
#define P25_MOD_HALF 80 /* The filter's taps either side of its centre */

struct p25Mod {
    float gain;      /**< Sample value of a +3 symbol, sustained */
    int8_t hist[16]; /**< Last symbols of the previous period */
};

/**
 * Initialise.
 *
 * @param m: modulator.
 * @param outer: sample value of a sustained +3 symbol (1800 Hz).
 */
void p25Mod_init(struct p25Mod *m, float outer);

/**
 * One 40 ms period.
 *
 * @param m: modulator.
 * @param dibits: P25_MOD_PERIOD_SYMBOLS symbols, one dibit a byte as
 * P25Tx.h writes them (01 +3, 00 +1, 10 -1, 11 -3).
 * @param out: P25_MOD_PERIOD_SAMPLES samples.
 */
void p25Mod_period(struct p25Mod *m, const uint8_t *dibits, int16_t *out);

#ifdef __cplusplus
}
#endif

#endif /* OPENRTX_P25_MOD_H */
