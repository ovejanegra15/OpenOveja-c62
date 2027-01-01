/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * Range scan and Dual-Watch, FM only, with no hardware in them so that they
 * can be tested on the host.
 *
 * Range scan: the VFO scan between two frequencies of the settings
 * (scanRangeLo, scanRangeHi) instead of the whole band.
 *
 * Dual-Watch: while listening to a channel, every DW_INTERVAL_MS the radio
 * goes to a second frequency (dwFreq) for DW_SETTLE_MS. Something heard there:
 * it stays on it (the audio, and PTT answers there) until it has been quiet
 * for DW_HOLD_MS, then goes back. It does not look while the channel's own
 * squelch is open.
 */

#ifndef SCAN_WATCH_H
#define SCAN_WATCH_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * The next frequency of a scan between lo and hi, around at either end. A
 * frequency outside the range goes to its start (upwards) or end.
 *
 * @param dir: +1 up, -1 down.
 */
static inline uint32_t scanRange_next(uint32_t rx, int dir, uint32_t step,
                                      uint32_t lo, uint32_t hi)
{
    if ((rx < lo) || (rx > hi))
        return (dir > 0) ? lo : hi;
    if (dir > 0)
        return (rx + step > hi) ? lo : rx + step;
    return (rx < lo + step) ? hi : rx - step;
}

#define DW_INTERVAL_MS 2000 /**< Time on the channel between two looks */
#define DW_SETTLE_MS 250    /**< A look: retune, then the squelch read */
#define DW_HOLD_MS 2000     /**< Quiet this long, back to the channel */

enum dwPhase {
    DW_IDLE = 0, /**< On the channel */
    DW_PEEK,     /**< Looking at the watched frequency */
    DW_HOLD,     /**< Stopped there: something is heard */
};

struct dualWatch {
    uint8_t phase;    /**< enum dwPhase */
    long long tick;   /**< When the phase began */
    long long heard;  /**< DW_HOLD: when the squelch was open last */
};

static inline void dualWatch_init(struct dualWatch *d, long long now)
{
    d->phase = DW_IDLE;
    d->tick = now;
    d->heard = now;
}

/**
 * One step, on each status update.
 *
 * @param on: Dual-Watch is on and can work (FM, main screen, no scan).
 * @param tx: transmitting.
 * @param open: the squelch is open on what is tuned now.
 * @return true to be on the watched frequency, false on the channel.
 */
static inline bool dualWatch_tick(struct dualWatch *d, long long now, bool on,
                                  bool tx, bool open)
{
    // Answering there: stay as long as the transmission lasts
    if (tx) {
        if (d->phase == DW_HOLD) {
            d->heard = now;
            return true;
        }
        dualWatch_init(d, now);
        return false;
    }

    if (!on) {
        dualWatch_init(d, now);
        return false;
    }

    switch (d->phase) {
        case DW_PEEK:
            if (now - d->tick < DW_SETTLE_MS)
                return true;
            if (open) {
                d->phase = DW_HOLD;
                d->tick = now;
                d->heard = now;
                return true;
            }
            dualWatch_init(d, now);
            return false;

        case DW_HOLD:
            if (open)
                d->heard = now;
            if (now - d->heard >= DW_HOLD_MS) {
                dualWatch_init(d, now);
                return false;
            }
            return true;

        default:
            // Something on the channel: keep listening to it
            if (open) {
                d->tick = now;
                return false;
            }
            if (now - d->tick >= DW_INTERVAL_MS) {
                d->phase = DW_PEEK;
                d->tick = now;
                return true;
            }
            return false;
    }
}

#ifdef __cplusplus
}
#endif

#endif /* SCAN_WATCH_H */
