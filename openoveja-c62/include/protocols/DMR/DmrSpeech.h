/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenOveja-c62 Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef OPENRTX_DMR_SPEECH_H
#define OPENRTX_DMR_SPEECH_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * DMR speech (CONFIG_DMR_VOICE): the AMBE+2 frames of the voice bursts,
 * decoded by mbelib-neo and played on the speaker. One timeslot is played at a
 * time: the first one heard, until it has been quiet for a moment. Without
 * CONFIG_DMR_VOICE these do nothing.
 */

/**
 * Start the playback thread (DMR mode enabled).
 */
#ifdef __ZEPHYR__
/** The speech decoder's thread priority: above the UI; the DMR and NXDN
 *  receivers raise themselves above it while it runs */
#define DMR_SPEECH_PRIORITY (K_LOWEST_APPLICATION_THREAD_PRIO - 1)
#define DMR_RX_PRIORITY (K_LOWEST_APPLICATION_THREAD_PRIO - 2)
#endif

void dmrSpeech_start(void);

/**
 * Stop it (DMR mode disabled).
 */
void dmrSpeech_stop(void);

/**
 * A voice burst received.
 *
 * @param slot: timeslot 1 or 2, 0 for a single transmitter.
 * @param bits: the burst, 264 bits, one bit per byte, polarity applied.
 * @param soft: each bit's reliability (struct dmrBurst), for soft-decision
 * decoding; NULL for hard decisions.
 */
void dmrSpeech_burst(uint8_t slot, const uint8_t *bits, const uint8_t *soft);

/**
 * A voice burst received, encrypted with Enhanced Privacy (DmrCrypt.h):
 * decrypted before it is played.
 *
 * @param slot: timeslot 1 or 2, 0 for a single transmitter.
 * @param bits: the burst, 264 bits, one bit per byte, polarity applied.
 * @param soft: each bit's reliability, or NULL (as dmrSpeech_burst()).
 * @param key: the 40-bit key; NULL for a clear burst (as dmrSpeech_burst()).
 * @param mi: the superframe's MI.
 * @param pos: the burst in the superframe, 0 (A) to 5 (F).
 */
void dmrSpeech_burstCrypt(uint8_t slot, const uint8_t *bits,
                          const uint8_t *soft, const uint8_t *key, uint32_t mi,
                          uint8_t pos);

/**
 * AMBE+2 frames received in one piece each (NXDN's voice frames): played as
 * a single transmitter's (timeslot 0).
 *
 * @param bits: n frames of 72 bits, one after the other, one bit per byte.
 * @param soft: each bit's reliability, or NULL.
 * @param n: number of frames.
 */
void dmrSpeech_frames(const uint8_t *bits, const uint8_t *soft, unsigned n);

/**
 * NXDN voice frames descrambled with the NXDN scrambler (cipher type 1,
 * NxdnCrypt.h) before they are played: not encryption, a keyed bit XOR. A
 * key of 0 (unknown) passes the frames through unmodified, as
 * dmrSpeech_frames().
 *
 * @param bits: n frames of 72 bits, one after the other, one bit per byte.
 * @param soft: each bit's reliability, or NULL.
 * @param n: number of frames.
 * @param scrambleKey: the 15-bit scrambler key, 1 to 32767; 0 for none.
 * @param basePos: the first frame's position in the superframe (frame * 4 +
 * VCH, 0 to 15); later frames follow in order.
 */
void dmrSpeech_framesScrambled(const uint8_t *bits, const uint8_t *soft,
                               unsigned n, uint16_t scrambleKey,
                               uint8_t basePos);

/**
 * A DMR voice burst descrambled with Motorola Basic Privacy (DmrCrypt.h)
 * before it is played: not encryption, a keyed bit XOR. A key index of 0
 * (unknown) passes the burst through unmodified, as dmrSpeech_burst().
 *
 * @param slot: timeslot 1 or 2, 0 for a single transmitter.
 * @param bits: the burst, 264 bits, one bit per byte, polarity applied.
 * @param soft: each bit's reliability, or NULL.
 * @param keyIndex: the Basic Privacy key index, 1 to 255; 0 for none.
 */
