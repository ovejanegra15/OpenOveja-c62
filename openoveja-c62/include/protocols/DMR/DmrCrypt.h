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
#define DMR_CRYPT_ALG_AES256 0x25 /**< PI header algorithm: DMRA AES-256 */
#define DMR_CRYPT_MFID 0x10    /**< PI header manufacturer: DMRA */
#define DMR_CRYPT_KEY_BYTES 5
#define DMR_CRYPT_AES_KEY_BYTES 32 /**< AES-256 key */
#define DMR_CRYPT_FRAMES 18    /**< AMBE+2 frames in a superframe */
#define DMR_CRYPT_DROP 256     /**< Keystream bytes dropped */
#define DMR_CRYPT_AES_STREAM 144 /**< Keystream bytes used in a superframe */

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

/*
 * DMRA AES-256 voice privacy (algorithm 0x25, MFID 0x10), as live DMR AES
 * radios do it and DSD-neo decodes it (crypto/dmr_mi.c, dsd_mbe.c). The
 * 16-byte AES IV is the 32-bit MI big-endian then 96 bits from the LFSR
 * x^32 + x^22 + x^2 + x + 1 seeded with the MI. AES-256-OFB gives 10 blocks
 * (160 bytes); the first block is dropped and the next 144 bytes
 * (DMR_CRYPT_AES_STREAM) are the keystream. Frame f of the superframe (0 to
 * 17) XORs the 49 vocoder bits with keystream bits [56*(f+1), 56*(f+1)+49),
 * most significant bit first. Each next superframe steps the MI through the
 * same LFSR 32 times. Known key only; this radio encrypts its own traffic.
 */

/**
 * @param mi: a superframe's MI.
 * @return the next superframe's (the AES LFSR, 32 steps).
 */
uint32_t dmrCrypt_aesNextMi(uint32_t mi);

/**
 * The AES-256 keystream for one superframe.
 *
 * @param key: the 32-byte AES-256 key.
 * @param mi: the superframe's MI.
 * @param stream: destination, DMR_CRYPT_AES_STREAM bytes.
 */
void dmrCrypt_aesKeystream(const uint8_t key[DMR_CRYPT_AES_KEY_BYTES],
                           uint32_t mi, uint8_t stream[DMR_CRYPT_AES_STREAM]);

/**
 * Encrypt (or decrypt, the same) one AMBE+2 frame's 49 bits with AES-256.
 *
 * @param stream: the superframe keystream from dmrCrypt_aesKeystream().
 * @param frame: the frame in the superframe, 0 to 17.
 * @param ambeD: the 49 bits, one per char, XORed in place.
 */
void dmrCrypt_aesFrame(const uint8_t stream[DMR_CRYPT_AES_STREAM],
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

/*
 * Hytera Basic Privacy (HBP): a repeating keystream, not a cipher. The key,
 * 40, 128 or 256 bits (10, 32 or 64 hex digits, 5, 16 or 32 bytes), is read
 * most significant bit first and repeated over a superframe's 18 AMBE+2
 * frames: frame f (0 to 17) XORs its 49 vocoder bits with the repeated key
 * bits [49 f, 49 f + 49), the pattern restarting with each superframe, not
 * with each frame. No MI and no PI header: the call is marked only by the
 * privacy flag of its link control with Hytera's feature set ID 0x68 and no
 * key ID. A received frame equal to AMBE+2's default silence vector is left
 * alone (Hytera sends it unencrypted). Known key only. As DSD-FME decodes it
 * (lwvmobile/dsd-fme, src/dsd_mbe.c, "Hytera BP") and DSD-neo (arancormonk/
 * dsd-neo, src/crypto/crypt-etc.c, hytera_bp_apply_frame49(), tests/core/
 * test_core_hytera_bp_silence.c).
 */
#define DMR_CRYPT_HBP_FID 0x68 /**< Link control feature set ID of Hytera */
#define DMR_CRYPT_HBP_MAX_BYTES 32 /**< The longest key, 256 bits */

/**
 * @param len: a key's length in bytes.
 * @return true for a Hytera Basic Privacy key length: 5, 16 or 32.
 */
bool dmrCrypt_hbpKeyLen(unsigned len);

/**
 * Scramble or descramble (the same) one AMBE+2 frame's 49 bits with Hytera
 * Basic Privacy.
 *
 * @param key: the key, most significant byte first.
 * @param keyLen: its length, 5, 16 or 32 bytes; anything else leaves the
 * bits untouched.
 * @param frame: the frame in the superframe, 0 to 17 (above is 17).
 * @param skipSilence: leave a frame equal to AMBE+2's silence vector alone
 * (when receiving).
 * @param ambeD: the 49 bits, one per char, XORed in place.
 * @return true if the bits were changed.
 */
bool dmrCrypt_hbpFrame(const uint8_t *key, unsigned keyLen, unsigned frame,
                       bool skipSilence, char ambeD[49]);

/**
 * A Hytera Basic Privacy key from text: exactly 10, 32 or 64 hex digits.
 *
 * @param text: the digits.
 * @param key: destination, DMR_CRYPT_HBP_MAX_BYTES.
 * @param keyLen: destination, 5, 16 or 32.
 * @return false if the text is not such a key.
 */
bool dmrCrypt_parseHbpKey(const char *text,
                          uint8_t key[DMR_CRYPT_HBP_MAX_BYTES],
                          uint8_t *keyLen);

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
