/*
 * SPDX-FileCopyrightText: Copyright 2026-2027 OpenOveja-c62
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

#define QUEUE_FRAMES 16     /* 480 ms */
#define PREBUFFER_FRAMES 8  /* 240 ms: smoother jitter buffer */
#define SILENCE_FRAMES 50   /* ~1.5 s of 30 ms frames */
#define THREAD_STACK 4096
#define FOLLOW_HOLD_MS 1100 /* Keep following a timeslot this long */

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
static volatile uint32_t statFrames;     /* Speech frames decoded */
static volatile uint32_t statBad;        /* Of which failed the CRC (BFI) */
static volatile uint32_t statOtherTs;    /* Slots ignored: other timeslot */
/* Playback statistics, playback thread only */
static volatile uint32_t playFrames;   /* Frames played */
static volatile uint32_t playBursts;   /* Playback bursts begun */
static volatile uint32_t playStreams;  /* Output streams started and synced */
static volatile uint32_t playBusy;     /* Speaker path refused */
static volatile uint32_t playNoStream; /* Output stream did not start */
static volatile uint32_t playNoBuffer; /* No output buffer: burst cut */
static uint8_t followTn;               /* rtx thread only, 0 = none */
static volatile uint8_t forcedTn;      /* Timeslot chosen by hand, 0 = auto */

/*
 * Quality of each timeslot, from the speech frames that pass their CRC.
 * A slot of an air-encrypted call decodes almost no frame; a clear one most.
 * Only a slot of good quality is followed. Slots not followed are decoded now
 * and then, to keep their quality up to date. rtx thread only.
 */
#define Q_LOCK 127         /* Lock onto clear timeslot once at least one frame decodes cleanly */
#define Q_KEEP 72          /* below this a followed slot is let go */
#define Q_SAMPLES 3        /* Require 3 decoded pairs before locking onto a slot */
#define PROBE_EVERY 4      /* Slots not followed: decode one of this many */
#define SLOT_STALE_MS 3000 /* A slot silent this long starts afresh */
/*
 * Auto: only start following a slot whose frames carry the talker shown on
 * the screen (talker_ssi == the ISSI of the top line). Slots of calls whose
 * signalling cannot be read come without a talker, and are the whistles.
 * 0 = also accept frames without talker (as before).
 */
#define AUTO_STRICT_TALKER 0
/*
 * Clear speech or ciphertext? The two frames of a slot are 30 ms apart. In clear
 * speech much of a frame (spectrum, pitch, gains) is close to the one before;
 * in an encrypted call the bits are random, so about half of the 137 bits
 * differ. Per slot, a running mean of the number of bits that differ between
 * the two frames of each decoded slot (times 16). A slot is followed only when
 * no other active slot is clearly less random than it.
 */
#define H_MIN_SAMPLES 6     /* Slots measured before they are compared */
#define H_MARGIN (2 * 16)   /* Another slot this much lower (bits) wins */
#define H_SWITCH_MARGIN (3 * 16) /* To leave the followed slot for another */
#define H_SWITCH_SAMPLES 10
/*
 * Absolute limits (bits that differ, times 16). Random bits average 68.5; the
 * clear speech measured on the C62 sits around 60 to 63. A slot is followed
 * only at or below H_LOCK_MAX, and let go when it rises to H_DROP or more,
 * for instance when the call on it is replaced by an encrypted one.
 */
#define H_LOCK_MAX (65 * 16)
#define H_DROP (67 * 16)
#define H_DROP_SAMPLES 16
#define H_ACTIVE_MS 600     /* A slot seen this recently takes part */
#define H_WAIT_MS 900       /* Wait this long for a slot to be measured */
static uint16_t slotH[5];       /* Mean differing bits x16; ~1096 if random */
static uint8_t slotHn[5];       /* Samples, saturating */
static long long slotFirst[5];  /* When the slot appeared afresh */
static uint8_t slotQ[5];       /* Timeslots 1..4 */
static uint8_t slotN[5];       /* Pairs decoded, saturating */
static uint8_t slotSkip[5];
static long long slotSeen[5];
static long long followLast;           /* rtx thread only, ms */
static oa_dec_t decoder;               /* Playback thread only */
static stream_sample_t pcm[2 * OA_FRAME_SAMPLES];

