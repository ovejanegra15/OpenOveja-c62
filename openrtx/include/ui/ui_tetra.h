/*
 * OpenOveja-c62 - RTL-SDR front-end for the telive / osmo-tetra ecosystem
 * Copyright (c) 2026 - 2027
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * TETRA band scanner.
 */

#ifndef UI_TETRA_H
#define UI_TETRA_H

#include <stdbool.h>
#include "core/state.h"
#include "core/input.h" // Añadimos esto para que kbd_msg_t esté definido

void ui_tetra_init();
void ui_tetra_updateFSM(bool *sync_rtx);
bool ui_tetra_updateGUI();
void ui_tetra_terminate();
void ui_tetra_handleKey(kbd_msg_t msg, bool *sync_rtx); // <-- AÑADIR ESTO

void _ui_drawMainTetra();

#endif /* UI_TETRA_H */