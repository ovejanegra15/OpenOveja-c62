/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenOveja-c62 Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef OPENRTX_DMR_VOICE_H
#define OPENRTX_DMR_VOICE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * The AMBE+2 frames of a DMR voice burst (ETSI TS 102 361-1, 5.1.2): three
 * frames of 72 bits, 20 ms of speech each. Frame 1 is bits 0 to 71, frame 2
 * bits 72 to 107 and 156 to 191, on both sides of the sync or embedded
 * signalling, frame 3 bits 192 to 263.
 */

#define DMR_VOICE_FRAMES 3 /**< AMBE+2 frames in a voice burst */
#define DMR_VOICE_FRAME_BITS 72

/**
 * An AMBE+2 frame as mbelib-neo takes it: the four FEC code words C0 to C3 (24,
 * 23, 11 and 14 bits used), deinterleaved, one bit per char.
 */
typedef char dmrAmbeFrame[4][24];

/**
 * A received bit and how sure it is: 0 a guess, 255 sure. Laid out as
 * mbelib-neo's mbe_soft_bit.
 */
typedef struct {
    uint8_t bit;
    uint8_t reliability;
} dmrSoftBit;

/** An AMBE+2 frame as dmrAmbeFrame, with each bit's reliability */
typedef dmrSoftBit dmrAmbeSoftFrame[4][24];

/**
 * The AMBE+2 frames of a voice burst.
 *
 * @param bits: the burst, 264 bits, one bit per byte, polarity applied.
 * @param frames: the three frames.
 */
void dmrVoice_frames(const uint8_t *bits,
                     dmrAmbeFrame frames[DMR_VOICE_FRAMES]);

/**
 * The AMBE+2 frames of a voice burst with each bit's reliability, for
 * soft-decision decoding.
 *
 * @param bits: the burst, 264 bits, one bit per byte, polarity applied.
 * @param soft: each bit's reliability (struct dmrBurst); NULL for all sure.
 * @param frames: the three frames; the unused places are 0.
 */
void dmrVoice_softFrames(const uint8_t *bits, const uint8_t *soft,
                         dmrAmbeSoftFrame frames[DMR_VOICE_FRAMES]);

/**
 * One AMBE+2 frame of 72 bits sent in one piece, as NXDN's voice frames
 * are (the same interleaving as a DMR frame's).
 *
 * @param bits: the 72 bits, one bit per byte.
 * @param soft: each bit's reliability; NULL for all sure.
 * @param frame: the frame.
 */
void dmrVoice_softFrame(const uint8_t *bits, const uint8_t *soft,
                        dmrAmbeSoftFrame frame);

/**
 * The speech of a voice burst from its three AMBE+2 frames, interleaved:
 * the inverse of dmrVoice_frames().
 *
 * @param frames: the three frames, as mbe_encodeAmbe3600x2450Frame() gives
 * them.
 * @param speech: 216 bits, one bit per byte: burst bits 0 to 107, then 156 to
 * 263 (the speech of dmrTx_voiceBurst()).
 */
void dmrVoice_pack(const dmrAmbeFrame frames[DMR_VOICE_FRAMES],
                   uint8_t *speech);

/**
 * One AMBE+2 frame as 72 bits sent in one piece (NXDN's voice frames): the
 * inverse of dmrVoice_softFrame().
 *
 * @param frame: as mbe_encodeAmbe3600x2450Frame() gives it.
 * @param bits: 72 bits, one bit per byte.
 */
void dmrVoice_packFrame(const dmrAmbeFrame frame, uint8_t *bits);

#ifdef __cplusplus
}
#endif

#endif /* OPENRTX_DMR_VOICE_H */
