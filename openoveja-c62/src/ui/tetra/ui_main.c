#include <stdio.h>
#include "ui/ui_tetra.h"
#include "interfaces/display.h"
#include "scanner.h"
#include "hwconfig.h"
#include "ui/ui_default.h"
#include "core/state.h"

extern scanner_t scanner;

extern const color_t color_white;
extern const color_t yellow_fab413;

void _ui_drawMainTetra(void)
{
    gfx_clearScreen();

    point_t pos_line1 = {10, 20};
    point_t pos_line2 = {10, 42};
    point_t pos_line3 = {10, 66};
    point_t pos_line4 = {10, 88};

    if (scanner.running) {
        const char *band_label = (scanner.start_hz == 390000000U)
                                ? "SCAN P1 390-392"
                                : "SCAN P2 420-423";

        gfx_print(pos_line1, FONT_SIZE_8PT, TEXT_ALIGN_CENTER, color_white, band_label);
        gfx_print(pos_line2, FONT_SIZE_10PT, TEXT_ALIGN_CENTER, yellow_fab413,
                  "%.4f MHz", (double)(scanner.current_freq / 1e6f));

        int n_hits = 0;
        const scanner_hit_t *hits = scanner_get_hits(&scanner, &n_hits);
        if (n_hits > 0 && hits != NULL) {
            gfx_print(pos_line3, FONT_SIZE_6PT, TEXT_ALIGN_CENTER, color_white,
                      "Hit: %.4f MHz", (double)(hits[n_hits - 1].freq_hz / 1e6f));
        } else {
            gfx_print(pos_line3, FONT_SIZE_6PT, TEXT_ALIGN_CENTER, color_white,
                      "ESC -> Manual");
        }
    } else {
        gfx_print(pos_line1, FONT_SIZE_8PT, TEXT_ALIGN_CENTER, color_white, "TETRA MANUAL");
        gfx_print(pos_line2, FONT_SIZE_10PT, TEXT_ALIGN_CENTER, yellow_fab413,
                  "%.4f MHz", (double)(state.channel.rx_frequency / 1e6f));
        gfx_print(pos_line3, FONT_SIZE_6PT, TEXT_ALIGN_CENTER, color_white,
                  "P1:390-392 P2:420-423");
        gfx_print(pos_line4, FONT_SIZE_6PT, TEXT_ALIGN_CENTER, color_white,
                  "ENTER:Menu ESC:Salir");
    }
}
