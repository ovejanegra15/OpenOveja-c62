/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenOveja-c62 Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "core/notify_tone.h"

/*
 * Memory note: the heap of this firmware is very tight (voice transmission
 * needs a 16 KB stack plus Codec2 on top of it), so this module keeps no RAM
 * of its own while idle: the sine table is constant (flash) and the thread
 * stack is allocated only while a melody is playing and freed right after.
 */

#define TONE_RATE        8000   /* Hz, same as the speech output streams    */
#define TONE_FRAME       160    /* Samples per half buffer, 20 ms           */
#define TONE_FADE        48     /* Samples of fade in and fade out (6 ms)   */
#define SINE_TABLE_SIZE  256

/* One period of a sine wave, amplitude 14000 out of 32767. */
static const int16_t sineTable[SINE_TABLE_SIZE] = {
         0,    344,    687,   1030,   1372,   1714,   2054,   2393,
      2731,   3067,   3402,   3734,   4064,   4392,   4716,   5039,
      5358,   5673,   5986,   6295,   6600,   6901,   7197,   7490,
      7778,   8061,   8340,   8613,   8882,   9144,   9402,   9654,
      9899,  10139,  10373,  10601,  10822,  11037,  11245,  11446,
     11641,  11828,  12008,  12181,  12347,  12505,  12656,  12799,
     12934,  13062,  13182,  13293,  13397,  13493,  13580,  13660,
     13731,  13794,  13848,  13895,  13933,  13962,  13983,  13996,
     14000,  13996,  13983,  13962,  13933,  13895,  13848,  13794,
     13731,  13660,  13580,  13493,  13397,  13293,  13182,  13062,
     12934,  12799,  12656,  12505,  12347,  12181,  12008,  11828,
     11641,  11446,  11245,  11037,  10822,  10601,  10373,  10139,
      9899,   9654,   9402,   9144,   8882,   8613,   8340,   8061,
      7778,   7490,   7197,   6901,   6600,   6295,   5986,   5673,
      5358,   5039,   4716,   4392,   4064,   3734,   3402,   3067,
      2731,   2393,   2054,   1714,   1372,   1030,    687,    344,
         0,   -344,   -687,  -1030,  -1372,  -1714,  -2054,  -2393,
     -2731,  -3067,  -3402,  -3734,  -4064,  -4392,  -4716,  -5039,
     -5358,  -5673,  -5986,  -6295,  -6600,  -6901,  -7197,  -7490,
     -7778,  -8061,  -8340,  -8613,  -8882,  -9144,  -9402,  -9654,
     -9899, -10139, -10373, -10601, -10822, -11037, -11245, -11446,
    -11641, -11828, -12008, -12181, -12347, -12505, -12656, -12799,
    -12934, -13062, -13182, -13293, -13397, -13493, -13580, -13660,
    -13731, -13794, -13848, -13895, -13933, -13962, -13983, -13996,
    -14000, -13996, -13983, -13962, -13933, -13895, -13848, -13794,
    -13731, -13660, -13580, -13493, -13397, -13293, -13182, -13062,
    -12934, -12799, -12656, -12505, -12347, -12181, -12008, -11828,
    -11641, -11446, -11245, -11037, -10822, -10601, -10373, -10139,
     -9899,  -9654,  -9402,  -9144,  -8882,  -8613,  -8340,  -8061,
     -7778,  -7490,  -7197,  -6901,  -6600,  -6295,  -5986,  -5673,
     -5358,  -5039,  -4716,  -4392,  -4064,  -3734,  -3402,  -3067,
     -2731,  -2393,  -2054,  -1714,  -1372,  -1030,   -687,   -344,
};

static size_t stepSamples(const struct toneStep *step)
{
    return ((size_t)step->ms * TONE_RATE) / 1000;
}

size_t toneMelody_length(const struct toneStep *steps)
{
    size_t total = 0;
    for (const struct toneStep *s = steps; s->ms != 0; s++)
        total += stepSamples(s);
    return total;
}

