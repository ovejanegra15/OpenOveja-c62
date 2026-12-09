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
#include "interfaces/delays.h"
#include "core/state.h"

// Instancia global del escáner
scanner_t scanner;
static bool initialized = false;

// Declaramos que _ui_drawMainTetra está en ui_main.c
extern void _ui_drawMainTetra();

void ui_tetra_init() {
    if (!initialized) {
        scanner_init(&scanner);
        initialized = true;
    }
}

void ui_tetra_updateFSM(bool *sync_rtx) {
    // La FSM de TETRA recibirá los eventos a través de la cola global
    // que el ui.c principal nos pase. 
    // (En este archivo no tocamos la cola, solo procesamos la lógica del escáner)
}

// Esta función la llamará el ui.c principal cada vez que se pulse un botón
// cuando estemos en modo TETRA.
void ui_tetra_handleKey(kbd_msg_t msg, bool *sync_rtx) {
    // NOTA: Cambia KEY_P1 y KEY_P2 por los nombres reales de tu input.h
    if (msg.keys & KEY_F1) { // Asumo que P1 es F1, ajústalo
        if (scanner.running && scanner.start_hz == 390000000) {
            scanner_stop(&scanner);
        } else {
            scanner_start(&scanner, 390000000, 392000000);
        }
    }
    else if (msg.keys & KEY_F2) { // Asumo que P2 es F2, ajústalo
        if (scanner.running && scanner.start_hz == 420000000) {
            scanner_stop(&scanner);
        } else {
            scanner_start(&scanner, 420000000, 423000000);
        }
    }
}

bool ui_tetra_updateGUI() {
    scanner_tick(&scanner);
    _ui_drawMainTetra();
    return true;
}

void ui_tetra_terminate() {
    scanner_stop(&scanner);
}