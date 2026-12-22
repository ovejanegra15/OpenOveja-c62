/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef STARTUP_SOUND_H
#define STARTUP_SOUND_H

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Startup sound: played in the radio's own speaker at power on, in one of
 * several styles (settings.bootSound). Style 0, Motorola, is the four
 * rising notes of a MOTOTRBO radio; the last style is off.
 */

/** Sample rate of startupSound_render(), Hz */
#define STARTUP_SOUND_RATE 8000

/** Styles: Motorola, Arpeggio, Data burst, Three beeps, Beep, Off */
#define STARTUP_SOUND_STYLES 6

/** The style that plays nothing */
#define STARTUP_SOUND_OFF (STARTUP_SOUND_STYLES - 1)

/**
 * @param style: 0 to STARTUP_SOUND_STYLES - 1.
 * @return the style's name, for the menu.
 */
const char *startupSound_name(uint8_t style);

/**
 * @param style: 0 to STARTUP_SOUND_STYLES - 1.
 * @return the length of the sound, samples; 0 for Off.
 */
size_t startupSound_length(uint8_t style);

/**
 * Render part of a startup sound as audio samples, STARTUP_SOUND_RATE per
 * second. Parts can be rendered in any order.
 * @param style: 0 to STARTUP_SOUND_STYLES - 1.
 * @param out: destination.
 * @param first: index of the first sample to render.
 * @param max: room in out, samples.
 * @return the number of samples written, 0 past the end.
 */
size_t startupSound_render(uint8_t style, int16_t *out, size_t first,
                           size_t max);

/**
 * Play a startup sound in the speaker, blocking until it ends (under a
 * second).
 * @param style: 0 to STARTUP_SOUND_STYLES - 1.
 * @param quieter: halvings of the level: 0 at power on, more for a
 * preview in the menu.
 */
void startupSound_play(uint8_t style, uint8_t quieter);

/**
 * As startupSound_play(), stopped early when stop() returns true (checked
 * every 30 ms): a preview cut short by the next key. stop may be NULL.
 */
void startupSound_playUntil(uint8_t style, uint8_t quieter, bool (*stop)(void));

#ifdef __cplusplus
}
#endif

#endif /* STARTUP_SOUND_H */
