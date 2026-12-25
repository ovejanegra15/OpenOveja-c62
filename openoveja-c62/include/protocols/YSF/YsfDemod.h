/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef OPENRTX_YSF_DEMOD_H
#define OPENRTX_YSF_DEMOD_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Yaesu System Fusion (C4FM) physical layer receiver: 4FSK at 4800
 * symbols/s from the 48 kHz output of an FM discriminator, cut into 100 ms
 * frames. NXDN's receiver (NxdnDemod.h) at YSF's rate:
 *
 *  1. 48 kHz as it comes: 10 samples per symbol (at 5, the timing's
 *     sample steps alone cost symbol errors)
 *  2. root raised cosine filter (alpha 0.2)
 *  3. synchronisation: the sync word, 20 symbols at the start of every
 *     frame (0xD471C9634D); its best fit gives the symbol timing, the DC
 *     offset and the deviation, and its sign the discriminator's polarity
 *  4. frames: 480 symbols from the sync, one every 100 ms; a frame without
 *     its sync found is cut where it should be, up to YSF_DEMOD_MISSED in a
 *     row. The DC offset is tracked across the frame's symbols
 *
 * A frame is handed over as 960 bits, two per symbol (dibit 01 is +3, 00
 * +1, 10 -1, 11 -3), the sync first, with each bit's reliability.
 */

#define YSF_DEMOD_IN_RATE 48000
#define YSF_DEMOD_SPS 10
#define YSF_DEMOD_RRC_TAPS 81 /* +-4 symbols */
#define YSF_DEMOD_RING 8192   /* Filtered samples kept, power of two */
#define YSF_DEMOD_MISSED 4    /* Frames without FSW before the lock goes */

#define YSF_FRAME_SYMBOLS 480
#define YSF_FRAME_BITS 960
#define YSF_FSW_SYMBOLS 20

struct ysfFrame {
    uint8_t bits[YSF_FRAME_BITS]; /**< One bit per byte, FSW first */
    uint8_t soft[YSF_FRAME_BITS]; /**< Each bit's reliability, 0 to 255 */
    bool syncFound;  /**< Its FSW was found (else cut by the flywheel) */
    float syncScore; /**< FSW correlation, 0 to 1 */
    float level;     /**< Outer symbol level, in input units */
    float dc;        /**< DC offset of the discriminator, input units */
    float error;     /**< RMS distance of the symbols from the ideal, as a
                          fraction of the outer level */
    uint32_t index;  /**< Frame count since the lock */
};

typedef void (*ysfDemodFrameFn)(void *user, const struct ysfFrame *f);

struct ysfDemod {
    /* Filter */
    float in[2 * YSF_DEMOD_RRC_TAPS];
    unsigned inPos;
    float ring[YSF_DEMOD_RING];
    uint32_t n; /**< Filtered samples so far */

    /* Sync search */
    bool locked;
    bool candidate;
    uint32_t candidateEnd;
    float peakLevel; /**< Best fitted level around the expected FSW */
    float peakScore;
    float peakDc;
    uint32_t peakAt;

    /* Frame timing, once locked */
    uint32_t syncAt; /**< Centre of the last FSW symbol of the next frame */
    bool syncFound;
    bool decided;    /**< Whether this frame's FSW was found is known */
    float syncScore;
    unsigned missed;
    uint32_t frames;
    float level, dc;
    bool inverted;          /**< The FSW was found with its sign inverted */
    bool polarityKnown;     /**< A frame decoded: inverted is the receiver's
                                 polarity, and the search keeps to it */

    struct ysfFrame frame; /**< The one being handed over (off the stack) */
    ysfDemodFrameFn onFrame;
    void *user;
};

/**
 * Initialise.
 *
 * @param d: demodulator.
 * @param onFrame: called for each frame, from ysfDemod_process().
 * @param user: passed to onFrame.
 */
void ysfDemod_init(struct ysfDemod *d, ysfDemodFrameFn onFrame, void *user);

/**
 * Forget the signal (retune, gap in the samples); the polarity, once a
 * frame decoded, is kept: it is the receiver's.
 */
void ysfDemod_reset(struct ysfDemod *d);

/**
 * Process discriminator samples.
 *
 * @param d: demodulator.
 * @param samples: 48 kHz samples.
 * @param n: number of samples.
 */
void ysfDemod_process(struct ysfDemod *d, const int16_t *samples, unsigned n);

/**
 * @return true while locked to a signal's frames.
 */
bool ysfDemod_locked(const struct ysfDemod *d);

#ifdef __cplusplus
}
#endif

#endif /* OPENRTX_YSF_DEMOD_H */
