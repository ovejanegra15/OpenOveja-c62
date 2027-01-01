/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef OPENRTX_NXDN_STATUS_H
#define OPENRTX_NXDN_STATUS_H

#include <stdbool.h>
#include <stdint.h>
#include "protocols/NXDN/NxdnLink.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * What the NXDN receive mode hears, for the UI: the signal, the call on,
 * and the recent calls. Written by the rtx thread, read with
 * nxdn_getStatus().
 */

#define NXDN_STATUS_RECENT 8
/** A call is shown this long after it ended, ms */
#define NXDN_STATUS_HANG_MS 3000

struct nxdnStatusCall {
    struct nxdnCall call;
    long long start; /**< Tick the call started */
    long long last;  /**< Tick it was last heard, or ended */
    bool active;
};

struct nxdnStatus {
    bool locked;
    bool ranKnown;
    uint8_t ran;
    struct nxdnStatusCall current;
    struct nxdnStatusCall recent[NXDN_STATUS_RECENT]; /**< Newest first */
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
    struct nxdnCall heard;
    /* Trunking (NxdnTrunk.h) */
    bool control;      /**< On a trunked control channel */
    uint32_t followHz; /**< Following a call on this traffic channel */
    uint32_t location; /**< The site's location ID, 0 if not heard */
    bool searching;    /**< Roaming: measuring or trying control channels */
};

/**
 * Copy the current NXDN status.
 */
void nxdn_getStatus(struct nxdnStatus *out);

/**
 * @return the call to show: the one on, else the last one ended within
 * NXDN_STATUS_HANG_MS; NULL if none. Points into status.
 */
const struct nxdnStatusCall *nxdn_shownCall(const struct nxdnStatus *status,
                                            long long now);

/* For the NXDN mode */

/**
 * Clear the status (new frequency, mode change); the recent calls stay.
 */
void nxdnStatus_reset(uint32_t freq);

/**
 * Handle a receiver event.
 *
 * @return false for the speech of a call stopped on the keypad: not played.
 */
bool nxdnStatus_onEvent(const struct nxdnEvent *ev, long long now);

/**
 * Stop the call on (red pressed during it): it is neither shown nor played
 * until it ends, and goes to the recent calls. Called by the UI.
 *
 * @param now: current tick, ms.
 * A call that ended but is still shown is hidden.
 *
 * @return false if no call was on or shown.
 */
bool nxdnStatus_stopCall(long long now);

/**
 * @return how many calls were stopped on the keypad so far (the NXDN mode
 * leaves a followed call when it changes).
 */
uint32_t nxdnStatus_stops(void);

/**
 * Set the trunking figures.
 *
 * @param control: on a trunked control channel.
 * @param tunedHz: the frequency received.
 * @param followHz: the traffic channel of a call followed, else 0.
 * @param location: the site's location ID, 0 if not heard.
 */
void nxdnStatus_setTrunk(bool control, uint32_t tunedHz, uint32_t followHz,
                         uint32_t location);

/**
 * Set whether roaming is measuring or trying control channels (a search),
 * for the screen.
 */
void nxdnStatus_setSearching(bool searching);

/**
 * Ask for a search of the control channels of the list for the strongest
 * site (long 0 on a trunked control channel). Called from the UI.
 */
void nxdnStatus_requestSearch(void);

/**
 * @return a count of the searches asked for: a change asks for one.
 */
uint8_t nxdnStatus_searchRequests(void);

/**
 * What is shown (the NXDN settings).
 *
 * @param ran: the RAN shown, + 1; 0 for any.
 * @param hideEncrypted: encrypted calls not shown, played or saved.
 * @param follow: trunked calls followed to their traffic channel.
 */
void nxdnStatus_setFilter(uint8_t ran, bool hideEncrypted, bool follow);

/**
 * The talkgroup filter: a group call to a talkgroup it refuses is not shown,
 * played or followed.
 *
 * @param passes: whether a talkgroup's calls pass, NULL for all.
 */
void nxdnStatus_setTgFilter(bool (*passes)(uint32_t tg));

/** @return whether a talkgroup's group calls pass the talkgroup filter */
bool nxdnStatus_tgPasses(uint32_t tg);

/**
 * @return whether a call is shown, by the settings.
 */
bool nxdnStatus_wanted(const struct nxdnCall *c);

/**
 * Talkgroup hold (a programmable key): only group calls to this talkgroup
 * pass, until released. 0 releases it.
 */
void nxdnStatus_setHold(uint32_t tg);

/** @return the talkgroup held, 0 if none */
uint32_t nxdnStatus_hold(void);

/**
 * @return the RAN shown + 1, 0 for any.
 */
uint8_t nxdnStatus_ranFilter(void);

/**
 * @return whether trunked calls are followed.
 */
bool nxdnStatus_follow(void);

/** Frequencies the strongest search looks at, at most */
#define NXDN_STRONGEST_MAX 32

/**
 * Ask the NXDN mode for the strongest of these frequencies (# in N mode):
 * the control channels among them if any are known, else all of them.
 */
void nxdnStatus_requestStrongest(const uint32_t *hz, uint8_t n);

/**
 * The NXDN mode takes the search asked for, if any.
 *
 * @param hz: NXDN_STRONGEST_MAX frequencies written here.
 * @return how many, 0 if none was asked for.
 */
uint8_t nxdnStatus_takeStrongestRequest(uint32_t *hz);

/** The NXDN mode's answer: the strongest, 0 if none was heard */
void nxdnStatus_setStrongest(uint32_t hz, int16_t dbm);

/**
 * The answer to the search, once.
 *
 * @return false if there is none (new).
 */
bool nxdnStatus_takeStrongest(uint32_t *hz, int16_t *dbm);

/**
 * Update the receiver figures.
 */
void nxdnStatus_setLink(const struct nxdnLink *l);

#ifdef __cplusplus
}
#endif

#endif /* OPENRTX_NXDN_STATUS_H */
