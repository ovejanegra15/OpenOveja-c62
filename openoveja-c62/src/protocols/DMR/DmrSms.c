/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenOveja-c62 Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <string.h>
#include "protocols/DMR/DmrFec.h"
#include "protocols/DMR/DmrLink.h"
#include "protocols/DMR/DmrSms.h"

/* Data types of the bursts (ETSI TS 102 361-1) */
#define DT_DATA_HEADER 6
#define DT_RATE_12 7
#define DT_RATE_34 8
#define DT_RATE_1 10

/* Data packet formats of the header */
#define DPF_UNCONFIRMED 2
#define SAP_IP 4

uint32_t dmrSms_crc32(const uint8_t *data, unsigned len)
{
    uint32_t crc = 0;

    for (unsigned i = 0; i + 1 < len; i += 2) {
        for (int k = 1; k >= 0; k--) {
            crc ^= (uint32_t)data[i + (unsigned)k] << 24;
            for (int b = 0; b < 8; b++)
                crc = (crc & 0x80000000u) ? (crc << 1) ^ 0x04C11DB7u : crc << 1;
        }
    }

    return crc;
}

void dmrSms_init(struct dmrSms *s)
{
    memset(s, 0, sizeof(*s));
}

/** UTF-16 little endian to UTF-8; returns octets written, without the NUL */
static unsigned utf16ToUtf8(const uint8_t *in, unsigned inLen, char *out,
                            unsigned outMax)
{
    unsigned n = 0;

    for (unsigned i = 0; i + 1 < inLen; i += 2) {
        uint32_t c = (uint32_t)in[i] | ((uint32_t)in[i + 1] << 8);

        if (c == 0)
            break;
        if (c >= 0xD800 && c < 0xDC00 && i + 3 < inLen) {
            uint32_t lo = (uint32_t)in[i + 2] | ((uint32_t)in[i + 3] << 8);
            if (lo >= 0xDC00 && lo < 0xE000) {
                c = 0x10000 + ((c - 0xD800) << 10) + (lo - 0xDC00);
                i += 2;
            }
        }

        if (c < 0x80) {
            if (n + 1 >= outMax)
                break;
            out[n++] = (char)c;
        } else if (c < 0x800) {
            if (n + 2 >= outMax)
                break;
            out[n++] = (char)(0xC0 | (c >> 6));
            out[n++] = (char)(0x80 | (c & 0x3F));
        } else if (c < 0x10000) {
            if (n + 3 >= outMax)
                break;
            out[n++] = (char)(0xE0 | (c >> 12));
            out[n++] = (char)(0x80 | ((c >> 6) & 0x3F));
            out[n++] = (char)(0x80 | (c & 0x3F));
        } else {
            if (n + 4 >= outMax)
                break;
            out[n++] = (char)(0xF0 | (c >> 18));
            out[n++] = (char)(0x80 | ((c >> 12) & 0x3F));
            out[n++] = (char)(0x80 | ((c >> 6) & 0x3F));
            out[n++] = (char)(0x80 | (c & 0x3F));
        }
    }
    out[n] = '\0';

    return n;
}

/**
 * Take the text out of the octets of a message: an IPv4 datagram to UDP port
 * 4007, with the payload described in DmrSms.h.
 */
static bool parseDatagram(const uint8_t *d, unsigned len, struct dmrSmsMsg *m)
{
    if (len < 20 + 8)
        return false;
    if ((d[0] >> 4) != 4 || (d[0] & 0xF) != 5)
        return false;                         /* IPv4, no options */
    if (d[9] != 17)
        return false;                         /* UDP */

    unsigned total = ((unsigned)d[2] << 8) | d[3];
    if (total > len || total < 28)
        return false;

    const uint8_t *udp = &d[20];
    unsigned dport = ((unsigned)udp[2] << 8) | udp[3];
    unsigned ulen = ((unsigned)udp[4] << 8) | udp[5];
    if (dport != DMR_SMS_UDP_PORT || ulen < 8 || 20 + ulen > total)
        return false;

    const uint8_t *p = &udp[8];
    unsigned plen = ulen - 8;
    if (plen < 10 || p[0] != 0x00 || (unsigned)p[1] + 2 > plen)
        return false;
    if (p[5] != 0x04 || p[6] != 0x0d || p[7] != 0x00 || p[8] != 0x0a
        || p[9] != 0x00)
        return false;                         /* not UTF-16 text */

    m->flags = p[2];
    m->msgId = (uint16_t)(((unsigned)p[3] << 8) | p[4]);
    m->textLen = (uint16_t)utf16ToUtf8(&p[10], (unsigned)p[1] + 2 - 10, m->text,
                                       sizeof(m->text));
    return true;
}

