/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef REMOTE_AUDIO_H
#define REMOTE_AUDIO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Audio to transmit from elsewhere than the radio's microphone (a computer
 * over the programming cable), on platforms that have it
 * (CONFIG_REMOTE_AUDIO). The operating mode keys up as for its PTT, which
 * the platform reports pressed, and asks for this audio instead of the
 * microphone's.
 */

/** @return true while the transmission is the remote one */
bool remoteAudio_active(void);

/** Send the remote audio to the transmitter, until remoteAudio_stopTx() */
void remoteAudio_startTx(void);

/** Stop sending it */
void remoteAudio_stopTx(void);

/**
 * Read the remote speech at 8 kHz, for a mode that encodes it itself (DMR):
 * waits until there are n samples, a little longer at the start of a
 * transmission, and fills with silence what does not come in time.
 *
 * @param samples: written here.
 * @param n: this many.
 */
void remoteAudio_read(int16_t *samples, size_t n);

#ifdef __cplusplus
}
#endif

#endif /* REMOTE_AUDIO_H */
