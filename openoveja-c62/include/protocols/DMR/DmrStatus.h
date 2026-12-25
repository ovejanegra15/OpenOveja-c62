/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenOveja-c62 Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef OPENRTX_DMR_STATUS_H
#define OPENRTX_DMR_STATUS_H

#include <stdbool.h>
#include <stdint.h>
#include "protocols/DMR/DmrLink.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * What the DMR receive mode hears, for the UI: the signal, each timeslot's
 * call, and the recent calls. Written by the rtx thread, read with
 * dmr_getStatus(). The settings' timeslot and colour code filters apply
 * here: a call they exclude is not shown.
 */

/** Recent calls kept */
#define DMR_STATUS_RECENT 8
/** A call is shown this long after it ended, ms */
#define DMR_STATUS_HANG_MS 3000

/** Timeslot filter */
enum dmrSlotFilter {
    DMR_SLOTS_BOTH = 0,
    DMR_SLOTS_1 = 1,
    DMR_SLOTS_2 = 2,
};

struct dmrStatusCall {
    struct dmrCall call;
    long long start; /**< Tick the call started */
    long long last;  /**< Tick it was last heard, or ended */
    bool active;     /**< Still on */
};

struct dmrStatus {
    bool locked;          /**< Locked to a DMR signal */
    enum dmrSync sync;    /**< What sent it: base station, mobile... */
    bool ccKnown;
    uint8_t colourCode;   /**< Of the last burst decoded */
    /** A Tier III control channel was heard (C_ALOHA or C_BCAST, standard
     * FID): a trunked system. Without it: a base station is Tier II (a
     * conventional repeater), a mobile Tier I (direct mode) */
    bool tier3;
    long long lastData;   /**< Tick of the last data or idle burst */
    uint8_t lastDataType; /**< Its data type */
    uint8_t lastDataSlot;
    /** Each timeslot's call (index 1 and 2; 0 for a single transmitter) */
    struct dmrStatusCall slot[3];
    struct dmrStatusCall recent[DMR_STATUS_RECENT]; /**< Newest first */
    uint8_t nRecent;
    bool recentStopped;   /**< The newest recent call was stopped on the
                               keypad: not shown once more after it */
    uint16_t symbolError; /**< Symbol error, % of the outer level */
    bool inverted;        /**< Discriminator polarity found inverted */
    uint32_t goodBursts;
    uint32_t badBursts;
    uint32_t tunedHz;
    /** The last call named on tunedHz, hidden by the filters or not: what
     * fast copy reads (core/fast_copy_ids.h) */
    bool heardKnown;
    struct dmrCall heard;
    /** Talker alias of each timeslot's call (index as slot), "" if none */
    char alias[3][DMR_ALIAS_LEN];
};

/**
 * Copy the current DMR status.
 *
 * @param out: destination.
 */
void dmr_getStatus(struct dmrStatus *out);

/**
 * @return the call to show: the newest active one of a timeslot let
 * through, else the last one ended within DMR_STATUS_HANG_MS; NULL if none.
 * Points into status.
 */
const struct dmrStatusCall *dmr_shownCall(const struct dmrStatus *status,
                                          long long now);

/* For the DMR mode */

/**
 * Clear the status (new frequency, mode change).
 *
 * @param freq: frequency received, Hz.
 */
void dmrStatus_reset(uint32_t freq);

/**
 * Handle a receiver event.
 *
 * @param ev: event.
 * @param now: current tick, ms.
 * @return true if the filters let it through (a call they exclude is
 * false).
 */
bool dmrStatus_onEvent(const struct dmrEvent *ev, long long now);

/**
 * Update the demodulator figures.
 */
void dmrStatus_setDemod(float symbolError, bool inverted, uint32_t good,
                        uint32_t bad);

/**
 * Set the filters (from the settings).
 *
 * @param slots: enum dmrSlotFilter.
 * @param colourCode: 0 for any, else the colour code plus one.
 */
void dmrStatus_setFilter(uint8_t slots, uint8_t colourCode);

/**
 * @return true if the filters let a call through.
 */
bool dmrStatus_wanted(const struct dmrCall *c);

/**
 * Talkgroup hold (a programmable key): only group calls to this talkgroup
 * pass, until released. 0 releases it.
 */
void dmrStatus_setHold(uint32_t tg);

/** @return the talkgroup held, 0 if none */
uint32_t dmrStatus_hold(void);

/**
 * Stop the call shown (red pressed during it): it is neither shown nor
 * played until it ends, and goes to the recent calls. Called by the UI.
 *
 * @param now: current tick, ms.
 * A call that ended but is still shown is hidden.
 *
 * @return false if no call was on or shown.
 */
bool dmrStatus_stopCall(long long now);

#ifdef __cplusplus
}
#endif

#endif /* OPENRTX_DMR_STATUS_H */
