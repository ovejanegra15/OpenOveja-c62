/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef OPENRTX_NXDN_TRUNK_H
#define OPENRTX_NXDN_TRUNK_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * NXDN Type-C trunking (NEXEDGE), receive only: the control channel's
 * messages (CAC), and following a voice call from the control channel to
 * the traffic channel it is assigned, and back.
 *
 * A call assignment names its traffic channel by a number. A site that
 * uses direct frequency assignment (DFA) says how to turn it into a
 * frequency (SITE_INFO); else the numbers are a table in the system's
 * programming, which no formula gives (OnQ, 2026-12-03: channel 40 on
 * 422.2375, 66 near 422.43125, 78 near 422.50625). That table is learnt:
 * for a number not known yet, the NXDN frequencies of the channel list
 * near the control channel are measured, and tried strongest first; a
 * frequency is kept for the number when the assigned call is heard there,
 * named, on the site's RAN. What is learnt is kept for each site (its
 * control channel tuned), so that roaming back to a site finds it again.
 *
 * The receiver decodes a carrier 6.25 kHz off (a lock alone proves
 * nothing), and a wide-area call is also carried by other sites (another
 * RAN): both are why the call's names and the RAN are checked.
 *
 * Message layouts as DSD-FME decodes them (nxdn_element.c, ISC licence).
 * No hardware here: the NXDN mode measures, and retunes as
 * nxdnTrunk_target() says.
 */

/** Known NXDN frequencies (the channel list) */
#define NXDN_TRUNK_KNOWN 96
/** Channel numbers learnt, of all the sites */
#define NXDN_TRUNK_MAP 64
/** Frequencies tried for one call */
#define NXDN_TRUNK_HUNT 24
/** Candidates within this of the control channel, Hz */
#define NXDN_TRUNK_NEAR_HZ 5000000
/** Candidates weaker than this are not tried, dBm (silent ones read -113
 *  to -118) */
#define NXDN_TRUNK_FLOOR_DBM -111
/** Candidates this much weaker than the strongest are not tried, dB (the
 *  carrier of a call stands out; 2026-12-03: -79 dBm, then -101) */
#define NXDN_TRUNK_SPAN_DB 15
/** A candidate found empty before ranks this much lower each time, dB */
#define NXDN_TRUNK_MISS_DB 4
/** A channel number not found: not looked for again for this long, ms */
#define NXDN_TRUNK_RETRY_MS 2000

/** On a traffic channel: back to the control channel when ... */
#define NXDN_TRUNK_ACQUIRE_MS 1500 /**< ... no lock this long after tuning */
#define NXDN_TRUNK_LOST_MS 800     /**< ... the lock lost this long */
#define NXDN_TRUNK_HANG_MS 2500    /**< ... no voice this long */
#define NXDN_TRUNK_MAX_MS 300000   /**< ... in any case */
/** Trying a frequency: the next one when ... */
#define NXDN_TRUNK_TRY_LOCK_MS 500  /**< ... no lock this long */
#define NXDN_TRUNK_TRY_VOICE_MS 900 /**< ... locked, no voice this long */
/** ... voice on the site's RAN this long, the call not named: taken (not
 *  learnt) */
#define NXDN_TRUNK_TRY_NAME_MS 1200
/** A call left (red, encrypted) is not followed again until its
 *  assignments stop this long */
#define NXDN_TRUNK_SKIP_MS 4000
/** No CAC this long on a control channel tuned away from home: back */
#define NXDN_TRUNK_CC_LOST_MS 6000

/** A control channel message */
struct nxdnCcMsg {
    uint8_t type; /**< NXDN_MSG_x, without the two flag bits */
    /* VCALL_ASSGN, DCALL_ASSGN, and their _DUP */
    bool emergency;
    bool group; /**< Else to a unit */
    uint8_t callType;
    uint16_t src;
    uint16_t dst;
    uint16_t channel; /**< Channel number, or the OFN with DFA */
    /* SITE_INFO, CCH_INFO */
    uint32_t location; /**< Location ID */
    uint16_t cc1, cc2; /**< Control channels (0: none) */
    bool cc1Current;   /**< CCH_INFO: cc1 is the one sending it */
    bool dfa;          /**< SITE_INFO: the site uses DFA */
    uint8_t dfaStep;   /**< Its stepping code */
    uint8_t dfaBase;   /**< Its base frequency code */
};

