#ifndef UI_TETRA_H
#define UI_TETRA_H

#include <stdbool.h>
#include "core/state.h"
#include "core/input.h"

void ui_tetra_init(void);
void ui_tetra_updateFSM(bool *sync_rtx);
bool ui_tetra_updateGUI(void);
void ui_tetra_terminate(void);
bool ui_tetra_handleKey(kbd_msg_t msg, bool *sync_rtx);
bool ui_tetra_isScanning(void);

void _ui_drawMainTetra(void);

#endif /* UI_TETRA_H */
