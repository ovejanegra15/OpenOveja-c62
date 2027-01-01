/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef OPMODE_P25_H
#define OPMODE_P25_H

#include "core/audio_path.h"
#include "core/audio_stream.h"
#include "rtx/OpMode.hpp"

/**
 * P25 Phase 1 receive mode: demodulates the radio's flat FM discriminator
 * output (C4FM, 4800 symbols/s) and decodes who calls whom and the NAC
 * (P25Link.h), for the UI (P25Status.h), and plays the speech when built
 * with CONFIG_DMR_VOICE (IMBE, mbelib-neo). Encrypted calls are named, not
 * played. Receive only: PTT does nothing.
 *
 * On a trunked system's control channel it follows each voice call to its
 * channel and comes back after (P25Trunk.h): an FDMA channel with the same
 * receiver, a Phase 2 (TDMA) one with P25P2.h, playing its slot's AMBE+2
 * half rate speech. A Phase 2 call is followed once the control channel
 * gave the system's WACN (its scrambling); it ends when its slot has had
 * no voice for P25_TRUNK_HANG_MS (its MAC messages are not read yet).
 *
 * Needs a 48 kHz RX audio input and a radio driver that sets up a flat
 * receive path for OPMODE_P25, as for DMR.
 */
class OpMode_P25 : public OpMode
{
public:
    OpMode_P25();
    ~OpMode_P25();

    virtual void enable() override;
    virtual void disable() override;
    virtual void update(rtxStatus_t *const status, const bool newCfg) override;

    virtual opmode getID() override
    {
        return OPMODE_P25;
    }

    virtual bool rxSquelchOpen() override
    {
        return false;
    }

private:
    void reset();
    void retune();
    void follow();
#ifdef CONFIG_P25_ROAM
    bool roamStep(long long now);
#endif
    void startSampling();
    void stopSampling();

    bool startRx;
    bool startTx;        // P25 transmit (CONFIG_P25_TX): a call to start
    unsigned dataErrors; // Consecutive failed reads of the sample stream
    size_t settle;       // Samples still to drop after a start
    uint32_t freq;       // Frequency received, Hz
    uint32_t homeFreq;   // Frequency tuned by the user, Hz
    pathId basebandPath;
    streamId basebandId;
};

#endif /* OPMODE_P25_H */
