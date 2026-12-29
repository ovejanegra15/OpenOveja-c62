/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenOveja-c62 Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef OPENRTX_DMR_TX_H
#define OPENRTX_DMR_TX_H

#include <stdbool.h>
#include <stdint.h>
#include "protocols/DMR/DmrDemod.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * DMR bursts to transmit, as a mobile in direct mode (simplex), the way
 * DMR radios send them: mobile station syncs, no CACH (ETSI TS 102 361-1).
 * A call is a voice LC header three times, voice superframes (bursts A to F,
 * the link control embedded in B to E), and a terminator twice.
 */

/* What is sent when the settings (settings_t dmrTx*) hold zero */
#ifndef C62_DMR_TX_TG
#define C62_DMR_TX_TG 1
#endif
#ifndef C62_DMR_TX_SRC
#define C62_DMR_TX_SRC 1
#endif
/* The colour code sent when the settings hold zero (0 to 15) */
#ifndef C62_DMR_TX_CC
#define C62_DMR_TX_CC 1
#endif

/**
 * The frequencies DMR is sent on, Hz: a VHF and a UHF range. The transmitter
 * is never keyed outside them. By default the amateur bands (IARU Region 1);
 * the build sets them (platform/targets/c62/CMakeLists.txt). The radio is
 * rated for 137 to 174 MHz and 390 to 480 MHz: outside them its output
 * filters do not clean the signal.
 */
#ifndef C62_DMR_TX_VHF_MIN
#define C62_DMR_TX_VHF_MIN 144000000u
#endif
#ifndef C62_DMR_TX_VHF_MAX
#define C62_DMR_TX_VHF_MAX 146000000u
#endif
#ifndef C62_DMR_TX_UHF_MIN
#define C62_DMR_TX_UHF_MIN 430000000u
#endif
#ifndef C62_DMR_TX_UHF_MAX
#define C62_DMR_TX_UHF_MAX 440000000u
#endif

static inline bool dmrTx_bandAllowed(uint32_t hz)
{
    return (hz >= C62_DMR_TX_VHF_MIN && hz <= C62_DMR_TX_VHF_MAX)
        || (hz >= C62_DMR_TX_UHF_MIN && hz <= C62_DMR_TX_UHF_MAX);
}
/*
 * C62_DMR_TX_TDMA_DIRECT: 1 sends the TDMA direct mode syncs of timeslot 1
 * or 2, for a radio whose channel is set to dual capacity direct mode (a
 * radio on TS1 does not play TS2); 0 (default) sends the mobile station
 * sync, which carries no timeslot: what radios on an ordinary simplex
 * channel decode. A Motorola R7 on a simplex channel did not decode the
 * TDMA direct mode syncs (2026-12-20).
 */
#ifndef C62_DMR_TX_TDMA_DIRECT
#define C62_DMR_TX_TDMA_DIRECT 0
#endif
#define DMR_TX_ID_MAX 16777215u /**< Largest 24-bit ID */

/** @return the talkgroup called, from its setting (0: the built-in one) */
static inline uint32_t dmrTx_talkgroup(uint32_t setting)
{
    return (setting != 0) ? setting : C62_DMR_TX_TG;
}

/** @return this radio's ID, from its setting (0: the built-in one) */
static inline uint32_t dmrTx_radioId(uint32_t setting)
{
    return (setting != 0) ? setting : C62_DMR_TX_SRC;
}

/** @return the colour code sent, from its setting (CC + 1, 0: CC1) */
static inline uint8_t dmrTx_colourCode(uint8_t setting)
{
    return (setting != 0) ? (uint8_t)((setting - 1) & 0xf)
                          : (uint8_t)(C62_DMR_TX_CC & 0xf);
}

/**
 * @return the timeslot to send in, from the receive filter setting (0 both,
 * 1, 2): with C62_DMR_TX_TDMA_DIRECT 2 for TS2, else 1 (Both sends TS1),
 * without it 0, the mobile station sync with no timeslot.
 */
static inline uint8_t dmrTx_slot(uint8_t slotFilter)
{
#if C62_DMR_TX_TDMA_DIRECT
    return (slotFilter == 2) ? 2 : 1;
#else
    (void)slotFilter;
    return 0;
#endif
}

/** A call's link control: who calls whom */
struct dmrTxCall {
    bool group;   /**< Group call, else private */
    uint32_t dst; /**< Talkgroup or called radio, 24 bits */
    uint32_t src; /**< This radio, 24 bits */
    bool privacy; /**< Encrypted: privacy option and the EMB's PI bit set */
    bool basic;   /**< With privacy: Motorola Basic Privacy, the EMB's PI bit
                       clear (as MOTOTRBO sends it; a set one is muted) */
    uint8_t slot; /**< Sync sent: 1 or 2 TDMA direct mode timeslot, 0 the
                       mobile station sync (no timeslot) */
    bool hytera;  /**< With privacy: Hytera Basic Privacy, the link control's
                       feature set ID 0x68 instead of Motorola's 0x10 (set
                       basic too: its EMB PI bit is clear) */
};