void dmrSpeech_burstBp(uint8_t slot, const uint8_t *bits, const uint8_t *soft,
                       uint8_t keyIndex);

/**
 * A DMR voice burst descrambled with Hytera Basic Privacy (DmrCrypt.h)
 * before it is played. An unusable key passes the burst through unmodified.
 *
 * @param slot: timeslot 1 or 2, 0 for a single transmitter.
 * @param bits: the burst, 264 bits, one bit per byte, polarity applied.
 * @param soft: each bit's reliability, or NULL.
 * @param key: the key, most significant byte first.
 * @param keyLen: 5, 16 or 32 bytes.
 * @param pos: the burst in the superframe, 0 (A) to 5 (F).
 */
void dmrSpeech_burstHbp(uint8_t slot, const uint8_t *bits,
                        const uint8_t *soft, const uint8_t *key,
                        uint8_t keyLen, uint8_t pos);

/**
 * Queue one P25 Phase 1 voice frame: IMBE, 144 bits with their FEC
 * (P25Link.h), decoded by mbelib-neo's IMBE decoder. Not saved as a call.
 *
 * @param bits: 144 bits, one a byte, codewords c0 to c7 in the order sent,
 * not descrambled.
 * @param soft: each bit's reliability, or NULL.
 */
void dmrSpeech_imbe(const uint8_t *bits, const uint8_t *soft);

/**
 * Queue one D-STAR voice frame: AMBE 3600x2400, the 72 bits as sent
 * (DstarRx.h), decoded by mbelib-neo. Not saved as a call.
 */
void dmrSpeech_dstar(const uint8_t *bits);

/**
 * An AMBE 3600x2400 frame (mbelib-neo's rows) as the 9 voice bytes of a
 * D-STAR frame, each byte's lowest bit first: the inverse of
 * dmrSpeech_dstar()'s bit order (CONFIG_DSTAR with CONFIG_DMR_VOICE).
 */
void dmrSpeech_dstarPack(const char fr[4][24], uint8_t bytes[9]);

/**
 * Queue one YSF V/D mode 2 voice frame: AMBE+2's 49 bits, their repetition
 * already voted on (YsfLink.h). Not saved as a call.
 */
void dmrSpeech_ambe49(const uint8_t *bits);

/**
 * The mode the speech is recorded under for replay (core/replay.h):
 * OPMODE_DMR, the default, OPMODE_NXDN or OPMODE_P25.
 */
void dmrSpeech_setMode(uint8_t mode);

/**
 * Start playing a saved DMR or NXDN call (TetraCallRec.c): a decoder state
 * of its own, apart from the live speech's.
 */
void dmrSpeech_replayStart(void);

/**
 * Whether the speech keeps up, for the log: frames lost to a full queue and
 * speaker halves left silent while frames waited, not decoded in time (both
 * since start); the longest a frame waited in the queue and the average
 * decode time (both since the last call, then cleared).
 */
void dmrSpeech_queueStats(uint32_t *dropped, uint32_t *late, uint32_t *delayMs,
                          uint32_t *decodeAvgUs);

/**
 * One frame of a saved call: its 49 decoded bits, one a byte as mbelib's
 * ambe_d, into 160 samples at 8 kHz. Silence without CONFIG_DMR_VOICE.
 */
void dmrSpeech_replayFrame(const char *ambeD, int16_t *out);

/**
 * Sound the emergency alarm on the speaker: a siren for three seconds, over
 * the speech if any (an emergency call heard).
 */
void dmrSpeech_alert(void);

/**
 * Drop the speech queued and decoded, at once: the call was stopped (red).
 */
void dmrSpeech_drop(void);

/**
 * Statistics, for the log.
 *
 * @param frames: AMBE frames queued.
 * @param errors: bit errors corrected in them (mbelib-neo's error count).
 * @param played: frames played.
 * @param busy: bursts of speech dropped, the speaker being taken.
 * @param decodeUs: longest decode of a frame, in microseconds.
 */
void dmrSpeech_stats(uint32_t *frames, uint32_t *errors, uint32_t *played,
                     uint32_t *busy, uint32_t *decodeUs);

#ifdef __cplusplus
}
#endif

#endif /* OPENRTX_DMR_SPEECH_H */
