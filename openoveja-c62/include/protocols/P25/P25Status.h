/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenOveja-c62 Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef OPENRTX_P25_STATUS_H
#define OPENRTX_P25_STATUS_H

#include <stdbool.h>
#include <stdint.h>
#include "protocols/P25/P25Link.h"
#include "protocols/P25/P25Trunk.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * What the P25 receive mode hears, for the UI: the signal, the call on,
 * the recent calls, and on a trunked system its site and the last Phase 2
 * call granted. Written by the rtx thread, read with p25_getStatus().
 */

#define P25_STATUS_RECENT 8
/** A call is shown this long after it ended, ms */
#define P25_STATUS_HANG_MS 3000
/** A Phase 2 grant is shown this long after its last one, ms */
#define P25_STATUS_TDMA_MS 3000

struct p25StatusCall {
    struct p25Call call;
    long long start; /**< Tick the call started */
    long long last;  /**< Tick it was last heard, or ended */
    bool active;
};

struct p25Status {
    bool locked;
    bool nacKnown;
    uint16_t nac;
    struct p25StatusCall current;
    struct p25StatusCall recent[P25_STATUS_RECENT]; /**< Newest first */
    uint8_t nRecent;
    bool recentStopped;   /**< The newest recent call was stopped on the
                             keypad: not shown once more after it */
    uint16_t symbolError; /**< Symbol error, % of the outer level */
    bool inverted;
    uint32_t goodFrames;
    uint32_t badFrames;
    uint32_t tunedHz;
    /** The last call named on tunedHz, hidden by the filters or not: what
     * fast copy reads (core/fast_copy_ids.h) */
    bool heardKnown;
    struct p25Call heard;
    /* Trunking (P25Trunk.h) */
    bool control;      /**< On a trunked control channel */
    uint32_t followHz; /**< Following a call on this voice channel */
    bool siteKnown;
    bool netKnown;
    uint32_t wacn;
    uint16_t sysid;
    uint8_t rfss, site;
    bool tdmaSite;           /**< The site has Phase 2 channels */
    struct p25TdmaCall tdma; /**< The last Phase 2 call granted */
    bool followTdma;         /**< The call followed is on a Phase 2 channel */
    uint8_t followSlot;      /**< ... in this slot, 0 or 1 */
    bool searching;          /**< Roaming: measuring or trying control
                                  channels */
};

/**
 * Copy the current P25 status.
 */
void p25_getStatus(struct p25Status *out);

/**
 * @return the call to show: the one on, else the last one ended within
 * P25_STATUS_HANG_MS; NULL if none. Points into status.
 */
const struct p25StatusCall *p25_shownCall(const struct p25Status *status,
                                          long long now);

/**
 * @return the Phase 2 call granted lately, NULL if none in
 * P25_STATUS_TDMA_MS. Points into status.
 */
const struct p25TdmaCall *p25_shownTdma(const struct p25Status *status,
                                        long long now);

/* For the P25 mode */

/**
 * Clear the status (new frequency, mode change); the recent calls stay.
 */
void p25Status_reset(uint32_t freq);

/**
 * Handle a receiver event.
 *
 * @return false for the speech of a call stopped on the keypad or hidden
 * by the settings: not played.
 */
bool p25Status_onEvent(const struct p25Event *ev, long long now);

/**
 * Stop the call on (red pressed during it): neither shown nor played until
 * it ends. A call that ended but is still shown is hidden.
 *
 * @return false if no call was on or shown.
 */
bool p25Status_stopCall(long long now);

/**
 * @return how many calls were stopped on the keypad so far.
 */
uint32_t p25Status_stops(void);

/**
 * The trunking figures.
 */
void p25Status_setTrunk(const struct p25Trunk *t, uint32_t tunedHz);

/**
 * Set whether roaming is measuring or trying control channels (a search),
 * for the screen.
 */
void p25Status_setSearching(bool searching);

/**
 * Ask for a search of the control channels for the strongest site (long 0
 * on a trunked control channel). Called from the UI.
 */
void p25Status_requestSearch(void);

/**
 * @return a count of the searches asked for: a change asks for one.
 */
uint8_t p25Status_searchRequests(void);

/**
 * What is shown (the P25 settings).
 *
 * @param hideEncrypted: encrypted calls not shown, played or followed.
 * @param follow: trunked calls followed to their voice channel.
 */
void p25Status_setFilter(bool hideEncrypted, bool follow);

/**
 * The talkgroup filter: a group call to a talkgroup it refuses is not shown,
 * played or followed.
 *
 * @param passes: whether a talkgroup's calls pass, NULL for all.
 */
void p25Status_setTgFilter(bool (*passes)(uint32_t tg));

/** @return whether a talkgroup's group calls pass the talkgroup filter */
bool p25Status_tgPasses(uint32_t tg);

/** @return whether a call is shown, by the settings */
bool p25Status_wanted(const struct p25Call *c);

/**
 * Talkgroup hold (a programmable key): only group calls to this talkgroup
 * pass, until released. 0 releases it.
 */
void p25Status_setHold(uint32_t tg);

/** @return the talkgroup held, 0 if none */
uint32_t p25Status_hold(void);

/** @return whether trunked calls are followed */
bool p25Status_follow(void);

/**
 * Follow only the talkgroups of the channel list (P25_TG, not skipped):
 * Settings > P25 > Follow.
 */
void p25Status_setListedOnly(bool listed);

/** @return whether only listed talkgroups are followed */
bool p25Status_listedOnly(void);

/** @return whether encrypted calls are hidden */
bool p25Status_hideEncrypted(void);

/**
 * Update the receiver figures.
 */
void p25Status_setLink(const struct p25Link *l);

#ifdef __cplusplus
}
#endif

#endif /* OPENRTX_P25_STATUS_H */