bool toneMelody_render(const struct toneStep *steps, size_t position,
                       int16_t *out, size_t count)
{
    size_t total = toneMelody_length(steps);

    for (size_t n = 0; n < count; n++) {
        size_t pos = position + n;
        int16_t sample = 0;

        if (pos < total) {
            // Find the step containing this sample
            size_t start = 0;
            const struct toneStep *s = steps;
            while ((s->ms != 0) && (pos >= start + stepSamples(s))) {
                start += stepSamples(s);
                s++;
            }

            if (s->freq != 0) {
                size_t len = stepSamples(s);
                size_t i   = pos - start;

                // Phase is derived from the position inside the tone, so the
                // render can start at any sample and stays continuous.
                uint32_t inc   = (uint32_t)(((uint64_t)s->freq << 32) / TONE_RATE);
                uint32_t phase = inc * (uint32_t)i;
                int32_t  value = sineTable[phase >> 24];

                // Fade in / fade out
                size_t fade = TONE_FADE;
                if (i < fade)
                    value = (value * (int32_t)i) / (int32_t)fade;
                else if ((len - i) <= fade)
                    value = (value * (int32_t)(len - i)) / (int32_t)fade;

                sample = (int16_t)value;
            }
        }

        out[n] = sample;
    }

    return (position + count) < total;
}

#ifdef __ZEPHYR__

#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include "core/audio_path.h"
#include "core/audio_stream.h"

/* The thread stack also holds the 640 byte sample buffer. */
#define TONE_STACK_SIZE 3584

/* Four short beeps: tone, short silence, tone, ... */
static const struct toneStep SMS_BEEPS[] = {
    { 1500, 160 },
    {    0,  90 },
    { 1500, 160 },
    {    0,  90 },
    { 1500, 160 },
    {    0,  90 },
    { 1500, 160 },
    {    0,   0 }
};

static pthread_t     toneTid;
static void         *toneStackMem = NULL;   /* Not NULL: thread not reaped yet */
static volatile bool toneRunning  = false;  /* Melody still playing            */

static void playMelody(const struct toneStep *steps, int16_t *buffer)
{
    pathId path = audioPath_request(SOURCE_MCU, SINK_SPK, PRIO_PROMPT);
    if (path < 0)
        return;     // Speaker busy with something more important

    memset(buffer, 0, TONE_FRAME * 2 * sizeof(int16_t));
    streamId stream = audioStream_start(path, buffer, TONE_FRAME * 2, TONE_RATE,
                                        STREAM_OUTPUT | BUF_CIRC_DOUBLE);
    if (stream < 0) {
        audioPath_release(path);
        return;
    }

    outputStream_sync(stream, false);

    size_t position = 0;
    bool   more     = true;
    while (more) {
        if (audioPath_getStatus(path) != PATH_OPEN)
            break;

        stream_sample_t *idle = outputStream_getIdleBuffer(stream);
        if (idle == NULL)
            break;

        more = toneMelody_render(steps, position, idle, TONE_FRAME);
        position += TONE_FRAME;
        outputStream_sync(stream, true);
    }

    audioStream_stop(stream);
    audioPath_release(path);
}

static void *toneThreadFn(void *arg)
{
    (void)arg;

    int16_t frameBuffer[TONE_FRAME * 2];
    playMelody(SMS_BEEPS, frameBuffer);

    toneRunning = false;
    return NULL;
}

/* Join the finished thread and give its stack back to the heap. */
static void reap(void)
{
    pthread_join(toneTid, NULL);
    free(toneStackMem);
    toneStackMem = NULL;
}

void notify_poll(void)
{
    if ((toneStackMem != NULL) && (toneRunning == false))
        reap();
}

void notify_playSms(void)
{
    if (toneStackMem != NULL) {
        if (toneRunning)
            return;     // Still playing the previous one
        reap();
    }

    void *stack = malloc(TONE_STACK_SIZE);
    if (stack == NULL)
        return;

    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstack(&attr, stack, TONE_STACK_SIZE);

    toneStackMem = stack;
    toneRunning  = true;
    if (pthread_create(&toneTid, &attr, toneThreadFn, NULL) != 0) {
        toneRunning  = false;
        toneStackMem = NULL;
        free(stack);
    }
}

#else

void notify_poll(void)
{
}

void notify_playSms(void)
{
}

#endif /* __ZEPHYR__ */
