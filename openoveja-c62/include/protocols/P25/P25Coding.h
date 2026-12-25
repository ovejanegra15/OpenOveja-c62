/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenOveja-c62 Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef OPENRTX_P25_CODING_H
#define OPENRTX_P25_CODING_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Project 25 Phase 1 (FDMA) channel coding, TIA-102.BAAA: the codes of the
 * network identifier, the headers, the link control and the trunking
 * blocks. Constants checked against MMDVMHost and OP25; the decoders are
 * our own (soft Viterbi for the trellis codes, Berlekamp-Massey for BCH
 * and Reed-Solomon).
 *
 * Bits are one per byte, 0 or 1, in the order sent, unless said otherwise.
 * Symbols are C4FM levels as the demodulator gives them: +3 is +96, +1 is
 * +32, -1 is -32, -3 is -96 (P25_SYM_UNIT), clipped to +-127. A dibit is
 * two bits, the first one the sign: 01 is +3, 00 is +1, 10 is -1, 11 is -3.
 *
 * The voice frames' own codes (Golay(23,12) and Hamming(15,11) with the
 * PN sequence of IMBE) are left to the vocoder (mbelib-neo).
 */

#define P25_SYM_UNIT 32 /**< Symbol value of a +1 */

/** Data unit IDs (DUID) */
#define P25_DUID_HDU 0x0   /**< Header data unit */
#define P25_DUID_TDU 0x3   /**< Terminator without link control */
#define P25_DUID_LDU1 0x5  /**< Logical link data unit 1 (voice, LC) */
#define P25_DUID_TSDU 0x7  /**< Trunking signalling data unit */
#define P25_DUID_LDU2 0xA  /**< Logical link data unit 2 (voice, ES) */
#define P25_DUID_PDU 0xC   /**< Packet data unit */
#define P25_DUID_TDULC 0xF /**< Terminator with link control */

/** The frame sync, 48 bits, as 24 symbols: +3 is 1, -3 is 0 */
#define P25_SYNC 0x5575F5FF77FFULL
#define P25_SYNC_SYMBOLS 24

/** A NID decoded with more bit errors than this is taken as noise */
#define P25_NID_MAX_ERRORS 6

/**
 * Decode a network identifier: 64 bits, NAC (12), DUID (4), the BCH(63,16)
 * parity (47) and a last bit that is 1 for LDUs only.
 *
 * @param bits: the 64 bits as sent.
 * @param nac: the network access code.
 * @param duid: the data unit ID.
 * @return the bit errors corrected (0 to P25_NID_MAX_ERRORS), -1 if it
 * does not decode or the DUID is not a known one.
 */
int p25_decodeNid(const uint8_t bits[64], uint16_t *nac, uint8_t *duid);

/**
 * Encode a network identifier (for tests and transmitters).
 */
void p25_encodeNid(uint16_t nac, uint8_t duid, uint8_t bits[64]);

/**
 * Golay(24,12,8): 12 data bits first, then 11 parity bits of the (23,12)
 * code with generator 0xC75, then the even parity of the 23.
 */
uint32_t p25_golay24Encode(uint16_t data);

/**
 * Decode a Golay(24,12,8) codeword (up to 3 bit errors corrected).
 *
 * @param data: the 12 data bits, corrected.
 * @return the errors corrected, -1 if not correctable.
 */
int p25_golay24Decode(uint32_t code, uint16_t *data);

/**
 * Golay(18,6,8): Golay(24,12) with the first 6 data bits 0, not sent.
 */
uint32_t p25_golay18Encode(uint8_t data);
int p25_golay18Decode(uint32_t code, uint8_t *data);

/**
 * Hamming(10,6,3): 6 data bits first (bit 9 the first sent), 4 parity.
 */
uint16_t p25_hamming10Encode(uint8_t data);
int p25_hamming10Decode(uint16_t code, uint8_t *data);

/**
 * Reed-Solomon over GF(64) (x^6 + x + 1), shortened from (63, 63 - n + k):
 * k data hexbits first, then n - k parity, roots alpha^1 to alpha^(n-k).
 * P25 uses (24,12,13) for LDU1 and TDULC link control, (24,16,9) for LDU2
 * encryption sync and (36,20,17) for the header.
 */
void p25_rsEncode(uint8_t *hexbits, unsigned n, unsigned k);

/**
 * Decode in place.
 *
 * @return the hexbits corrected, -1 if not correctable.
 */
int p25_rsDecode(uint8_t *hexbits, unsigned n, unsigned k);

/**
 * Decode a whole Reed-Solomon (63, 63 - nroots) codeword over GF(64)
 * (x^6 + x + 1, roots alpha^1 to alpha^nroots), with erasures: the
 * positions known to be wrong or missing (punctured). Hexbit i is the
 * coefficient of x^(62-i). P25 Phase 2 sends its MAC messages in
 * RS(63,35) shortened (leading hexbits 0, not sent) and punctured (trailing
 * parity not sent): RS(45,26) on the FACCH, RS(52,30) on the SACCH.
 *
 * @param hexbits: the 63 hexbits, corrected in place.
 * @param nroots: parity hexbits, at most 40.
 * @param erasures: their positions, nErasures of them.
 * @return the hexbits corrected (erasures included), -1 if not
 * correctable.
 */
int p25_rs63Decode(uint8_t hexbits[63], unsigned nroots,
                   const uint8_t *erasures, unsigned nErasures);

/**
 * The 98 dibits of a trellis coded block (trunking block, packet block)
 * as sent, from the data dibits of the frame.
 */
#define P25_TRELLIS_SYMBOLS 98

/**
 * Rate 1/2 trellis code: 12 bytes (a TSBK, a packet header) into 98
 * symbols, interleaved.
 */
void p25_trellis12Encode(const uint8_t in[12], int8_t sym[98]);

/**
 * Decode a rate 1/2 trellis block, soft decisions (Viterbi).
 *
 * @param sym: the 98 symbols as received.
 * @param out: the 12 bytes.
 * @return the symbols that differ from the decoded block's, as a measure
 * of its errors.
 */
unsigned p25_trellis12Decode(const int8_t sym[98], uint8_t out[12]);

/**
 * Rate 3/4 trellis code: 18 bytes (a confirmed packet's data block).
 */
void p25_trellis34Encode(const uint8_t in[18], int8_t sym[98]);
unsigned p25_trellis34Decode(const int8_t sym[98], uint8_t out[18]);

/**
 * CRC-CCITT of trunking blocks and packet headers: polynomial 0x1021,
 * initial 0, inverted; sent high byte first in the last two bytes.
 *
 * @param n: bytes, the CRC excluded.
 */
uint16_t p25_crc16(const uint8_t *data, unsigned n);

/**
 * @return true if the last two of n bytes are the CRC of the others.
 */
bool p25_crc16Check(const uint8_t *data, unsigned n);

/**
 * Bits of a symbol value: hard decisions.
 */
static inline void p25_symBits(int8_t v, uint8_t *b1, uint8_t *b0)
{
    *b1 = (v < 0) ? 1 : 0;
    int a = (v < 0) ? -v : v;
    *b0 = (a > 2 * P25_SYM_UNIT) ? 1 : 0;
}

/**
 * The symbol value of a dibit, ideal.
 */
static inline int8_t p25_dibitSym(uint8_t dibit)
{
    static const int8_t level[4] = { P25_SYM_UNIT, 3 * P25_SYM_UNIT,
                                     -P25_SYM_UNIT, -3 * P25_SYM_UNIT };
    return level[dibit & 3];
}

#ifdef __cplusplus
}
#endif

#endif /* OPENRTX_P25_CODING_H */
