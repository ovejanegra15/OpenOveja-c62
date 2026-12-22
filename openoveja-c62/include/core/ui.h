/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 * 
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef UI_H
#define UI_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * This function initialises the User Interface, starting the
 * Finite State Machine describing the user interaction.
 */
void ui_init();

/**
 * This function writes the OpenRTX splash screen image into the framebuffer
 * centered in the screen space.
 */
void ui_drawSplashScreen();

/**
 * This function updates the local copy of the radio state
 * the local copy is called last_state
 * and is accessible from all the UI code as extern variable.
 */
void ui_saveState();

/**
 * This function advances the User Interface FSM, basing on the
 * current radio state and the keys pressed.
 *
 * @param sync_rtx: If true RTX needs to be synchronized
 */
void ui_updateFSM(bool *sync_rtx);

/**
 * This function redraws the GUI based on the last radio state.
 *
 * @return true if GUI has been updated and a screen render is necessary.
 */
bool ui_updateGUI();

/**
 * Push an event to the UI event queue.
 *
 * @param type: event type.
 * @param data: event data.
 * @return true on success false on failure.
 */
bool ui_pushEvent(const uint8_t type, const uint32_t data);

/**
 * \brief Change the radio mode from outside the UI (a computer over the
 * programming cable), as the mode key would, at the UI's next turn. Not
 * while transmitting.
 *
 * @param mode: an OPMODE_ value.
 * @return false if that mode is not built in.
 */
bool ui_requestMode(uint8_t mode);

/**
 * \brief The radio modes built in, in the mode key's order.
 *
 * @param modes: OPMODE_ values written here.
 * @param max: at most this many.
 * @return how many.
 */
uint8_t ui_modesBuiltIn(uint8_t *modes, uint8_t max);

/**
 * \brief Settings were changed from outside the UI (state.settings, under
 * state_mutex): at its next turn, the UI applies the backlight and sends the
 * configuration to the rtx. They are saved as any change is.
 */
void ui_settingsChanged(void);

/**
 * This function terminates the User Interface.
 */
void ui_terminate();

#ifdef __cplusplus
}
#endif

#endif /* UI_H */
