/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <stddef.h>
#include <string.h>
#include "core/audio_path.h"
#include "core/audio_stream.h"
#include "core/roger_beep.h"
#include "hwconfig.h"
#include "interfaces/delays.h"

/* A tone (or silence, hz 0) for a time */
struct step {
    uint16_t hz;
    uint16_t ms;
};

/* Two rising tones */
static const struct step classic[] = { { 1000, 90 }, { 1500, 90 } };

/* One short beep */
static const struct step single[] = { { 1200, 120 } };

/* Two short beeps */
static const struct step twice[] = { { 1600, 60 }, { 0, 40 }, { 1600, 60 } };

/* Three quick rising tones */
static const struct step chirp[] = { { 1200, 45 }, { 1600, 45 }, { 2000, 60 } };

/* Falling, then low: a "bloop" */
static const struct step bloop[] = { { 1400, 50 }, { 900, 50 }, { 600, 70 } };

/* K, Morse for "over": dah dit dah */
static const struct step morseK[] = {
    { 800, 180 }, { 0, 60 }, { 800, 60 }, { 0, 60 }, { 800, 180 },
};

static const struct {
    const char *name;
    const struct step *steps;
    size_t n;
} styles[ROGER_BEEP_STYLES] = {
    { "Off", NULL, 0 },
    { "Classic", classic, sizeof(classic) / sizeof(classic[0]) },
    { "Single", single, sizeof(single) / sizeof(single[0]) },
    { "Double", twice, sizeof(twice) / sizeof(twice[0]) },
    { "Chirp", chirp, sizeof(chirp) / sizeof(chirp[0]) },
    { "Bloop", bloop, sizeof(bloop) / sizeof(bloop[0]) },
    { "Morse K", morseK, sizeof(morseK) / sizeof(morseK[0]) },
    { "Sweep", NULL, 0 },    /* Played by sweep() */
    { "Moto MDC", NULL, 0 }, /* Played by mdcBurst() */
};

#define STYLE_SWEEP 7
#define STYLE_MDC 8

/** A rising sweep, 700 to 2300 Hz in 0.2 s */
static void sweep(rogerBeepTone tone)
{
    for (uint16_t hz = 700; hz <= 2300; hz += 80) {
        tone(hz);
        delayMs(10);
    }
}

/**
 * The sound of a Motorola MDC-1200 data burst, the "brrrp" many Motorola
 * radios send when keyed or unkeyed: 1200 baud FSK, 1200 Hz for a 1 and
 * 1800 Hz for a 0, here with a fixed bit pattern (it carries no ID).
 */
static void mdcBurst(rogerBeepTone tone)
{
    /* Bit sync (alternating), a sync word, then a scrambled payload: 0.15 s */
    uint32_t lfsr = 0x1d872b41u;

    for (unsigned bit = 0; bit < 180; bit++) {
        unsigned one;
        if (bit < 24) {
            one = bit & 1;
        } else if (bit < 64) {
            one = (0x07092a446full >> (63 - bit)) & 1;
        } else {
            one = lfsr & 1;
            lfsr = (lfsr >> 1) ^ ((lfsr & 1) ? 0xa3000000u : 0);
        }
        tone(one ? 1200 : 1800);
        delayUs(833);
    }
}

/* Talk permit tones */
static const struct step tpBeep[] = { { 1000, 100 } };
static const struct step tpDouble[] = { { 1400, 50 }, { 0, 30 }, { 1400, 50 } };
/*
 * Measured from recordings of three radios: Motorola's trunking talk permit
 * (910 Hz, four bursts getting longer), three short 1000 Hz beeps, and four
 * notes, G C G E.
 */
static const struct step tpMoto[] = {
    { 910, 26 }, { 0, 21 }, { 910, 27 }, { 0, 21 },
    { 910, 51 }, { 0, 31 }, { 910, 77 },
};
static const struct step tpTriple[] = {
    { 1000, 23 }, { 0, 17 }, { 1000, 23 }, { 0, 17 }, { 1000, 23 },
};
static const struct step tpMelody[] = {
    { 1568, 30 },
    { 1047, 40 },
    { 1568, 40 },
    { 1319, 40 },
};
static const struct step tpChime[] = { { 1500, 60 }, { 1000, 90 } };

static const struct {
    const char *name;
    const struct step *steps;
    size_t n;
} permits[TALK_PERMIT_STYLES] = {
    { "Off", NULL, 0 },
    { "Beep", tpBeep, sizeof(tpBeep) / sizeof(tpBeep[0]) },
    { "Double", tpDouble, sizeof(tpDouble) / sizeof(tpDouble[0]) },
    { "Motorola", tpMoto, sizeof(tpMoto) / sizeof(tpMoto[0]) },
    { "Triple", tpTriple, sizeof(tpTriple) / sizeof(tpTriple[0]) },
    { "Melody", tpMelody, sizeof(tpMelody) / sizeof(tpMelody[0]) },
    { "Chime", tpChime, sizeof(tpChime) / sizeof(tpChime[0]) },
};

