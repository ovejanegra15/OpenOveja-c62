/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenOveja-c62 Contributors
 * 
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef RTX_H
#define RTX_H

#include "core/datatypes.h"
#include <stdint.h>
#include <stddef.h>
#include "core/cps.h"
#include <pthread.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct
{
    uint8_t opMode;         /**< Operating mode (FM, DMR, ...) */

    uint8_t bandwidth : 2,  /**< Channel bandwidth             */
            txDisable : 1,  /**< Disable TX operation          */
            scan      : 1,  /**< Scan enabled                  */
            opStatus  : 2,  /**< Operating status (OFF, ...)   */
            pktTxDisable : 1, /**< Disable packet (SMS) TX only */
            _padding  : 1;  /**< Padding to 8 bits             */

    freq_t rxFrequency;     /**< RX frequency, in Hz           */
    freq_t txFrequency;     /**< TX frequency, in Hz           */

    uint32_t txPower;       /**< TX power, in mW               */
    uint8_t  sqlLevel;      /**< Squelch opening level         */

    uint16_t rxToneEn : 1,  /**< RX CTC/DCS tone enable        */
             rxTone   : 15; /**< RX CTC/DCS tone               */

    uint16_t txToneEn : 1,  /**< TX CTC/DCS tone enable        */
             txTone   : 15; /**< TX CTC/DCS tone               */

    bool     toneEn;

    uint8_t  can      : 4,  /**< M17 Channel Access Number     */
             canRxEn  : 1,  /**< M17 Check CAN on RX           */
             _unused  : 3;

    char     source_address[10];       /**< M17 call source address    */
    char     destination_address[10];  /**< M17 call routing address   */
    bool     invertRxPhase;            /**< M17 RX phase inversion     */
    bool     lsfOk;                    /**  M17 LSF is valid           */
    char     M17_dst[10];              /**  M17 LSF destination        */
    char     M17_src[10];              /**  M17 LSF source             */
    char     M17_link[10];             /**  M17 LSF traffic originator */
    char     M17_refl[10];             /**  M17 LSF reflector module   */
    char     M17_meta_text[53];        /**< M17 Meta Text              */
}
rtxStatus_t;

/**
 * \enum bandwidth Enumeration type defining the current rtx bandwidth.
 */
enum bandwidth
{
    BW_12_5 = 0,    /**< 12.5kHz bandwidth */
    BW_25   = 1     /**< 25kHz bandwidth   */
};

/**
 * \enum opmode Enumeration type defining the current rtx operating mode.
 */
enum opmode
{
    OPMODE_NONE = 0,        /**< No opMode selected */
    OPMODE_FM   = 1,        /**< Analog FM          */
    OPMODE_DMR  = 2,        /**< DMR                */
    OPMODE_M17  = 3,        /**< M17                */
    OPMODE_TETRA = 4,       /**< TETRA (receive)    */
    OPMODE_NXDN = 5,        /**< NXDN48 (receive)   */
    OPMODE_P25  = 6,        /**< P25 Phase 1 (receive) */
    OPMODE_DSTAR = 7,       /**< D-STAR (receive)   */
    OPMODE_YSF  = 8         /**< Yaesu System Fusion (receive) */
};

/**
 * \enum opstatus Enumeration type defining the current rtx operating status.
 */
enum opstatus
{
    OFF = 0,        /**< OFF          */
    RX  = 1,        /**< Receiving    */
    TX  = 2         /**< Transmitting */
};


/**
 * Initialise rtx stage.
 * @param m: pointer to the mutex protecting the shared configuration data
 * structure.
 */
void rtx_init(pthread_mutex_t *m);

/**
 * Shut down rtx stage
 */
void rtx_terminate();

/**
 * Post a new RTX configuration on the internal message queue. Data structure
 * \b must be protected by the same mutex whose pointer has been passed as a
 * parameter to rtx_init(). This driver only copies its content into the internal
 * data structure, eventual garbage collection has to be performed by caller.
 * @param cfg: pointer to a structure containing the new RTX configuration.
 */
void rtx_configure(const rtxStatus_t *cfg);

/**
 * Obtain a copy of the RTX driver's internal status data structure.
 * @return copy of the RTX driver's internal status data structure.
 */
rtxStatus_t rtx_getCurrentStatus();

/**
 * High-level code is in charge of calling this function periodically, since it
 * contains all the RTX management functionalities.
 */
void rtx_task();

/**
 * Get current RSSI in dBm.
 * @return RSSI value in dBm.
 */
rssi_t rtx_getRssi();

/**
 * Get current status of the RX squelch. This function is thread-safe and can
 * be called also from threads other than the one running the RTX task.
 * @return true if RX squelch is open.
 */
bool rtx_rxSquelchOpen();

/**
 * Status of a packet descriptor, see struct pktDesc.
 */
enum pktStatus
{
    PKT_STATUS_IDLE = 0,    /**< Not owned by the rtx stage                    */
    PKT_STATUS_SUBMITTED,   /**< Owned by the rtx stage, do not touch          */
    PKT_STATUS_DONE,        /**< Completed successfully, owned by the caller   */
    PKT_STATUS_ERROR        /**< Handed back without completing, caller's own  */
};

/**
 * Descriptor of a packet to be received or transmitted by the operating mode,
 * submitted with rtx_addPacketRx() or rtx_addPacketTx().
 *
 * While status is PKT_STATUS_SUBMITTED the descriptor and its buffer belong to
 * the rtx stage and must not be accessed. The stage hands the descriptor back
 * by setting status to PKT_STATUS_DONE or PKT_STATUS_ERROR; this is also done
 * for every pending descriptor when the operating mode is left.
 */
struct pktDesc
{
    void                   *buffer;  /**< Packet buffer, layout set by the mode */
    size_t                  size;    /**< RX: buffer size. TX: bytes to send    */
    int                     res;     /**< RX: number of payload bytes received  */
    volatile enum pktStatus status;  /**< Ownership and completion status       */
};

/**
 * Submit a descriptor to receive one packet. On success the descriptor is
 * marked PKT_STATUS_SUBMITTED and is completed when a packet addressed to this
 * radio has been received. This function can be called from any thread.
 *
 * @param desc: descriptor, with buffer and size set.
 * @return zero on success, a negative error code if the current operating
 * mode cannot receive packets; the descriptor is then left untouched.
 */
int rtx_addPacketRx(struct pktDesc *desc);

/**
 * Submit a descriptor to transmit one packet. On success the descriptor is
 * marked PKT_STATUS_SUBMITTED and is completed once the transmission ended.
 * This function can be called from any thread.
 *
 * @param desc: descriptor, with buffer and size set.
 * @return zero on success, a negative error code if the current operating
 * mode cannot transmit packets; the descriptor is then left untouched.
 */
int rtx_addPacketTx(struct pktDesc *desc);

#ifdef __cplusplus
}
#endif

#endif /* RTX_H */