/**
 * Read a control channel message.
 *
 * @param msg: the message, packed, its type in the first byte (the CAC's
 * bits from bit 8).
 * @param dfa: the site uses DFA (assignments carry an OFN).
 * @param out: the fields its type has.
 * @return false for a type not read here.
 */
bool nxdnTrunk_parse(const uint8_t *msg, bool dfa, struct nxdnCcMsg *out);

enum nxdnTrunkAction {
    NXDN_TRUNK_STAY,    /**< Nothing to do */
    NXDN_TRUNK_FOLLOW,  /**< Tune to nxdnTrunk_target() */
    NXDN_TRUNK_RETURN,  /**< Back to the control channel */
    NXDN_TRUNK_MEASURE, /**< Measure the candidates, then
                             nxdnTrunk_measured() */
};

struct nxdnTrunkMap {
    uint16_t channel;
    uint32_t hz;
    uint32_t site; /**< The site's control channel it was learnt on (homeHz) */
};

struct nxdnTrunk {
    uint32_t ccHz;     /**< The control channel listened to, 0: none */
    uint32_t homeHz;   /**< Where the user tuned */
    bool ccSeen;       /**< A CAC was decoded on ccHz */
    long long lastCac;
    uint8_t ran;       /**< The site's RAN, of its CACs */
    uint32_t location;
    uint16_t cc1, cc2; /**< The site's control channels */
    bool dfa;
    uint32_t dfaBaseHz, dfaStepHz;
    /* Following */
    bool away;             /**< On a traffic channel */
    uint32_t trafficHz;
    struct nxdnCcMsg call; /**< Its assignment */
    long long tunedAt;
    long long lastLock;    /**< Last tick locked, while away */
    long long lastVoice;
    long long firstVoice;  /**< On this frequency, on the site's RAN; 0 */
    bool locked;
    bool everLocked;       /**< On this frequency */
    bool confirmed;        /**< The assigned call was named here */
    /* Finding the call's frequency */
    bool hunting;
    uint32_t cand[NXDN_TRUNK_HUNT];
    int16_t candDbm[NXDN_TRUNK_HUNT];
    uint8_t nCand, candAt;
    bool learnt;      /**< The last follow learnt its channel */
    uint16_t lostCh;  /**< A channel number not found ... */
    long long lostAt; /**< ... then */
    const char *why;  /**< Why it last went back or moved on, for the
                              log */
    /* A call not to follow */
    bool skipOn;
    uint16_t skipDst;
    long long skipLast;

    /* The channel list's frequencies: kept by nxdnTrunk_moveCc() */
    uint32_t known[NXDN_TRUNK_KNOWN];
    uint8_t nKnown;
    bool control[NXDN_TRUNK_KNOWN];   /**< known[i] carries a control
                                           channel: not a candidate */
    uint8_t misses[NXDN_TRUNK_KNOWN]; /**< known[i] found empty, times */
    uint8_t site[NXDN_TRUNK_KNOWN];   /**< known[i]'s site in the list, 0
                                           any */
    uint8_t addingSite;               /**< Of the frequencies added next */

    /* Learnt: kept by nxdnTrunk_init() too */
    struct nxdnTrunkMap map[NXDN_TRUNK_MAP];
    uint8_t nMap;
    uint32_t mapChanges; /**< Counts what was learnt and forgotten */
};

/**
 * Start on a channel the user tuned to. What was learnt is kept, each
 * site's for when it is tuned again.
 *
 * @param hz: its frequency.
 */
void nxdnTrunk_init(struct nxdnTrunk *t, uint32_t hz);

/**
 * Move to another control channel (roaming: another site, or another of the
 * site's): as nxdnTrunk_init(), and the known frequencies stay.
 *
 * @param hz: its frequency.
 */
