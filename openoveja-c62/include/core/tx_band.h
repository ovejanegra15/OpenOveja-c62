/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef TX_BAND_H
#define TX_BAND_H

#include <stdbool.h>
#include <stdint.h>
#include "interfaces/platform.h"

/**
 * \brief Is a frequency in one of the radio's rated bands (hwInfo_t), the
 * only ones it transmits in? Receive may go wider (RX_WIDE_MIN_HZ to
 * RX_WIDE_MAX_HZ on the C62).
 *
 * @param hz: frequency, Hz.
 * @return true if the radio may transmit there.
 */
static inline bool txBand_rated(uint32_t hz)
{
    const hwInfo_t *hw = platform_getHwInfo();
    if (hw->vhf_band && hz >= hw->vhf_minFreq * 1000000u
        && hz <= hw->vhf_maxFreq * 1000000u)
        return true;
    if (hw->uhf_band && hz >= hw->uhf_minFreq * 1000000u
        && hz <= hw->uhf_maxFreq * 1000000u)
        return true;
    return false;
}

#ifdef PLATFORM_C62
/* Receive anywhere the BK4819 tunes below its 840 MHz range: the radio's
 * front end is filtered for its bands, so outside them it is weaker. Above
 * ~574 MHz nothing was heard (2026-12-06) */
#define RX_WIDE_MIN_HZ 18000000u
#define RX_WIDE_MAX_HZ 600000000u
#endif

#endif /* TX_BAND_H */
