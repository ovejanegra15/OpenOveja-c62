/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef OPENRTX_KEYRING_H
#define OPENRTX_KEYRING_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * A small keyring of descrambler keys, one table shared by the digital
 * modes. These keys hide meaning from a casual listener but are not secret:
 * the key spaces are tiny (NXDN scrambler 32767, Basic Privacy 255) and the
 * table is kept and loaded as plain text.
 *
 * An entry is { protocol, key ID, algorithm, key }. A caller that decodes a
 * voice frame looks its call's protocol and key ID up here; a miss means an
 * unknown key, so the caller passes the audio through unmodified rather than
 * dropping the call.
 *
 * The table can be reloaded from its source while the radio runs (hot
 * reload): keyring_loadText() replaces every entry at once, so a new key
 * list takes effect on the next voice frame without a restart.
 */

#define KEYRING_MAX_ENTRIES 32
#define KEYRING_KEY_BYTES 32 /**< The longest key (AES-256) */
#define KEYRING_TEA_BYTES 10 /**< TETRA TEA, 80 bits */
#define KEYRING_EP_BYTES 5   /**< DMR Enhanced Privacy, 40 bits */

/** Protocols a key belongs to */
enum keyringProto {
    KEYRING_PROTO_DMR = 0,
    KEYRING_PROTO_NXDN = 1,
    KEYRING_PROTO_P25 = 2,
    KEYRING_PROTO_TETRA = 3,
};

/** Scrambling algorithms */
enum keyringAlg {
    KEYRING_ALG_NONE = 0,
    KEYRING_ALG_NXDN_SCRAMBLER, /**< key: 2 bytes, 15-bit seed, little-endian */
    KEYRING_ALG_MOTO_BP,        /**< key: 1 byte, Basic Privacy index 1..255 */
    KEYRING_ALG_DMR_EP,         /**< key: 5 bytes, Enhanced Privacy 40-bit */
    KEYRING_ALG_TEA1,           /**< key: 10 bytes, TETRA TEA1 80-bit */
    KEYRING_ALG_TEA2,           /**< key: 10 bytes, TETRA TEA2 80-bit */
    KEYRING_ALG_TEA3,           /**< key: 10 bytes, TETRA TEA3 80-bit */
};

struct keyringEntry {
    uint8_t proto;                  /**< enum keyringProto */
    uint8_t keyId;                  /**< The key's ID within its protocol */
    uint8_t alg;                    /**< enum keyringAlg */
    uint8_t keyLen;                 /**< Bytes of key used */
    uint8_t key[KEYRING_KEY_BYTES]; /**< The key, normalised per algorithm */
};

/** \brief Empty the table. */
void keyring_clear(void);

/** \brief Number of entries held. */
size_t keyring_count(void);

/**
 * \brief Add one key.
 *
 * @param proto: enum keyringProto.
 * @param keyId: the key's ID within the protocol.
 * @param alg: enum keyringAlg.
 * @param key: the key bytes (normalised per algorithm).
 * @param keyLen: how many, at most KEYRING_KEY_BYTES.
 * @return false if the table is full or the arguments are out of range.
 */
bool keyring_add(uint8_t proto, uint8_t keyId, uint8_t alg, const uint8_t *key,
                 uint8_t keyLen);

/**
 * \brief Find a key by protocol and ID.
 *
 * @param proto: enum keyringProto.
 * @param keyId: the key's ID.
 * @return the entry, or NULL for an unknown key.
 */
const struct keyringEntry *keyring_lookup(uint8_t proto, uint8_t keyId);

/**
 * \brief The entry at an index, for iterating the whole table.
 *
 * @param index: 0 to keyring_count() - 1.
 * @return the entry, or NULL if the index is out of range.
 */
const struct keyringEntry *keyring_at(size_t index);

/**
 * \brief The key for a call on a channel: the channel list's key for that
 * channel (KEY in the list), then the list's key for every channel, then this
 * table's.
 *
 * @param proto: enum keyringProto.
 * @param keyId: the key ID the call sends (0 where none is sent).
 * @param channel: the channel list index of the channel in use, or -1 for
 * the VFO or a channel not in the list.
 * @return the entry (valid until the next call), or NULL for none.
 */
const struct keyringEntry *keyring_find(uint8_t proto, uint8_t keyId,
                                        int channel);

/**
 * \brief Replace the whole table from plain text (hot reload).
 *
 * One entry per line, `#` begins a comment, blank lines ignored:
 *   <proto> <algorithm> <id> <key>
 * where <proto> is dmr, nxdn, p25 or tetra; <algorithm> is scrambler, bp, ep,
 * tea1, tea2 or tea3; <id> is decimal; and <key> is the scrambler seed
 * (decimal or 0x hex, 1 to 32767), the Basic Privacy index (decimal, 1 to
 * 255), the Enhanced Privacy key (up to 10 hex digits), or the TETRA TEA key
 * (exactly 20 hex digits, 80 bits). On a parse error nothing is changed.
 *
 * @param text: the key list.
 * @return the number of entries loaded, or -1 on a parse error.
 */
int keyring_loadText(const char *text);

#if !defined(__ZEPHYR__)
/**
 * \brief Point the keyring at a text file as its source (host/emulator).
 *
 * @param path: the file's path, kept by reference; NULL clears it.
 */
void keyring_setSource(const char *path);

/**
 * \brief Reload the table from the source file set by keyring_setSource().
 *
 * @return entries loaded, 0 if there is no source, or -1 on an error.
 */
int keyring_reload(void);
#endif

#ifdef __cplusplus
}
#endif

#endif /* OPENRTX_KEYRING_H */
