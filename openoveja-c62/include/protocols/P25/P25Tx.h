/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenOveja-c62 Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef OPENRTX_P25_TX_H
#define OPENRTX_P25_TX_H

#include <stdbool.h>
#include <stdint.h>
#include "protocols/P25/P25Link.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * P25 Phase 1 frames as sent, built for the receiver's tests (and a
 * transmitter to come): one dibit a symbol (01 is +3, 00 +1, 10 -1,
 * 11 -3), sync, NID and status symbols included.
 */

/** Status symbol sent: "unknown", as a subscriber unit sends */
#define P25_TX_STATUS 2

#ifndef C62_P25_TX_TG
#define C62_P25_TX_TG 1
#endif
#ifndef C62_P25_TX_SRC
#define C62_P25_TX_SRC 1
#endif
/* The NAC sent when none is heard on the channel */
#ifndef C62_P25_TX_NAC
#define C62_P25_TX_NAC 0x293
#endif

#define P25_TX_ID_MAX 16777215u /**< Largest 24-bit radio ID */

/** @return the talkgroup called, from its setting (0: the built-in one) */
static inline uint16_t p25Tx_talkgroup(uint16_t setting)
{
    return (setting != 0) ? setting : (uint16_t)C62_P25_TX_TG;
}

/** @return this radio's ID, from its setting (0: the built-in one) */
static inline uint32_t p25Tx_radioId(uint32_t setting)
{
    return (setting != 0) ? (setting & P25_TX_ID_MAX) :
                            (uint32_t)C62_P25_TX_SRC;
}

/** Encryption sync: message indicator, algorithm, key */
struct p25TxCrypt {
    uint8_t mi[9];
    uint8_t algId; /**< P25_ALG_CLEAR for none */
    uint16_t keyId;
};

/**
 * A group voice channel user link control word (LCO 0).
 *
 * @param opts: service options (0x80 emergency, 0x40 encrypted).
 */
void p25Tx_lcGroup(uint16_t tg, uint32_t src, uint8_t opts, uint8_t lc[9]);

/**
 * A unit to unit voice channel user link control word (LCO 3).
 */
void p25Tx_lcUnit(uint32_t dst, uint32_t src, uint8_t opts, uint8_t lc[9]);

/** @return the symbols written: P25_HDU_SYMBOLS */
unsigned p25Tx_hdu(uint16_t nac, uint16_t tg, uint8_t mfid,
                   const struct p25TxCrypt *crypt, uint8_t *out);

/**
 * An LDU1: nine voice frames (144 bits each, codeword order, one bit a
 * byte) and the link control.
 */
unsigned p25Tx_ldu1(uint16_t nac, const uint8_t lc[9],
                    const uint8_t voice[P25_LDU_VOICE][P25_IMBE_BITS],
                    uint8_t *out);

/** An LDU2: nine voice frames and the encryption sync */
unsigned p25Tx_ldu2(uint16_t nac, const struct p25TxCrypt *crypt,
                    const uint8_t voice[P25_LDU_VOICE][P25_IMBE_BITS],
                    uint8_t *out);

/**
 * IMBE silence: a voice frame (144 bits, codeword order, one bit a byte)
 * that plays as quiet, for a frame the speech encoder has not given in time
 * or a call sent with no speech.
 */
void p25Tx_silence(uint8_t voice[P25_IMBE_BITS]);

#define P25_TX_SPEECH_MAX 16   /**< Speech frames held: 320 ms */
#define P25_TX_SPEECH_MARGIN 3 /**< Frames kept in hand: 60 ms */

/**
 * The speech frames waiting for their LDU. An LDU takes its nine frames at
 * once, when it is built, and the builds come 160 or 200 ms apart (40 ms
 * modulator periods): with no frames in hand, one comes short every other
 * LDU and each shortage is a 20 ms hole in the speech. Here a short LDU
 * (at the start, or after a late encoder) sends its silence first, its
 * speech at the end, and keeps P25_TX_SPEECH_MARGIN frames in hand, so that
 * the speech then runs on without a gap.
 */
struct p25TxSpeech {
    uint8_t frame[P25_TX_SPEECH_MAX][P25_IMBE_BITS / 8]; /**< Packed */
    uint8_t head;
    uint8_t count;
    bool filling;       /**< No speech sent since the start or a shortage */
    uint16_t shortLdus; /**< LDUs padded before the end (the first too) */
};

/** Empty, for a new call */
void p25TxSpeech_reset(struct p25TxSpeech *s);

/** @return true if no more frames fit */
bool p25TxSpeech_full(const struct p25TxSpeech *s);

/** Add a speech frame (144 bits, codeword order, one bit a byte) */
void p25TxSpeech_push(struct p25TxSpeech *s, const uint8_t bits[P25_IMBE_BITS]);

/**
 * The next LDU's nine voice frames: speech, silence where it is short.
 *
 * @param last: no more speech will come (the call's end): the frames left
 * go first and silence after them, none kept back.
 * @return the speech frames used.
 */
unsigned p25TxSpeech_ldu(struct p25TxSpeech *s, bool last,
                         uint8_t voice[P25_LDU_VOICE][P25_IMBE_BITS]);

/** Key-up preamble length: 80 ms */
#define P25_TX_PREAMBLE_SYMBOLS 384

/**
 * A preamble before the HDU, while the transmitter settles: +3 and -3 in
 * turn, as MMDVM's P25 transmitter keys up (its TX delay), so that the
 * receiver's levels and symbol clock are set when the HDU comes.
 *
 * @return the symbols written: n.
 */
unsigned p25Tx_preamble(unsigned n, uint8_t *out);

unsigned p25Tx_tdu(uint16_t nac, uint8_t *out);
unsigned p25Tx_tdulc(uint16_t nac, const uint8_t lc[9], uint8_t *out);

/**
 * A TSDU of 1 to 3 trunking blocks: their first 10 bytes given, the CRC
 * and the last block flag set here.
 *
 * @param out: room for 360 symbols.
 */
unsigned p25Tx_tsdu(uint16_t nac, const uint8_t (*tsbk)[P25_TSBK_BYTES],
                    unsigned n, uint8_t *out);

#ifdef __cplusplus
}
#endif

#endif /* OPENRTX_P25_TX_H */
