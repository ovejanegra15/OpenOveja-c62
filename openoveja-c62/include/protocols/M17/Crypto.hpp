/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenOveja-c62 Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef M17_CRYPTO_H
#define M17_CRYPTO_H

#include <cstdint>
#include <cstddef>

namespace M17
{

/**
 * AES-256 in counter mode for M17 voice streams.
 *
 * The 256 bit key is fixed at build time (M17_AES_KEY_HEX, 64 hex digits). If
 * no valid key was provided at build time, available() returns false and the
 * rest of the firmware behaves exactly as before.
 *
 * Counter block of each stream frame (16 bytes, one AES block per payload):
 *     bytes  0..13 : IV, carried in the META field of the LSF
 *     bytes 14..15 : 15 bit frame number, big endian (end-of-stream bit cleared)
 */
class Crypto
{
public:

    static constexpr size_t IV_SIZE      = 14;  ///< IV size, bytes.
    static constexpr size_t PAYLOAD_SIZE = 16;  ///< Stream frame payload, bytes.

    /// LSF "encryption subtype" value used to signal AES-256.
    static constexpr uint8_t SUBTYPE_AES256 = 2;

    /**
     * @return true if a valid key has been compiled into the firmware.
     */
    static bool available();

    /**
     * Generate a fresh IV for a new transmission. Mixes a boot-relative
     * timestamp, a high resolution cycle counter and an internal PRNG state
     * that evolves on every call, so two transmissions never share an IV.
     *
     * @param iv: output buffer, IV_SIZE bytes.
     */
    static void generateIv(uint8_t *iv);

    /**
     * Encrypt or decrypt (the operation is the same in CTR mode) one stream
     * frame payload in place.
     *
     * @param iv: stream IV, IV_SIZE bytes.
     * @param frameNumber: frame number of the stream frame (top bit ignored).
     * @param payload: PAYLOAD_SIZE bytes, processed in place.
     * @return false, leaving the payload untouched, if no key is available.
     */
    static bool crypt(const uint8_t *iv, uint16_t frameNumber, uint8_t *payload);

    /**
     * Raw AES-256 block encryption with an explicit key. Exposed for the
     * self test only.
     */
    static void aes256EncryptBlock(const uint8_t key[32], const uint8_t in[16],
                                   uint8_t out[16]);
};

}      // namespace M17

#endif // M17_CRYPTO_H
