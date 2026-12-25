/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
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
    return (setting != 0) ? (uint8_t)((setting - 1) & 0xf) : 1;
}

/** A call's link control: who calls whom */
struct dmrTxCall {
    bool group;   /**< Group call, else private */
    uint32_t dst; /**< Talkgroup or called radio, 24 bits */
    uint32_t src; /**< This radio, 24 bits */
    bool privacy; /**< Encrypted: privacy option and the EMB's PI bit set */
    bool basic;   /**< With privacy: Motorola Basic Privacy, the EMB's PI bit
                       clear (as MOTOTRBO sends it; a set one is muted) */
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
 */
void dmrTx_piBurst(uint8_t *bits, uint8_t cc, uint8_t alg, uint8_t keyId,
                   uint32_t mi, uint32_t dst);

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

#ifdef __cplusplus
}
#endif

#endif /* OPENRTX_DMR_TX_H */
