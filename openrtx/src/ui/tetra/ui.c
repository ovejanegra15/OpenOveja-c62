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

extern void _ui_drawMainTetra(void);

void ui_tetra_init(void)
{
    if (!initialized) {
        scanner_init(&scanner);
        initialized = true;
    }
}

bool ui_tetra_isScanning(void)
{
    return scanner.running;
}

void ui_tetra_updateFSM(bool *sync_rtx)
{
    (void)sync_rtx;
}

bool ui_tetra_handleKey(kbd_msg_t msg, bool *sync_rtx)
{
    if (msg.keys & KEY_F1) {
        if (scanner.running && scanner.start_hz == TETRA_SCAN_P1_START_HZ) {
            scanner_stop(&scanner);
        } else {
            scanner_start(&scanner, TETRA_SCAN_P1_START_HZ, TETRA_SCAN_P1_STOP_HZ);
        }
        if (sync_rtx) {
            *sync_rtx = true;
        }
        return true;
    }

    if (msg.keys & KEY_F2) {
        if (scanner.running && scanner.start_hz == TETRA_SCAN_P2_START_HZ) {
            scanner_stop(&scanner);
        } else {
            scanner_start(&scanner, TETRA_SCAN_P2_START_HZ, TETRA_SCAN_P2_STOP_HZ);
        }
        if (sync_rtx) {
            *sync_rtx = true;
        }
        return true;
    }

    if ((msg.keys & KEY_ESC) && scanner.running) {
        scanner_stop(&scanner);
        if (sync_rtx) {
            *sync_rtx = true;
        }
        return true;
    }

    return false;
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
}