/* Defined in TetraStatus.c: false for a slot of an E2EE call */
bool tetraStatus_slotClear(uint8_t tn);

static bool callIsEncrypted(void)
{
    struct tetraStatus st;
    tetra_getStatus(&st);
    return st.call && st.callEncrypted;
}

static pthread_t thread;
static pthread_attr_t attr;
static volatile bool running;
static volatile bool stopRequest;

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
 * Play queued speech until a second of silence, then release the speaker.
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

    pthread_mutex_lock(&queueMutex);
    queueHead = queueCount = 0;
    pthread_mutex_unlock(&queueMutex);
    followTn = 0;
    memset(slotQ, 0, sizeof(slotQ));
    memset(slotN, 0, sizeof(slotN));
    memset(slotSeen, 0, sizeof(slotSeen));
    memset(slotH, 0, sizeof(slotH));
    memset(slotHn, 0, sizeof(slotHn));
    memset(slotFirst, 0, sizeof(slotFirst));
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
#ifdef __ZEPHYR__
    void *stack;
    size_t size;
    pthread_attr_getstack(&attr, &stack, &size);
    free(stack);
#endif
}

/** Queue the good frames of a decoded slot for the playback thread. */
static void pushFrames(const struct tetra_speech *sp)
{
    pthread_mutex_lock(&queueMutex);
    for (int i = 0; i < 2; i++) {
        /* On overflow drop the oldest frame */
        if (queueCount == QUEUE_FRAMES) {
            queueHead = (queueHead + 1) % QUEUE_FRAMES;
            queueCount--;
        }
        if (sp->bfi[i]) {
            statBad++;
            continue;
        }
        struct frame *f = &queue[(queueHead + queueCount) % QUEUE_FRAMES];
        memcpy(f->bits, sp->bits[i], OA_FRAME_BITS);
        f->bfi = 0;
        queueCount++;
        statFrames++;
    }
    pthread_mutex_unlock(&queueMutex);
}

void tetraSpeech_setSlot(uint8_t tn)
{
    forcedTn = tn <= 4 ? tn : 0;
    followTn = 0;
}

uint8_t tetraSpeech_slot(void)
{
    return forcedTn;
}

uint8_t tetraSpeech_followedTn(void)
{
    if (!running || followTn == 0)
        return 0;
    if (getTick() - followLast >= FOLLOW_HOLD_MS)
        return 0;
    return followTn;
}

/**
 * May this slot be followed: is no other active slot clearly less random?
 * A slot that has just appeared is waited for a little, to be measured.
 */
static bool hBest(uint8_t tn, long long now)
{
    if (slotHn[tn] < H_MIN_SAMPLES || slotH[tn] > H_LOCK_MAX)
        return false;
    for (uint8_t o = 1; o <= 4; o++) {
        if (o == tn || now - slotSeen[o] >= H_ACTIVE_MS)
            continue;
        if (slotHn[o] < H_MIN_SAMPLES) {
            if (now - slotFirst[o] < H_WAIT_MS)
                return false;
            continue;
        }
        if (slotH[o] + H_MARGIN < slotH[tn])
            return false;
    }
    return true;
}

