/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenOveja-c62 Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef OPENRTX_AES_H
#define OPENRTX_AES_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * AES-128 and AES-256 (FIPS-197), with an OFB keystream generator used for
 * P25 and DMR voice privacy. No decryption primitive is provided: this radio
 * only enciphers its own transmissions, with a key the operator sets.
 *
 * The block cipher and key schedule follow FIPS-197; the S-box and round
 * constants are the standard tables. Verified against the FIPS-197 and
 * NIST SP 800-38A known-answer vectors in tests/unit/aes.cpp.
 */

#define AES_BLOCK_BYTES 16

/** Key sizes, in bytes. */
#define AES_128_KEY_BYTES 16
#define AES_256_KEY_BYTES 32

/**
 * Output-feedback keystream: E(iv), E(E(iv)), ... concatenated.
 *
 * Standard OFB with a full 16-byte feedback block: block 0 is the cipher of
 * the IV, each next block the cipher of the one before. XOR the output over
 * the plaintext to encrypt (or over the ciphertext to decrypt).
 *
 * @param key: the key.
 * @param keyBytes: AES_128_KEY_BYTES or AES_256_KEY_BYTES; else nothing is
 *                  written.
 * @param iv: the 16-byte initialisation vector.
 * @param out: destination for nblocks * 16 bytes.
 * @param nblocks: keystream blocks wanted.
 */
void aes_ofbKeystream(const uint8_t *key, size_t keyBytes,
                      const uint8_t iv[AES_BLOCK_BYTES], uint8_t *out,
                      unsigned nblocks);

#ifdef __cplusplus
}
#endif

#endif /* OPENRTX_AES_H */
