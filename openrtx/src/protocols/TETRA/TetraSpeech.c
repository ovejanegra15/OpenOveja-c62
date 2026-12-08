/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "protocols/TETRA/TetraSpeech.h"
#include "protocols/TETRA/TetraStatus.h"

/* Defined in TetraStatus.c: may this timeslot's speech be played? */
bool tetraStatus_clearSlot(uint8_t tn, uint32_t talker, uint16_t callId);

#ifdef CONFIG_TETRA_SPEECH

#include <pthread.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <openacelp.h>
#include <tetra/tetra.h>
#include "core/audio_path.h"
#include "core/audio_stream.h"
#include "interfaces/delays.h"

#define QUEUE_FRAMES 16        /* 480 ms */
#define PREBUFFER_FRAMES 5     /* 150 ms */
#define SILENCE_FRAMES 15      /* ~450 ms of 30 ms frames */
#define THREAD_STACK 4096
#define CALL_IDLE_RESET_MS 900
/*
 * TEST: play only this timeslot (1..4), whatever the signalling says. Set it
 * to the slot where the SDR sees the clear call. 0 = automatic selection.
 */
#define TETRA_FORCE_TN 0

#define MIN_GOOD_STREAK 4      /* require a steadier run of good frames */
#define MAX_BAD_STREAK 6       /* ~180 ms in a row: flush */

struct frame {
    uint8_t bits[OA_FRAME_BITS];
    uint8_t bfi;
};

/* Queue from the rtx thread (libtetra callback) to the playback thread */
static pthread_mutex_t queueMutex = PTHREAD_MUTEX_INITIALIZER;
static struct frame queue[QUEUE_FRAMES];
static unsigned queueHead;
static unsigned queueCount;

static struct tetra_speech_ws channelWs; /* rtx thread only */
static volatile uint32_t statFrames;     /* Speech frames queued/decoded */
static volatile uint32_t statBad;        /* Bad frames (BFI) */
static volatile uint32_t statOtherTs;    /* Slots ignored: other timeslot or mismatch */
static volatile uint32_t statStolenU;    /* Traffic slots with TETRA_HALF_STOLEN_U */

/* Playback statistics, playback thread only */
static volatile uint32_t playFrames;
static volatile uint32_t playBursts;
static volatile uint32_t playStreams;
static volatile uint32_t playBusy;
static volatile uint32_t playNoStream;
static volatile uint32_t playNoBuffer;

static long long tsLast[5]; /* rtx thread only, per timeslot 1..4 (ms) */
static oa_dec_t decoder;    /* Playback thread only */
static stream_sample_t pcm[2 * OA_FRAME_SAMPLES];

static pthread_t thread;
static pthread_attr_t attr;
static volatile bool running;
static volatile bool stopRequest;

static void flushQueueLocked(void)
{
    queueHead = 0;
    queueCount = 0;
}

static void flushQueue(void)
{
    pthread_mutex_lock(&queueMutex);
    flushQueueLocked();
    pthread_mutex_unlock(&queueMutex);
}

static unsigned queued(void)
{
    pthread_mutex_lock(&queueMutex);
    unsigned n = queueCount;
    pthread_mutex_unlock(&queueMutex);
    return n;
}

static bool pop(struct frame *f)
{
    bool ok = false;
    pthread_mutex_lock(&queueMutex);
    if (queueCount > 0) {
        *f = queue[queueHead];
        queueHead = (queueHead + 1) % QUEUE_FRAMES;
        queueCount--;
        ok = true;
    }
    pthread_mutex_unlock(&queueMutex);
    return ok;
}

/**
 * Play queued speech until silence or path loss, then release the speaker.
 */
static void playBurst(void)
{
    playBursts++;
    pathId path = audioPath_request(SOURCE_MCU, SINK_SPK, PRIO_RX);
    if (audioPath_getStatus(path) != PATH_OPEN) {
        playBusy++;
        audioPath_release(path);
        sleepFor(0, 100);
        return;
    }

    memset(pcm, 0, sizeof(pcm));
    streamId stream = audioStream_start(path, pcm, 2 * OA_FRAME_SAMPLES, 8000,
                                        STREAM_OUTPUT | BUF_CIRC_DOUBLE);
    if (stream < 0) {
        playNoStream++;
        audioPath_release(path);
        sleepFor(0, 100);
        return;
    }

    memset(&decoder, 0, sizeof(decoder));
    oa_dec_init(&decoder, &oa_tables_tetra);
    outputStream_sync(stream, false);
    playStreams++;

    unsigned silence = 0;
    while (!stopRequest && silence < SILENCE_FRAMES
           && audioPath_getStatus(path) == PATH_OPEN) {
        stream_sample_t *out = outputStream_getIdleBuffer(stream);
        if (out == NULL) {
            playNoBuffer++;
            break;
        }

        struct frame f;
        if (pop(&f)) {
            oa_dec_frame(&decoder, f.bits, f.bfi, out);
            playFrames++;
            silence = 0;
        } else {
            memset(out, 0, OA_FRAME_SAMPLES * sizeof(*out));
            silence++;
        }
        outputStream_sync(stream, true);
    }

    audioStream_stop(stream);
    audioPath_release(path);
}

static void *playback(void *arg)
{
    (void)arg;
    while (!stopRequest) {
        if (queued() >= PREBUFFER_FRAMES)
            playBurst();
        else
            sleepFor(0, 10);
    }
    return NULL;
}

