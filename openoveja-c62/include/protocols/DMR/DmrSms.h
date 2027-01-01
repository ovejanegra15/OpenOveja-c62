/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenOveja-c62 Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef DMR_SMS_H
#define DMR_SMS_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Short messages (SMS) of DMR, as sent by the Retevis RT3S (captured from it).
 *
 * The radio sends the text as an IPv4/UDP datagram, in unconfirmed data (data
 * header DPF 2, SAP 4, ETSI TS 102 361-1): a data header burst, then the
 * blocks it announces, each of 12 octets in rate 1/2 data bursts. The last
 * block ends with a 32-bit CRC. The datagram goes to UDP port 4007, and its
 * payload is
 *
 *   00 <n> <flags> <id:2> 04 0d 00 0a 00 <text, UTF-16 little endian>
 *
 * where n counts the octets after it. Rate 3/4 blocks, confirmed data and the
 * short data formats are not handled yet.
 */

/** Blocks of a message: 12 octets each, to carry text of up to ~400 letters */
#define DMR_SMS_MAX_BLOCKS 64

/** Longest text kept, in UTF-8 octets (and a NUL) */
#define DMR_SMS_TEXT_MAX 600

/** The UDP port of the text messages */
#define DMR_SMS_UDP_PORT 4007

/** Message flags, as sent: bit 6 asks for an acknowledgement (assumed) */
#define DMR_SMS_FLAG_ACK_REQ 0x40

/** What dmrSms_burst() tells */
enum dmrSmsResult {
    DMR_SMS_NONE = 0,     /**< Nothing finished */
    DMR_SMS_MESSAGE,      /**< A message is complete: see dmrSmsMsg */
    DMR_SMS_DROPPED       /**< A message was given up (bad CRC, not text...) */
};

/** A message received */
struct dmrSmsMsg {
    uint32_t src;      /**< Sender's DMR ID */
    uint32_t dst;      /**< Destination ID, a talkgroup if group */
    bool group;        /**< Sent to a group */
    uint8_t flags;     /**< As sent, see DMR_SMS_FLAG_ACK_REQ */
    uint16_t msgId;    /**< Message number, as sent */
    uint16_t textLen;  /**< Octets of text, UTF-8 */
    bool repeat;       /**< The same message as the last delivered one */
    uint32_t crc;      /**< Its CRC-32, to tell messages apart */
    char text[DMR_SMS_TEXT_MAX]; /**< Text, UTF-8, NUL terminated */
};

/** Packet buffer of a message as the inbox gets it (messages_store()) */
struct dmrSmsPkt {
    uint32_t src;
    uint32_t dst;
    uint8_t group;
    uint8_t flags;
    uint16_t msgId;
    uint16_t textLen;
    char text[]; /* textLen octets, UTF-8 */
};

/** Size of struct dmrSmsPkt before the text, octets */
#define DMR_SMS_PKT_HEADER 14

/** State of the message being received */
struct dmrSms {
    bool active;              /**< A header was seen and blocks follow */
    uint8_t blocksLeft;
    uint8_t pad;              /**< Pad octets before the CRC */
    bool group;
    uint32_t src, dst;
    unsigned len;             /**< Octets collected */
    uint8_t data[DMR_SMS_MAX_BLOCKS * 12];
    /* The last message completed, to drop what the sender repeats */
    bool haveLast;
    uint32_t lastSrc, lastCrc;
    uint16_t lastId;
    /* Counters, for the log */
    unsigned nHeaders, nMessages, nDropped, nRepeats;
};

/**
 * Start, or restart, the reception of messages.
 */
void dmrSms_init(struct dmrSms *s);

/**
 * Give a data burst to the message receiver.
 *
 * @param s: receiver state.
 * @param dataType: type of the burst, DMR_DT_x (DmrLink.h).
 * @param info: the 12 octets the burst's BPTC decodes to.
 * @param infoOk: the BPTC decode succeeded.
 * @param out: filled when DMR_SMS_MESSAGE is returned.
 * @return DMR_SMS_MESSAGE when a message is complete; if out->repeat is set
 * it is one the sender repeats, already delivered.
 */
enum dmrSmsResult dmrSms_burst(struct dmrSms *s, unsigned dataType,
                               const uint8_t info[12], bool infoOk,
                               struct dmrSmsMsg *out);

/**
 * Tell that a message was delivered, so that its repetitions are known. Not
 * done for one that could not be delivered: the sender will repeat it.
 */
void dmrSms_delivered(struct dmrSms *s, const struct dmrSmsMsg *m);

/**
 * The 32-bit CRC of a message: polynomial 0x04C11DB7, from zero, over the
 * octets with each pair swapped, as the RT3S sends it.
 *
 * @param data: octets, an even number of them.
 * @param len: number of octets.
 */
uint32_t dmrSms_crc32(const uint8_t *data, unsigned len);

#ifdef __cplusplus
}
#endif

#endif /* DMR_SMS_H */
