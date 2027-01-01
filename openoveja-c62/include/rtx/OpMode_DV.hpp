/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef OPMODE_DV_H
#define OPMODE_DV_H

#include "core/audio_path.h"
#include "core/audio_stream.h"
#include "rtx/OpMode.hpp"

/**
 * D-STAR and Yaesu System Fusion receive modes, one class for both:
 * demodulate the radio's flat FM discriminator output (D-STAR GMSK at 4800
 * bit/s, DstarRx.h; YSF C4FM at 4800 symbols/s, YsfDemod.h and YsfLink.h),
 * read who calls whom for the UI (DvStatus.h), and play the speech when
 * built with CONFIG_DMR_VOICE: D-STAR's AMBE 3600x2400 and YSF's V/D mode
 * 2 AMBE+2, both decoded by mbelib-neo. With CONFIG_DV_TX, PTT sends a
 * direct call in either (DvTx.h).
 *
 * Needs a 48 kHz RX audio input and a radio driver that sets up a flat
 * receive path for the mode, as for DMR.
 */
class OpMode_DV : public OpMode
{
public:
    explicit OpMode_DV(opmode id);
    ~OpMode_DV();

    virtual void enable() override;
    virtual void disable() override;
    virtual void update(rtxStatus_t *const status, const bool newCfg) override;

    virtual opmode getID() override
    {
        return id;
    }

    virtual bool rxSquelchOpen() override
    {
        return false;
    }

private:
    void reset();
    void startSampling();
    void stopSampling();

    opmode id;
    bool startRx;
    bool startTx; // PTT or VOX: a transmission to start (CONFIG_DV_TX)
    unsigned dataErrors; // Consecutive failed reads of the sample stream
    size_t settle;       // Samples still to drop after a start
    uint32_t freq;       // Frequency received, Hz
    pathId basebandPath;
    streamId basebandId;
};

#endif /* OPMODE_DV_H */