void tetraSpeech_start(void)
{
    if (running)
        return;

    flushQueue();
    memset(tsLast, 0, sizeof(tsLast));
    stopRequest = false;

    pthread_attr_init(&attr);
#ifdef __ZEPHYR__
    void *stack = malloc(THREAD_STACK);
    if (stack == NULL)
        return;
    pthread_attr_setstack(&attr, stack, THREAD_STACK);
#else
    pthread_attr_setstacksize(&attr, THREAD_STACK);
#endif
    running = pthread_create(&thread, &attr, playback, NULL) == 0;
#ifdef __ZEPHYR__
    if (!running)
        free(stack);
#endif
}

void tetraSpeech_stop(void)
{
    if (!running)
        return;

    stopRequest = true;
    pthread_join(thread, NULL);
    running = false;
    flushQueue();
#ifdef __ZEPHYR__
    void *stack;
    size_t size;
    pthread_attr_getstack(&attr, &stack, &size);
    free(stack);
#endif
}

void tetraSpeech_traffic(const struct tetra_traffic *t)
{
    if (!running || t == NULL)
        return;

    static uint8_t callTn = 0;
    static long long lastCallFrameMs = 0;
    static int goodStreak = 0, badStreak = 0;
    long long now = getTick();

    if (t->encrypted || t->circuit_type != 0) {
        statOtherTs++;
        return;
    }
    if (t->half[0] == TETRA_HALF_STOLEN_U || t->half[1] == TETRA_HALF_STOLEN_U) {
        statStolenU++;
        return;
    }
    uint8_t tn = t->time.tn;
    if (tn < 1 || tn > 4)
        return;

#if TETRA_FORCE_TN
    if (tn != TETRA_FORCE_TN) {
        statOtherTs++;
        return;
    }
#endif

    /* Release the lock if the call has been silent for a while */
    if (callTn != 0 && now - lastCallFrameMs >= CALL_IDLE_RESET_MS) {
        callTn = 0;
        flushQueue();
    }

    /* While a call is locked, other slots/calls are ignored untouched */
    if (callTn != 0 && tn != callTn) {
        statOtherTs++;
        return;
    }

    /* Only audio of calls that the signalling marks as clear */
#if !TETRA_FORCE_TN
    if (!tetraStatus_clearSlot(tn, t->talker_ssi, t->call_id)) {
        statOtherTs++;
        return;
    }
#endif

    if (callTn == 0) {
        callTn = tn;
        goodStreak = badStreak = 0;
        memset(&channelWs, 0, sizeof(channelWs));
        flushQueue();
    }
    lastCallFrameMs = now;
    tsLast[tn] = now;

    struct tetra_speech sp;
    tetra_speech_decode(&channelWs, t, &sp);

    pthread_mutex_lock(&queueMutex);
    for (int i = 0; i < 2; i++) {
        bool bad = sp.bfi[i] != 0;
        if (bad) {
            statBad++;
            badStreak++;
            goodStreak = 0;
        } else {
            badStreak = 0;
            goodStreak++;
        }
        if (badStreak >= MAX_BAD_STREAK) {
            flushQueueLocked();
            continue;
        }
        if (bad)
            continue;
        if (goodStreak < MIN_GOOD_STREAK && queueCount == 0)
            continue;
        if (queueCount == QUEUE_FRAMES) {
            queueHead = (queueHead + 1) % QUEUE_FRAMES;
            queueCount--;
        }
        struct frame *fr = &queue[(queueHead + queueCount) % QUEUE_FRAMES];
        memcpy(fr->bits, sp.bits[i], OA_FRAME_BITS);
        fr->bfi = bad;
        queueCount++;
        statFrames++;
    }
    pthread_mutex_unlock(&queueMutex);
}

void tetraSpeech_playStats(uint32_t *played, uint32_t *busy, uint32_t *noStream,
                           uint32_t *noBuffer, uint32_t *bursts,
                           uint32_t *streams)
{
    *bursts = playBursts;
    *streams = playStreams;
    *played = playFrames;
    *busy = playBusy;
    *noStream = playNoStream;
    *noBuffer = playNoBuffer;
}

void tetraSpeech_stats(uint32_t *frames, uint32_t *bad, uint32_t *otherTs)
{
    *frames = statFrames;
    *bad = statBad;
    *otherTs = statOtherTs;
}

uint32_t tetraSpeech_stolenU(void)
{
    return statStolenU;
}

#else  /* CONFIG_TETRA_SPEECH */

void tetraSpeech_stats(uint32_t *frames, uint32_t *bad, uint32_t *otherTs)
{
    *frames = *bad = *otherTs = 0;
}

uint32_t tetraSpeech_stolenU(void)
{
    return 0;
}

void tetraSpeech_playStats(uint32_t *played, uint32_t *busy, uint32_t *noStream,
                           uint32_t *noBuffer, uint32_t *bursts,
                           uint32_t *streams)
{
    *played = *busy = *noStream = *noBuffer = *bursts = *streams = 0;
}

void tetraSpeech_start(void)
{
}

void tetraSpeech_stop(void)
{
}

void tetraSpeech_traffic(const struct tetra_traffic *t)
{
    (void)t;
}

#endif /* CONFIG_TETRA_SPEECH */
