/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenOveja-c62 Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef OPENRTX_DMR_PULSE_H
#define OPENRTX_DMR_PULSE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Pulsed DMR transmit (C62_DMR_TX_PULSED): a mobile keys its carrier only
 * during its own timeslot (ETSI TS 102 361-1: a 30 ms slot, 27.5 ms of
 * burst with a guard at each end). The modulator (DmrMod.h) makes one
 * 60 ms period of the burst and then silence; this is when, in the
 * period's own time (0 at its first sample at the transmitter's input),
 * the power amplifier is keyed on and off.
 */

/**
 * First symbol's leading edge in the modulator's output, samples: the
 * filter's 40-sample delay less half a symbol (DmrMod.c).
 */
#define DMR_PULSE_FIRST_EDGE_SAMPLE 35
/** The burst: 132 symbols at 10 samples */
#define DMR_PULSE_BURST_SAMPLES 1320
/** A switch later than this after its time counts as late, us */
#define DMR_PULSE_LATE_US 200
/** Longest guard accepted, us (the slot has 1250 us each side) */
#define DMR_PULSE_GUARD_MAX_US 10000

struct dmrPulseTimes {
    int32_t onUs;  /**< Keyed on, from the period's start (may be < 0) */
    int32_t offUs; /**< Keyed off */
};

/**
 * When to key on and off for one period.
 *
 * @param t: the times.
 * @param offsetUs: added to both, for the transmitter's delay beyond what
 * the audio path reports (negative: earlier).
 * @param guardUs: on this long before the first symbol, off this long after
 * the last, limited to DMR_PULSE_GUARD_MAX_US.
 */
void dmrPulse_times(struct dmrPulseTimes *t, int32_t offsetUs,
                    uint32_t guardUs);

/*
 * Soft edges (C62_DMR_TX_RAMP): the amplifier's bias is stepped along a
 * raised cosine through the guard before the first symbol and after the
 * last, instead of the amplifier going on and off in one step (the hard
 * edge spreads sideways as thin streaks on a waterfall). The steps lie
 * wholly inside the guards, never over a symbol.
 */

/** Most steps in a ramp */
#define DMR_PULSE_RAMP_MAX_STEPS 10
/** The bias is set to zero this long before the amplifier is keyed, us */
#define DMR_PULSE_RAMP_PRE_US 100
/** Most events one period needs: the key on and off, the zero, 2 ramps */
#define DMR_PULSE_MAX_EVENTS (3 + 2 * DMR_PULSE_RAMP_MAX_STEPS)

enum dmrPulseKind {
    DMR_PULSE_PA_ON,  /**< Key the amplifier */
    DMR_PULSE_PA_OFF, /**< Unkey it */
    DMR_PULSE_BIAS,   /**< Set the amplifier bias to level */
};

struct dmrPulseEvent {
    int32_t us;   /**< From the period's start, as dmrPulseTimes */
    uint8_t kind; /**< enum dmrPulseKind */
    uint8_t level;
};

/**
 * @return step k of n of a rising raised-cosine ramp to full, 0 at k = 0.
 */
uint8_t dmrPulse_rampLevel(unsigned k, unsigned n, uint8_t full);

/**
 * The events of one period, in order of time. With no ramp (steps 0 or
 * rampUs 0) just the key on and off. With one: the bias to zero, the key
 * on, the bias up in steps over the guard, then down in steps to zero
 * over the other guard, then the key off.
 *
 * @param ev: where, room for DMR_PULSE_MAX_EVENTS.
 * @param t: the key times (dmrPulse_times()).
 * @param rampUs: the ramp's length, limited to guardUs.
 * @param steps: levels in a ramp, limited to DMR_PULSE_RAMP_MAX_STEPS.
 * @param guardUs: the guard the times were made with.
 * @param full: the bias at full power.
 * @return the number of events.
 */
unsigned dmrPulse_events(struct dmrPulseEvent *ev, const struct dmrPulseTimes *t,
                         uint32_t rampUs, unsigned steps, uint32_t guardUs,
                         uint8_t full);

/** What the switches did in a call, for the log at its end */
struct dmrPulseStats {
    uint32_t switches; /**< Done */
    uint32_t ons;      /**< Of them on */
    uint32_t offs;     /**< Of them off */
    uint32_t late;     /**< More than DMR_PULSE_LATE_US after their time */
    uint32_t dropped;  /**< Not done: their time had long passed */
    int32_t onMin;     /**< On, from the buffer hand-over, us */
    int32_t onMax;
    int32_t offMin;    /**< Off, from the buffer hand-over, us */
    int32_t offMax;
    uint32_t lateMax;  /**< Latest after its time, us */
    uint32_t durMax;   /**< Longest switch (the bus transaction), us */
    uint32_t biases;   /**< Bias steps done (C62_DMR_TX_RAMP) */
    uint32_t biasLate; /**< Of them more than DMR_PULSE_LATE_US late */
    uint32_t biasDurMax; /**< Longest, us */
};

/** Clear. */
void dmrPulseStats_reset(struct dmrPulseStats *s);

/**
 * Count a switch.
 *
 * @param s: the statistics.
 * @param on: on, else off.
 * @param relUs: its time, from the buffer hand-over.
 * @param lateUs: after the time it was meant for (0 if on time).
 * @param durUs: how long it took.
 */
void dmrPulseStats_add(struct dmrPulseStats *s, int on, int32_t relUs,
                       uint32_t lateUs, uint32_t durUs);

/** Count a bias step. */
void dmrPulseStats_addBias(struct dmrPulseStats *s, uint32_t lateUs,
                           uint32_t durUs);

#ifdef __cplusplus
}
#endif

#endif /* OPENRTX_DMR_PULSE_H */
