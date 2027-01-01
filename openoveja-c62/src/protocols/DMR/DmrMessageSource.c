/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenOveja-c62 Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <errno.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include "core/messages.h"
#include "protocols/DMR/DmrMessageSource.h"
#include "protocols/DMR/DmrSms.h"
#include "rtx/rtx.h"

/*
 * A packet buffer of DMR holds a struct dmrSmsPkt: the IDs, the message
 * number and the text, in UTF-8 with a NUL after it. On reception
 * pktDesc::res holds the bytes used.
 */
_Static_assert(DMR_SMS_PKT_HEADER + DMR_SMS_TEXT_MAX <= MSG_PKT_MAX_SIZE,
               "DMR messages must fit in an inbox packet buffer");
_Static_assert(offsetof(struct dmrSmsPkt, text) == DMR_SMS_PKT_HEADER,
               "Layout of struct dmrSmsPkt");

static int processRx(const struct pktDesc *pkt)
{
    if (pkt->buffer == NULL || pkt->res < (int)DMR_SMS_PKT_HEADER)
        return -EINVAL;

    const struct dmrSmsPkt *p = pkt->buffer;
    unsigned avail = (unsigned)pkt->res - DMR_SMS_PKT_HEADER;
    unsigned len = (p->textLen < avail) ? p->textLen : avail;

    if (len == 0)
        return -EPROTO;

    struct message msg;
    memset(&msg, 0, sizeof(msg));
    msg.body = p->text;          /* NUL terminated by the receiver */
    msg.bodyLen = (uint16_t)len;
    msg.mode = OPMODE_DMR;
    msg.direction = MSG_DIR_RX;
    msg.status = MSG_STATUS_RECEIVED;
    msg.unread = 1;
    char tmp[24];
    snprintf(tmp, sizeof(tmp), "%lu", (unsigned long)(p->src & 0xFFFFFFu));
    strncpy(msg.sender, tmp, sizeof(msg.sender) - 1);
    snprintf(tmp, sizeof(tmp), "%s%lu", p->group ? "TG" : "",
             (unsigned long)(p->dst & 0xFFFFFFu));
    strncpy(msg.recipient, tmp, sizeof(msg.recipient) - 1);

    int32_t seq = messages_store(&msg);
    return (seq < 0) ? seq : 0;
}

#pragma GCC diagnostic ignored "-Wpedantic"
const struct messageSrc dmr_sms_src = {
    .processRx = processRx,
    .formatTx = NULL,           /* no sending yet: the inbox hides compose */
    .broadcastAddr = NULL,
    .name = "DMR SMS",
    .mode = OPMODE_DMR,
};
#pragma GCC diagnostic pop
