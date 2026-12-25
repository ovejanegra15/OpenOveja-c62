/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef OPENRTX_NXDN_CODING_H
#define OPENRTX_NXDN_CODING_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * NXDN channel coding (NXDN TS 1-A), for an 80 ms frame of 384 bits, one bit
 * per byte, two per symbol (the sign first):
 *
 *   bits 0 to 19     FSW, the frame sync word
 *   bits 20 to 35    LICH: 8 bits, each the sign of a +3 or -3 symbol
 *   bits 36 to 95    SACCH: 26 bits (structure, RAN, 18 bits of a message),
 *                    CRC-6, 4 tail bits; convolutional code (K = 5, rate
 *                    1/2), 12 of the 72 bits punctured, interleaved 12 x 5
 *   bits 96 to 383   four voice frames (VCH) of 72 bits, AMBE+2 laid out as
 *                    DMR's; or a FACCH1 in place of two of them: 80 bits of
 *                    a message, CRC-12, 4 tail bits; coded the same way,
 *                    48 of 192 bits punctured, interleaved 16 x 9
 *
 * A trunked system's control channel sends, outbound, a CAC in place of
 * the SACCH and the payload:
 *
 *   bits 36 to 335   CAC: 155 bits (structure, RAN, 147 bits of message),
 *                    CRC-16, 4 tail bits; the same convolutional code, 50 of
 *                    350 bits punctured, interleaved 25 x 12
 *   bits 336 to 383  not decoded
 *
 * Everything after the FSW is scrambled: the sign of a symbol inverted
 * where a PN9 sequence has a one.
 *
 * Message bits are packed first bit in the high bit of the first byte, as
 * the layer 3 messages are laid out.
 */

#define NXDN_LICH_AT 20
#define NXDN_SACCH_AT 36
#define NXDN_SACCH_BITS 60
#define NXDN_PAYLOAD_AT 96
#define NXDN_FACCH1_BITS 144
#define NXDN_VCH_BITS 72
#define NXDN_CAC_AT 36
#define NXDN_CAC_BITS 300
#define NXDN_CAC_DATA 155 /**< Structure (2), RAN (6), message (147) */
#define NXDN_CAC_BYTES 20

/** LICH fields */
#define NXDN_RFCT_RCCH 0
#define NXDN_RFCT_RTCH 1
#define NXDN_RFCT_RDCH 2
#define NXDN_RFCT_RTCH_C 3
#define NXDN_FCT_SACCH_NS 0   /**< SACCH not in a superframe: header, end */
#define NXDN_FCT_UDCH 1       /**< User data */
#define NXDN_FCT_SACCH_SS 2   /**< SACCH superframe: voice */
#define NXDN_FCT_SACCH_IDLE 3
#define NXDN_STEAL_FACCH 0    /**< Two FACCH1 */
#define NXDN_STEAL_FACCH1_1 1 /**< FACCH1 first, then two VCH */
#define NXDN_STEAL_FACCH1_2 2 /**< Two VCH, then FACCH1 */
#define NXDN_STEAL_NONE 3     /**< Four VCH */

/** LICH direction bit: set for outbound (from the repeater or site) */
#define NXDN_LICH_OUTBOUND 0x02

/** SACCH structure: which quarter of a superframe's message */
#define NXDN_SR_1_4 3
#define NXDN_SR_2_4 2
#define NXDN_SR_3_4 1
#define NXDN_SR_4_4 0
#define NXDN_SR_SINGLE 0

/** Layer 3 message types */
#define NXDN_MSG_VCALL 0x01
#define NXDN_MSG_VCALL_IV 0x03
#define NXDN_MSG_TX_REL_EX 0x07
#define NXDN_MSG_TX_REL 0x08
#define NXDN_MSG_DCALL_HDR 0x09
#define NXDN_MSG_IDLE 0x10
#define NXDN_MSG_DISC 0x11
/* Trunked control channel (NXDN TS 1-A part 1-E, as DSD-FME decodes them) */
#define NXDN_MSG_VCALL_ASSGN 0x04
#define NXDN_MSG_VCALL_ASSGN_DUP 0x05
#define NXDN_MSG_DCALL_ASSGN_DUP 0x0D
#define NXDN_MSG_DCALL_ASSGN 0x0E
#define NXDN_MSG_SITE_INFO 0x18
#define NXDN_MSG_SRV_INFO 0x19
#define NXDN_MSG_CCH_INFO 0x1A
#define NXDN_MSG_ADJ_SITE_INFO 0x1B

/**
 * Descramble or scramble (the same) a frame in place: bits 20 to 383.
 */
void nxdn_scramble(uint8_t bits[384]);

/**
 * @return the LICH of a frame (descrambled), its 8 bits.
 */
uint8_t nxdn_lich(const uint8_t bits[384]);

/**
 * @return whether a LICH's parity bit is right.
 */
bool nxdn_lichValid(uint8_t lich);

/**
 * Write a LICH into a frame, its parity set.
 */
void nxdn_putLich(uint8_t bits[384], uint8_t lich);

/**
 * Decode the SACCH of a frame (descrambled).
 *
 * @param bits: the frame.
 * @param soft: each bit's reliability, or NULL for all sure.
 * @param out: its 26 bits, packed: structure (2 bits), RAN (6), 18 bits
 * of message.
 * @return true if its CRC is right.
 */
bool nxdn_sacch(const uint8_t bits[384], const uint8_t *soft, uint8_t out[4]);

/**
 * Write a SACCH into a frame.
 *
 * @param in: 26 bits, packed as nxdn_sacch() gives them.
 */
void nxdn_putSacch(uint8_t bits[384], const uint8_t in[4]);

/**
 * Decode a FACCH1.
 *
 * @param bits: the frame.
 * @param soft: each bit's reliability, or NULL.
 * @param at: where it starts: NXDN_PAYLOAD_AT, or NXDN_PAYLOAD_AT + 144.
 * @param out: its 80 bits of message, packed.
 * @return true if its CRC is right.
 */
bool nxdn_facch1(const uint8_t bits[384], const uint8_t *soft, unsigned at,
                 uint8_t out[10]);

/**
 * Write a FACCH1 into a frame.
 */
void nxdn_putFacch1(uint8_t bits[384], unsigned at, const uint8_t in[10]);

/**
 * Decode the CAC of an outbound control channel frame (descrambled).
 *
 * @param bits: the frame.
 * @param soft: each bit's reliability, or NULL.
 * @param out: its 155 bits, packed: structure (2 bits), RAN (6), 147 bits
 * of message.
 * @return true if its CRC is right.
 */
bool nxdn_cac(const uint8_t bits[384], const uint8_t *soft,
              uint8_t out[NXDN_CAC_BYTES]);

/**
 * Write a CAC into a frame (for tests).
 *
 * @param in: 155 bits, packed as nxdn_cac() gives them.
 */
void nxdn_putCac(uint8_t bits[384], const uint8_t in[NXDN_CAC_BYTES]);

/**
 * Write the FSW into a frame.
 */
void nxdn_putFsw(uint8_t bits[384]);

#ifdef __cplusplus
}
#endif

#endif /* OPENRTX_NXDN_CODING_H */