void nxdnTrunk_moveCc(struct nxdnTrunk *t, uint32_t hz);

/**
 * Add an NXDN frequency of the channel list, a candidate for traffic
 * channels.
 */
void nxdnTrunk_addKnown(struct nxdnTrunk *t, uint32_t hz);

/**
 * Add a control channel of the channel list (NXDN_CHANNEL ... CC): known,
 * never a candidate for traffic channels.
 */
void nxdnTrunk_addControl(struct nxdnTrunk *t, uint32_t hz);

/**
 * The frequencies added from now on belong to one site: on one of its
 * control channels, only its frequencies are candidates for traffic
 * channels (with those of no site).
 *
 * @param site: 1 onwards; 0 no site.
 */
void nxdnTrunk_setSite(struct nxdnTrunk *t, uint8_t site);

/**
 * A control channel message heard (on the control channel).
 *
 * @param msg: read by nxdnTrunk_parse().
 * @param ran: the RAN of its CAC.
 * @param now: tick, ms.
 * @return NXDN_TRUNK_FOLLOW to tune to nxdnTrunk_target(), or
 * NXDN_TRUNK_MEASURE to measure the candidates first.
 */
enum nxdnTrunkAction nxdnTrunk_control(struct nxdnTrunk *t,
                                       const struct nxdnCcMsg *msg, uint8_t ran,
                                       long long now);

/**
 * Learn a channel's frequency kept from before (a table saved for the
 * site): as if found on air.
 */
void nxdnTrunk_restore(struct nxdnTrunk *t, uint16_t channel, uint32_t hz);

/**
 * The frequency of a channel number, if known: DFA, or learnt.
 *
 * @return Hz, 0 if not known.
 */
uint32_t nxdnTrunk_channelHz(const struct nxdnTrunk *t, uint16_t channel);

/**
 * The candidates were measured: try them, strongest first.
 *
 * @param dbm: the level of each of t->cand[], in order.
 * @return NXDN_TRUNK_FOLLOW, or NXDN_TRUNK_STAY if none is strong enough.
 */
enum nxdnTrunkAction nxdnTrunk_measured(struct nxdnTrunk *t, const int16_t *dbm,
                                        long long now);

/**
 * What the receiver does on a traffic channel.
 *
 * @param locked: it has a lock now.
 * @param control: its last frame was a control channel's.
 * @param ranOk: the RAN of its frames is the site's.
 * @param voice: voice frames came.
 * @param now: tick, ms.
 */
void nxdnTrunk_traffic(struct nxdnTrunk *t, bool locked, bool control,
                       bool ranOk, bool voice, long long now);

/**
 * A call named on the traffic channel.
 *
 * @param dst: the group or unit it calls.
 * @param ranOk: on the site's RAN.
 * @return NXDN_TRUNK_FOLLOW for the next candidate, NXDN_TRUNK_RETURN to
 * go back, else NXDN_TRUNK_STAY (the call found).
 */
enum nxdnTrunkAction nxdnTrunk_named(struct nxdnTrunk *t, uint16_t dst,
                                     bool ranOk, long long now);

/**
 * Time passing.
 *
 * @return NXDN_TRUNK_FOLLOW for the next candidate, NXDN_TRUNK_RETURN to
 * go back to nxdnTrunk_target().
 */
enum nxdnTrunkAction nxdnTrunk_tick(struct nxdnTrunk *t, long long now);

/**
 * Leave the call followed (red, or it is encrypted): back to the control
 * channel, and the call not followed again while it goes on.
 *
 * @return NXDN_TRUNK_RETURN if it was following one.
 */
enum nxdnTrunkAction nxdnTrunk_leave(struct nxdnTrunk *t, long long now);

/**
 * @return the frequency to listen on: the traffic channel while away,
 * else the control channel.
 */
uint32_t nxdnTrunk_target(const struct nxdnTrunk *t);

#ifdef __cplusplus
}
#endif

#endif /* OPENRTX_NXDN_TRUNK_H */
