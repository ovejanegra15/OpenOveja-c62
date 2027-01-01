/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <math.h>
#include <stdbool.h>
#include <string.h>
#include "hwconfig.h"
#include "core/startup_sound.h"

#define MAX_PARTS 4

/*
 * A note: its length and up to four sine parts. Shaped notes rise in 4 ms
 * and fall in their last 10 ms, as a beep; the others only fade at the
 * start and end of the whole sound. No parts: silence.
 */
struct note {
    uint16_t ms;
    uint8_t parts;
    bool shaped;
    struct {
        uint16_t hz;
        float level;
    } part[MAX_PARTS];
};

/* A beep-like note: the tone and two soft harmonics */
#define BEEP(ms, hz)                                                      \
    { ms, 3, true, { { hz, 0.45f }, { 2 * (hz), 0.11f }, { 3 * (hz), 0.045f } } }
#define REST(ms) { ms, 0, false, { { 0, 0 } } }
#define TONE(ms, hz) { ms, 1, false, { { hz, 0.45f } } }

/* Motorola: the four rising notes of a MOTOTRBO radio */
static const struct note motorola[] = {
    { 200, 1, false, { { 261, 0.0163f } } },
    { 200, 2, false, { { 392, 0.0368f }, { 784, 0.1063f } } },
    { 200, 3, false, { { 330, 0.0223f }, { 660, 0.2237f }, { 990, 0.1869f } } },
    { 160,
      4,
      false,
      { { 524, 0.1228f },
        { 1048, 0.2218f },
        { 1572, 0.2695f },
        { 2096, 0.3414f } } },
};

/* C, E, G and the C above */
static const struct note arpeggio[] = {
    BEEP(100, 523), BEEP(100, 659), BEEP(100, 784), BEEP(220, 1047),
};

/* A fast 1200 / 1800 Hz burst, as at the start of a data burst */
static const struct note dataBurst[] = {
    TONE(35, 1200), TONE(35, 1800), TONE(35, 1200),
    TONE(35, 1800), TONE(35, 1200), TONE(35, 1800),
};

/* Three rising pips */
static const struct note threeBeeps[] = {
    BEEP(80, 880), REST(70), BEEP(80, 988), REST(70), BEEP(140, 1319),
};

static const struct note beep[] = { BEEP(150, 1000) };

static const struct {
    const char *name;
    const struct note *notes;
    unsigned count;
} styles[STARTUP_SOUND_STYLES] = {
    { "Motorola", motorola, sizeof(motorola) / sizeof(motorola[0]) },
    { "Arpeggio", arpeggio, sizeof(arpeggio) / sizeof(arpeggio[0]) },
    { "Data burst", dataBurst, sizeof(dataBurst) / sizeof(dataBurst[0]) },
    { "Three beeps", threeBeeps, sizeof(threeBeeps) / sizeof(threeBeeps[0]) },
    { "Beep", beep, 1 },
    { "Off", NULL, 0 },
};

/* Full scale of the recording, a little below the DAC's for headroom */
#define FULL_SCALE 26000.0f
#define FADE (STARTUP_SOUND_RATE / 333) /* 3 ms at the start and the end */
#define RISE (STARTUP_SOUND_RATE / 250) /* 4 ms, a shaped note */
#define FALL (STARTUP_SOUND_RATE / 100) /* 10 ms, a shaped note */
#define PI_F 3.14159265f

static size_t noteLength(const struct note *n)
{
    return (size_t)n->ms * STARTUP_SOUND_RATE / 1000;
}

const char *startupSound_name(uint8_t style)
{
    return (style < STARTUP_SOUND_STYLES) ? styles[style].name : "";
}

size_t startupSound_length(uint8_t style)
{
    size_t total = 0;
    if (style >= STARTUP_SOUND_STYLES)
        return 0;
    for (unsigned n = 0; n < styles[style].count; n++)
        total += noteLength(&styles[style].notes[n]);
    return total;
}

size_t startupSound_render(uint8_t style, int16_t *out, size_t first,
                           size_t max)
{
    size_t total = startupSound_length(style);
    size_t count = 0;

    for (size_t i = first; i < total && count < max; i++, count++) {
        const struct note *notes = styles[style].notes;
        unsigned n = 0;
        size_t start = 0;
        while (i >= start + noteLength(&notes[n])) {
            start += noteLength(&notes[n]);
            n++;
        }
        const struct note *note = &notes[n];

        /* One time base for all the notes: no phase jump inside a note */
        float t = (float)i / STARTUP_SOUND_RATE;
        float v = 0;
        for (unsigned p = 0; p < note->parts; p++) {
            float cycles = t * note->part[p].hz;
            cycles -= floorf(cycles);
            v += note->part[p].level * sinf(2.0f * PI_F * cycles);
        }
        if (note->shaped) {
            size_t in = i - start, len = noteLength(note);
            if (in < RISE)
                v *= (float)in / RISE;
            if (len - in <= FALL)
                v *= (float)(len - 1 - in) / FALL;
        }
        v *= FULL_SCALE;
        if (i < FADE)
            v = v * (float)i / FADE;
        if (total - i <= FADE)
            v = v * (float)(total - 1 - i) / FADE;
        out[count] = (int16_t)lrintf(v);
    }

    return count;
}

#ifdef CONFIG_STARTUP_SOUND
#include "core/audio_path.h"
#include "core/audio_stream.h"

void startupSound_play(uint8_t style, uint8_t quieter)
{
    startupSound_playUntil(style, quieter, NULL);
}

void startupSound_playUntil(uint8_t style, uint8_t quieter, bool (*stop)(void))
{
    static stream_sample_t buf[2 * 240]; /* Two halves of 30 ms */
    const size_t half = sizeof(buf) / sizeof(buf[0]) / 2;
    size_t total = startupSound_length(style);

    if (total == 0)
        return;

    pathId path = audioPath_request(SOURCE_MCU, SINK_SPK, PRIO_PROMPT);
    if (audioPath_getStatus(path) != PATH_OPEN) {
        audioPath_release(path);
        return;
    }

    memset(buf, 0, sizeof(buf));
    streamId stream = audioStream_start(path, buf, 2 * half, STARTUP_SOUND_RATE,
                                        STREAM_OUTPUT | BUF_CIRC_DOUBLE);
    if (stream < 0) {
        audioPath_release(path);
        return;
    }

    outputStream_sync(stream, false);
    /* The sound, then two halves of silence so that all of it plays */
    for (size_t pos = 0; pos < total + 2 * half; pos += half) {
        if (stop != NULL && stop())
            break;
        stream_sample_t *out = outputStream_getIdleBuffer(stream);
        if (out == NULL)
            break;
        size_t n = startupSound_render(style, out, pos, half);
        for (size_t i = 0; i < n; i++)
            out[i] = (stream_sample_t)(out[i] >> quieter);
        memset(out + n, 0, (half - n) * sizeof(out[0]));
        outputStream_sync(stream, true);
    }

    audioStream_stop(stream);
    audioPath_release(path);
}
#endif
