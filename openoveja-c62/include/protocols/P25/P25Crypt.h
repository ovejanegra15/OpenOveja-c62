/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenOveja-c62 Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef OPENRTX_P25_CRYPT_H
#define OPENRTX_P25_CRYPT_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * P25 Phase 1 AES voice privacy (ALGID 0x84 AES-256, 0x89 AES-128), as
 * DSD-neo decodes it (p25_lfsr.c, dsd_mbe.c). Known key only: this radio
 * encrypts its own transmissions with a key the operator sets.
 *
 * The 16-byte AES IV is the first 64 bits of the Message Indicator (MI), big
 * endian, followed by the 64 bits of that value advanced once through the
 * P25 LFSR C(x) = x^64 + x^62 + x^46 + x^38 + x^27 + x^15 + 1. AES-OFB gives
 * 15 blocks (240 octets). Over one LDU1+LDU2 superframe (18 IMBE frames)
 * frame f reads 11 octets (88 bits) at the octet offset from
 * p25Crypt_frameOctet(f), XORed over the 88-bit IMBE frame, most significant
 * bit first. The MI for the next superframe is p25Crypt_nextMi().
 */

#define P25_CRYPT_BLOCKS 15        /**< AES-OFB blocks per superframe */
#define P25_CRYPT_OCTETS (P25_CRYPT_BLOCKS * 16) /**< 240 keystream octets */

/**
 * @param mi: a superframe's 64-bit MI.
 * @return the next superframe's (the P25 LFSR, advanced 64 steps).
 */
uint64_t p25Crypt_nextMi(uint64_t mi);

/**
 * The AES keystream for one superframe.
 *
 * @param key: the AES key.
 * @param keyBytes: 16 (AES-128) or 32 (AES-256).
 * @param mi: the superframe's 64-bit MI.
 * @param ks: destination, P25_CRYPT_OCTETS bytes.
 */
void p25Crypt_keystream(const uint8_t *key, size_t keyBytes, uint64_t mi,
                        uint8_t ks[P25_CRYPT_OCTETS]);

/**
 * @param frame: an IMBE frame of the superframe, 0 to 17.
 * @return the keystream octet offset of its 11 octets.
 */
unsigned p25Crypt_frameOctet(unsigned frame);

/**
 * Encrypt (or decrypt, the same) one 88-bit IMBE frame.
 *
 * @param ks: the superframe keystream from p25Crypt_keystream().
 * @param frame: the IMBE frame of the superframe, 0 to 17.
 * @param imbe: the 88 bits, one per byte, XORed in place.
 */
void p25Crypt_applyFrame(const uint8_t ks[P25_CRYPT_OCTETS], unsigned frame,
                         uint8_t imbe[88]);

#ifdef __cplusplus
}
#endif

#endif /* OPENRTX_P25_CRYPT_H */