/**
 * A PI header burst (DMR_DT_PI_HEADER): the encryption of the call that
 * follows, as DMRA sends it: algorithm, manufacturer (DMRA), key ID, the
 * first superframe's MI, the called ID, then the CRC (mask 0x6969).
 *
 * @param bits: the burst, 264 bits, one bit per byte.
 * @param cc: colour code, 0 to 15.
 * @param alg: algorithm (DMR_CRYPT_ALG_RC4).
 * @param keyId: key ID.
 * @param mi: message indicator.
 * @param dst: the talkgroup or radio called.
 * @param slot: as dmrTxCall.slot.
 */
void dmrTx_piBurst(uint8_t *bits, uint8_t cc, uint8_t alg, uint8_t keyId,
                   uint32_t mi, uint32_t dst, uint8_t slot);

/**
 * A data burst carrying the link control: the voice LC header
 * (DMR_DT_VOICE_LC_HEADER) or the terminator (DMR_DT_TERMINATOR_LC).
 *
 * @param bits: the burst, 264 bits, one bit per byte.
 * @param cc: colour code, 0 to 15.
 * @param dataType: DMR_DT_VOICE_LC_HEADER or DMR_DT_TERMINATOR_LC.
 * @param call: the call.
 */
void dmrTx_lcBurst(uint8_t *bits, uint8_t cc, uint8_t dataType,
                   const struct dmrTxCall *call);

/**
 * Voice burst n of a superframe: A (0) carries the voice sync, B to E (1 to
 * 4) the embedded link control, F (5) none.
 *
 * @param bits: the burst, 264 bits, one bit per byte.
 * @param cc: colour code, 0 to 15.
 * @param n: 0 to 5.
 * @param call: the call.
 * @param speech: its three AMBE+2 frames, 216 bits, one bit per byte, as
 * sent (dmrTx_silence() for silence).
 */
void dmrTx_voiceBurst(uint8_t *bits, uint8_t cc, unsigned n,
                      const struct dmrTxCall *call, const uint8_t *speech);

/**
 * Three AMBE+2 silence frames, 216 bits.
 */
void dmrTx_silence(uint8_t *speech);

/** Speech frames held (160 ms), each 49 bits before the FEC */
#define DMR_TX_SPEECH_MAX 8
/** Frames kept in hand once the speech is under way: 60 ms */
#define DMR_TX_SPEECH_MARGIN 3
/** Bits of an AMBE+2 frame before its FEC */
#define DMR_TX_AMBE_BITS 49
/** Frames in a voice burst */
#define DMR_TX_BURST_FRAMES 3

/**
 * The speech frames waiting for their burst. A burst takes its three frames
 * when it is built, a period (60 ms) apart, while the encoder makes one
 * every 20 ms and now and then one late: with no frames in hand a late one
 * left a whole burst silent. Here a short burst (at the start, or after a
 * late encoder) sends its silence first, its speech at the end, and keeps
 * DMR_TX_SPEECH_MARGIN frames in hand so that the speech then runs on
 * without a gap. The same as P25's p25TxSpeech.
 */
struct dmrTxSpeech {
    uint8_t frame[DMR_TX_SPEECH_MAX][DMR_TX_AMBE_BITS]; /**< One bit a byte */
    uint8_t head;
    uint8_t count;
    bool filling;          /**< No speech sent since the start or a shortage */
    uint16_t shortBursts;  /**< Bursts padded with silence before the end */
    uint16_t silentFrames; /**< Frames of silence sent in them */
};

/** Empty, for a new call */
void dmrTxSpeech_reset(struct dmrTxSpeech *s);

/** @return true if no more frames fit */
bool dmrTxSpeech_full(const struct dmrTxSpeech *s);

/** Add a speech frame (49 bits, one bit per byte). */
void dmrTxSpeech_push(struct dmrTxSpeech *s,
                      const uint8_t bits[DMR_TX_AMBE_BITS]);

/**
 * The next burst's three frames: speech, the silence where it is short.
 *
 * @param last: no more speech will come (the call's end): the frames left
 * go first and silence after them, none kept back.
 * @param silent: the silence frame, 49 bits.
 * @param out: the three frames.
 * @return the speech frames used, 0 to 3.
 */
unsigned dmrTxSpeech_burst(struct dmrTxSpeech *s, bool last,
                           const uint8_t silent[DMR_TX_AMBE_BITS],
                           uint8_t out[DMR_TX_BURST_FRAMES][DMR_TX_AMBE_BITS]);

#ifdef __cplusplus
}
#endif

#endif /* OPENRTX_DMR_TX_H */
