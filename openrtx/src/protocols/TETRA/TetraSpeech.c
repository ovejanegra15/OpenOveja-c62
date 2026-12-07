/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "protocols/TETRA/TetraSpeech.h"
#include "protocols/TETRA/TetraStatus.h"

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
#define SILENCE_FRAMES 40      /* ~1.2 s of 30 ms frames */
#define THREAD_STACK 4096
#define CALL_IDLE_RESET_MS 900
#define MIN_GOOD_STREAK 2      /* Require consecutive clean frames to avoid squelch chirps */
#define MAX_BAD_STREAK 6       /* Flush queue on sustained bad frames (whistles/noise) */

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
static volatile uint32_t statOtherTs;    /* Slots ignored: other timeslot or non-call */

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
            if (f.bfi) {
                memset(out, 0, OA_FRAME_SAMPLES * sizeof(*out));
            } else {
                oa_dec_frame(&decoder, f.bits, f.bfi, out);
            }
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
    static uint32_t activeGssi = 0;
    static uint32_t activeIssi = 0;
    static long long lastCallFrameMs = 0;
    static int goodStreak = 0;
    static int badStreak = 0;
    long long now = getTick();

    if (t->encrypted || t->circuit_type != 0) {
        flushQueue();
        return;
    }

    uint8_t tn = t->time.tn;
    if (tn < 1 || tn > 4)
        return;

    struct tetraStatus st;
    tetra_getStatus(&st);

    /* Reset call lock if call ended or active timeslot went silent */
    if (callTn != 0 && (!st.call || st.callEncrypted
                        || (now - lastCallFrameMs) >= CALL_IDLE_RESET_MS)) {
        callTn = 0;
        activeGssi = 0;
        activeIssi = 0;
        goodStreak = 0;
        badStreak = 0;
        memset(&channelWs, 0, sizeof(channelWs));
        flushQueue();
    }

    /* Require an active clear call with at least one valid SSI/GSSI */
    uint32_t dst = (st.callDst != 0) ? (uint32_t)st.callDst : 0;
    uint32_t src = (t->talker_ssi != 0) ? (uint32_t)t->talker_ssi
                   : ((st.talker != 0) ? (uint32_t)st.talker : 0);

    if (!st.call || st.callEncrypted || (dst == 0 && src == 0)) {
        statOtherTs++;
        return;
    }

    /* Lock onto the timeslot of the valid call once */
    if (callTn == 0) {
        callTn = tn;
        activeGssi = dst;
        activeIssi = src;
        goodStreak = 0;
        badStreak = 0;
        memset(&channelWs, 0, sizeof(channelWs));
        flushQueue();
    } else {
        if (activeGssi == 0 && dst != 0)
            activeGssi = dst;
        if (activeIssi == 0 && src != 0)
            activeIssi = src;
    }

    /* Strictly ignore any other timeslot while this call is active */
    if (tn != callTn) {
        statOtherTs++;
        return;
    }

    /* Reject conflicting GSSI or ISSI on the locked timeslot */
    if (activeGssi != 0 && dst != 0 && dst != activeGssi) {
        statOtherTs++;
        return;
    }
    if (activeIssi != 0 && src != 0 && src != activeIssi) {
        statOtherTs++;
        return;
    }

    lastCallFrameMs = now;
    tsLast[tn] = now;

    struct tetra_speech sp;
    tetra_speech_decode(&channelWs, t, &sp);

    /* Reject frames with BFI to prevent whistles/noise bursts */
    if (sp.bfi[0] != 0 || sp.bfi[1] != 0) {
        uint8_t badInPair = (sp.bfi[0] != 0 ? 1 : 0) + (sp.bfi[1] != 0 ? 1 : 0);
        statBad += badInPair;
        badStreak += badInPair;
        goodStreak = 0;
        if (badStreak >= MAX_BAD_STREAK) {
            flushQueue();
        }
        return;
    }

    badStreak = 0;
    goodStreak += 2;

    if (goodStreak < MIN_GOOD_STREAK) {
        return;
    }

    pthread_mutex_lock(&queueMutex);
    for (int i = 0; i < 2; i++) {
        if (queueCount == QUEUE_FRAMES) {
            queueHead = (queueHead + 1) % QUEUE_FRAMES;
            queueCount--;
        }
        struct frame *f = &queue[(queueHead + queueCount) % QUEUE_FRAMES];
        memcpy(f->bits, sp.bits[i], OA_FRAME_BITS);
        f->bfi = 0;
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

#else  /* CONFIG_TETRA_SPEECH */

void tetraSpeech_stats(uint32_t *frames, uint32_t *bad, uint32_t *otherTs)
{
    *frames = *bad = *otherTs = 0;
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
