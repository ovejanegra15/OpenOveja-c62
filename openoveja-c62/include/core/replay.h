/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenOveja-c62 Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef REPLAY_H
#define REPLAY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Instant replay (CONFIG_REPLAY): the last REPLAY_SECONDS of what was
 * received, FM channel audio and the digital modes' speech, kept at
 * 8 kHz, and played again on request. A pause of REPLAY_GAP_MS starts a new
 * transmission, and so does another talker named by replay_setTag();
 * the last REPLAY_TRANSMISSIONS are kept, the oldest cut as the memory
 * fills up. Playback has the lowest audio priority: anything received
 * takes the speaker back.
 *
 * With CONFIG_REPLAY_SECTION the memory goes in that linker section (the
 * C62: PSRAM).
 */

#define REPLAY_RATE 8000
#define REPLAY_SECONDS 30
#define REPLAY_SAMPLES (REPLAY_RATE * REPLAY_SECONDS)
/** No sound for this long: the next sound is a new transmission, ms */
#define REPLAY_GAP_MS 700
#define REPLAY_TRANSMISSIONS 8
/** Shorter transmissions are not kept: a squelch tail, a click */
#define REPLAY_MIN_SAMPLES (REPLAY_RATE / 4)

/** What a transmission was, set by the mode receiving it (replay_setTag) */
struct replayTag {
    uint8_t mode;     /**< enum opmode; 0: not said */
    uint32_t hz;      /**< Frequency received */
    char channel[16]; /**< Channel name, empty in VFO mode; TETRA: the
                           location area's name */
    bool ids;         /**< DMR, NXDN, TETRA: src, dst and group known */
    bool group;       /**< DMR, NXDN, TETRA: group call */
    uint32_t src;     /**< DMR, NXDN, TETRA: who talked (TETRA: 0 unknown) */
    uint32_t dst;     /**< DMR, NXDN, TETRA: the group or radio called */
    char from[10];    /**< M17: the source callsign */
    char to[10];      /**< M17: the destination callsign */
};

/** A transmission kept */
struct replayInfo {
    struct replayTag tag;
    long long start;  /**< Tick it began */
    uint16_t seconds; /**< Its length, rounded up */
    bool whole;       /**< All of it still kept (the oldest is cut short) */
};

struct replayStatus {
    bool playing;
    uint8_t index;   /**< Transmission playing: 1 the last, 2 the one before */
    uint8_t count;   /**< Transmissions kept */
    uint16_t length; /**< Of the one playing, seconds */
    uint16_t played; /**< Of the one playing, seconds */
};

/**
 * Keep received audio (the rtx thread, the audio driver, the speech
 * threads). Audio of another mode than the last starts a new transmission,
 * which takes the tag set (replay_setTag()) only if it is of its mode.
 *
 * @param mode: the mode it is received in (enum opmode).
 * @param pcm: samples at REPLAY_RATE.
 * @param n: number of samples.
 */
void replay_record(uint8_t mode, const int16_t *pcm, size_t n);

/**
 * Play the last transmission; while one plays, the one before it (UI).
 */
void replay_play(void);

/**
 * Play a transmission (UI).
 *
 * @param index: 1 the last, 2 the one before...
 */
void replay_playIndex(uint8_t index);

/**
 * Say what is being received: the transmission being recorded, if one is,
 * and the next ones take this tag (the rtx thread).
 *
 * @param tag: the tag.
 */
void replay_setTag(const struct replayTag *tag);

/**
 * What a transmission kept was (UI).
 *
 * @param index: 1 the last, 2 the one before...
 * @param out: destination.
 * @return false if there is no such transmission.
 */
bool replay_info(uint8_t index, struct replayInfo *out);

/** Stop playing (UI). */
void replay_stop(void);

/** Copy the state (UI). */
void replay_get(struct replayStatus *out);

#ifdef __cplusplus
}
#endif

#endif /* REPLAY_H */
