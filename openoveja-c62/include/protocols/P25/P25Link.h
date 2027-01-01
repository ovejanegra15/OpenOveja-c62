/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenOveja-c62 Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef OPENRTX_P25_LINK_H
#define OPENRTX_P25_LINK_H

#include <stdbool.h>
#include <stdint.h>
#include "protocols/P25/P25Coding.h"
#include "protocols/P25/P25Demod.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * P25 Phase 1 receiver, on top of the demodulator: each frame's network
 * identifier (NAC and data unit), then by its data unit
 *
 *  - HDU, the header: talkgroup, encryption (algorithm, key, MI)
 *  - LDU1 and LDU2: nine IMBE voice frames each, handed over one by one as
 *    they come; the link control of LDU1 (who calls whom) and the
 *    encryption sync of LDU2
 *  - TDU and TDULC, the terminators: the call ends
 *  - TSDU: the trunking signalling blocks (TSBK) of a control channel, for
 *    P25Trunk.h
 *  - PDU: the header (its length); alternate multiple block trunking
 *    (MBT) messages go up with their blocks
 *
 * Receive only. Encrypted calls are named, their speech not played: a call
 * joined late holds its voice frames until its LDU says whether it is
 * encrypted (service options of LDU1, algorithm of LDU2).
 *
 * Layout (TIA-102.BAAA): a status symbol after every 35 symbols from the
 * frame's start, the frame padded to a whole number of 36.
 */

/** Frame lengths in symbols sent, status symbols included */
#define P25_HDU_SYMBOLS 396
#define P25_LDU_SYMBOLS 864
#define P25_TDU_SYMBOLS 72
#define P25_TDULC_SYMBOLS 216
#define P25_NID_END 56 /**< The NID's last symbol */
/** The longest frame kept whole (an LDU) */
#define P25_FRAME_MAX P25_LDU_SYMBOLS

#define P25_IMBE_BITS 144 /**< A voice frame, its FEC included */
#define P25_LDU_VOICE 9   /**< Voice frames in an LDU */
#define P25_TSBK_BYTES 12 /**< A trunking block, its CRC included */
#define P25_MBT_BLOCKS 3  /**< MBT data blocks kept */

/** Algorithm ID of clear speech */
#define P25_ALG_CLEAR 0x80
#define P25_ALG_AES256 0x84 /**< AES-256 (OFB), the only one this radio sends */

/** Frames without voice before a call is taken as ended (no TDU) */
#define P25_LINK_CALL_TIMEOUT 3
/** Frames in a row whose NID does not decode before the lock goes */
#define P25_LINK_BAD_FRAMES 3

struct p25Call {
    bool ids;       /**< src and dst are known (link control) */
    bool dstKnown;  /**< dst known (the header has the talkgroup) */
    bool group;     /**< Group call (else to a unit) */
    uint32_t src;   /**< The talking unit, 24 bits */
    uint32_t dst;   /**< Talkgroup (16 bits) or unit (24 bits) */
    uint16_t nac;
    uint8_t mfid;   /**< Manufacturer of the link control */
    bool emergency;
    bool encKnown;  /**< Whether it is encrypted is known */
    bool encrypted;
    uint8_t algId;  /**< P25_ALG_CLEAR if clear or not known */
    uint16_t keyId;
    bool lateEntry; /**< Joined without its header */
};

enum p25EventType {
    P25_EV_LOCK,  /**< Lock gained or lost */
    P25_EV_CALL,  /**< A call started, was named, or ended */
    P25_EV_VOICE, /**< A voice frame */
    P25_EV_TSBK,  /**< A trunking block, CRC checked */
    P25_EV_MBT,   /**< Alternate multiple block trunking message */
};

enum p25CallWhat {
    P25_CALL_START,
    P25_CALL_UPDATE,
    P25_CALL_END,
};

struct p25Event {
    enum p25EventType type;
    uint16_t nac; /**< Of the frame it came in */
    union {
        struct {
            bool locked;
        } lock;
        struct {
            enum p25CallWhat what;
            struct p25Call call;
        } call;
        struct {
            const uint8_t *bits; /**< 144 bits, one a byte, in the order of
                                      the vocoder's codewords c0 to c7 */
            const uint8_t *soft; /**< Each bit's reliability, 0 to 255 */
            uint8_t index;       /**< In the superframe: 0 to 8 LDU1, 9 to
                                      17 LDU2 */
            bool encrypted;
            bool encKnown;       /**< Whether it is encrypted is known */
        } voice;
        struct {
            const uint8_t *block; /**< P25_TSBK_BYTES, the CRC last */
        } tsbk;
        struct {
            const uint8_t *header; /**< 12 bytes, the CRC last */
            const uint8_t *blocks; /**< 12 bytes each */
            uint8_t nBlocks;
        } mbt;
    } u;
};

