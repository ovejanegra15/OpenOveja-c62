/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef OPENRTX_DV_STATUS_H
#define OPENRTX_DV_STATUS_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * What the D-STAR and YSF receive modes (OpMode_DV.hpp) hear, for the UI
 * and the PC link: the call on, or the last one for a few seconds after.
 * One status for both: one mode runs at a time.
 */

/** A call is shown this long after it ended, ms */
#define DV_STATUS_HANG_MS 3000

struct dvCall {
    char src[14];  /**< Who talks: D-STAR MY with its suffix ("VE3ABC/ID51"),
                        YSF source */
    char dst[11];  /**< D-STAR UR (CQCQCQ), YSF destination */
    char rpt1[9];  /**< D-STAR: the repeater it went through */
    char rpt2[9];
    char text[21]; /**< D-STAR's slow data message */
    uint8_t dgid;  /**< YSF: digital group ID */
    bool late;     /**< Joined after the header (D-STAR: from slow data) */
    bool stopped;  /**< Stopped on the keypad: hidden and silent until it
                        ends */
    bool active;
    long long start; /**< Tick it started */
    long long last;  /**< Tick it was last heard, or ended */
};

struct dvStatus {
    uint8_t mode;  /**< OPMODE_DSTAR or OPMODE_YSF, 0 when off */
    bool locked;   /**< A signal of the mode is received */
    struct dvCall call;
    uint32_t frames; /**< Voice frames since the mode started */
    uint32_t tunedHz;
};

/** A copy of the status */
void dv_getStatus(struct dvStatus *out);

/**
 * The call to show: the one on, or the last one for DV_STATUS_HANG_MS
 * after it ended. NULL if none.
 */
const struct dvCall *dv_shownCall(const struct dvStatus *s, long long now);

/**
 * Stop the call on (red on the main screen): hidden and silent until it
 * ends.
 *
 * @return true if a call was on.
 */
bool dvStatus_stopCall(void);

/* For the modes */

/** A stop asked for since the last call (the mode marks its call) */
bool dvStatus_takeStop(void);

/** Start afresh: a mode on a frequency (mode 0: off) */
void dvStatus_reset(uint8_t mode, uint32_t hz);

/** Replace the status with the mode's own copy */
void dvStatus_set(const struct dvStatus *s);

#ifdef __cplusplus
}
#endif

#endif /* OPENRTX_DV_STATUS_H */