void tetraSpeech_traffic(const struct tetra_traffic *t)
{
    if (!running || t->encrypted || t->circuit_type != 0)
        return;

    /* Timeslot chosen by hand: only this slot, and only clear identified calls */
    uint8_t force = forcedTn;
    if (force != 0) {
        if (t->time.tn != force) {
            statOtherTs++;
            return;
        }
        struct tetraStatus fst;
        tetra_getStatus(&fst);
        bool slotBlocked = callIsEncrypted()
                         || (force >= 1 && force <= 4 && !tetraStatus_slotClear(force))
                         || !fst.call || fst.callEncrypted
                         || fst.callDst == 0 || fst.talker == 0
                         || (t->talker_ssi != 0 && t->talker_ssi != fst.talker);
        if (slotBlocked) {
            if (followTn == force) {
                followTn = 0;
                pthread_mutex_lock(&queueMutex);
                queueHead = queueCount = 0;
                pthread_mutex_unlock(&queueMutex);
            }
            statOtherTs++;
            return;
        }
        if (followTn != force) {
            followTn = force;
            pthread_mutex_lock(&queueMutex);
            queueHead = queueCount = 0;
            pthread_mutex_unlock(&queueMutex);
        }
        followLast = getTick();
        struct tetra_speech fsp;
        tetra_speech_decode(&channelWs, t, &fsp);
        pushFrames(&fsp);
        return;
    }

    /* A slot showing the signalling of an E2EE call is never played */
    if (t->time.tn >= 1 && t->time.tn <= 4
        && !tetraStatus_slotClear(t->time.tn)) {
        if (followTn == t->time.tn) {
            followTn = 0;
            pthread_mutex_lock(&queueMutex);
            queueHead = queueCount = 0;
            pthread_mutex_unlock(&queueMutex);
        }
        statOtherTs++;
        return;
    }
    
    if (callIsEncrypted()) {
        statOtherTs++; // Opcional: contamos que lo hemos ignorado
        return;
    }
    
    


    struct tetraStatus st;
    tetra_getStatus(&st);
    if (!st.call || st.callEncrypted || st.callDst == 0 || st.talker == 0 || t->encrypted || (t->talker_ssi != 0 && t->talker_ssi != st.talker))
        return;

    uint8_t tn = t->time.tn;
    if (tn < 1 || tn > 4)
        return;

    long long now = getTick();
    if (followTn != 0 && now - followLast >= FOLLOW_HOLD_MS) {
        followTn = 0;
        pthread_mutex_lock(&queueMutex);
        queueHead = queueCount = 0;
        pthread_mutex_unlock(&queueMutex);
    }
    if (now - slotSeen[tn] > SLOT_STALE_MS) {
        slotQ[tn] = 0;
        slotN[tn] = 0;
        slotSkip[tn] = 0;
        slotHn[tn] = 0;
    }
    if (slotN[tn] == 0 && slotHn[tn] == 0 && now - slotSeen[tn] > H_ACTIVE_MS)
        slotFirst[tn] = now;
    slotSeen[tn] = now;

    /* Another slot than the followed one: only keep its quality up to date */
    if (followTn != 0 && tn != followTn && ++slotSkip[tn] < PROBE_EVERY)
        return;
    slotSkip[tn] = 0;

    struct tetra_speech sp;
    tetra_speech_decode(&channelWs, t, &sp);

    int sample = ((sp.bfi[0] ? 0 : 1) + (sp.bfi[1] ? 0 : 1)) * 127;
    if (slotN[tn] == 0)
        slotQ[tn] = (uint8_t)sample;
    else
        slotQ[tn] = (uint8_t)((int)slotQ[tn] + (sample - (int)slotQ[tn]) / 8);
    if (slotN[tn] < 255)
        slotN[tn]++;

    if (!sp.bfi[0] && !sp.bfi[1]) {
        unsigned d = 0;
        for (int k = 0; k < OA_FRAME_BITS; k++)
            d += (sp.bits[0][k] ^ sp.bits[1][k]) & 1;
        int s16 = (int)(d * 16);
        if (slotHn[tn] == 0)
            slotH[tn] = (uint16_t)s16;
        else
            slotH[tn] = (uint16_t)((int)slotH[tn] + (s16 - (int)slotH[tn]) / 8);
        if (slotHn[tn] < 255)
            slotHn[tn]++;
    }

    bool clearCallActive = (st.call && !st.callEncrypted && st.callDst != 0 && st.talker != 0 && t->talker_ssi != 0 && t->talker_ssi == st.talker && (!sp.bfi[0] || !sp.bfi[1]));
    uint8_t prevFollow = followTn;
    if (followTn == 0) {
        bool hasClearTalker = (st.call && !st.callEncrypted && st.callDst != 0 && st.talker != 0);
        bool partialStart = (hasClearTalker && slotN[tn] <= 3 && (sp.bfi[0] != sp.bfi[1] || t->talker_ssi == 0));
        uint8_t minLockQ = hasClearTalker ? Q_LOCK : 160;
        if (!tetraStatus_slotClear(tn) || slotQ[tn] < minLockQ || slotN[tn] < Q_SAMPLES
            || partialStart || sp.bfi[0] || sp.bfi[1]
            || !hBest(tn, now)
            || (AUTO_STRICT_TALKER && t->talker_ssi != st.talker)
            || (hasClearTalker && t->talker_ssi != 0 && t->talker_ssi != st.talker))
            return;
        followTn = tn;
        if (followTn != prevFollow) {
            pthread_mutex_lock(&queueMutex);
            queueHead = queueCount = 0;
            pthread_mutex_unlock(&queueMutex);
        }
    } else if (tn != followTn) {
        bool hasClearTalker = (st.call && !st.callEncrypted && st.callDst != 0 && st.talker != 0);
        bool cleanBothHalves = (!sp.bfi[0] && !sp.bfi[1]);
        bool incomingClearFrame = tetraStatus_slotClear(tn)
            && slotQ[tn] >= Q_LOCK && slotN[tn] >= Q_SAMPLES
            && (!sp.bfi[0] || !sp.bfi[1])
            && (!hasClearTalker || t->talker_ssi == st.talker);
        bool verifiedTalkerClear = (hasClearTalker && t->talker_ssi == st.talker
            && incomingClearFrame && cleanBothHalves && slotQ[tn] >= 160 && slotN[tn] >= 3);
        bool lessRandom = slotHn[tn] >= H_SWITCH_SAMPLES
            && slotHn[followTn] >= H_MIN_SAMPLES
            && slotH[tn] <= H_LOCK_MAX
            && slotH[tn] + H_SWITCH_MARGIN < slotH[followTn];
        bool goodFrame = tetraStatus_slotClear(tn) && slotQ[tn] >= Q_LOCK
            && (!sp.bfi[0] || !sp.bfi[1]);
        if ((incomingClearFrame && slotQ[followTn] < Q_LOCK)
            || (verifiedTalkerClear && slotQ[followTn] < 200)
            || (goodFrame && lessRandom)) {
            followTn = tn;
            pthread_mutex_lock(&queueMutex);
            queueHead = queueCount = 0;
            pthread_mutex_unlock(&queueMutex);
        } else {
            /* Keep priority on the followed voice slot; do not mix another slot's frames */
            return;
        }
    }
    followLast = now;
    if (tn == followTn && slotHn[tn] >= H_DROP_SAMPLES && slotH[tn] >= H_DROP) {
        followTn = 0; /* Its frames became random: encrypted, not speech */
        pthread_mutex_lock(&queueMutex);
        queueHead = queueCount = 0;
        pthread_mutex_unlock(&queueMutex);
        return;
    }
    if (slotN[tn] >= 8 && slotQ[tn] < Q_KEEP && !st.voice) {
        followTn = 0;
        pthread_mutex_lock(&queueMutex);
        queueHead = queueCount = 0;
        pthread_mutex_unlock(&queueMutex);
        return;
    }

    if (followTn != tn)
        return;

    pushFrames(&sp);
}

/** Mean differing bits between the two frames of each slot, for the screen. */
void tetraSpeech_randomness(uint8_t h[4])
{
    for (int i = 0; i < 4; i++)
        h[i] = slotHn[i + 1] < 2 ? 0 : (uint8_t)(slotH[i + 1] / 16);
}

/** Quality of the four timeslots, 0..254, for the diagnostics. */
void tetraSpeech_quality(uint8_t q[4])
{
    for (int i = 0; i < 4; i++)
        q[i] = slotQ[i + 1];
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

void tetraSpeech_quality(uint8_t q[4])
{
    q[0] = q[1] = q[2] = q[3] = 0;
}

void tetraSpeech_randomness(uint8_t h[4])
{
    h[0] = h[1] = h[2] = h[3] = 0;
}

void tetraSpeech_setSlot(uint8_t tn)
{
    (void)tn;
}

uint8_t tetraSpeech_slot(void)
{
    return 0;
}

#endif /* CONFIG_TETRA_SPEECH */






