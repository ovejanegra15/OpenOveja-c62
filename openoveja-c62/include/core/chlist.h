/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef OPENRTX_CHLIST_H
#define OPENRTX_CHLIST_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Channel list image: the channels of memory mode, and the TETRA talkgroup
 * names, filters and location area names, in one binary image kept apart
 * from the firmware (on the C62, in its own flash area). One firmware then
 * serves everyone, each with their own list.
 *
 * scripts/chlist.py builds an image from a list header, the format of
 * platform/drivers/CPS/cps_io_builtin.c and
 * openrtx/include/protocols/TETRA/TetraIds.h. The image is read in place:
 * names point into it.
 *
 * Layout, little endian, every record 4-byte aligned:
 *
 *   header, 32 bytes:
 *     0  magic "OCHL"
 *     4  u16 version (2; 1 is read too, it has no priorities)
 *     6  u16 header size (32)
 *     8  u32 image size, header included
 *    12  u32 CRC-32 (IEEE) of the bytes after the header
 *    16  u16 channels, u16 filters, u16 identities, u16 location areas,
 *        u16 identity ranges, u16 reserved (0)
 *    28  u32 offset of the string table from the start of the image
 *   then the records, in that order:
 *     channel 20 bytes: u32 rx Hz, u32 tx Hz, u32 name, u8 mode, u8
 *       bandwidth (enum bandwidth), u8 flags (bit 0: receive only, 1:
 *       control channel, 2: traffic channel), u8 rx
 *       tone, u8 tx tone (bit 7: enabled, bits 6-0: CTCSS index), 3 x u8 0
 *     filter 4 bytes: u32 name (filter 1 onwards; 0 is "All")
 *     identity 12 bytes: u32 SSI (bits 0-23) and priority (bits 24-31),
 *       u32 name, u32 filter mask
 *     location area 8 bytes: u16 LA, u16 0, u32 name
 *     identity range 20 bytes: u32 first SSI (bits 0-23) and priority
 *       (bits 24-31), u32 last SSI, u32 name format, u32 base, u32 filter
 *       mask
 *   then the strings, each ending with a NUL; names are offsets into them.
 *
 * DMR contacts, the names of DMR IDs and talkgroups, and the privacy keys of
 * DMR channels follow the image in an extension of their own, so that
 * firmware without them reads the image as before (it stops at the image
 * size). At the image size rounded up to 4:
 *
 *   extension header, 20 bytes:
 *     0  magic "DMRC"
 *     4  u16 version (2), u16 contacts
 *     8  u32 extension size, header included
 *    12  u32 CRC-32 (IEEE) of the bytes after the extension header
 *    16  u16 keys, u16 reserved (0)
 *   then the contacts, 8 bytes each, by ID: u32 ID (bits 0-23; bit 24 for
 *     an NXDN name; bit 25 for a P25 talkgroup, its priority in bits 26-29,
 *     bit 30 not followed, bit 31 encrypted), u32 name
 *   then the keys, 8 bytes each: u16 channel (index, 0 the first), u8 key
 *     ID, 5 bytes of key (DMR Enhanced Privacy, protocols/DMR/DmrCrypt.h)
 *   then their strings, each ending with a NUL; names are offsets into them.
 *
 * A damaged or missing extension leaves the image in use, without contacts.
 *
 * The filters NXDN and P25 talkgroups belong to (the third argument of
 * NXDN_ID, TF() among P25_TG's flags) follow the DMR extension, at its end
 * rounded up to 4, so that firmware without them reads the rest as before:
 *
 *   talkgroup filters header, 16 bytes:
 *     0  magic "TGFM"
 *     4  u16 version (1), u16 entries
 *     8  u32 size, header included
 *    12  u32 CRC-32 (IEEE) of the bytes after the header
 *   then the entries, 8 bytes each, by key: u32 key (the ID with
 *     CHLIST_NXDN_NAME or CHLIST_P25_NAME, as in the DMR extension), u32
 *     filter mask (bit n for filter n of the image's filters)
 *
 * Privacy keys (KEY in a list) follow the talkgroup filters, at their end
 * rounded up to 4; a list with keys always has both extensions before them,
 * empty if need be:
 *
 *   keys header, 16 bytes:
 *     0  magic "KEYS"
 *     4  u16 version (1), u16 entries
 *     8  u32 size, header included
 *    12  u32 CRC-32 (IEEE) of the bytes after the header
 *   then the entries, 12 bytes each: u16 channel (index, 0 the first;
 *     CHLIST_KEY_EVERY for every channel and the VFO), u8 protocol (enum
 *     keyringProto), u8 algorithm (enum keyringAlg), u8 key ID, u8 0, 5 bytes
 *     of key (normalised as in core/keyring.h), u8 0
 *
 * Filter masks: bit n for filter n, bit 0 for an alarm talkgroup, bit 31
 * unused. Priorities: 0 none, 1 (lowest) to 15. A range's
 * name format has exactly one %u (with optional flags and width), given
 * the SSI minus the base.
 */

#define CHLIST_VERSION 2
/** Oldest version read: version 1 has no priorities (bits 24-31 zero) */
#define CHLIST_VERSION_MIN 1
#define CHLIST_HEADER_SIZE 32
/** Filters an image can define, besides "All" */
#define CHLIST_MAX_FILTERS 30

#define CHLIST_RX_ONLY 0x01
/* NXDN: a trunked system's control channel (NXDN_CHANNEL ... CC), one of its
 * traffic channels (TRUNK). Firmware before them reads only bit 0 */
#define CHLIST_CONTROL 0x02
#define CHLIST_TRAFFIC 0x04

struct chlistChannel {
    uint32_t rxHz;
    uint32_t txHz;
    const char *name;
    uint8_t mode;
    uint8_t bandwidth;
    uint8_t flags;
    uint8_t rxTone;
    uint8_t txTone;
    uint8_t toneFlags; /**< CHLIST_RX_DCS... */
    uint16_t spare;    /**< P25: the radio ID's high 16 bits (below) */
};

/*
 * DMR channels: the colour code (CC(n) in the list) + 1 in rxTone, 0 for
 * none: Settings > DMR's colour codes then stay as they are.
 */
/*
 * A P25 channel that transmits (P25_CHANNEL(..., TX, tg, id)) may have its
 * own talkgroup, in rxTone (low byte) and txTone (high byte), and radio ID,
 * in toneFlags (low byte) and spare (high 16 bits). 0: Settings > P25's.
 * Any P25 channel may have a NAC (NAC(0x293)): NAC + 1 in bandwidth's bits
 * 1-7 and flags' bits 3-7, 0 for none; and txHz its own (TX(hz)).
 */

/**
 * The NAC of the list's P25 channel of this name and frequency, if it has
 * one (P25_CHANNEL(..., NAC(0x293))).
 *
 * @param name: the channel's name (state.channel.name).
 * @param hz: its receive frequency.
 * @param nac: its NAC.
 * @return true if it has one.
 */
bool chlist_p25ChannelNac(const char *name, uint32_t hz, uint16_t *nac);

/** A channel's mode for P mode (OPMODE_P25 in rtx.h, as chlist.py) */
#define CHLIST_MODE_P25 6

/** Channel names compared up to this many characters (CPS_STR_SIZE) */
#define CHLIST_NAME_CMP 32

/**
 * The talkgroup and radio ID of the list's P25 channel of this name and
 * frequency, if it has its own.
 *
 * @param name: the channel's name (state.channel.name).
 * @param hz: its frequency.
 * @return false if there is no such channel or it has none: then the
 *         settings' apply.
 */
bool chlist_p25ChannelTx(const char *name, uint32_t hz, uint16_t *tg,
                         uint32_t *id);

/* Tone flags of a channel: its tones are DCS codes, and inverted */
#define CHLIST_RX_DCS 0x01
#define CHLIST_TX_DCS 0x02
#define CHLIST_RX_DCS_INV 0x04
#define CHLIST_TX_DCS_INV 0x08

struct chlistId {
    uint32_t ssi;
    const char *name;
    uint32_t filters;
    uint8_t priority; /**< 0 none, 1 to 15 */
};

struct chlistLa {
    uint16_t la;
    const char *name;
};

struct chlistRange {
    uint32_t first;
    uint32_t last;
    const char *format;
    uint32_t base;
    uint32_t filters;
    uint8_t priority; /**< 0 none, 1 to 15 */
};

/**
 * Use an image. Checks it whole first: without a valid image the list is
 * empty.
 *
 * @param image: start of the image, 4-byte aligned; it must stay readable.
 * @param maxSize: bytes readable from image.
 * @return 0 if the image is used, a negative number saying why not: -1 no
 * image (erased flash), -2 other version, -3 bad size or layout, -4 bad
 * CRC, -5 bad string or name format.
 */
int chlist_open(const void *image, size_t maxSize);

/**
 * Stop using the image: the list is empty.
 */
void chlist_close(void);

/** @return true if an image is in use. */
bool chlist_valid(void);

size_t chlist_channelCount(void);
size_t chlist_filterCount(void); /**< Filters besides "All" */
size_t chlist_idCount(void);
size_t chlist_laCount(void);
size_t chlist_rangeCount(void);

/**
 * Records by index, 0 onwards. Each returns false past the end.
 */
bool chlist_channel(size_t i, struct chlistChannel *out);
const char *chlist_filterName(size_t i); /**< i = 0 is filter 1 */
bool chlist_id(size_t i, struct chlistId *out);
bool chlist_la(size_t i, struct chlistLa *out);
bool chlist_range(size_t i, struct chlistRange *out);

/** @return the number of DMR contacts. */
size_t chlist_dmrCount(void);

/**
 * A DMR contact by index, in ID order.
 *
 * @param i: 0 onwards.
 * @param id: destination, the ID or talkgroup.
 * @param name: destination, its name.
 * @return false past the last one.
 */
bool chlist_dmrContact(size_t i, uint32_t *id, const char **name);

/**
 * Any name of the list (DMR_ID, NXDN_ID, P25_TG) by index, in table order.
 *
 * @param i: 0 onwards.
 * @param key: destination, the ID with its type bits (CHLIST_NXDN_NAME,
 *             CHLIST_P25_NAME and the P25 flags above them).
 * @param name: destination, its name.
 * @return false past the last one.
 */
bool chlist_nameAt(size_t i, uint32_t *key, const char **name);

/**
 * The privacy key of a DMR channel.
 *
 * @param channel: the channel's index, 0 the first.
 * @param key: destination, 5 bytes.
 * @param keyId: destination, the key's ID sent in the PI header.
 * @return false if the channel has no key.
 */
bool chlist_dmrKey(size_t channel, uint8_t key[5], uint8_t *keyId);

/**
 * The name of a DMR ID or talkgroup.
 *
 * @param id: the ID, 24 bits.
 * @return its name, NULL if it has none.
 */
const char *chlist_dmrName(uint32_t id);

/* NXDN names (NXDN_ID) are kept with the DMR ones, this bit set in the ID */
#define CHLIST_NXDN_NAME 0x01000000u

/**
 * The name of an NXDN talkgroup or unit, from the list's NXDN_ID entries.
 *
 * @param id: talkgroup or unit ID, 1 to 65535.
 * @return the name, or NULL if the list has none for it.
 */
const char *chlist_nxdnName(uint32_t id);

/* P25 talkgroups (P25_TG) are kept with the DMR names, this bit set in the
 * ID, their flags above it */
#define CHLIST_P25_NAME 0x02000000u
#define CHLIST_P25_PRIO_SHIFT 26
#define CHLIST_P25_SKIP 0x40000000u
#define CHLIST_P25_ENC 0x80000000u

/**
 * A P25 talkgroup of the list (P25_TG).
 *
 * @param tg: the talkgroup.
 * @param name: its name, or NULL if not wanted.
 * @param priority: its priority (0 none, 1 to 15), or NULL.
 * @param skip: not to be followed, or NULL.
 * @param encrypted: known encrypted, or NULL.
 * @return false if it is not listed.
 */
bool chlist_p25Talkgroup(uint32_t tg, const char **name, uint8_t *priority,
                         bool *skip, bool *encrypted);

/**
 * The filters an NXDN talkgroup or a P25 talkgroup belongs to.
 *
 * @param id: talkgroup, 1 to 65535.
 * @return the filter mask, bit n for filter n; 0 if it is in none.
 */
uint32_t chlist_nxdnFilters(uint32_t id);
uint32_t chlist_p25Filters(uint32_t tg);

/**
 * Whether a filter applies to a mode: some talkgroup of the mode is in it.
 *
 * @param mode: CHLIST_NXDN_NAME or CHLIST_P25_NAME.
 * @param filter: filter number, 1 onwards (0, "All", never applies).
 */
bool chlist_filterUsed(uint32_t mode, size_t filter);

/**
 * Whether a talkgroup's calls pass a filter: always for "All" (0) and for a
 * filter that does not apply to the mode, else only if the talkgroup is in
 * it (an unlisted one is not).
 *
 * @param mode: CHLIST_NXDN_NAME or CHLIST_P25_NAME.
 * @param id: talkgroup, 1 to 65535.
 * @param filter: filter number.
 */
bool chlist_tgPasses(uint32_t mode, uint32_t id, size_t filter);

/**
 * CRC-32 (IEEE 802.3, as zlib's crc32()).
 */
uint32_t chlist_crc32(const void *data, size_t len);

/** A key entry's channel for every channel (and the VFO) */
#define CHLIST_KEY_EVERY 0xffffu

/** \brief Number of privacy keys (KEY entries) in the list. */
size_t chlist_keyCount(void);

/**
 * The privacy key for a call: the channel's own key for this protocol and
 * key ID first, then one for every channel.
 *
 * @param channel: the channel's index, or CHLIST_KEY_EVERY for the VFO (only
 * the keys for every channel).
 * @param proto: enum keyringProto.
 * @param keyId: the key ID the call sends (0 where none is sent).
 * @param alg: destination, enum keyringAlg.
 * @param key: destination, 5 bytes.
 * @return false if there is no such key.
 */
bool chlist_key(size_t channel, uint8_t proto, uint8_t keyId, uint8_t *alg,
                uint8_t key[32]);

/**
 * The index of the channel of this name and mode.
 *
 * @param name: the channel's name, maybe a copy cut short to nameSize - 1
 * characters (as in channel_t).
 * @param nameSize: the size of the buffer it was copied into.
 * @param mode: its opmode.
 * @return the index, or -1 if there is none (or the name is empty).
 */
int chlist_find(const char *name, size_t nameSize, uint8_t mode);

/*
 * Zones (ZONE("Name") in a list) follow the privacy keys, at their end
 * rounded up to 4; a list with zones has the keys (and so the DMR and
 * talkgroup filter extensions) before them, empty if need be:
 *   zones header, 16 bytes:
 *     0  magic "ZONE"
 *     4  u16 version (1), u16 zones
 *     8  u32 size (header included), 12 u32 CRC-32 of what follows
 *   then a record per zone, 8 bytes: u32 name (offset into the names),
 *   u16 first entry, u16 entries; then the entries, u16 channel indexes
 *   (0 the first); then the names, NUL-terminated.
 */

/** \brief Number of zones in the list (0 without any). */
size_t chlist_zoneCount(void);

/** \brief A zone's name, NULL past the last. */
const char *chlist_zoneName(size_t z);

/** \brief Number of channels in a zone. */
size_t chlist_zoneSize(size_t z);

/** \brief The index of a zone's i-th channel in the list, -1 if none. */
int chlist_zoneChannel(size_t z, size_t i);

#ifdef __cplusplus
}
#endif

#endif /* OPENRTX_CHLIST_H */