void dmrSms_delivered(struct dmrSms *s, const struct dmrSmsMsg *m)
{
    s->haveLast = true;
    s->lastSrc = m->src;
    s->lastId = m->msgId;
    s->lastCrc = m->crc;
}

enum dmrSmsResult dmrSms_burst(struct dmrSms *s, unsigned dataType,
                               const uint8_t info[12], bool infoOk,
                               struct dmrSmsMsg *out)
{
    if (dataType == DT_DATA_HEADER) {
        bool wasActive = s->active;
        s->active = false;

        if (!infoOk)
            return wasActive ? DMR_SMS_DROPPED : DMR_SMS_NONE;

        uint16_t crc = dmrFec_crcCcitt(info, 10) ^ 0xCCCCu;
        if (crc != (uint16_t)(((unsigned)info[10] << 8) | info[11]))
            return wasActive ? DMR_SMS_DROPPED : DMR_SMS_NONE;

        unsigned blocks = info[8] & 0x7F;
        /* Only the unconfirmed IP data the RT3S sends */
        if ((info[0] & 0xF) != DPF_UNCONFIRMED || (info[1] >> 4) != SAP_IP
            || blocks == 0 || blocks > DMR_SMS_MAX_BLOCKS)
            return wasActive ? DMR_SMS_DROPPED : DMR_SMS_NONE;

        s->nHeaders++;
        s->active = true;
        s->blocksLeft = (uint8_t)blocks;
        s->pad = (uint8_t)((((info[0] >> 4) & 1) << 4) | (info[1] & 0xF));
        s->group = (info[0] & 0x80) != 0;
        s->dst = ((uint32_t)info[2] << 16) | ((uint32_t)info[3] << 8) | info[4];
        s->src = ((uint32_t)info[5] << 16) | ((uint32_t)info[6] << 8) | info[7];
        s->len = 0;
        return DMR_SMS_NONE;
    }

    if (!s->active)
        return DMR_SMS_NONE;

    if (dataType != DT_RATE_12) {
        /* Rate 3/4 and rate 1 blocks, or something else: not handled */
        if (dataType == DT_RATE_34 || dataType == DT_RATE_1) {
            s->active = false;
            s->nDropped++;
            return DMR_SMS_DROPPED;
        }
        return DMR_SMS_NONE;                  /* idle, CSBK... */
    }

    if (!infoOk) {
        s->active = false;
        s->nDropped++;
        return DMR_SMS_DROPPED;
    }

    memcpy(&s->data[s->len], info, 12);
    s->len += 12;
    if (--s->blocksLeft > 0)
        return DMR_SMS_NONE;

    /* Complete: CRC-32 in the last 4 octets, then the pad before it */
    s->active = false;
    unsigned total = s->len;
    uint32_t want = (uint32_t)s->data[total - 4]
                  | ((uint32_t)s->data[total - 3] << 8)
                  | ((uint32_t)s->data[total - 2] << 16)
                  | ((uint32_t)s->data[total - 1] << 24);
    uint32_t crc = dmrSms_crc32(s->data, total - 4);
    unsigned useful = (total >= 4u + s->pad) ? total - 4u - s->pad : 0;

    if (crc != want || useful == 0) {
        s->nDropped++;
        return DMR_SMS_DROPPED;
    }

    memset(out, 0, sizeof(*out));
    if (!parseDatagram(s->data, useful, out)) {
        s->nDropped++;
        return DMR_SMS_DROPPED;
    }
    out->src = s->src;
    out->dst = s->dst;
    out->group = s->group;

    out->crc = crc;
    /* The sender repeats a message it does not see acknowledged */
    out->repeat = s->haveLast && s->lastSrc == s->src
               && s->lastId == out->msgId && s->lastCrc == crc;
    if (out->repeat)
        s->nRepeats++;
    else
        s->nMessages++;

    return DMR_SMS_MESSAGE;
}
