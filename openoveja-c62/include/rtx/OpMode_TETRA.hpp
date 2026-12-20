/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenOveja-c62 Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef OPMODE_TETRA_H
#define OPMODE_TETRA_H

#include "core/audio_path.h"
#include "core/audio_stream.h"
#include "OpMode.hpp"

/**
 * TETRA TMO downlink receive mode: demodulates the radio's flat FM
 * discriminator output (pi/4-DQPSK by integrate-and-dump) and decodes it
 * with libtetra. Receive only: PTT does nothing in this mode.
 *
 * Needs a 48 kHz RX audio input and a radio driver that sets up a wide,
 * flat receive path for OPMODE_TETRA.
 */
struct tetra_retune;

class OpMode_TETRA : public OpMode
{
public:
    OpMode_TETRA();
    ~OpMode_TETRA();

    virtual void enable() override;
    virtual void disable() override;
    virtual void update(rtxStatus_t *const status, const bool newCfg) override;

    virtual opmode getID() override
    {
        return OPMODE_TETRA;
    }

    virtual bool rxSquelchOpen() override
    {
        return false;
    }

    /**
     * libtetra asks to follow a call to another carrier of the cell, or to
     * return to the main one. Runs in the receiving context (rtx thread).
     */
    bool followCall(const struct tetra_retune *r);

private:
    void returnToMain();

    void reset();
    void initDemod();
    void resetDmo();
    void receiveTmo(const int16_t *samples, size_t len);
    void resync(bool overrun);
    void startSampling();
    void stopSampling();

    bool startRx;
    unsigned dataErrors; // Consecutive failed reads of the sample stream
    size_t settle;       // Samples still to drop after a start or retune
    uint32_t demodJumps; // Demodulator slips and re-acquisitions seen
    pathId basebandPath;
    streamId basebandId;
    rtxStatus_t *rtxRef;   // Live rtx status, used to retune while following
    uint32_t followMainHz; // Main carrier to go back to while following, 0 if not
};

#endif /* OPMODE_TETRA_H */
