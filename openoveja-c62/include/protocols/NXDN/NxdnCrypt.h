/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef OPENRTX_NXDN_CRYPT_H
#define OPENRTX_NXDN_CRYPT_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * NXDN scrambler (cipher type 1, NXDN_CIPHER_SCRAMBLER). Not cryptographic
 * encryption: a 15-bit LFSR keystream XORed over the vocoder bits, defeated
 * by its 32767-value key space. Descrambling is the inverse of scrambling
 * (XOR), so this one function does both.
 *
 * The LFSR is the Fibonacci register of NXDN TS 1-D sections 5.3.1 and
 * 5.4.4.1 (figure 5.3-1): 15 stages, bit 0 the output, bit 0 XOR bit 1 fed
 * into bit 14 on each step. It is seeded with the key and run as one
 * continuous keystream across a superframe: the voice frame at position
 * `pos` (frame * 4 + VCH, 0 to 15) takes the 49 keystream bits starting at
 * offset pos * 49.
 *
 * Algorithm from the NXDN Technical Specification, cross-checked against
 * RadioFoundry's clean-room implementation (MIT) and its spec test vectors;
 * see tests/unit/nxdn_crypt.cpp. Key values are not secret.
 */

#define NXDN_SCRAMBLER_KEY_MAX 0x7FFFu /**< 15-bit key, 1 to 32767 */

/**
 * \brief Scramble or descramble one voice frame's 49 vocoder bits in place.
 *
 * A zero or out-of-range key, or an out-of-range position, leaves the bits
 * untouched (an unknown key passes the call through unmodified).
 *
 * @param key: the 15-bit scrambler key, 1 to 32767; 0 is "no key".
 * @param pos: the frame's position in the superframe, frame * 4 + VCH, 0 to
 * 15.
 * @param ambeD: the 49 vocoder bits, one per char, XORed in place.
 */
void nxdnCrypt_frame(uint16_t key, unsigned pos, char ambeD[49]);

/**
 * \brief A scrambler key from text: up to 5 decimal or 4 hex digits.
 *
 * @param text: the digits; a leading "0x" or "0X" selects hex.
 * @param key: destination, set to the parsed value (0 to 32767).
 * @return false if the text is not a valid key in range 0 to 32767.
 */
bool nxdnCrypt_parseKey(const char *text, uint16_t *key);

#ifdef __cplusplus
}
#endif

#endif /* OPENRTX_NXDN_CRYPT_H */
