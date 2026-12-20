/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenOveja-c62 Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef OPENRTX_DMR_CRYPT_H
#define OPENRTX_DMR_CRYPT_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * DMR voice privacy as Motorola's Enhanced Privacy (DMRA, algorithm 0x21):
 * RC4 keyed with the 40-bit key then the 32-bit message indicator (MI), its
 * first 256 bytes dropped, then 7 bytes for each AMBE+2 frame of a
 * superframe (the frame's 49 bits, first bit first, in 7 bytes). The MI of
 * the first superframe is sent in the PI header; each next superframe uses
 * the one before stepped 32 times through the LFSR x^32 + x^4 + x^2 + 1. As
 * DSD-FME decodes it (dsd_mbe.c, dmr_pi.c).
 */

#define DMR_CRYPT_ALG_RC4 0x21 /**< PI header algorithm: DMRA RC4 */
#define DMR_CRYPT_MFID 0x10    /**< PI header manufacturer: DMRA */
#define DMR_CRYPT_KEY_BYTES 5
#define DMR_CRYPT_FRAMES 18    /**< AMBE+2 frames in a superframe */
#define DMR_CRYPT_DROP 256     /**< Keystream bytes dropped */

/*
 * Motorola Basic Privacy (MOTOTRBO): not encryption but a scrambler, one of
 * 255 fixed 16-bit keys chosen by index (1 to 255) and XORed over the
 * vocoder bits, defeated by its 255-value key space. The key index is set
 * by the user, not carried over the air (the PI/flags only mark a call as
 * private). Key table and keystream from DSD-FME (lwvmobile/dsd-fme,
 * include/bp.h and src/dsd_mbe.c); the key values are not secret.
 */
#define DMR_CRYPT_BP_KEYS 255 /**< Key indices 1 to 255 */

/**
 * RC4 keystream.
 *
 * @param key: the key.
 * @param keyLen: its length, bytes.
 * @param drop: keystream bytes skipped first.
 * @param out: destination.
 * @param n: bytes wanted.
 */
void dmrCrypt_rc4(const uint8_t *key, unsigned keyLen, unsigned drop,
                  uint8_t *out, unsigned n);

/**
 * @param mi: a superframe's MI.
 * @return the next superframe's.
 */
uint32_t dmrCrypt_nextMi(uint32_t mi);

/**
 * Encrypt or decrypt (the same) one AMBE+2 frame's 49 bits.
 *
 * @param key: the 40-bit key.
 * @param mi: the superframe's MI.
 * @param frame: the frame in the superframe, 0 to 17.
 * @param ambeD: the 49 bits, one per char, changed in place.
 */
void dmrCrypt_frame(const uint8_t key[DMR_CRYPT_KEY_BYTES], uint32_t mi,
                    unsigned frame, char ambeD[49]);

/**
 * Scramble or descramble (the same) one AMBE+2 frame's 49 bits with
 * Motorola Basic Privacy. An index of 0 or above DMR_CRYPT_BP_KEYS leaves
 * the bits untouched (an unknown key passes the call through unmodified).
 *
 * @param keyIndex: the Basic Privacy key index, 1 to 255.
 * @param ambeD: the 49 bits, one per char, XORed in place.
 */
void dmrCrypt_bpFrame(uint8_t keyIndex, char ambeD[49]);

/**
 * A key from text: hex digits, at most 10; fewer are taken as the low
 * digits of the 40-bit number (12345678 is 0012345678).
 *
 * @param text: the digits.
 * @param key: destination.
 * @return false if the text is not 1 to 10 hex digits.
 */
bool dmrCrypt_parseKey(const char *text, uint8_t key[DMR_CRYPT_KEY_BYTES]);

#ifdef __cplusplus
}
#endif

#endif /* OPENRTX_DMR_CRYPT_H */
