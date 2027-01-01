/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef TETRA_CALL_STORE_H
#define TETRA_CALL_STORE_H

#include <stdbool.h>
#include <stdint.h>
#include "rtx/rtx.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Calls saved on the radio (CONFIG_TETRA_CALLREC), of every mode: the
 * speech of each call and what is known of it. TETRA calls are kept as
 * received, ACELP coded; DMR and NXDN as the 49 bits of each AMBE+2 frame,
 * decoded (and decrypted); M17 as its Codec2 3200 frames; FM as 3-bit ADPCM
 * at 8 kHz, each over on its own. Kept in flash by the platform (on
 * the C62, call_store_partition), the oldest calls written over when it is
 * full. TetraCallRec.h records and plays them.
 *
 * A call is named by its sequence number, which never repeats.
 */

/**
 * One frame slot: TETRA, a 30 ms ACELP frame (137 bits, then the bad frame
 * flag, packed); M17, two 20 ms Codec2 3200 frames of 8 bytes, at 0 and 8;
 * DMR and NXDN, two 20 ms AMBE+2 frames of 49 bits in 7 bytes, at 0 and 9;
 * FM, 48 ADPCM samples of 3 bits, most significant bit first
 */
#define CALLSTORE_FRAME_BYTES 18
#define CALLSTORE_CODEC2_BYTES 8
#define CALLSTORE_AMBE_BYTES 7
#define CALLSTORE_AMBE_BITS 49
/** Talking parties kept per call */
#define CALLSTORE_TALKERS 4

/** The time is the network's local time, else UTC */
#define CALLSTORE_LOCAL_TIME 0x01
/** A group call */
#define CALLSTORE_GROUP 0x02
/**
 * The mode of the call (enum opmode) in the top 4 bits of the flags; 0, in
 * calls saved before other modes were, is TETRA
 */
#define CALLSTORE_MODE_SHIFT 4

/*
 * What the fields hold, by mode:
 *   TETRA      dst the talkgroup or called SSI, talkers the SSIs, la the
 *              location area, the time the network's
 *   DMR, NXDN  dst the talkgroup or radio called, talkers the radio IDs
 *   M17        dst and la the destination callsign (base 40, 48 bits: low
 *              32 in dst, high 16 in la; 0 for ALL), talkers[0] and [1] the
 *              source's (low 32, high 16)
 *   FM         dst the frequency received, Hz
 */

struct callStoreInfo {
    uint32_t seq;                        /**< Set when saved */
    uint32_t dst;                        /**< Talkgroup, or called SSI */
    uint32_t talkers[CALLSTORE_TALKERS]; /**< First ones heard, 0: none */
    uint32_t frames;                     /**< Speech frames, 30 ms each */
    uint16_t la;                         /**< Location area of the cell */
    uint16_t year;                       /**< Start, network time; 0: none */
    uint16_t dayOfYear;                  /**< 0 for 1 January */
    uint32_t secOfDay;                   /**< Seconds since midnight */
    uint8_t flags;                       /**< CALLSTORE_... */
    /* Saved since 0.6.1; 0 and empty in older calls */
    uint32_t hz;                         /**< Frequency it was heard on */
    char channel[16];                    /**< Channel name, empty in VFO */
};

/** @return the mode of a saved call (enum opmode). */
static inline uint8_t callStore_mode(const struct callStoreInfo *info)
{
    uint8_t mode = info->flags >> CALLSTORE_MODE_SHIFT;
    return (mode == 0) ? (uint8_t)OPMODE_TETRA : mode;
}

/** @return the length of a frame slot of a mode, us. */
static inline uint32_t callStore_slotUs(uint8_t mode)
{
    if (mode == OPMODE_TETRA)
        return 30000;
    if (mode == OPMODE_FM)
        return 6000; /* 48 ADPCM samples at 8 kHz */
    return 40000;
}

/** @return true once the store has been read (at start-up). */
bool callStore_ready(void);

/** @return the number of calls saved. */
uint16_t callStore_count(void);

/**
 * @param n: 0 for the newest call, 1 for the one before...
 * @param out: what is known of it.
 * @return false past the oldest.
 */
bool callStore_info(uint16_t n, struct callStoreInfo *out);

/**
 * Read speech frames of a saved call.
 *
 * @param seq: the call.
 * @param first: first frame.
 * @param buf: CALLSTORE_FRAME_BYTES a frame.
 * @param count: frames to read.
 * @return the frames read, or -1 if the call is gone.
 */
int callStore_read(uint32_t seq, uint32_t first, uint8_t *buf, uint32_t count);

/**
 * Save a call, writing over the oldest ones if needed. Slow: it erases and
 * writes flash, pausing in between so that the rest of the radio keeps
 * running. Call it from a thread of its own.
 *
 * @param info: what is known of the call; seq is set.
 * @param frames: its speech frames.
 * @return 0 on success, a negative value if it could not be written or
 * does not fit.
 */
int callStore_save(struct callStoreInfo *info, const uint8_t *frames);

/**
 * Delete a saved call.
 *
 * @param seq: the call.
 * @return 0 on success.
 */
int callStore_delete(uint32_t seq);

/** @return the most frames one call can have. */
uint32_t callStore_maxFrames(void);

#ifdef __cplusplus
}
#endif

#endif /* TETRA_CALL_STORE_H */
