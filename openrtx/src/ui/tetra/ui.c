/*
 * OpenOveja-c62 - RTL-SDR front-end for the telive / osmo-tetra ecosystem
 * Copyright (c) 2026 - 2027
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * TETRA band scanner.
 */

#include <stdio.h>
#include <stdint.h>
#include "ui/ui_tetra.h"
#include "scanner.h"
#include "core/input.h"
#include "interfaces/keyboard.h"
#include "interfaces/delays.h"
#include "core/state.h"

#define TETRA_SCAN_P1_START_HZ 390000000U
#define TETRA_SCAN_P1_STOP_HZ  392000000U
#define TETRA_SCAN_P2_START_HZ 420000000U
#define TETRA_SCAN_P2_STOP_HZ  423000000U

scanner_t scanner;
static bool initialized = false;
static bool tetra_manual_freq = true;

extern void _ui_drawMainTetra(void);

void ui_tetra_init(void)
{
    if (!initialized) {
        scanner_init(&scanner);
        tetra_manual_freq = true;
        initialized = true;
    }
}

bool ui_tetra_isManualFreqMode(void)
{
    return tetra_manual_freq;
}

void ui_tetra_updateFSM(bool *sync_rtx)
{
    (void)sync_rtx;
}

void ui_tetra_handleKey(kbd_msg_t msg, bool *sync_rtx)
{
    if (msg.keys & KEY_F1) {
        if (scanner.running && scanner.start_hz == TETRA_SCAN_P1_START_HZ) {
            scanner_stop(&scanner);
            tetra_manual_freq = true;
        } else {
            tetra_manual_freq = false;
            scanner_start(&scanner, TETRA_SCAN_P1_START_HZ, TETRA_SCAN_P1_STOP_HZ);
        }
        if (sync_rtx) {
            *sync_rtx = true;
        }
    }
    else if (msg.keys & KEY_F2) {
        if (scanner.running && scanner.start_hz == TETRA_SCAN_P2_START_HZ) {
            scanner_stop(&scanner);
            tetra_manual_freq = true;
        } else {
            tetra_manual_freq = false;
            scanner_start(&scanner, TETRA_SCAN_P2_START_HZ, TETRA_SCAN_P2_STOP_HZ);
        }
        if (sync_rtx) {
            *sync_rtx = true;
        }
    }
    else if (msg.keys & KEY_ESC) {
        if (scanner.running || !tetra_manual_freq) {
            scanner_stop(&scanner);
            tetra_manual_freq = true;
            if (sync_rtx) {
                *sync_rtx = true;
            }
        }
    }
}

bool ui_tetra_updateGUI(void)
{
    if (scanner.running) {
        scanner_tick(&scanner);
    }
    _ui_drawMainTetra();
    return true;
}

void ui_tetra_terminate(void)
{
    scanner_stop(&scanner);
    tetra_manual_freq = true;
}
