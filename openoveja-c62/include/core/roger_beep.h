/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenOveja-c62 Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef ROGER_BEEP_H
#define ROGER_BEEP_H

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Roger beeps: the tones sent at the end of an FM transmission, in several
 * styles. Style 0 is off. The radio plays them with a tone generator that
 * it adds to the transmitted audio.
 *
 * Talk permit tones: heard in the radio's own speaker when PTT is pressed,
 * before the transmitter keys up, as on Motorola radios. Not transmitted.
 */

/** Styles, 0 (off) included */
#define ROGER_BEEP_STYLES 9

/** Talk permit styles, 0 (off) included */
#define TALK_PERMIT_STYLES 7

/** Sample rate of talkPermit_render(), Hz */
#define TALK_PERMIT_RATE 8000

/** Samples of the longest talk permit tone */
#define TALK_PERMIT_MAX_SAMPLES (TALK_PERMIT_RATE * 3 / 10)

/**
 * Turn the transmit tone on at a frequency, or off.
 *
 * @param hz: frequency, Hz; 0 for off.
 */
typedef void (*rogerBeepTone)(uint16_t hz);

/**
 * @param style: 0 to ROGER_BEEP_STYLES - 1.
 * @return the style's name, for the menu.
 */
const char *rogerBeep_name(uint8_t style);

/**
 * Play a style, blocking until it ends; the tone is off afterwards.
 *
 * @param style: 0 (nothing) to ROGER_BEEP_STYLES - 1.
 * @param tone: sets the transmit tone.
 */
void rogerBeep_play(uint8_t style, rogerBeepTone tone);

/** Longest roger beep, samples at TALK_PERMIT_RATE (Morse K: 0.54 s) */
#define ROGER_BEEP_MAX_SAMPLES (TALK_PERMIT_RATE * 6 / 10)

/**
 * Render a roger beep as audio samples, TALK_PERMIT_RATE per second, for a
 * transmission that carries it as sound (DMR) rather than with the tone
 * generator.
 *
 * @param style: 0 (nothing) to ROGER_BEEP_STYLES - 1.
 * @param out: destination.
 * @param max: room in out, samples.
 * @return the number of samples written.
 */
size_t rogerBeep_render(uint8_t style, int16_t *out, size_t max);

/** Longest roger beep in 20 ms frames (Morse K: 0.54 s) */
#define ROGER_BEEP_MAX_FRAMES 30

/**
 * A roger beep as one tone per 20 ms frame, for a vocoder that sends tones
 * as tone frames (DMR's AMBE+2): the frequency sounding at the middle of
 * each frame.
 *
 * @param style: 0 (nothing) to ROGER_BEEP_STYLES - 1.
 * @param hz: destination, one frequency per frame, 0 for silence.
 * @param max: room in hz, frames.
 * @return the number of frames written.
 */
size_t rogerBeep_frames(uint8_t style, uint16_t *hz, size_t max);

/**
 * @param style: 0 to TALK_PERMIT_STYLES - 1.
 * @return the talk permit style's name, for the menu.
 */
const char *talkPermit_name(uint8_t style);

/**
 * Render a talk permit tone as audio samples, TALK_PERMIT_RATE per second.
 *
 * @param style: 0 (nothing) to TALK_PERMIT_STYLES - 1.
 * @param out: destination.
 * @param max: room in out, samples.
 * @return the number of samples written, 0 for none.
 */
size_t talkPermit_render(uint8_t style, int16_t *out, size_t max);

/**
 * Play a talk permit tone in the radio's own speaker, blocking until it
 * ends: before the transmitter keys up.
 *
 * @param style: 0 (nothing) to TALK_PERMIT_STYLES - 1.
 */
void talkPermit_playLocal(uint8_t style);

/**
 * Play a talk permit tone in the speaker, quietly, blocking until it ends:
 * a preview in the menu.
 * @param style: 0 (nothing) to TALK_PERMIT_STYLES - 1.
 */
void talkPermit_preview(uint8_t style, bool (*stop)(void));

/**
 * Play a roger beep in the speaker, quietly, blocking until it ends: a
 * preview in the menu (it is not transmitted).
 * @param style: 0 (nothing) to ROGER_BEEP_STYLES - 1.
 */
void rogerBeep_preview(uint8_t style, bool (*stop)(void));

#ifdef __cplusplus
}
#endif

#endif /* ROGER_BEEP_H */
