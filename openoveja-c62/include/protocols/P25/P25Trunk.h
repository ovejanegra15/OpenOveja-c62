/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenOveja-c62 Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef OPENRTX_P25_TRUNK_H
#define OPENRTX_P25_TRUNK_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * P25 trunking, receive only: the control channel's trunking blocks
 * (TSBK, TIA-102.AABC), and following a voice call from the control
 * channel to the channel it is granted, and back.
 *
 * A grant names its channel by a 16-bit channel ID: a band (the top 4
 * bits) and a channel number in it. The control channel broadcasts each
 * band's base frequency and spacing (IDEN_UP, IDEN_UP_VU, IDEN_UP_TDMA),
 * so frequencies need no table of our own.
 *
 * Phase 2: the control channel of a Phase 2 system is a Phase 1 one
 * (FDMA, this receiver), and IDEN_UP_TDMA marks the bands whose channels
 * are TDMA, two slots a carrier. A grant to such a channel is a Phase 2
 * call (H-DQPSK, AMBE+2 half rate, P25P2.h), followed once the receiver
 * can (tdmaOk) and the system's IDs (its scrambling) are known. On a Phase
 * 2 voice channel the MAC messages carry trunking messages too
 * (p25Trunk_voiceChannel()): a grant to a talkgroup of a higher priority
 * than the call followed moves there.
 *
 * Talkgroups: the caller may give each its flags (tgFlags, from the
 * channel list): not followed, known encrypted, a priority, listed (with
 * listedOnly, only those are followed).
 *
 * Sites: the neighbour sites (ADJ_STS_BCST) and the site's other control
 * channels (SCCB) are kept, for roaming (p25Trunk_sites()).
 *
 * Message layouts as OP25 decodes them (tk_p25.py). No hardware here: the
 * P25 mode retunes as p25Trunk_target() says.
 */

#define P25_TRUNK_BANDS 16

/** On a voice channel: back to the control channel when ... */
#define P25_TRUNK_ACQUIRE_MS 1500 /**< ... no lock this long after tuning */
#define P25_TRUNK_LOST_MS 800     /**< ... the lock lost this long */
/** ... on a Phase 2 channel (its carrier stops when the calls end) */
#define P25_TRUNK_LOST_TDMA_MS 300
#define P25_TRUNK_HANG_MS 2000  /**< ... no voice this long */
#define P25_TRUNK_END_MS 400    /**< ... this long after a terminator */
#define P25_TRUNK_MAX_MS 300000 /**< ... in any case */
/** A call left (red, encrypted) is not followed again until its grants
 *  stop this long */
#define P25_TRUNK_SKIP_MS 4000
/** Encrypted talkgroups remembered (struct p25Trunk) */
#define P25_TRUNK_ENC_TGS 16
/** Other sites and control channels remembered */
#define P25_TRUNK_SITES 12

/** Talkgroup flags (tgFlags): the priority in the low 4 bits, 0 none */
#define P25_TG_PRIORITY 0x0F
#define P25_TG_SKIP 0x10   /**< Not followed */
#define P25_TG_ENC 0x20    /**< Known encrypted */
#define P25_TG_LISTED 0x40 /**< In the list */

/** TSBK opcodes read here (MFID 0 unless said) */
#define P25_TSBK_GRP_V_CH_GRANT 0x00
#define P25_TSBK_GRP_V_CH_GRANT_UPDT 0x02
#define P25_TSBK_GRP_V_CH_GRANT_UPDT_EXP 0x03
#define P25_TSBK_UU_V_CH_GRANT 0x04
#define P25_TSBK_UU_V_CH_GRANT_UPDT 0x06
#define P25_TSBK_TDMA_SYNC_BCST 0x30
#define P25_TSBK_IDEN_UP_TDMA 0x33
#define P25_TSBK_IDEN_UP_VU 0x34
#define P25_TSBK_SCCB 0x39
#define P25_TSBK_RFSS_STS_BCST 0x3A
#define P25_TSBK_NET_STS_BCST 0x3B
#define P25_TSBK_ADJ_STS_BCST 0x3C
#define P25_TSBK_IDEN_UP 0x3D

