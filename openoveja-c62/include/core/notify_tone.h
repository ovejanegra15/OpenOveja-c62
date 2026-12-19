/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenOveja-c62 Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef NOTIFY_TONE_H
#define NOTIFY_TONE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * One step of a notification melody: a tone, or a silence if freq is zero.
 */
struct toneStep
{
    uint16_t freq;      /**< Frequency in Hz, zero for silence */
    uint16_t ms;        /**< Duration in milliseconds          */
};

/**
 * Render part of a melody as 16 bit mono samples at 8 kHz. Each tone has a
 * short fade in and fade out to avoid clicks. Pure function, no hardware.
 *
 * @param steps: melody, ended by a step with ms == 0.
 * @param position: sample position in the melody of the first output sample.
 * @param out: output buffer.
 * @param count: number of samples to render.
 * @return true while the melody is not over after the rendered samples.
 */
bool toneMelody_render(const struct toneStep *steps, size_t position,
                       int16_t *out, size_t count);

/**
 * Total length of a melody in samples at 8 kHz.
 */
size_t toneMelody_length(const struct toneStep *steps);

/**
 * Play the "SMS received" notification through the speaker: four short beeps.
 * It does not block the caller and does not depend on the voice prompt level.
 * The C62 has no buzzer or BK4819 beeps, so the tone goes through the same
 * audio path used for speech.
 */
void notify_playSms(void);

/**
 * Release the resources of a finished notification melody. Cheap: call it
 * regularly from the UI loop.
 */
void notify_poll(void);

#ifdef __cplusplus
}
#endif

#endif /* NOTIFY_TONE_H */
