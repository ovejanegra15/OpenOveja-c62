/*
 * OpenOveja-c62 - RTL-SDR front-end for the telive / osmo-tetra ecosystem
 * Copyright (c) 2026 - 2027
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * TETRA band scanner.
 */

#include <stdio.h>
#include "ui/ui_tetra.h"
#include "interfaces/display.h"
#include "scanner.h"
#include "hwconfig.h"
#include "ui/ui_default.h"

extern scanner_t scanner;

extern const color_t color_white;
extern const color_t yellow_fab413;

void _ui_drawMainTetra(void)
{
    gfx_clearScreen();

    point_t pos_line1 = {10, 20};
    point_t pos_line2 = {10, 40};
    point_t pos_line3 = {10, 60};
    point_t pos_line4 = {10, 80};

    if (scanner.running) {
        const char *band_label = (scanner.start_hz == 390000000U)
                                ? "SCAN P1: 390-392"
                                : "SCAN P2: 420-423";

        gfx_print(pos_line1, FONT_SIZE_8PT, TEXT_ALIGN_CENTER, color_white, band_label);
        gfx_print(pos_line2, FONT_SIZE_8PT, TEXT_ALIGN_CENTER, yellow_fab413,
                  "%.4f MHz", (double)(scanner.current_freq / 1e6f));

        int n_hits = 0;
        const scanner_hit_t *hits = scanner_get_hits(&scanner, &n_hits);
        if (n_hits > 0 && hits != NULL) {
            gfx_print(pos_line3, FONT_SIZE_6PT, TEXT_ALIGN_CENTER, color_white,
                      "Found: %d", n_hits);
            gfx_print(pos_line4, FONT_SIZE_6PT, TEXT_ALIGN_CENTER, color_white,
                      "Last: %.4f MHz", (double)(hits[n_hits - 1].freq_hz / 1e6f));
        } else {
            gfx_print(pos_line3, FONT_SIZE_6PT, TEXT_ALIGN_CENTER, color_white,
                      "RED -> Manual Freq");
        }
    } else {
        gfx_print(pos_line1, FONT_SIZE_8PT, TEXT_ALIGN_CENTER, color_white, "TETRA MANUAL");
        gfx_print(pos_line2, FONT_SIZE_6PT, TEXT_ALIGN_CENTER, color_white, "P1: 390-392 MHz");
        gfx_print(pos_line3, FONT_SIZE_6PT, TEXT_ALIGN_CENTER, color_white, "P2: 420-423 MHz");
        gfx_print(pos_line4, FONT_SIZE_6PT, TEXT_ALIGN_CENTER, color_white, "214-8 LA 4025");
    }
}