/* A sine wave, one period in 64 steps, peak 10000 */
static const int16_t sine[64] = {
    0,     980,   1951,  2903,  3827,  4714,  5556,  6344,  7071,   7730,
    8315,  8819,  9239,  9569,  9808,  9952,  10000, 9952,  9808,   9569,
    9239,  8819,  8315,  7730,  7071,  6344,  5556,  4714,  3827,   2903,
    1951,  980,   0,     -980,  -1951, -2903, -3827, -4714, -5556,  -6344,
    -7071, -7730, -8315, -8819, -9239, -9569, -9808, -9952, -10000, -9952,
    -9808, -9569, -9239, -8819, -8315, -7730, -7071, -6344, -5556,  -4714,
    -3827, -2903, -1951, -980,
};

const char *talkPermit_name(uint8_t style)
{
    return (style < TALK_PERMIT_STYLES) ? permits[style].name : permits[0].name;
}

size_t talkPermit_render(uint8_t style, int16_t *out, size_t max)
{
    /* Each tone fades in and out over 2 ms: no clicks */
    const unsigned fade = TALK_PERMIT_RATE / 500;
    uint32_t phase = 0;
    size_t n = 0;

    if (style == 0 || style >= TALK_PERMIT_STYLES)
        return 0;

    for (size_t s = 0; s < permits[style].n; s++) {
        const struct step *st = &permits[style].steps[s];
        unsigned len = (unsigned)st->ms * TALK_PERMIT_RATE / 1000;
        uint32_t inc = (uint32_t)(((uint64_t)st->hz << 32) / TALK_PERMIT_RATE);

        for (unsigned i = 0; i < len && n < max; i++, n++) {
            if (st->hz == 0) {
                out[n] = 0;
                continue;
            }
            int32_t v = sine[phase >> 26];
            unsigned edge = (i < len - 1 - i) ? i : len - 1 - i;
            if (edge < fade)
                v = v * (int32_t)edge / (int32_t)fade;
            out[n] = (int16_t)v;
            phase += inc;
        }
    }

    return n;
}

const char *rogerBeep_name(uint8_t style)
{
    return (style < ROGER_BEEP_STYLES) ? styles[style].name : styles[0].name;
}

/* rogerBeep_render(): the samples so far, written by the tone callback */
static struct {
    int16_t *out;
    size_t max;
    size_t n;
    uint32_t phase;
    uint16_t hz;
    uint64_t us;      /* Time rendered so far: the samples follow it exactly */
    uint16_t *frames; /* rogerBeep_frames(): one tone per 20 ms, else NULL */
} render;

static void renderTone(uint16_t hz)
{
    render.hz = hz;
}

/**
 * Write the tone set last for a time, as the delays of the styles do.
 */
static void renderFor(uint32_t us)
{
    if (render.frames != NULL) {
        /* The frames whose middle falls in this step take its tone */
        uint64_t from = render.us;
        render.us += us;
        while (render.n < render.max) {
            uint64_t mid = (uint64_t)render.n * 20000 + 10000;
            if (mid < from || mid >= render.us)
                break;
            render.frames[render.n++] = render.hz;
        }
        return;
    }
    render.us += us;
    size_t end = (size_t)(render.us * TALK_PERMIT_RATE / 1000000);
    uint32_t inc = (uint32_t)(((uint64_t)render.hz << 32) / TALK_PERMIT_RATE);

    while (render.n < end && render.n < render.max) {
        render.out[render.n++] = (render.hz == 0) ? 0 :
                                                    sine[render.phase >> 26];
        render.phase += inc;
    }
}

/** Walk through a style's tones with renderTone() and renderFor() */
static void walk(uint8_t style)
{
    if (style == STYLE_SWEEP) {
        for (uint16_t hz = 700; hz <= 2300; hz += 80) {
            renderTone(hz);
            renderFor(10000);
        }
    } else if (style == STYLE_MDC) {
        uint32_t lfsr = 0x1d872b41u;
        for (unsigned bit = 0; bit < 180; bit++) {
            unsigned one;
            if (bit < 24) {
                one = bit & 1;
            } else if (bit < 64) {
                one = (0x07092a446full >> (63 - bit)) & 1;
            } else {
                one = lfsr & 1;
                lfsr = (lfsr >> 1) ^ ((lfsr & 1) ? 0xa3000000u : 0);
            }
            renderTone(one ? 1200 : 1800);
            renderFor(833);
        }
    } else {
        for (size_t i = 0; i < styles[style].n; i++) {
            renderTone(styles[style].steps[i].hz);
            renderFor((uint32_t)styles[style].steps[i].ms * 1000);
        }
    }
}