#define P25_MFID_MOTOROLA 0x90

/** A band of channels */
struct p25Band {
    bool valid;
    uint8_t slots;      /**< 1 FDMA; 2 (or 4) TDMA slots a carrier */
    uint32_t baseHz;    /**< Channel 0 */
    uint32_t spacingHz;
    int32_t txOffsetHz; /**< Of the units' transmit frequency */
};

/** A voice channel grant */
struct p25Grant {
    bool group;     /**< Else unit to unit */
    bool optsKnown; /**< The message has the service options (updates have
                         none: an encrypted talkgroup is then known from
                         its earlier grants, P25_TRUNK_ENC_TGS) */
    uint8_t opts;   /**< Service options: 0x80 emergency, 0x40 encrypted */
    uint16_t channel;
    uint32_t dst;   /**< Talkgroup or unit */
    uint32_t src;   /**< 0 if the message has none (updates) */
};

/** A trunking block, read */
struct p25Tsbk {
    uint8_t opcode;
    uint8_t mfid;
    /* Grants: up to two (updates carry two) */
    uint8_t nGrants;
    struct p25Grant grant[2];
    /* IDEN_UP, IDEN_UP_VU, IDEN_UP_TDMA */
    uint8_t band;
    struct p25Band bandInfo;
    /* RFSS_STS_BCST, NET_STS_BCST, ADJ_STS_BCST, SCCB */
    uint16_t sysid;
    uint8_t rfss, site;
    uint32_t wacn;
    uint16_t ccChannel;
    uint16_t ccChannel2; /**< SCCB: its second channel, 0 if none */
};

/** Another site, or another control channel of this one */
struct p25Site {
    uint16_t channel; /**< Its control channel */
    uint16_t sysid;
    uint8_t rfss, site;
    bool own;       /**< This site's (SCCB) */
    long long last; /**< Last heard */
};

/**
 * Read a trunking block (CRC checked before).
 *
 * @return false for one not read here.
 */
bool p25Trunk_parseTsbk(const uint8_t tsbk[12], struct p25Tsbk *out);

enum p25TrunkAction {
    P25_TRUNK_STAY,   /**< Nothing to do */
    P25_TRUNK_FOLLOW, /**< Tune to p25Trunk_target() */
    P25_TRUNK_RETURN, /**< Back to the control channel */
};

/** A Phase 2 call granted (not followed) */
struct p25TdmaCall {
    struct p25Grant grant;
    uint32_t hz;
    uint8_t slot;
    long long at; /**< Tick of its last grant, 0 if none */
};

struct p25Trunk {
    uint32_t ccHz; /**< The control channel listened to */
    bool ccSeen;   /**< A TSBK was decoded on it */
    long long lastTsbk;
    uint16_t nac;  /**< Of the control channel */
    struct p25Band band[P25_TRUNK_BANDS];
    bool siteKnown, netKnown;
    uint16_t sysid;
    uint8_t rfss, site;
    uint32_t wacn;
    bool tdmaSite; /**< Phase 2 is on: TDMA bands or a TDMA sync */
    /* Following */
    bool tdmaOk;          /**< Phase 2 calls can be followed (set by the
                               receiver): once the system's IDs are known,
                               as its channels are scrambled with them */
    bool away;            /**< On a voice channel */
    uint32_t trafficHz;
    bool trafficTdma;     /**< A Phase 2 channel */
    uint8_t trafficSlot;  /**< Its slot (logical channel), 0 or 1 */
    struct p25Grant call; /**< Its grant */
    long long tunedAt;
    long long lastLock;
    long long lastVoice;
    long long endedAt; /**< A terminator heard, else 0 */
    bool locked;
    bool everLocked;
    const char *why; /**< Why it last went back, for the log */
    /* A call not to follow */
    bool skipOn;
    uint32_t skipDst;
    long long skipLast;
    /* The last Phase 2 call granted */
    struct p25TdmaCall tdma;
    /* Talkgroups granted encrypted lately, the newest first: their updates
     * are taken as encrypted too */
    uint32_t encTg[P25_TRUNK_ENC_TGS];
    uint8_t nEncTg;
    /* Neighbours and the site's other control channels */
    struct p25Site sites[P25_TRUNK_SITES];
    uint8_t nSites;
    /* Set by the caller (after p25Trunk_init) */
    uint8_t (*tgFlags)(uint32_t tg); /**< A talkgroup's P25_TG_ flags */
    bool listedOnly; /**< Only talkgroups P25_TG_LISTED are followed */
    bool preempted;  /**< The last follow left a call for a priority one */
};

