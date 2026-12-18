/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenOveja-c62 Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef M17_SMS_DIAG_H
#define M17_SMS_DIAG_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Counters of the SMS (M17 packet) path, kept by the M17 operating mode and
 * shown on the diagnostic screen of the messages list. They let a user see
 * where a message is lost without a serial console.
 */
struct smsDiag
{
    volatile uint32_t txQueued;     /**< Packets accepted for transmission     */
    volatile uint32_t txDone;       /**< Packets transmitted                   */
    volatile uint32_t txErr;        /**< Packets given back as failed          */
    volatile uint32_t rxLsf;        /**< LSF frames received (voice or packet) */
    volatile uint32_t rxLsfPkt;     /**< ... of which announce a packet        */
    volatile uint32_t rxLsfMatch;   /**< ... of which pass the CAN/call filter */
    volatile uint32_t rxPktFrames;  /**< Packet frames received and accepted   */
    volatile uint32_t rxNoDesc;     /**< Packet frames dropped: no RX buffer   */
    volatile uint32_t rxDone;       /**< Complete packets handed to the inbox  */
    volatile uint32_t rxDrop;       /**< Packets dropped: CRC or sequence error*/
};

extern struct smsDiag m17_sms_diag;

#ifdef __cplusplus
}
#endif

#endif /* M17_SMS_DIAG_H */
