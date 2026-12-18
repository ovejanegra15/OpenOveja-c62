/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenOveja-c62 Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "core/notify_tone.h"
#include <math.h>

#define TONE_RATE        8000   /* Hz, same as the speech output streams    */
#define TONE_FRAME       160    /* Samples per half buffer, 20 ms           */
#define TONE_AMPLITUDE   14000  /* Out of 32767                             */
#define TONE_FADE        48     /* Samples of fade in and fade out (6 ms)   */
#define SINE_TABLE_SIZE  256

static int16_t sineTable[SINE_TABLE_SIZE];
static bool    sineReady = false;

static void buildSineTable(void)
{
    if (sineReady)
        return;

    for (int i = 0; i < SINE_TABLE_SIZE; i++)
        sineTable[i] = (int16_t)(sinf((2.0f * 3.14159265f * (float)i)
                                      / (float)SINE_TABLE_SIZE)
                                 * (float)TONE_AMPLITUDE);
    sineReady = true;
}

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
    buildSineTable();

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

#include <zephyr/kernel.h>
#include <string.h>
#include "core/audio_path.h"
#include "core/audio_stream.h"

/* Two beeps: tone, short silence, tone. */
static const struct toneStep SMS_BEEPS[] = {
    { 1500, 160 },
    {    0,  90 },
    { 1500, 160 },
    {    0,   0 }
};

#define TONE_STACK_SIZE 2048
#define TONE_PRIORITY   K_PRIO_PREEMPT(8)

K_THREAD_STACK_DEFINE(toneStack, TONE_STACK_SIZE);
static struct k_thread toneThread;
K_SEM_DEFINE(toneSem, 0, 1);
static bool toneThreadStarted = false;

/* Double buffer for the output stream: static, no heap use. */
static int16_t toneBuffer[TONE_FRAME * 2];

static void playMelody(const struct toneStep *steps)
{
    pathId path = audioPath_request(SOURCE_MCU, SINK_SPK, PRIO_PROMPT);
    if (path < 0)
        return;     // Speaker busy with something more important

    memset(toneBuffer, 0, sizeof(toneBuffer));
    streamId stream = audioStream_start(path, toneBuffer, TONE_FRAME * 2,
                                        TONE_RATE,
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

static void toneThreadFn(void *a, void *b, void *c)
{
    (void)a;
    (void)b;
    (void)c;

    while (1) {
        k_sem_take(&toneSem, K_FOREVER);
        playMelody(SMS_BEEPS);
    }
}

void notify_playSms(void)
{
    if (toneThreadStarted == false) {
        toneThreadStarted = true;
        k_thread_create(&toneThread, toneStack, K_THREAD_STACK_SIZEOF(toneStack),
                        toneThreadFn, NULL, NULL, NULL, TONE_PRIORITY, 0,
                        K_NO_WAIT);
        k_thread_name_set(&toneThread, "tone");
    }

    // A request that arrives while the melody is playing is dropped
    k_sem_give(&toneSem);
}

#else

void notify_playSms(void)
{
}

#endif /* __ZEPHYR__ */