/**
 * Start on a channel the user tuned to. The bands, encrypted talkgroups
 * and sites learnt stay if it is the same one as before.
 */
void p25Trunk_init(struct p25Trunk *t, uint32_t hz);

/**
 * Move to another control channel of the same system (roaming): what was
 * learnt of the system stays (bands, network, sites, encrypted talkgroups),
 * the site is learnt again.
 */
void p25Trunk_moveCc(struct p25Trunk *t, uint32_t hz);

/**
 * The control channels known besides the one listened to: this site's
 * other ones first, then the neighbour sites', the latest heard first.
 *
 * @return how many written to hz (at most max).
 */
unsigned p25Trunk_sites(const struct p25Trunk *t, uint32_t *hz, unsigned max);

/**
 * A trunking message heard on a voice channel (a Phase 2 MAC message):
 * learnt as on the control channel, and a grant to a talkgroup of a higher
 * priority than the call followed moves there.
 *
 * @return P25_TRUNK_FOLLOW to tune to p25Trunk_target().
 */
enum p25TrunkAction p25Trunk_voiceChannel(struct p25Trunk *t,
                                          const struct p25Tsbk *m,
                                          bool hideEncrypted, long long now);

/**
 * Whether a talkgroup is encrypted, as a voice channel says (Phase 2
 * MAC): remembered for its grant updates.
 */
void p25Trunk_noteEncryption(struct p25Trunk *t, uint32_t tg, bool encrypted);

/**
 * The frequency of a channel ID, if its band is known.
 *
 * @param slot: its TDMA slot (0 or 1), or 0xFF on an FDMA channel.
 * @return Hz, 0 if its band is not known.
 */
uint32_t p25Trunk_channelHz(const struct p25Trunk *t, uint16_t channel,
                            uint8_t *slot);

/**
 * A trunking block heard on the control channel.
 *
 * @param follow: voice calls are followed (the settings).
 * @param hideEncrypted: encrypted calls are not followed.
 * @return P25_TRUNK_FOLLOW to tune to p25Trunk_target().
 */
enum p25TrunkAction p25Trunk_control(struct p25Trunk *t,
                                     const struct p25Tsbk *m, uint16_t nac,
                                     bool follow, bool hideEncrypted,
                                     long long now);

/**
 * What the receiver does on a voice channel, once per block of samples.
 *
 * @param locked: it has a lock now.
 * @param voice: voice frames came.
 * @param ended: a terminator came.
 */
void p25Trunk_traffic(struct p25Trunk *t, bool locked, bool voice, bool ended,
                      long long now);

/**
 * Time passing.
 *
 * @return P25_TRUNK_RETURN to go back to the control channel.
 */
enum p25TrunkAction p25Trunk_tick(struct p25Trunk *t, long long now);

/**
 * Leave the call followed (red, or it is encrypted): back to the control
 * channel, and the call not followed again while it goes on.
 *
 * @return P25_TRUNK_RETURN if it was following one.
 */
enum p25TrunkAction p25Trunk_leave(struct p25Trunk *t, long long now);

/**
 * @return the frequency to listen on: the voice channel while away, else
 * the control channel.
 */
uint32_t p25Trunk_target(const struct p25Trunk *t);

#ifdef __cplusplus
}
#endif

#endif /* OPENRTX_P25_TRUNK_H */
