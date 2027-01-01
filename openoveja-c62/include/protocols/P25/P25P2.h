/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenOveja-c62 Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef OPENRTX_P25_P2_H
#define OPENRTX_P25_P2_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * P25 Phase 2 (TDMA) outbound receiver: H-DQPSK at 6000 symbols/s from the
 * 48 kHz output of the FM discriminator (the radio's flat RX audio).
 *
 * Each symbol is a phase step of 1/4 or 3/4 of pi, either way: through the
 * discriminator, the frequency integrated over the symbol. Two samples are
 * averaged into one (24 kHz, 4 per symbol), integrated over 4 and decided
 * modulo a turn (8/3 of the outer level), as P25Demod.h reads LSM.
 *
 * The channel is cut in timeslots of 180 symbols (30 ms), 12 to a
 * superframe, alternating between the two logical channels (the slots of
 * the grants, 0 and 1). Each timeslot starts with 20 symbols of ISCH: the
 * sync (S-ISCH) in timeslots 2, 3, 6, 7, 10 and 11, else a codeword giving
 * the timeslot's number (I-ISCH). The burst after it is scrambled with a
 * sequence of the superframe's 2160 symbols, seeded by the system's WACN,
 * system ID and NAC; its type (DUID) is in 4 symbols, sent clear. A voice
 * burst carries 4 (4V) or 2 (2V) AMBE+2 half rate frames of 72 bits, in
 * the layout of DMR's (DmrVoice.h).
 *
 * The other bursts carry MAC messages: on the FACCH (a whole timeslot)
 * 144 bits in RS(45,26), on the SACCH 168 bits in RS(52,30), both from
 * RS(63,35) over GF(64), then a CRC-12. MAC_PTT starts a transmission (who
 * talks, to which group, its encryption), MAC_END_PTT ends it; MAC_ACTIVE,
 * MAC_HANGTIME and MAC_IDLE carry messages: who talks on the channel, and
 * trunking messages as the control channel sends them (grant updates,
 * neighbour sites).
 *
 * The frame sync, ISCH and DUID codes, the burst layout, the scrambling
 * sequence and the MAC layout are as OP25 (boatbod/op25, GPLv3) reads
 * them, and were checked on recordings of a Phase 2 voice channel.
 */

#define P25P2_IN_RATE 48000
#define P25P2_SPS 4            /* Samples per symbol at 24 kHz */
#define P25P2_SLOT_SYMBOLS 180 /* A timeslot */
#define P25P2_SUPERFRAME_SLOTS 12
#define P25P2_SYNC_SYMBOLS 20
#define P25P2_FRAME_BITS 72 /* An AMBE+2 frame, with its FEC */
#define P25P2_HISTORY 256   /* Integrated samples kept, power of 2 */
/** Timeslots in a row without a sync before the lock goes */
#define P25P2_MISSED_SLOTS 12

#define P25P2_SYNC 0x575D57F7FFULL /* 20 symbols, +3 and -3 only */
#define P25P2_MAC_FAST 18          /**< Bytes of a FACCH MAC message */
#define P25P2_MAC_SLOW 21          /**< Bytes of a SACCH MAC message */

/** Burst types (DUID) */
enum p25p2Duid {
    P25P2_DUID_4V = 0,
    P25P2_DUID_SACCH_S = 3, /**< Scrambled */
    P25P2_DUID_LCCH_S = 4,
    P25P2_DUID_2V = 6,
    P25P2_DUID_FACCH_S = 9,
    P25P2_DUID_SACCH = 12,
    P25P2_DUID_LCCH = 13,
    P25P2_DUID_FACCH = 15,
};

enum p25p2EventType {
    P25P2_EV_LOCK,  /**< Lock gained or lost */
    P25P2_EV_BURST, /**< A timeslot read */
    P25P2_EV_VOICE, /**< A voice frame */
    P25P2_EV_MAC,   /**< A MAC message, CRC checked */
};

/** MAC PDU types: the top 3 bits of its first byte */
enum p25p2MacPdu {
    P25P2_MAC_SIGNAL = 0,
    P25P2_MAC_PTT = 1,
    P25P2_MAC_END_PTT = 2,
    P25P2_MAC_IDLE = 3,
    P25P2_MAC_ACTIVE = 4,
    P25P2_MAC_HANGTIME = 6,
};

struct p25p2Event {
    enum p25p2EventType type;
    union {
        struct {
            bool locked;
        } lock;
        struct {
            uint8_t slot;    /**< In the superframe, 0 to 11 */
            uint8_t channel; /**< Logical channel, 0 or 1 */
            int8_t duid;     /**< enum p25p2Duid, -1 if not decoded */
        } burst;
        struct {
            const uint8_t *bits; /**< 72 bits, one a byte, descrambled */
            const uint8_t *soft; /**< Each bit's reliability, 0 to 255 */
            uint8_t channel;
        } voice;
        struct {
            const uint8_t *bytes; /**< P25P2_MAC_FAST or _SLOW, CRC off */
            uint8_t len;
            uint8_t channel;
        } mac;
    } u;
};

typedef void (*p25p2EventFn)(void *user, const struct p25p2Event *ev);

struct p25p2Rx {
    /* 24 kHz, integrated over a symbol */
    float pending;
    bool havePending;
    float box[P25P2_SPS];
    unsigned boxPos;
    float hist[P25P2_HISTORY];
    uint32_t n; /**< Samples integrated so far */

    /* Sync search */
    bool candidate;
    uint32_t candidateEnd;
    uint32_t peakAt; /**< First symbol's sample */
    float peakScore, peakLevel, peakDc;
    bool peakInverted;

    /* The timeslot being read */
    bool locked;
    bool inverted;
    float level, dc;
    uint32_t slotStart;              /**< Sample of its first symbol */
    uint32_t pendingStart;           /**< The next one's, from its sync */
    bool pendingValid;
    unsigned next;                   /**< Next symbol to read */
    unsigned missed;                 /**< Timeslots since the last sync */
    int8_t slotId;                   /**< In the superframe, -1 not known yet */
    uint8_t dibits[P25P2_SLOT_SYMBOLS];
    uint8_t rel[P25P2_SLOT_SYMBOLS]; /**< Reliability of each dibit's
                                          bits: high nibble b1, low b0 */

    /* Descrambling */
    uint8_t mask[P25P2_SUPERFRAME_SLOTS * P25P2_SLOT_SYMBOLS];
    bool maskValid;

    /* Statistics */
    uint32_t syncs;
    uint32_t slots;
    uint32_t ischBad;
    uint32_t voiceFrames;
    uint32_t macGood, macBad;

    p25p2EventFn onEvent;
    void *user;
};

/**
 * Initialise.
 *
 * @param onEvent: called for each event, from p25p2_process().
 * @param user: passed to onEvent.
 */
void p25p2_init(struct p25p2Rx *r, p25p2EventFn onEvent, void *user);

/**
 * Forget the signal (retune). The scrambling sequence stays.
 */
void p25p2_reset(struct p25p2Rx *r);

/**
 * Set the system the channel belongs to (from its control channel): the
 * scrambling sequence.
 */
void p25p2_setSystem(struct p25p2Rx *r, uint32_t wacn, uint16_t sysid,
                     uint16_t nac);

/**
 * Process discriminator samples.
 *
 * @param samples: 48 kHz samples.
 * @param n: number of samples.
 */
void p25p2_process(struct p25p2Rx *r, const int16_t *samples, unsigned n);

/** Up to this many trunking messages read from one MAC message */
#define P25P2_MAC_TSBKS 3

/** What a MAC message says */
struct p25p2Mac {
    uint8_t pdu; /**< enum p25p2MacPdu */
    /* MAC_PTT, MAC_END_PTT */
    uint32_t src;  /**< 24 bits; 0xFFFFFF in MAC_END_PTT: not given */
    uint16_t group;
    uint8_t algId; /**< MAC_PTT: 0x80 clear */
    uint16_t keyId;
    /* Who talks on the channel (GRP_V_CH_USR, UU_V_CH_USR) */
    bool user;
    bool userGroup;   /**< A group call (else unit to unit) */
    uint8_t userOpts; /**< Service options: 0x40 encrypted, 0x80 emergency */
    uint32_t userDst; /**< Group or unit */
    uint32_t userSrc;
    /* Trunking messages, as the control channel's trunking blocks
     * (P25Trunk.h): opcode, MFID 0, 8 bytes, the CRC not filled */
    uint8_t nTsbk;
    uint8_t tsbk[P25P2_MAC_TSBKS][12];
};

/**
 * Read a MAC message (P25P2_EV_MAC).
 *
 * @return false for a PDU not read here (MAC_SIGNAL, reserved).
 */
bool p25p2_parseMac(const uint8_t *bytes, unsigned len, struct p25p2Mac *m);

/** Encode a MAC message into a timeslot's 180 dibits (for tests): its
 *  ACCH symbols; fast for the FACCH, else the SACCH */
void p25p2_macEncode(const uint8_t *bytes, bool fast,
                     uint8_t dibits[P25P2_SLOT_SYMBOLS]);

/* Codes, for the receiver and tests */

/**
 * The scrambling sequence of a system: 2160 dibits, for the superframe's
 * timeslots one after the other, 180 each (the first 10 of a timeslot's
 * symbols are not scrambled, so its dibit k >= 10 takes
 * mask[slot * 180 + k - 10]).
 */
void p25p2_mask(uint32_t wacn, uint16_t sysid, uint16_t nac,
                uint8_t mask[P25P2_SUPERFRAME_SLOTS * P25P2_SLOT_SYMBOLS]);

/** The I-ISCH codeword of a value (0 to 127), 40 bits */
uint64_t p25p2_ischEncode(unsigned value);

/**
 * Decode an ISCH.
 *
 * @param cw: its 20 dibits, the first in the highest bits.
 * @param errors: bit errors corrected, or NULL.
 * @return the I-ISCH value (0 to 127), -2 for the S-ISCH (sync), -1 if
 * neither.
 */
int p25p2_ischDecode(uint64_t cw, int *errors);

/** The DUID codeword of a burst type: 8 bits, sent as 4 dibits */
uint8_t p25p2_duidEncode(unsigned duid);

/** @return the burst type of a DUID codeword, -1 if not decoded */
int p25p2_duidDecode(uint8_t cw);

/** The logical channel (0 or 1) of a timeslot of the superframe */
uint8_t p25p2_channelOf(unsigned slot);

/** Where the voice frames of a burst start, in symbols of the timeslot */
extern const uint8_t p25p2_voiceAt[4];

#ifdef __cplusplus
}
#endif

#endif /* OPENRTX_P25_P2_H */
