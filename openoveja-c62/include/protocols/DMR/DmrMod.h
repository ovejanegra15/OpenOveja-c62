/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenOveja-c62 Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef OPENRTX_DMR_MOD_H
#define OPENRTX_DMR_MOD_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * DMR 4FSK modulator: 4800 symbols/s, root raised cosine (roll-off 0.2),
 * to 48 kHz samples for the transmitter's modulation input. The carrier
 * stays on for a whole call: each 60 ms period is the burst (132 symbols)
 * and filler (156 symbols, pseudo-random, no sync) where a mobile would
 * be silent, so the transmitter is not switched on and off 16 times a
 * second.
 */

#define DMR_MOD_RATE 48000
#define DMR_MOD_SPS 10
#define DMR_MOD_PERIOD_SYMBOLS 288 /* 60 ms */
#define DMR_MOD_PERIOD_SAMPLES (DMR_MOD_PERIOD_SYMBOLS * DMR_MOD_SPS)
#define DMR_MOD_SLOT_SYMBOLS 144 /* 30 ms: a timeslot */
#define DMR_MOD_TAPS 81

struct dmrMod {
    float h[DMR_MOD_TAPS];
    float gain;     /**< Sample value of a +3 symbol, sustained */
    int8_t hist[8]; /**< Last symbols of the previous period */
    uint32_t prbs;  /**< Filler generator */
    bool pulsed;    /**< Filler is silence: the carrier is keyed off then */
};

/**
 * Pulsed transmit (C62_DMR_TX_PULSED): the filler after the burst is zero
 * symbols, not pseudo-random ones, for a transmitter that is switched off
 * there (DmrPulse.h). The burst is the same.
 */
static inline void dmrMod_setPulsed(struct dmrMod *m, bool pulsed)
{
    m->pulsed = pulsed;
}

/**
 * Initialise.
 *
 * @param m: modulator.
 * @param outer: sample value of a sustained +3 symbol (outer deviation).
 */
void dmrMod_init(struct dmrMod *m, float outer);

/**
 * One 60 ms period: a burst, then filler.
 *
 * @param m: modulator.
 * @param bits: the burst, 264 bits, one bit per byte.
 * @param out: DMR_MOD_PERIOD_SAMPLES samples.
 */
void dmrMod_period(struct dmrMod *m, const uint8_t *bits, int16_t *out);

#ifdef __cplusplus
}
#endif

#endif /* OPENRTX_DMR_MOD_H */