typedef void (*p25LinkEventFn)(void *user, const struct p25Event *ev);

struct p25Link {
    struct p25Demod demod;
    int8_t sym[P25_FRAME_MAX]; /**< The frame's symbols as received */
    bool locked;
    bool inFrame;              /**< A frame's NID decoded, its symbols coming */
    uint8_t duid;              /**< Of this frame */
    uint16_t nac;              /**< Of this frame, or the last one */
    bool nacKnown;
    unsigned length; /**< Of this frame in symbols, 0 if not known yet */
    uint8_t blocks;  /**< TSBK or PDU blocks decoded in this frame */
    bool lastBlock;  /**< The last TSBK of the frame decoded */
    bool blockBad;   /**< A block of this frame failed its CRC */
    uint8_t pduHeader[12];
    uint8_t pduBlocks[P25_MBT_BLOCKS * 12];
    uint8_t pduWanted;  /**< Data blocks the PDU header announces */
    bool pduMbt;        /**< It is an MBT */
    uint8_t voiceDone;  /**< Voice frames of this LDU handed over */

    bool active;        /**< A call is on */
    struct p25Call call;
    uint8_t idleFrames; /**< Frames since the call's last voice */
    uint8_t badFrames;  /**< In a row, NID not decoded */
    bool control;       /**< The last frame was a control channel's */
    uint32_t unlocked;  /**< Samples since the demodulator lost the sync */

    /* Voice frames held until the call says if it is encrypted */
    uint8_t heldBits[P25_LDU_VOICE][P25_IMBE_BITS];
    uint8_t heldSoft[P25_LDU_VOICE][P25_IMBE_BITS];
    uint8_t heldIndex[P25_LDU_VOICE];
    uint8_t nHeld;
    uint8_t vBits[P25_IMBE_BITS]; /**< The voice frame handed over */
    uint8_t vSoft[P25_IMBE_BITS];

    /* Statistics */
    uint32_t goodFrames;
    uint32_t badFramesTotal;
    uint32_t tsbkGood, tsbkBad;
    uint32_t lsmFrames; /**< Frames read as LSM (P25Demod.h) */
    float error;        /**< Symbol error of the frames, smoothed */
    p25LinkEventFn onEvent;
    void *user;
};

/**
 * Initialise.
 *
 * @param onEvent: called for each event, from p25Link_process().
 * @param user: passed to onEvent.
 */
void p25Link_init(struct p25Link *l, p25LinkEventFn onEvent, void *user);

/**
 * Forget the signal (retune, gap in the samples): a call on ends.
 */
void p25Link_reset(struct p25Link *l);

/**
 * Process discriminator samples.
 *
 * @param samples: 48 kHz samples.
 * @param n: number of samples.
 */
void p25Link_process(struct p25Link *l, const int16_t *samples, unsigned n);

/** For tests, and called by the demodulator */
void p25Link_sync(void *link, const struct p25SyncInfo *s);
enum p25SymAnswer p25Link_symbol(void *link, unsigned k, int8_t value);

/**
 * The symbol index sent of a frame's n-th data symbol (status symbols
 * skipped): n + n / 35.
 */
static inline unsigned p25_dataPos(unsigned n)
{
    return n + n / 35;
}

/**
 * Read a link control word (9 bytes, from LDU1 or TDULC) into a call.
 *
 * @return false for a format not read here.
 */
bool p25Link_parseLc(const uint8_t lc[9], struct p25Call *c);

/** First data bit of each voice frame of an LDU (status symbols skipped) */
extern const uint16_t p25_lduVoiceAt[P25_LDU_VOICE];
/** Where each of a voice frame's 144 bits is sent, from its first */
extern const uint8_t p25_imbeInterleave[P25_IMBE_BITS];

#ifdef __cplusplus
}
#endif

#endif /* OPENRTX_P25_LINK_H */