size_t rogerBeep_frames(uint8_t style, uint16_t *hz, size_t max)
{
    if (style == 0 || style >= ROGER_BEEP_STYLES)
        return 0;

    render.frames = hz;
    render.max = max;
    render.n = 0;
    render.hz = 0;
    render.us = 0;
    walk(style);
    render.frames = NULL;
    return render.n;
}

size_t rogerBeep_render(uint8_t style, int16_t *out, size_t max)
{
    if (style == 0 || style >= ROGER_BEEP_STYLES)
        return 0;

    render.frames = NULL;
    render.out = out;
    render.max = max;
    render.n = 0;
    render.phase = 0;
    render.hz = 0;
    render.us = 0;
    walk(style);

    /* Fade the last 2 ms: no click */
    const size_t fade = TALK_PERMIT_RATE / 500;
    for (size_t i = 0; i < fade && i < render.n; i++) {
        size_t k = render.n - 1 - i;
        out[k] = (int16_t)((int32_t)out[k] * (int32_t)i / (int32_t)fade);
    }
    return render.n;
}

void rogerBeep_play(uint8_t style, rogerBeepTone tone)
{
    if (style == 0 || style >= ROGER_BEEP_STYLES)
        return;

    if (style == STYLE_SWEEP) {
        sweep(tone);
    } else if (style == STYLE_MDC) {
        mdcBurst(tone);
    } else {
        for (size_t i = 0; i < styles[style].n; i++) {
            tone(styles[style].steps[i].hz);
            delayMs(styles[style].steps[i].ms);
        }
    }

    tone(0);
}

/* The talk permit tone, or a roger beep for its preview: room for either */
#define LOCAL_MAX_SAMPLES                                                    \
    ((ROGER_BEEP_MAX_SAMPLES > TALK_PERMIT_MAX_SAMPLES)                      \
         ? ROGER_BEEP_MAX_SAMPLES : TALK_PERMIT_MAX_SAMPLES)
#ifdef CONFIG_DMR_SECTION
static int16_t permitSound[LOCAL_MAX_SAMPLES]
    __attribute__((section(CONFIG_DMR_SECTION)));
#else
static int16_t permitSound[LOCAL_MAX_SAMPLES];
#endif

static void playLocal(size_t n, uint8_t quieter, bool (*stop)(void));

void talkPermit_playLocal(uint8_t style)
{
    size_t n = talkPermit_render(style, permitSound, TALK_PERMIT_MAX_SAMPLES);
    playLocal(n, 0, NULL);
}

void talkPermit_preview(uint8_t style, bool (*stop)(void))
{
    size_t n = talkPermit_render(style, permitSound, TALK_PERMIT_MAX_SAMPLES);
    playLocal(n, 2, stop);
}

void rogerBeep_preview(uint8_t style, bool (*stop)(void))
{
    size_t n = rogerBeep_render(style, permitSound, LOCAL_MAX_SAMPLES);
    playLocal(n, 2, stop);
}

/** Play the first n samples of permitSound, quieter by halvings */
static void playLocal(size_t n, uint8_t quieter, bool (*stop)(void))
{
    static stream_sample_t buf[2 * 240]; /* Two halves of 30 ms */
    const size_t half = sizeof(buf) / sizeof(buf[0]) / 2;

    if (n == 0)
        return;

    pathId path = audioPath_request(SOURCE_MCU, SINK_SPK, PRIO_PROMPT);
    if (audioPath_getStatus(path) != PATH_OPEN) {
        audioPath_release(path);
        return;
    }
    memset(buf, 0, sizeof(buf));
    streamId stream = audioStream_start(path, buf, 2 * half, TALK_PERMIT_RATE,
                                        STREAM_OUTPUT | BUF_CIRC_DOUBLE);
    if (stream < 0) {
        audioPath_release(path);
        return;
    }
    outputStream_sync(stream, false);
    /* The sound, then two halves of silence so that all of it plays */
    for (size_t pos = 0; pos < n + 2 * half; pos += half) {
        if (stop != NULL && stop())
            break;
        stream_sample_t *out = outputStream_getIdleBuffer(stream);
        if (out == NULL)
            break;
        for (size_t i = 0; i < half; i++)
            out[i] = (pos + i < n)
                   ? (stream_sample_t)(permitSound[pos + i] >> quieter) : 0;
        outputStream_sync(stream, true);
    }
    audioStream_stop(stream);
    audioPath_release(path);
}
