/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 * 
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <inttypes.h>
#include "core/utils.h"
#include "ui/ui_default.h"
#include "core/roger_beep.h"
#include "core/vox.h"
#ifdef CONFIG_STARTUP_SOUND
#include "core/startup_sound.h"
#endif
#ifdef CONFIG_CHLIST
#include "core/chlist.h"
#endif
#ifdef CONFIG_DMR_TX
#include "protocols/DMR/DmrTx.h"
#endif
#ifdef CONFIG_NXDN_TX
#include "protocols/NXDN/NxdnTx.h"
#endif
#ifdef CONFIG_P25_TX
#include "protocols/P25/P25Tx.h"
#endif
#include "protocols/TETRA/TetraCallRec.h"
#include "interfaces/audio.h"
#ifdef CONFIG_MEMCH
#include "core/memch.h"
#endif
#include "interfaces/nvmem.h"
#include "interfaces/cps_io.h"
#include "interfaces/platform.h"
#include "interfaces/delays.h"
#include "core/memory_profiling.h"
#include "core/input.h"
#include "ui/ui_strings.h"
#include "core/voicePromptUtils.h"

#ifdef PLATFORM_TTWRPLUS
#include "drivers/baseband/SA8x8.h"
#endif

/* UI main screen helper functions, their implementation is in "ui_main.c" */
extern void _ui_drawMainBottom();
extern const char* _ui_getToneEnabledString(bool tone_tx_enable,
                            bool tone_rx_enable, bool use_abbreviation);

static char priorSelectedMenuName[MAX_ENTRY_LEN] = "\0";
static char priorSelectedMenuValue[MAX_ENTRY_LEN] = "\0";
static bool priorEditMode = false;
static uint32_t lastValueUpdate=0;

const char *display_timer_values[] =
{
    "OFF",
    "5 s",
    "10 s",
    "15 s",
    "20 s",
    "25 s",
    "30 s",
    "1 min",
    "2 min",
    "3 min",
    "4 min",
    "5 min",
    "15 min",
    "30 min",
    "45 min",
    "1 hour"
};
void _ui_reset_menu_anouncement_tracking()
 {
     *priorSelectedMenuName='\0';
     *priorSelectedMenuValue='\0';
 }

static bool DidSelectedMenuItemChange(char* menuName, char* menuValue)
{
    // menu name can't be empty.
    if ((menuName == NULL) || (*menuName == '\0'))
        return false;

    // If value is supplied it can't be empty but it does not have to be supplied.
    if ((menuValue != NULL) && (*menuValue == '\0'))
        return false;

    if (strcmp(menuName, priorSelectedMenuName) != 0)
    {
        strcpy(priorSelectedMenuName, menuName);
        if (menuValue != NULL)
            strcpy(priorSelectedMenuValue, menuValue);
        else
            *priorSelectedMenuValue = '\0'; // reset it since we've changed menu item.

        return true;
    }

    if ((menuValue != NULL) && (strcmp(menuValue, priorSelectedMenuValue) != 0))
    {
        // avoid chatter when value changes rapidly!
    uint32_t now=getTick();

        uint32_t interval=now - lastValueUpdate;
        lastValueUpdate = now;
        if (interval < 1000)
            return false;
        strcpy(priorSelectedMenuValue, menuValue);
        return true;
    }

    return false;
}
/*
Normally we determine if we should say the word menu if a menu entry has no
associated value that can be changed.
There are some menus however with no associated value which are not submenus,
e.g. the entries under Channels, contacts, Info,
which are navigable but not modifyable.
*/
static bool ScreenContainsReadOnlyEntries(int menuScreen)
{
    switch (menuScreen)
    {
    case MENU_CHANNEL:
    case MENU_CONTACTS:
    case MENU_INFO:
        return true;
    }
    return false;
}

static void announceMenuItemIfNeeded(char* name, char* value, bool editMode)
{
    if (state.settings.vpLevel < vpLow)
        return;

    if ((name == NULL) || (*name == '\0'))
        return;

    if (DidSelectedMenuItemChange(name, value) == false)
        return;

    // Stop any prompt in progress and/or clear the buffer.
    vp_flush();

    vp_announceText(name, vpqDefault);
// We determine if we should say the word Menu as follows:
// The name has no  associated value ,
// i.e. does not represent a modifyable name/value pair.
// We're not in edit mode.
// The screen is navigable but entries  are readonly.
    if (!value && !editMode && !ScreenContainsReadOnlyEntries(state.ui_screen))
        vp_queueStringTableEntry(&currentLanguage->menu);

    if (editMode)
        vp_queuePrompt(PROMPT_EDIT);
    if ((value != NULL) && (*value != '\0'))
        vp_announceText(value, vpqDefault);

    vp_play();
}

/**
 * Width of a text in pixels. gfx_getTextWidth() stops counting at the
 * screen width: measure a few letters at a time.
 */
static uint16_t _ui_menuTextWidth(fontSize_t font, const char *text)
{
    char part[5];
    uint16_t width = 0;
    size_t len = strlen(text);

    for (size_t i = 0; i < len; i += sizeof(part) - 1) {
        snprintf(part, sizeof(part), "%s", text + i);
        width += gfx_getTextWidth(font, part);
    }
    return width;
}

/**
 * Print a menu line of a name and its value, the value on the right. When
 * both do not fit, the value goes a size smaller, and if still too long
 * the name is cut short: they never overlap.
 */
static void _ui_printNameValue(point_t pos, color_t color, char *name,
                               const char *value)
{
    const uint16_t gap = 6;
    /* The room between the paddings on both sides */
    const uint16_t room = CONFIG_SCREEN_WIDTH - 2 * layout.horizontal_pad;
    fontSize_t valueFont = layout.menu_font;
    uint16_t nameW = _ui_menuTextWidth(layout.menu_font, name);
    uint16_t valueW = _ui_menuTextWidth(valueFont, value);

    if (nameW + gap + valueW > room
        && valueFont > FONT_SIZE_5PT) {
        valueFont = (fontSize_t)(valueFont - 1);
        valueW = _ui_menuTextWidth(valueFont, value);
    }

    size_t len = strlen(name);
    while (len > 1 && nameW + gap + valueW > room) {
        name[--len] = '\0';
        name[len - 1] = '.';
        nameW = _ui_menuTextWidth(layout.menu_font, name);
    }

    gfx_print(pos, layout.menu_font, TEXT_ALIGN_LEFT, color, "%s", name);
    // As text: a value may hold a %
    gfx_print(pos, valueFont, TEXT_ALIGN_RIGHT, color, "%s", value);
}

#ifdef CONFIG_UI_STATUS_BAR
/*
 * Menu lists above the soft key footer: rows a pixel shorter, so that as
 * many fit as before, the selected one on blue
 */
#define LIST_FIRST_Y 33
#define LIST_ROW_H 15
/* The selected row: white, black text, as before the status bar */
static const color_t listSelected = { 255, 255, 255, 255 };
#endif

/** Where the rows of a menu list start, how tall each is, how many fit */
static void _ui_listRows(point_t *pos, uint16_t *rowH, uint8_t *rows)
{
#ifdef CONFIG_UI_STATUS_BAR
    pos->x = layout.line1_pos.x;
    pos->y = LIST_FIRST_Y;
    *rowH = LIST_ROW_H;
    *rows = (UI_FOOTER_Y - (LIST_FIRST_Y - LIST_ROW_H + 3)) / LIST_ROW_H;
#else
    *pos = layout.line1_pos;
    *rowH = layout.menu_h;
    *rows = (CONFIG_SCREEN_HEIGHT - 1 - pos->y) / layout.menu_h + 1;
#endif
}

uint16_t _ui_listFirst(uint16_t sel, uint16_t rows, uint16_t count)
{
    /* One list is on screen at a time: one window for all of them */
    static uint16_t top;

    if (rows == 0)
        rows = 1;
    if (sel < top)
        top = sel;
    else if (sel >= top + rows)
        top = sel - rows + 1;
    if (count > 0 && top + rows > count)
        top = (count > rows) ? count - rows : 0;
    return top;
}

void _ui_drawMenuList(uint8_t selected, int (*getCurrentEntry)(char *buf, uint8_t max_len, uint8_t index))
{
    point_t pos;
    uint16_t row_h;
    // Number of menu entries that fit in the screen height
    uint8_t entries_in_screen;
    _ui_listRows(&pos, &row_h, &entries_in_screen);
    uint8_t scroll = _ui_listFirst(selected, entries_in_screen, 0);
    char entry_buf[MAX_ENTRY_LEN] = "";
    color_t text_color = color_white;
    for(int item=0, result=0; (result == 0) && (item < entries_in_screen); item++)
    {
        // Call function pointer to get current menu entry string
        result = (*getCurrentEntry)(entry_buf, sizeof(entry_buf), item+scroll);
        if(result != -1)
        {
            text_color = color_white;
            if(item + scroll == selected)
            {
                // Draw rectangle under selected item, compensating for text height
                point_t rect_pos = {0, pos.y - row_h + 3};
                #ifdef CONFIG_UI_STATUS_BAR
                text_color = color_black;
                gfx_drawRect(rect_pos, CONFIG_SCREEN_WIDTH, row_h, listSelected, true);
                #else
                text_color = color_black;
                gfx_drawRect(rect_pos, CONFIG_SCREEN_WIDTH, row_h, color_white, true);
                #endif
                announceMenuItemIfNeeded(entry_buf, NULL, false);
            }
            gfx_print(pos, layout.menu_font, TEXT_ALIGN_LEFT, text_color, entry_buf);
            pos.y += row_h;
        }
    }
    #ifdef CONFIG_UI_STATUS_BAR
    _ui_drawFooter("Select", "Back");
    #endif
}

void _ui_drawMenuListValue(ui_state_t* ui_state, uint8_t selected,
                           int (*getCurrentEntry)(char *buf, uint8_t max_len, uint8_t index),
                           int (*getCurrentValue)(char *buf, uint8_t max_len, uint8_t index))
{
    point_t pos;
    uint16_t row_h;
    // Number of menu entries that fit in the screen height
    uint8_t entries_in_screen;
    _ui_listRows(&pos, &row_h, &entries_in_screen);
    uint8_t scroll = _ui_listFirst(selected, entries_in_screen, 0);
    char entry_buf[MAX_ENTRY_LEN] = "";
    char value_buf[MAX_ENTRY_LEN] = "";
    color_t text_color = color_white;
    for(int item=0, result=0; (result == 0) && (item < entries_in_screen); item++)
    {
        // Call function pointer to get current menu entry string
        result = (*getCurrentEntry)(entry_buf, sizeof(entry_buf), item+scroll);
        // Call function pointer to get current entry value string
        result = (*getCurrentValue)(value_buf, sizeof(value_buf), item+scroll);
        if(result != -1)
        {
            text_color = color_white;
            if(item + scroll == selected)
            {
                // Draw rectangle under selected item, compensating for text height
                // If we are in edit mode, draw a hollow rectangle
                bool full_rect = true;
                #ifdef CONFIG_UI_STATUS_BAR
                // White, black text; editing: a white outline
                color_t rect_color = listSelected;
                text_color = color_black;
                #else
                color_t rect_color = color_white;
                text_color = color_black;
                #endif
                if(ui_state->edit_mode)
                {
                    text_color = color_white;
                    full_rect = false;
                }
                point_t rect_pos = {0, pos.y - row_h + 3};
                gfx_drawRect(rect_pos, CONFIG_SCREEN_WIDTH, row_h, rect_color, full_rect);
                bool editModeChanged = priorEditMode != ui_state->edit_mode;
                priorEditMode = ui_state->edit_mode;
                // force the menu item to be spoken  when the edit mode changes.
                // E.g. when pressing Enter on Display Brightness etc.
                if (editModeChanged)
                    priorSelectedMenuName[0]='\0';
                if (!ui_state->edit_mode || editModeChanged)
                {// If in edit mode, only want to speak the char being entered,,
            //not repeat the entire display.
                    announceMenuItemIfNeeded(entry_buf, value_buf,
                                             ui_state->edit_mode);
                }
            }
            _ui_printNameValue(pos, text_color, entry_buf, value_buf);
            pos.y += row_h;
        }
    }
    #ifdef CONFIG_UI_STATUS_BAR
    if(ui_state->edit_mode)
        _ui_drawFooter("Set", "Cancel");
    else
        _ui_drawFooter("Select", "Back");
    #endif
}

int _ui_getMenuTopEntryName(char *buf, uint8_t max_len, uint8_t index)
{
    if(index >= menu_num) return -1;
    sniprintf(buf, max_len, "%s", menu_items[index]);
    return 0;
}

int _ui_getSettingsEntryName(char *buf, uint8_t max_len, uint8_t index)
{
    if(index >= settings_num) return -1;
    sniprintf(buf, max_len, "%s",
              settings_items[_ui_settingsItemAt(index,
                                                last_state.channel.mode)]);
    return 0;
}

int _ui_getDisplayEntryName(char *buf, uint8_t max_len, uint8_t index)
{
    if(index >= display_num) return -1;
    sniprintf(buf, max_len, "%s", display_items[index]);
    return 0;
}

int _ui_getDisplayValueName(char *buf, uint8_t max_len, uint8_t index)
{
    if(index >= display_num) return -1;
    uint8_t value = 0;
    switch(index)
    {
#ifdef CONFIG_SCREEN_BRIGHTNESS
        case D_BRIGHTNESS:
            value = last_state.settings.brightness;
            break;
#endif
#ifdef CONFIG_SCREEN_CONTRAST
        case D_CONTRAST:
            value = last_state.settings.contrast;
            break;
#endif
        case D_TIMER:
            sniprintf(buf, max_len, "%s",
                     display_timer_values[last_state.settings.display_timer]);
            return 0;
        case D_DIM_TIMER:
            sniprintf(buf, max_len, "%s",
                     display_timer_values[last_state.settings.dimTimer]);
            return 0;
        case D_DIM_LEVEL: {
            uint8_t pct = last_state.settings.dimLevel;
            sniprintf(buf, max_len, "%u%%",
                      (pct == 0) ? DIM_LEVEL_DEFAULT : pct);
            return 0;
        }
        case D_BATTERY: {
            static const char *const styles[] = { "Icon, %", "Icon", "%",
                                                  "% in icon" };
            sniprintf(buf, max_len, "%s",
                      styles[last_state.settings.batteryStyle & 3]);
            return 0;
        }
        case D_KEYPAD: {
            static const char *const lights[] = { "Auto", "Full",
                                                  "Off" };
            sniprintf(buf, max_len, "%s",
                      lights[last_state.settings.keypadLight % 3]);
            return 0;
        }
    }
    sniprintf(buf, max_len, "%d", value);
    return 0;
}

#ifdef CONFIG_GPS
int _ui_getSettingsGPSEntryName(char *buf, uint8_t max_len, uint8_t index)
{
    if(index >= settings_gps_num) return -1;
    sniprintf(buf, max_len, "%s", settings_gps_items[index]);
    return 0;
}

int _ui_getSettingsGPSValueName(char *buf, uint8_t max_len, uint8_t index)
{
    if(index >= settings_gps_num) return -1;
    switch(index)
    {
        case G_ENABLED:
            sniprintf(buf, max_len, "%s", (last_state.settings.gps_enabled) ?
                                                      currentLanguage->on  :
                                                      currentLanguage->off);
            break;
#ifdef CONFIG_RTC
        case G_SET_TIME:
            sniprintf(buf, max_len, "%s", (last_state.settings.gpsSetTime) ?
                                               currentLanguage->on :
                                               currentLanguage->off);
            break;
        case G_TIMEZONE:
        {
            int8_t tz_hr = (last_state.settings.utc_timezone / 2);
            int8_t tz_mn = (last_state.settings.utc_timezone % 2) * 5;
            char   sign  = ' ';

            if(last_state.settings.utc_timezone > 0)
            {
                sign = '+';
            }
            else if(last_state.settings.utc_timezone < 0)
            {
                sign   = '-';
                tz_hr *= (-1);
                tz_mn *= (-1);
            }

            sniprintf(buf, max_len, "%c%d.%d", sign, tz_hr, tz_mn);
        }
            break;
#endif
    }
    return 0;
}
#endif

/* In ui.c */
extern uint8_t _ui_radioChoices(uint8_t item);
extern uint8_t _ui_radioChoiceNow(uint8_t item);
extern const char *_ui_radioGroupTitle(void);
extern const uint16_t tx_timeouts[];
extern const uint8_t n_tx_timeouts;

/* The programmable keys' actions (enum p2Key) */
static const char *const p2Names[P2_KEYS] = { "Replay", "Monitor", "Reverse",
                                              "Scan", "Dual-Watch", "Power",
                                              "Key lock", "Spectrum",
                                              "Nothing", "Torch", "TG hold",
                                              "DW A/B", "Step size",
                                              "Zones", "Keep freq",
                                              "Chan/VFO" };

/** A step of the frequency, in kHz */
static void _ui_stepName(char *buf, uint8_t max_len, uint32_t st)
{
    if (st % 1000 == 0)
        sniprintf(buf, max_len, "%lu kHz", (unsigned long)(st / 1000));
    else
        sniprintf(buf, max_len, "%lu.%02lu kHz", (unsigned long)(st / 1000),
                  (unsigned long)(st % 1000 / 10));
}

/** A transmit timeout: off, or seconds then minutes */
static void _ui_txTimeoutName(char *buf, uint8_t max_len, uint8_t n)
{
    if (n == 0 || n > n_tx_timeouts) {
        sniprintf(buf, max_len, "Off");
        return;
    }
    uint16_t sec = tx_timeouts[n - 1];
    if (sec < 60)
        sniprintf(buf, max_len, "%u s", sec);
    else
        sniprintf(buf, max_len, "%u min", sec / 60);
}

/**
 * The name of one of a setting's choices, in the list they open as
 * (_ui_radioChoices()).
 */
static void _ui_radioChoiceName(uint8_t item, uint8_t choice, char *buf,
                                uint8_t max_len)
{
    switch (item) {
        case R_STEP:
            _ui_stepName(buf, max_len, freq_steps[choice % n_freq_steps]);
            return;
#ifdef CONFIG_STARTUP_SOUND
        case R_BOOT_SOUND:
            sniprintf(buf, max_len, "%s", startupSound_name(choice));
            return;
#endif
#ifdef CONFIG_ROGER_BEEP
        case R_TALK_PERMIT:
            sniprintf(buf, max_len, "%s", talkPermit_name(choice));
            return;
        case R_ROGER_BEEP:
            sniprintf(buf, max_len, "%s", rogerBeep_name(choice));
            return;
#endif
#ifdef CONFIG_REPLAY
        case R_P2_KEY:
        case R_P2_LONG:
        case R_RED_SHORT:
        case R_RED_LONG:
#ifdef CONFIG_TORCH
        case R_P1_KEY:
        case R_P1_LONG:
#endif
            sniprintf(buf, max_len, "%s", p2Names[choice % P2_KEYS]);
            return;
#endif
        case R_TX_TIMEOUT:
            _ui_txTimeoutName(buf, max_len, choice);
            return;
#ifdef CONFIG_SCAN
        case R_SCAN_STEP:
            if (choice == 0 || choice > n_freq_steps)
                sniprintf(buf, max_len, "VFO step");
            else
                _ui_stepName(buf, max_len, freq_steps[choice - 1]);
            return;
#endif
        default:
            buf[0] = '\0';
            return;
    }
}

int _ui_getAccessibilityValueName(char *buf, uint8_t max_len, uint8_t index);

/* The row of the setting whose choices are open */
static uint8_t pickerRow;

/** A row of the open list of choices: the one set marked */
static int _ui_getPickerEntry(char *buf, uint8_t max_len, uint8_t index)
{
    uint8_t item = _ui_radioItemAt(last_state.ui_screen, pickerRow);
    if (index >= _ui_radioChoices(item))
        return -1;
    char name[24];
    _ui_radioChoiceName(item, index, name, sizeof(name));
    sniprintf(buf, max_len, "%s %s",
              (index == _ui_radioChoiceNow(item)) ? ">" : " ", name);
    return 0;
}

int _ui_getRadioEntryName(char *buf, uint8_t max_len, uint8_t index)
{
    if(index >= _ui_radioRows(last_state.ui_screen)) return -1;
    sniprintf(buf, max_len, "%s",
              settings_radio_items[_ui_radioItemAt(last_state.ui_screen,
                                                   index)]);
    return 0;
}

#ifdef CONFIG_SCAN
/** A frequency of Settings > Radio in MHz (462.5625), or what 0 means */
static void _ui_menuFreq(char *buf, uint8_t max_len, uint32_t hz,
                         const char *none)
{
    if (hz == 0)
        sniprintf(buf, max_len, "%s", none);
    else
        sniprintf(buf, max_len, "%lu.%04lu", (unsigned long)(hz / 1000000),
                  (unsigned long)(hz % 1000000 / 100));
}
#endif

int _ui_getRadioValueName(char *buf, uint8_t max_len, uint8_t index)
{
    if(index >= _ui_radioRows(last_state.ui_screen))
        return -1;
    index = _ui_radioItemAt(last_state.ui_screen, index);

    switch(index)
    {
        case R_CALLSIGN:
            sniprintf(buf, max_len, "%s",
                      (last_state.settings.callsign[0] != '\0')
                          ? last_state.settings.callsign : "-");
            return 0;
#ifdef CONFIG_SPK_BOOST
        case R_SPK_BOOST:
            sniprintf(buf, max_len, "%u", (last_state.settings.spkBoost % 3) + 1);
            return 0;
#endif
#ifdef CONFIG_REPLAY
#ifdef CONFIG_TORCH
        case R_P1_KEY:
            sniprintf(buf, max_len, "%s",
                      p2Names[settings_p1Short(&last_state.settings)]);
            return 0;
        case R_P1_LONG:
            sniprintf(buf, max_len, "%s",
                      p2Names[settings_keyLong(last_state.settings.p1Long)]);
            return 0;
#endif
        case R_P2_KEY:
            sniprintf(buf, max_len, "%s",
                      p2Names[last_state.settings.p2Key % P2_KEYS]);
            return 0;
        case R_P2_LONG: {
            uint8_t l = settings_keyLong(last_state.settings.p2Long);
            sniprintf(buf, max_len, "%s",
                      (l == P2_NONE && last_state.settings.p2Key == P2_REPLAY)
                          ? "Stop replay" : p2Names[l]);
            return 0;
        }
        case R_RED_SHORT:
            sniprintf(buf, max_len, "%s",
                      p2Names[settings_redShort(&last_state.settings)]);
            return 0;
        case R_RED_LONG:
            sniprintf(buf, max_len, "%s",
                      p2Names[settings_redLong(&last_state.settings)]);
            return 0;
#endif
#ifdef CONFIG_STARTUP_SOUND
        case R_BOOT_SOUND:
            sniprintf(buf, max_len, "%s",
                      startupSound_name(last_state.settings.bootSound));
            return 0;
#endif
        case R_BOOT_MSG:
            sniprintf(buf, max_len, "%s",
                      (last_state.settings.bootMsg[0] != '\0')
                          ? last_state.settings.bootMsg : "-");
            return 0;
        case R_LOW_BAT:
            if (last_state.settings.lowBatPct == 0)
                sniprintf(buf, max_len, "Off");
            else
                sniprintf(buf, max_len, "%u%%", last_state.settings.lowBatPct);
            return 0;
        case R_KEY_BEEP:
            sniprintf(buf, max_len, "%s",
                      last_state.settings.keyBeep ? "On" : "Off");
            return 0;
        case R_TX_OFF:
            sniprintf(buf, max_len, "%s",
                      last_state.settings.txOff ? "Off" : "On");
            return 0;
        case R_KEEP_FREQ:
            sniprintf(buf, max_len, "%s",
                      last_state.settings.vfoKeepFreq ? "Keep freq"
                                                      : "Mode's own");
            return 0;
        case R_VOICE:
            return _ui_getAccessibilityValueName(buf, max_len, A_LEVEL);
        case R_PHONETIC:
            return _ui_getAccessibilityValueName(buf, max_len, A_PHONETIC);
        case R_MACRO_LATCH:
            return _ui_getAccessibilityValueName(buf, max_len, A_MACRO_LATCH);
        case R_KEY_MAP:
            sniprintf(buf, max_len, ">");
            return 0;
        case R_AUTO_LOCK:
            if (last_state.settings.autoLock == 0)
                sniprintf(buf, max_len, "Off");
            else
                sniprintf(buf, max_len, "%u s", last_state.settings.autoLock);
            return 0;
        case R_TX_TIMEOUT:
            _ui_txTimeoutName(buf, max_len, last_state.settings.txTimeout);
            return 0;
#ifdef CONFIG_ROGER_BEEP
        case R_TALK_PERMIT:
            sniprintf(buf, max_len, "%s",
                      talkPermit_name(last_state.settings.talkPermit));
            return 0;
        case R_ROGER_BEEP:
            sniprintf(buf, max_len, "%s",
                      rogerBeep_name(last_state.settings.rogerBeep));
            return 0;
#endif
#ifdef CONFIG_VOX
        case R_VOX:
            if (last_state.settings.voxLevel == 0)
                sniprintf(buf, max_len, "%s", currentLanguage->off);
            else
                sniprintf(buf, max_len, "%u", last_state.settings.voxLevel);
            return 0;
        case R_VOX_DELAY: {
            uint32_t ms = vox_hangMs(last_state.settings.voxDelay);
            if (ms % 1000 == 0)
                sniprintf(buf, max_len, "%lu s", (unsigned long)(ms / 1000));
            else
                sniprintf(buf, max_len, "%lu.%lu s", (unsigned long)(ms / 1000),
                          (unsigned long)(ms % 1000 / 100));
            return 0;
        }
#endif
#ifdef CONFIG_SCAN
        case R_SCAN_MODES:
            sniprintf(buf, max_len, "%s", last_state.settings.scanAllModes ?
                                          "All modes" : "This mode");
            return 0;
        case R_SCAN_RESUME: {
            static const char *names[] = { "Carrier", "Time", "Stop" };
            uint8_t r = last_state.settings.scanResume;
            sniprintf(buf, max_len, "%s",
                      names[(r < SCAN_RESUME_NUM) ? r : 0]);
            return 0;
        }
        case R_SCAN_LO:
            _ui_menuFreq(buf, max_len, last_state.settings.scanRangeLo,
                         "Band start");
            return 0;
        case R_SCAN_HI:
            _ui_menuFreq(buf, max_len, last_state.settings.scanRangeHi,
                         "Band end");
            return 0;
        case R_SCAN_STEP: {
            uint8_t n = last_state.settings.scanRangeStep;
            if ((n == 0) || (n > n_freq_steps)) {
                sniprintf(buf, max_len, "VFO step");
            } else {
                uint32_t st = freq_steps[n - 1];
                if (st % 1000 == 0)
                    sniprintf(buf, max_len, "%lu kHz",
                              (unsigned long)(st / 1000));
                else
                    sniprintf(buf, max_len, "%lu.%02lu kHz",
                              (unsigned long)(st / 1000),
                              (unsigned long)(st % 1000 / 10));
            }
            return 0;
        }
        case R_DW:
            sniprintf(buf, max_len, "%s",
                      last_state.settings.dwEnabled ? "On" : "Off");
            return 0;
        case R_DW_FREQ:
            _ui_menuFreq(buf, max_len, last_state.settings.dwFreq, "Not set");
            return 0;
#endif
        default:
            break;
    }

    // A mode on or off
    uint8_t mode = _ui_radioItemMode(index);
    if(mode != OPMODE_NONE)
    {
        sniprintf(buf, max_len, "%s",
                  settings_modeOff(&last_state.settings, mode) ? "Off" : "On");
        return 0;
    }

    // Only returning the sign
    if(index == R_DIRECTION)
    {
        buf[0] = (last_state.channel.tx_frequency >= last_state.channel.rx_frequency) ? '+' : '-';
        buf[1] = '\0';

        return 0;
    }

    // Return an x.y string
    uint32_t value  = 0;
    switch(index)
    {
        case R_OFFSET:
        {
            uint32_t txFreq = last_state.channel.tx_frequency;
            uint32_t rxFreq = last_state.channel.rx_frequency;

            // Yes, we're basically reinventing the abs() here. The problem is
            // that abs() works on signed integers and using it would mean
            // casting values back and forth between signed and unsigned.
            if(txFreq > rxFreq)
                value = txFreq - rxFreq;
            else
                value = rxFreq - txFreq;
        }
            break;

        case R_STEP:
            value = freq_steps[last_state.step_index];
            break;
    }

    uint32_t div    = 1;
    char     prefix = ' ';

    if(value >= 1000000)
    {
        prefix = 'M';
        div    = 1000000;
    }
    else if(value >= 1000)
    {
        prefix = 'k';
        div    = 1000;
    }

    // NOTE: casts are there only to squelch -Wformat warnings on the
    // sniprintf.
    char str[16];
    sniprintf(str, sizeof(str), "%u.%u", (unsigned int)(value / div),
                                        (unsigned int)(value % div));
    stripTrailingZeroes(str);
    sniprintf(buf, max_len, "%s%cHz", str, prefix);

    return 0;
}

#ifdef CONFIG_M17
int _ui_getM17EntryName(char *buf, uint8_t max_len, uint8_t index)
{
    if(index >= settings_m17_num) return -1;
    sniprintf(buf, max_len, "%s", settings_m17_items[index]);
    return 0;
}

int _ui_getM17ValueName(char *buf, uint8_t max_len, uint8_t index)
{
    if(index >= settings_m17_num)
        return -1;

    switch(index)
    {
        case M17_METATEXT:
            // limit display to 8 characters
            if (strlen(last_state.settings.M17_meta_text) > 7)
            {
                char tmp[8];
                memcpy(tmp, last_state.settings.M17_meta_text, 7);
                tmp[7] = 0;
                // append asterisk to indicate more characters than displayed
                sniprintf(buf, max_len, "%s*", tmp);
            }
            else
                sniprintf(buf, max_len, "%s", last_state.settings.M17_meta_text);
        break;

        case M17_CAN:
            sniprintf(buf, max_len, "%d", last_state.settings.m17_can);
            break;
        case M17_CAN_RX:
            sniprintf(buf, max_len, "%s", (last_state.settings.m17_can_rx) ?
                                                           currentLanguage->on :
                                                           currentLanguage->off);
            break;
#ifdef CONFIG_TETRA_CALLREC
        case M17_SAVE_CALLS:
            sniprintf(buf, max_len, "%s",
                      (last_state.settings.saveModes & (1u << OPMODE_M17)) ?
                          currentLanguage->on : currentLanguage->off);
            break;
#endif
    }

    return 0;
}
#endif

void _ui_toneName(char *buf, size_t len, uint8_t index, bool dcs, bool inv)
{
#ifdef CONFIG_DCS
    if (dcs) {
        sniprintf(buf, len, "D%03o%c", dcs_code[index % DCS_CODE_NUM],
                  inv ? 'I' : 'N');
        return;
    }
#else
    (void)dcs;
    (void)inv;
#endif
    uint16_t tone = ctcss_tone[index % CTCSS_FREQ_NUM];
    sniprintf(buf, len, "%d.%d", tone / 10, tone % 10);
}

void _ui_stepTone(uint8_t *index, bool *dcs, bool *inv, int step)
{
#ifdef CONFIG_DCS
    const int count = CTCSS_FREQ_NUM + 2 * DCS_CODE_NUM;
    int pos = !*dcs  ? (*index % CTCSS_FREQ_NUM)
            : !*inv ? CTCSS_FREQ_NUM + (*index % DCS_CODE_NUM)
                    : CTCSS_FREQ_NUM + DCS_CODE_NUM + (*index % DCS_CODE_NUM);
#else
    const int count = CTCSS_FREQ_NUM;
    int pos = *index % CTCSS_FREQ_NUM;
#endif
    pos = (pos + count + step) % count;
    *dcs = pos >= CTCSS_FREQ_NUM;
    *inv = pos >= CTCSS_FREQ_NUM + DCS_CODE_NUM;
    *index = (uint8_t)(!*dcs ? pos
                       : (pos - CTCSS_FREQ_NUM) % DCS_CODE_NUM);
}

/*
 * Tone picker (Settings > FM > TX tone or RX tone): first the kind, Off,
 * CTCSS, then with CONFIG_DCS DCS normal and inverted, then a list of the
 * kind's tones or codes. Every choice has a position: Off first, the CTCSS
 * tones, the DCS codes normal, then inverted.
 */

/* First position of each kind */
#define TP_CTCSS 1
#define TP_DCS (TP_CTCSS + CTCSS_FREQ_NUM)
#define TP_DCS_INV (TP_DCS + DCS_CODE_NUM)

uint16_t _ui_tonePickCount(void)
{
#ifdef CONFIG_DCS
    return TP_DCS_INV + DCS_CODE_NUM;
#else
    return TP_DCS;
#endif
}

uint8_t _ui_tonePickKinds(void)
{
#ifdef CONFIG_DCS
    return TP_KIND_DCS_INV + 1;
#else
    return TP_KIND_CTCSS + 1;
#endif
}

uint16_t _ui_tonePickStart(uint8_t kind)
{
    switch (kind) {
        case TP_KIND_CTCSS:
            return TP_CTCSS;
        case TP_KIND_DCS:
            return TP_DCS;
        case TP_KIND_DCS_INV:
            return TP_DCS_INV;
        default:
            return 0;
    }
}

uint16_t _ui_tonePickEnd(uint8_t kind)
{
    if (kind + 1 >= _ui_tonePickKinds())
        return _ui_tonePickCount();
    return _ui_tonePickStart(kind + 1);
}

uint8_t _ui_tonePickKind(uint16_t pos)
{
    if (pos >= TP_DCS_INV)
        return TP_KIND_DCS_INV;
    if (pos >= TP_DCS)
        return TP_KIND_DCS;
    if (pos >= TP_CTCSS)
        return TP_KIND_CTCSS;
    return TP_KIND_OFF;
}

uint16_t _ui_tonePickPos(bool enabled, uint8_t index, bool dcs, bool inv)
{
    if (!enabled)
        return 0;
#ifdef CONFIG_DCS
    if (dcs)
        return (inv ? TP_DCS_INV : TP_DCS) + index % DCS_CODE_NUM;
#else
    (void)dcs;
    (void)inv;
#endif
    return TP_CTCSS + index % CTCSS_FREQ_NUM;
}

void _ui_tonePickGet(uint16_t pos, bool *enabled, uint8_t *index, bool *dcs,
                     bool *inv)
{
    *enabled = pos != 0;
    *dcs = pos >= TP_DCS;
    *inv = pos >= TP_DCS_INV;
    if (pos == 0)
        *index = 0;
    else if (!*dcs)
        *index = (uint8_t)(pos - TP_CTCSS);
    else
        *index = (uint8_t)((pos - TP_DCS) % DCS_CODE_NUM);
}

int _ui_tonePickFind(uint8_t kind, const char *digits)
{
    size_t n = strlen(digits);
    char text[8];

    if ((n == 0) || (kind == TP_KIND_OFF))
        return -1;

    for (uint16_t p = _ui_tonePickStart(kind); p < _ui_tonePickEnd(kind);
         p++) {
        if (p < TP_DCS)
            sniprintf(text, sizeof(text), "%u",
                      ctcss_tone[p - TP_CTCSS] / 10);
#ifdef CONFIG_DCS
        else
            sniprintf(text, sizeof(text), "%03o",
                      dcs_code[(p - TP_DCS) % DCS_CODE_NUM]);
#endif
        if (strncmp(text, digits, n) == 0)
            return p;
    }
    return -1;
}

/** The name of a choice: Off, 88.5 Hz, D023 N */
static void _ui_tonePickName(uint16_t pos, char *name, size_t nlen)
{
    bool enabled, dcs, inv;
    uint8_t index;

    _ui_tonePickGet(pos, &enabled, &index, &dcs, &inv);
    if (!enabled) {
        sniprintf(name, nlen, "%s", currentLanguage->off);
        return;
    }
#ifdef CONFIG_DCS
    if (dcs) {
        sniprintf(name, nlen, "D%03o %c", dcs_code[index], inv ? 'I' : 'N');
        return;
    }
#endif
    uint16_t tone = ctcss_tone[index];
    sniprintf(name, nlen, "%u.%u Hz", tone / 10, tone % 10);
}

static const char *_ui_tonePickKindName(uint8_t kind)
{
    static const char *const names[] = { "Off", "CTCSS", "DCS", "DCS inv" };
    return names[kind % 4];
}

/** One row of the picker, selected or not, text on the right */
static void _ui_tonePickRow(point_t *pos, bool selected, const char *name,
                            const char *right, color_t side)
{
    color_t text = color_white;

    if (selected) {
        point_t r = { 0, (uint16_t)(pos->y - layout.menu_h + 3) };
        gfx_drawRect(r, CONFIG_SCREEN_WIDTH, layout.menu_h, color_white,
                     true);
        text = color_black;
        side = color_black;
    }
    gfx_print(*pos, layout.menu_font, TEXT_ALIGN_LEFT, text, "%s", name);
    point_t at = { pos->x, (uint16_t)(pos->y - 1) };
    gfx_print(at, FONT_SIZE_6PT, TEXT_ALIGN_RIGHT, side, "%s", right);
    pos->y += layout.menu_h;
}

void _ui_drawTonePick(ui_state_t *ui_state)
{
    static const color_t muted = { 150, 150, 150, 255 };
    const channel_t *ch = &last_state.channel;
    bool tx = ui_state->tone_pick_tx;
    uint16_t inUse = tx ? _ui_tonePickPos(ch->fm.txToneEn, ch->fm.txTone,
                                          ch->txDcs, ch->txDcsInv)
                        : _ui_tonePickPos(ch->fm.rxToneEn, ch->fm.rxTone,
                                          ch->rxDcs, ch->rxDcsInv);
    uint8_t kind = ui_state->tone_pick_kind;
    point_t pos = layout.line1_pos;
    char name[16];
    char right[16];

    gfx_clearScreen();

    if (!ui_state->tone_pick_list) {
        // The kinds, the one in use showing its tone
        gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
                  color_white, tx ? "TX tone" : "RX tone");
        for (uint8_t k = 0; k < _ui_tonePickKinds(); k++) {
            uint16_t n = _ui_tonePickEnd(k) - _ui_tonePickStart(k);
            color_t side = muted;

            if (_ui_tonePickKind(inUse) == k) {
                if (k == TP_KIND_OFF)
                    sniprintf(right, sizeof(right), "in use");
                else
                    _ui_tonePickName(inUse, right, sizeof(right));
                side = yellow_fab413;
            } else if (k == TP_KIND_OFF) {
                right[0] = '\0';
            } else {
                sniprintf(right, sizeof(right), "%u %s", n,
                          (k == TP_KIND_CTCSS) ? "tones" : "codes");
            }
            _ui_tonePickRow(&pos, k == kind, _ui_tonePickKindName(k), right,
                            side);
        }
        return;
    }

    // The tones or codes of one kind
    uint16_t start = _ui_tonePickStart(kind);
    uint16_t count = _ui_tonePickEnd(kind) - start;
    uint16_t sel = ui_state->tone_pick_pos - start;
    uint16_t rows = (CONFIG_SCREEN_HEIGHT - 1 - pos.y) / layout.menu_h + 1;

    if (ui_state->tone_pick_digits[0] != '\0')
        gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
                  yellow_fab413, "Go to %s_", ui_state->tone_pick_digits);
    else
        gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
                  color_white, "%s %s", tx ? "TX" : "RX",
                  _ui_tonePickKindName(kind));

    // The selection in the middle, where it can be
    uint16_t first = (sel > rows / 2) ? sel - rows / 2 : 0;
    if (first + rows > count)
        first = (count > rows) ? count - rows : 0;

    for (uint16_t i = first; i < count && pos.y < CONFIG_SCREEN_HEIGHT;
         i++) {
        uint16_t p = start + i;
        _ui_tonePickName(p, name, sizeof(name));
        _ui_tonePickRow(&pos, i == sel, name, (p == inUse) ? "in use" : "",
                        yellow_fab413);
    }
}

#ifdef CONFIG_SELFTEST
/*
 * Self test (Menu > Self test): parts, live figures, keys and registers,
 * one page each.
 */

static const color_t stMuted = { 150, 150, 150, 255 };
static const color_t stPass = { 60, 230, 90, 255 };
static const color_t stFail = { 240, 60, 50, 255 };
static const color_t stLast = { 255, 191, 0, 255 };

/* PTT is not a key of the keyboard: its own bit among the keys seen */
#define SELFTEST_PTT (1UL << 31)

static const struct {
    uint32_t key;
    const char *name;
} stKeys[] = {
    { KEY_ENTER, "Grn" },   { KEY_UP, "Up" },      { KEY_DOWN, "Dn" },
    { KEY_ESC, "Red" },   { KEY_1, "1" },        { KEY_2, "2" },
    { KEY_3, "3" },        { KEY_4, "4" },        { KEY_5, "5" },
    { KEY_6, "6" },        { KEY_7, "7" },        { KEY_8, "8" },
    { KEY_9, "9" },        { KEY_STAR, "*" },     { KEY_0, "0" },
    { KEY_HASH, "#" },     { SELFTEST_PTT, "PTT" }, { KEY_MONI, "Side" },
    { KEY_F1, "P1" },      { KEY_F2, "P2" },
};

/* Keys per row of the keys page: the arrows, the keypad, the side */
static const uint8_t stKeyRows[] = { 4, 3, 3, 3, 3, 4 };

static const char *const stPageNames[] = { "Parts", "Live", "Keys",
                                           "Registers" };

/** A line of the self test: a name on the left, a value on the right */
static void _ui_selfTestLine(point_t pos, const char *name, color_t vc,
                             const char *value)
{
    gfx_print(pos, layout.menu_font, TEXT_ALIGN_LEFT, color_white, "%s",
              name);
    /* Too wide for the row beside the name: the value smaller */
    fontSize_t vf = layout.menu_font;
    if (gfx_getTextWidth(vf, name) + gfx_getTextWidth(vf, value) + 6
        > CONFIG_SCREEN_WIDTH - 2 * layout.horizontal_pad)
        vf = FONT_SIZE_6PT;
    gfx_print(pos, vf, TEXT_ALIGN_RIGHT, vc, "%s", value);
}

/** Lines that fit below the title */
static uint16_t _ui_selfTestRows(uint16_t rowH)
{
    return (CONFIG_SCREEN_HEIGHT - layout.line1_pos.y + rowH - 9) / rowH;
}

static void _ui_drawSelfTestParts(ui_state_t *ui_state, point_t pos)
{
    uint16_t rows = _ui_selfTestRows(layout.menu_h);
    uint8_t count = ui_state->selftest_count;

    if (count == 0) {
        gfx_print(layout.line2_pos, layout.line2_font, TEXT_ALIGN_CENTER,
                  stMuted, "No checks here");
        return;
    }
    if (ui_state->selftest_scroll + rows > count)
        ui_state->selftest_scroll = (count > rows) ? count - rows : 0;

    for (uint16_t i = ui_state->selftest_scroll; i < count && rows > 0;
         i++, rows--) {
        const struct selftestItem *it = &ui_state->selftest_items[i];
        color_t c = (it->result == SELFTEST_PASS)   ? stPass
                  : (it->result == SELFTEST_FAIL) ? stFail
                                                  : color_white;
        _ui_selfTestLine(pos, it->name, c, it->value);
        pos.y += layout.menu_h;
    }
}

static void _ui_drawSelfTestLive(ui_state_t *ui_state, point_t pos)
{
    char v[24];
    uint32_t s = (uint32_t)(getTick() / 1000);
    uint16_t mv = last_state.v_bat;

    (void)ui_state;

    snprintf(v, sizeof(v), "%ld dBm", (long)last_state.rssi);
    _ui_selfTestLine(pos, "Signal", color_white, v);
    pos.y += layout.menu_h;

    snprintf(v, sizeof(v), "%u.%02u V %u%%", mv / 1000, mv % 1000 / 10,
             last_state.charge);
    _ui_selfTestLine(pos, "Battery", color_white, v);
    pos.y += layout.menu_h;

    snprintf(v, sizeof(v), "%u", platform_getMicLevel());
    _ui_selfTestLine(pos, "Mic level", color_white, v);
    pos.y += layout.menu_h;

    bool ptt = platform_getPttStatus();
    _ui_selfTestLine(pos, "PTT", ptt ? stLast : color_white,
                     ptt ? "pressed" : "up");
    pos.y += layout.menu_h;

    snprintf(v, sizeof(v), "%lu:%02lu:%02lu", (unsigned long)(s / 3600),
             (unsigned long)(s / 60 % 60), (unsigned long)(s % 60));
    _ui_selfTestLine(pos, "Uptime", color_white, v);
}

static void _ui_drawSelfTestKeys(ui_state_t *ui_state, point_t pos)
{
    const uint16_t rowH = 14;
    const uint16_t pad = layout.horizontal_pad;
    const uint16_t width = CONFIG_SCREEN_WIDTH - 2 * pad;
    uint32_t seen = ui_state->selftest_keys_seen;
    uint32_t last = ui_state->selftest_keys_last;
    unsigned k = 0;
    char lastText[32] = "";

    if (platform_getPttStatus()) {
        seen |= SELFTEST_PTT;
        last = SELFTEST_PTT;
        ui_state->selftest_keys_seen = seen;
    }

    pos.y -= layout.menu_h - 3;
    for (unsigned r = 0; r < sizeof(stKeyRows); r++) {
        uint16_t n = stKeyRows[r];
        uint16_t w = width / n;
        for (unsigned c = 0; c < n; c++, k++) {
            uint32_t key = stKeys[k].key;
            bool on = (seen & key) != 0;
            bool now = (last & key) != 0;
            point_t box = { (uint16_t)(pad + c * w), pos.y };
            color_t fill = now ? stLast : stPass;

            if (on)
                gfx_drawRect(box, w - 2, rowH - 2, fill, true);
            else
                gfx_drawRect(box, w - 2, rowH - 2, stMuted, false);
            point_t t = { box.x, (uint16_t)(box.y + rowH - 4) };
            // Centred in the box: print centred on a box-wide line
            uint16_t tw = (uint16_t)(strlen(stKeys[k].name) * 5);
            t.x = (uint16_t)(box.x + ((w - 2 > tw) ? (w - 2 - tw) / 2 : 0));
            gfx_print(t, FONT_SIZE_6PT, TEXT_ALIGN_LEFT,
                      on ? color_black : color_white, "%s", stKeys[k].name);
            if (now && lastText[0] == '\0')
                snprintf(lastText, sizeof(lastText), "%s%s",
                         stKeys[k].name,
                         ui_state->selftest_keys_long ? " long" : "");
        }
        pos.y += rowH;
    }

    point_t foot = { 0, (uint16_t)(CONFIG_SCREEN_HEIGHT - 2) };
    if (lastText[0] != '\0')
        gfx_print(foot, FONT_SIZE_6PT, TEXT_ALIGN_CENTER, stLast,
                  "Last: %s", lastText);
    else if (last != 0)
        gfx_print(foot, FONT_SIZE_6PT, TEXT_ALIGN_CENTER, stLast,
                  "Last: 0x%08lx", (unsigned long)last);
    else
        gfx_print(foot, FONT_SIZE_6PT, TEXT_ALIGN_CENTER, stMuted,
                  "Press each key. Red twice to leave");
}

static void _ui_drawSelfTestRegs(ui_state_t *ui_state, point_t pos)
{
    const uint16_t rowH = 9;
    const uint16_t pad = layout.horizontal_pad;
    uint16_t rows = _ui_selfTestRows(rowH);
    uint16_t total = 0;
    uint8_t addr;
    uint16_t value;

    while (selftest_reg(total, &addr, NULL))
        total++;
    if (total == 0) {
        gfx_print(layout.line2_pos, layout.line2_font, TEXT_ALIGN_CENTER,
                  stMuted, "No registers");
        return;
    }

    // Two registers a line
    uint16_t lines = (total + 1) / 2;
    if (ui_state->selftest_scroll + rows > lines)
        ui_state->selftest_scroll = (lines > rows) ? lines - rows : 0;

    pos.y -= layout.menu_h - rowH;
    for (uint16_t l = ui_state->selftest_scroll; l < lines && rows > 0;
         l++, rows--) {
        for (uint16_t c = 0; c < 2; c++) {
            uint16_t n = l * 2 + c;
            if (!selftest_reg(n, &addr, &value))
                break;
            point_t at = { (uint16_t)(pad + c * CONFIG_SCREEN_WIDTH / 2),
                           pos.y };
            gfx_print(at, FONT_SIZE_6PT, TEXT_ALIGN_LEFT, stMuted, "%02X",
                      addr);
            at.x += 18;
            gfx_print(at, FONT_SIZE_6PT, TEXT_ALIGN_LEFT, color_white,
                      "%04X", value);
        }
        pos.y += rowH;
    }
}

void _ui_drawSelfTest(ui_state_t *ui_state)
{
    uint8_t page = ui_state->selftest_page % SELFTEST_PAGES;
    point_t pos = { layout.horizontal_pad, layout.line1_pos.y };

    gfx_clearScreen();
    gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER, color_white,
              "%s %u/%u", stPageNames[page], page + 1, SELFTEST_PAGES);

    switch (page) {
        case SELFTEST_PAGE_PARTS:
            _ui_drawSelfTestParts(ui_state, pos);
            break;
        case SELFTEST_PAGE_LIVE:
            _ui_drawSelfTestLive(ui_state, pos);
            break;
        case SELFTEST_PAGE_KEYS:
            _ui_drawSelfTestKeys(ui_state, pos);
            break;
        default:
            _ui_drawSelfTestRegs(ui_state, pos);
            break;
    }
}
#endif

int _ui_getFMEntryName(char* buf, uint8_t max_len, uint8_t index)
{
    if (index >= settings_fm_num)
        return -1;

    sniprintf(buf, max_len, "%s", settings_fm_items[index]);
    return 0;
}

int _ui_getFMValueName(char* buf, uint8_t max_len, uint8_t index)
{
    if (index >= settings_fm_num)
        return -1;

    const channel_t *ch = &last_state.channel;

    switch (index) {
        case FM_SQUELCH: {
            // Opens above -127 + level * 66 / 15 dBm (OpMode_FM)
            uint8_t level = last_state.settings.sqlLevel;
            if (level == 0)
                sniprintf(buf, max_len, "%s", currentLanguage->off);
            else
                sniprintf(buf, max_len, "%d dBm", -127 + level * 66 / 15);
            break;
        }

        case FM_WIDTH:
            sniprintf(buf, max_len, "%s",
                      ch->am ? "AM" : (ch->bandwidth == BW_12_5) ? "12.5 kHz"
                                                                 : "25 kHz");
            break;

        case FM_POWER:
            if (ch->power % 1000 == 0)
                sniprintf(buf, max_len, "%lu W",
                          (unsigned long)(ch->power / 1000));
            else
                sniprintf(buf, max_len, "%lu.%lu W",
                          (unsigned long)(ch->power / 1000),
                          (unsigned long)(ch->power % 1000 / 100));
            break;

        case FM_TONE_MODE:
            sniprintf(buf, max_len, "%s",
                      _ui_getToneEnabledString(ch->fm.txToneEn,
                                               ch->fm.rxToneEn, false));
            break;

#ifdef CONFIG_DTMF
        case FM_TX_HASH:
            sniprintf(buf, max_len, "%s",
                      last_state.settings.txHash1750 ? "1750 Hz" : "DTMF #");
            break;
#endif
#ifdef CONFIG_TETRA_CALLREC
        case FM_SAVE_CALLS:
            sniprintf(buf, max_len, "%s",
                      (last_state.settings.saveModes & (1u << OPMODE_FM)) ?
                          currentLanguage->on : currentLanguage->off);
            break;
#endif

        case FM_TX_TONE:
        case FM_RX_TONE: {
            // Off unless tone mode sends (TX) or waits for (RX) a tone
            if (index == FM_TX_TONE && !ch->fm.txToneEn)
                sniprintf(buf, max_len, "%s", currentLanguage->off);
            else if (index == FM_RX_TONE && !ch->fm.rxToneEn)
                sniprintf(buf, max_len, "%s", currentLanguage->off);
            else if (index == FM_TX_TONE)
                _ui_toneName(buf, max_len, ch->fm.txTone, ch->txDcs,
                             ch->txDcsInv);
            else
                _ui_toneName(buf, max_len, ch->fm.rxTone, ch->rxDcs,
                             ch->rxDcsInv);
            break;
        }
    }

    return 0;
}

/**
 * Where the cursor of a text typed on the keypad goes, and how. While the
 * key's letters still cycle (pressing it again changes the letter) it blinks
 * in yellow under that letter; once that time is over it stays, in white,
 * where the next letter goes: the same key again then starts a new letter.
 *
 * @param line: the text, copied (cut to fit).
 * @param at: the index of the letter the cursor is under.
 * @param col: its colour.
 * @return false in the blink's dark half: no cursor now.
 */
static bool _ui_typingSpot(const ui_state_t *ui_state, const char *buf,
                           char line[64], size_t *at, color_t *col)
{
    static const color_t cycleCol = { 255, 214, 90, 255 };
    const long long now = getTick();
    const bool typed = (ui_state->last_keypress != 0);
    const bool cycling = typed && ((now - ui_state->last_keypress)
                                   < input_longPressTimeout);
    if (cycling && ((now / 150) & 1))
        return false;
    snprintf(line, 64, "%s", buf);
    size_t len = strlen(line);
    *at = ui_state->input_position + ((typed && !cycling) ? 1 : 0);
    if (*at > len)
        *at = len;
    *col = cycling ? cycleCol : color_white;
    return true;
}

/** The underline itself: under the letter at x, of the given width */
static void _ui_typingBar(uint16_t x, uint16_t baseline, uint16_t w,
                          color_t col)
{
    gfx_drawRect((point_t){ x, (uint16_t)(baseline + 2) },
                 (w > 2) ? w - 1 : 2, 2, col, true);
}

void ui_drawTypingCursorLine(const ui_state_t *ui_state, fontSize_t font,
                             const char *lead, const char *buf,
                             uint16_t baseline)
{
    char line[64];
    size_t at;
    color_t col;
    if (!_ui_typingSpot(ui_state, buf, line, &at, &col))
        return;
    size_t len = strlen(line);
    char whole[80], before[80];
    snprintf(whole, sizeof(whole), "%s%s", lead, line);
    snprintf(before, sizeof(before), "%s%.*s", lead, (int)at, line);
    char here[2] = { (at < len) ? line[at] : 'M', '\0' };
    uint16_t x = (uint16_t)((CONFIG_SCREEN_WIDTH
                             - gfx_getTextWidth(font, whole)) / 2
                            + gfx_getTextWidth(font, before));
    _ui_typingBar(x, baseline, gfx_getTextWidth(font, here), col);
}

void ui_drawTypingCursorBox(const ui_state_t *ui_state, fontSize_t font,
                            const char *buf, point_t start, uint16_t max_x,
                            int16_t clip_top, int16_t clip_bot)
{
    char line[64];
    size_t at;
    color_t col;
    if (!_ui_typingSpot(ui_state, buf, line, &at, &col))
        return;
    /* The text up to the cursor and one letter for it, wrapped as drawn:
     * the line it ends on, and the first letter of that line */
    char t[66];
    snprintf(t, sizeof(t), "%.*s%c", (int)at, line,
             (at < strlen(line)) ? line[at] : 'M');
    uint16_t lineY = gfx_measureText(font, t, start.x, max_x, at + 1);
    uint16_t firstY = gfx_measureText(font, t, start.x, max_x, 1);
    size_t first = at;
    while (first > 0
           && gfx_measureText(font, t, start.x, max_x, first) == lineY)
        first--;
    if (gfx_measureText(font, t, start.x, max_x, first + 1) != lineY)
        first++;
    char before[66];
    snprintf(before, sizeof(before), "%.*s", (int)(at - first), t + first);
    char here[2] = { t[at], '\0' };
    int16_t baseline = start.y + (int16_t)(lineY - firstY);
    if (baseline < clip_top || baseline + 4 > clip_bot)
        return;
    _ui_typingBar((uint16_t)(start.x + gfx_getTextWidth(font, before)),
                  (uint16_t)baseline, gfx_getTextWidth(font, here), col);
}

/**
 * The cursor of a text typed on the keypad, one line centred as
 * gfx_printLine(1, 1, top_h, bottom, ...) draws it.
 */
static void _ui_drawTypingCursor(const ui_state_t *ui_state, fontSize_t font,
                                 const char *buf)
{
    const uint8_t fontH = gfx_getFontHeight(font);
    const int16_t top = layout.top_h;
    const int16_t bottom = CONFIG_SCREEN_HEIGHT - layout.bottom_h;
    ui_drawTypingCursorLine(ui_state, font, "", buf,
                            (uint16_t)(top + (bottom - top - fontH) / 2
                                       + fontH));
}

#ifdef CONFIG_MEMCH
/* Set by _ui_drawSettingsMemory() for the entry functions below */
static const ui_state_t *memUi;

/** A mode's name, as Menu > Channel edit shows it */
static const char *_ui_memModeName(uint8_t mode)
{
    switch (mode) {
        case OPMODE_FM:
            return "FM";
        case OPMODE_DMR:
            return "DMR";
        case OPMODE_M17:
            return "M17";
        case OPMODE_TETRA:
            return "TETRA";
        case OPMODE_NXDN:
            return "NXDN";
        case OPMODE_P25:
            return "P25";
        default:
            return "?";
    }
}

/** A frequency with five decimals: 446.00625 */
static void _ui_memFreq(char *buf, uint8_t max_len, freq_t hz)
{
    sniprintf(buf, max_len, "%lu.%05lu", (unsigned long)(hz / 1000000),
              (unsigned long)(hz % 1000000 / 10));
}

uint8_t _ui_memFormRows(const channel_t *ch, uint8_t *out)
{
    uint8_t n = 0;
    uint8_t mode = ch->mode;
    bool tx = (mode == OPMODE_FM) || (mode == OPMODE_DMR)
           || (mode == OPMODE_NXDN) || (mode == OPMODE_M17);

    out[n++] = MF_NAME;
    out[n++] = MF_MODE;
    out[n++] = MF_RX;
    if (tx)
        out[n++] = MF_TX;
    if (mode == OPMODE_FM)
        out[n++] = MF_WIDTH;
    if (tx)
        out[n++] = MF_POWER;
    if (mode == OPMODE_FM) {
        out[n++] = MF_RX_TONE;
        out[n++] = MF_TX_TONE;
    }
    if ((mode == OPMODE_DMR) || (mode == OPMODE_NXDN)) {
        out[n++] = MF_RX_CODE;
        out[n++] = MF_TX_CODE;
        out[n++] = MF_TX_TG;
    }
    if (mode == OPMODE_M17)
        out[n++] = MF_RX_CODE;
    if (tx)
        out[n++] = MF_RX_ONLY;
    out[n++] = MF_SAVE;
    return n;
}

/** A slot of the list: "#5 Home" (#, not M: that is M17's letter) */
static int _ui_getMemorySlotName(char *buf, uint8_t max_len, uint8_t index)
{
    if (index >= MEMCH_SLOTS)
        return -1;
    channel_t ch;
    if (memch_read(index, &ch))
        sniprintf(buf, max_len, "#%u %s", index + 1, ch.name);
    else
        sniprintf(buf, max_len, "#%u empty", index + 1);
    return 0;
}

/** Its frequency on the right, after the mode's letter if not FM */
static int _ui_getMemorySlotFreq(char *buf, uint8_t max_len, uint8_t index)
{
    if (index >= MEMCH_SLOTS)
        return -1;
    channel_t ch;
    buf[0] = '\0';
    if (memch_read(index, &ch)) {
        char tag[3] = { 0 };
        if (ch.mode != OPMODE_FM) {
            tag[0] = _ui_memModeName(ch.mode)[0];
            tag[1] = ' ';
        }
        sniprintf(buf, max_len, "%s%lu.%03lu", tag,
                  (unsigned long)(ch.rx_frequency / 1000000),
                  (unsigned long)(ch.rx_frequency % 1000000 / 1000));
    }
    return 0;
}

/** The actions of the slot selected: New and Save for an empty one */
static int _ui_getMemoryActionName(char *buf, uint8_t max_len, uint8_t index)
{
    bool used = memch_used(memUi->mem_slot);
    if (index >= (used ? settings_memory_num : 2))
        return -1;
    if (!used) {
        sniprintf(buf, max_len, "%s",
                  (index == 0) ? "New channel" : "Save current here");
        return 0;
    }
    if (index == MEM_SAVE)
        sniprintf(buf, max_len, "Replace with current");
    else if (index == MEM_DELETE && memUi->mem_delete_armed)
        sniprintf(buf, max_len, "Green again: delete");
    else
        sniprintf(buf, max_len, "%s", settings_memory_items[index]);
    return 0;
}

/** A row of the form: its name on the left */
static int _ui_getMemFormName(char *buf, uint8_t max_len, uint8_t index)
{
    uint8_t rows[MF_NUM];
    uint8_t n = _ui_memFormRows(&memUi->mem_ch, rows);
    if (index >= n)
        return -1;
    uint8_t mode = memUi->mem_ch.mode;
    const char *name = "";
    switch (rows[index]) {
        case MF_NAME:
            name = "Name";
            break;
        case MF_MODE:
            name = "Mode";
            break;
        case MF_RX:
            name = "RX";
            break;
        case MF_TX:
            name = "TX";
            break;
        case MF_WIDTH:
            name = "Width";
            break;
        case MF_POWER:
            name = "Power";
            break;
        case MF_RX_TONE:
            name = "RX tone";
            break;
        case MF_TX_TONE:
            name = "TX tone";
            break;
        case MF_RX_CODE:
            name = (mode == OPMODE_DMR)  ? "Colour code"
                 : (mode == OPMODE_NXDN) ? "RAN"
                                         : "CAN";
            break;
        case MF_TX_CODE:
            name = (mode == OPMODE_DMR) ? "TX colour code" : "TX RAN";
            break;
        case MF_TX_TG:
            name = "TX talkgroup";
            break;
        case MF_RX_ONLY:
            name = "RX only";
            break;
        case MF_SAVE:
            sniprintf(buf, max_len, "Save to #%u", memUi->mem_slot + 1);
            return 0;
    }
    sniprintf(buf, max_len, "%s", name);
    return 0;
}

/** A row of the form: its value on the right; a number being typed */
static int _ui_getMemFormValue(char *buf, uint8_t max_len, uint8_t index)
{
    uint8_t rows[MF_NUM];
    uint8_t n = _ui_memFormRows(&memUi->mem_ch, rows);
    if (index >= n)
        return -1;
    const channel_t *ch = &memUi->mem_ch;
    const struct memchCodes *c = &memUi->mem_codes;
    uint8_t row = rows[index];
    buf[0] = '\0';

    if ((memUi->mem_typing != 0) && (memUi->mem_typing == row)) {
        const char *d = memUi->mem_digits;
        if (row == MF_TX_TG) {
            sniprintf(buf, max_len, "%s_", d);
        } else {
            // Three digits, the point, the rest: 446.006_
            size_t len = strlen(d);
            if (len <= 3)
                sniprintf(buf, max_len, "%s_", d);
            else
                sniprintf(buf, max_len, "%.3s.%s_", d, d + 3);
        }
        return 0;
    }

    switch (row) {
        case MF_NAME:
            sniprintf(buf, max_len, "%s", ch->name[0] ? ch->name : "-");
            break;
        case MF_MODE:
            sniprintf(buf, max_len, "%s", _ui_memModeName(ch->mode));
            break;
        case MF_RX:
            _ui_memFreq(buf, max_len, ch->rx_frequency);
            break;
        case MF_TX:
            _ui_memFreq(buf, max_len, ch->tx_frequency);
            break;
        case MF_WIDTH:
            sniprintf(buf, max_len, "%s",
                      ch->am ? "AM" : (ch->bandwidth == BW_25) ? "25 kHz"
                                                               : "12.5 kHz");
            break;
        case MF_POWER:
            sniprintf(buf, max_len, "%lu.%lu W",
                      (unsigned long)(ch->power / 1000),
                      (unsigned long)(ch->power % 1000 / 100));
            break;
        case MF_RX_TONE:
            if (!ch->fm.rxToneEn)
                sniprintf(buf, max_len, "%s", currentLanguage->off);
            else
                _ui_toneName(buf, max_len, ch->fm.rxTone, ch->rxDcs,
                             ch->rxDcsInv);
            break;
        case MF_TX_TONE:
            if (!ch->fm.txToneEn)
                sniprintf(buf, max_len, "%s", currentLanguage->off);
            else
                _ui_toneName(buf, max_len, ch->fm.txTone, ch->txDcs,
                             ch->txDcsInv);
            break;
        case MF_RX_CODE:
            if (c->rx == 0)
                sniprintf(buf, max_len, "%s",
                          (ch->mode == OPMODE_M17) ? "Keep" : "Any");
            else
                sniprintf(buf, max_len, "%u", c->rx - 1);
            break;
        case MF_TX_CODE:
            if (c->tx == 0)
                sniprintf(buf, max_len, "Default");
            else
                sniprintf(buf, max_len, "%u", c->tx - 1);
            break;
        case MF_TX_TG:
            if (c->txTg == 0)
                sniprintf(buf, max_len, "Default");
            else
                sniprintf(buf, max_len, "%lu", (unsigned long)c->txTg);
            break;
        case MF_RX_ONLY:
            sniprintf(buf, max_len, "%s", ch->rx_only ? "Yes" : "No");
            break;
        default:
            break;
    }
    return 0;
}


void _ui_drawSettingsMemory(ui_state_t *ui_state)
{
    gfx_clearScreen();
    memUi = ui_state;

    if (ui_state->mem_naming) {
        // The name being typed, in a box, as the M17 callsign
        gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
                  color_white, "Name of #%u", ui_state->mem_slot + 1);
        uint16_t rect_width = CONFIG_SCREEN_WIDTH - (layout.horizontal_pad * 2);
        uint16_t rect_height = (CONFIG_SCREEN_HEIGHT
                                - (layout.top_h + layout.bottom_h)) / 2;
        point_t rect_origin = { (CONFIG_SCREEN_WIDTH - rect_width) / 2,
                                (CONFIG_SCREEN_HEIGHT - rect_height) / 2 };
        gfx_drawRect(rect_origin, rect_width, rect_height, color_white, false);
        gfx_printLine(1, 1, layout.top_h, CONFIG_SCREEN_HEIGHT - layout.bottom_h,
                      layout.horizontal_pad, layout.menu_font,
                      TEXT_ALIGN_CENTER, color_white, ui_state->new_name);
        _ui_drawTypingCursor(ui_state, layout.menu_font, ui_state->new_name);
        /* How to type: any arrow is the backspace */
        static const color_t hintGrey = { 150, 150, 150, 255 };
        point_t hint = { layout.horizontal_pad,
                         (uint16_t)(rect_origin.y + rect_height + 16) };
        gfx_print(hint, FONT_SIZE_6PT, TEXT_ALIGN_CENTER, hintGrey,
                  "Arrows: delete");
        hint.y += 14;
        gfx_print(hint, FONT_SIZE_6PT, TEXT_ALIGN_CENTER, hintGrey,
                  "OK: save  Back: cancel");
        return;
    }

    if (ui_state->mem_form) {
        // The slot's form; a problem with the number typed in the title
        if (ui_state->mem_status != NULL)
            gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
                      yellow_fab413, "%s", ui_state->mem_status);
        else if (ui_state->mem_typing != 0)
            gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
                      yellow_fab413, "Type, green keeps");
        else
            gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
                      color_white, "%s #%u",
                      memch_used(ui_state->mem_slot) ? "Edit" : "New",
                      ui_state->mem_slot + 1);
        _ui_drawMenuListValue(ui_state, ui_state->mem_row, _ui_getMemFormName,
                              _ui_getMemFormValue);
        return;
    }

    if (ui_state->mem_actions) {
        // What to do with the slot: its name on top
        channel_t ch;
        if (memch_read(ui_state->mem_slot, &ch))
            gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
                      color_white, "#%u %.10s", ui_state->mem_slot + 1,
                      ch.name);
        else
            gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
                      color_white, "#%u (empty)", ui_state->mem_slot + 1);
        _ui_drawMenuList(ui_state->mem_action, _ui_getMemoryActionName);
        return;
    }

    // The slots; the last action's result in the title for a moment
    if (ui_state->mem_status != NULL)
        gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
                  yellow_fab413, "%s", ui_state->mem_status);
    else
        gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
                  color_white, "Channel edit");
    _ui_drawMenuListValue(ui_state, ui_state->mem_slot, _ui_getMemorySlotName,
                          _ui_getMemorySlotFreq);
}
#endif

int _ui_getAccessibilityEntryName(char *buf, uint8_t max_len, uint8_t index)
{
    if(index >= settings_accessibility_num) return -1;
    sniprintf(buf, max_len, "%s", settings_accessibility_items[index]);
    return 0;
}

int _ui_getAccessibilityValueName(char *buf, uint8_t max_len, uint8_t index)
{
    if(index >= settings_accessibility_num) return -1;
    uint8_t value = 0;
    switch(index)
    {
        case A_LEVEL:
        {
            value = last_state.settings.vpLevel;
            switch (value)
            {
                case vpNone:
                    sniprintf(buf, max_len, "%s", currentLanguage->off);
                    break;
                case vpBeep:
                    sniprintf(buf, max_len, "%s", currentLanguage->beep);
                    break;
                default:
                                    sniprintf(buf, max_len, "%d", (value-vpBeep));
                    break;
            }
            break;
        }
        case A_PHONETIC:
            sniprintf(buf, max_len, "%s", last_state.settings.vpPhoneticSpell ? currentLanguage->on : currentLanguage->off);
            break;
        case A_MACRO_LATCH:
            sniprintf(buf, max_len, "%s", last_state.settings.macroMenuLatch ? currentLanguage->on : currentLanguage->off);
            break;
    }
    return 0;
}

#ifdef CONFIG_TETRA
int _ui_getTetraEntryName(char *buf, uint8_t max_len, uint8_t index)
{
    if(index >= settings_tetra_num) return -1;
    sniprintf(buf, max_len, "%s", settings_tetra_items[index]);
    return 0;
}

int _ui_getTetraValueName(char *buf, uint8_t max_len, uint8_t index)
{
    bool on;

    if(index >= settings_tetra_num) return -1;
    switch(index)
    {
        case T_FOLLOW:
            on = !last_state.settings.tetraFollowOff;
            break;
        case T_JOIN:
            on = !last_state.settings.tetraJoinOff;
            break;
        case T_ROAM:
            on = !last_state.settings.tetraRoamOff;
            break;
        case T_ALARM_BEEP:
            on = !last_state.settings.tetraAlarmOff;
            break;
        case T_LAST_CALL:
            on = !last_state.settings.tetraLastCallOff;
            break;
#ifdef CONFIG_TETRA_CALLREC
        case T_SAVE_CALLS: {
            static const char *modes[CALLREC_MODES] = { NULL, "All", "Marked",
                                                        "Filter" };
            uint8_t m = last_state.settings.tetraSaveCalls;
            if (m == 0 || m >= CALLREC_MODES)
                sniprintf(buf, max_len, "%s", currentLanguage->off);
            else
                sniprintf(buf, max_len, "%s", modes[m]);
            return 0;
        }
#endif
#ifdef CONFIG_TETRA_AFC
        case T_AFC:
            on = !last_state.settings.tetraAfcOff;
            break;
#endif
        case T_SHOW_FREQ:
            sniprintf(buf, max_len, "%s",
                      last_state.settings.tetraFreqAlways ? "Always"
                                                          : "In VFO");
            return 0;
        default:
            on = !last_state.settings.tetraFilterReset;
            break;
    }
    sniprintf(buf, max_len, "%s", on ? currentLanguage->on : currentLanguage->off);
    return 0;
}
#endif

#ifdef CONFIG_DMR_RX
int _ui_getDmrEntryName(char *buf, uint8_t max_len, uint8_t index)
{
    if(index >= settings_dmr_num) return -1;
    sniprintf(buf, max_len, "%s", settings_dmr_items[index]);
    return 0;
}

int _ui_getDmrValueName(char *buf, uint8_t max_len, uint8_t index)
{
    if(index >= settings_dmr_num) return -1;
    switch(index)
    {
        case DMR_TIMESLOT:
            if(last_state.settings.dmrSlotFilter == 0)
                sniprintf(buf, max_len, "Both");
            else
                sniprintf(buf, max_len, "TS%u",
                          last_state.settings.dmrSlotFilter);
            break;
        case DMR_COLOUR_CODE:
            if(last_state.settings.dmrColourCode == 0)
                sniprintf(buf, max_len, "Any");
            else
                sniprintf(buf, max_len, "%u",
                          last_state.settings.dmrColourCode - 1);
            break;
#ifdef CONFIG_TETRA_CALLREC
        case DMR_SAVE_CALLS:
            sniprintf(buf, max_len, "%s",
                      (last_state.settings.saveModes & (1u << OPMODE_DMR)) ?
                          currentLanguage->on : currentLanguage->off);
            break;
#endif
#ifdef CONFIG_DMR_TX
        case DMR_TX_CC:
            sniprintf(buf, max_len, "%u",
                      dmrTx_colourCode(last_state.settings.dmrTxCc));
            break;
        case DMR_TX_TG:
            sniprintf(buf, max_len, "%lu", (unsigned long)
                      dmrTx_talkgroup(last_state.settings.dmrTxTg));
            break;
        case DMR_TX_ID:
            sniprintf(buf, max_len, "%lu", (unsigned long)
                      dmrTx_radioId(last_state.settings.dmrTxId));
            break;
        case DMR_POWER: {
            uint32_t p = last_state.channel.power;
            if (p % 1000 == 0)
                sniprintf(buf, max_len, "%lu W", (unsigned long)(p / 1000));
            else
                sniprintf(buf, max_len, "%lu.%lu W", (unsigned long)(p / 1000),
                          (unsigned long)(p % 1000 / 100));
            break;
        }
#endif
    }
    return 0;
}
#endif

int _ui_getBackupRestoreEntryName(char *buf, uint8_t max_len, uint8_t index)
{
    if(index >= backup_restore_num) return -1;
    sniprintf(buf, max_len, "%s", backup_restore_items[index]);
    return 0;
}

int _ui_getInfoEntryName(char *buf, uint8_t max_len, uint8_t index)
{
    if(index >= info_num) return -1;
    sniprintf(buf, max_len, "%s", info_items[index]);
    return 0;
}

int _ui_getInfoValueName(char *buf, uint8_t max_len, uint8_t index)
{
    const hwInfo_t* hwinfo = platform_getHwInfo();
    if(index >= info_num) return -1;
    switch(index)
    {
        case 0: // Git Version, without the "super62-" and "v" of the tags
        {
            const char *v = GIT_VERSION;
            if(strncmp(v, "super62-", 8) == 0)
                v += 8;
            if(v[0] == 'v' && v[1] >= '0' && v[1] <= '9')
                v++;
            sniprintf(buf, max_len, "%s", v);
            /* Beside "Version": too long, its parts after the last dash go
             * (the commits since, the build) */
            uint16_t room = CONFIG_SCREEN_WIDTH - 2 * layout.horizontal_pad
                          - gfx_getTextWidth(layout.menu_font, "Version") - 8;
            char *dash;
            while(gfx_getTextWidth(layout.menu_font, buf) > room
                  && (dash = strrchr(buf, '-')) != NULL)
                *dash = '\0';
        }
            break;
        case 1: // Battery voltage
        {
            // Compute integer part and mantissa of voltage value, adding 50mV
            // to mantissa for rounding to nearest integer
            uint16_t volt  = (last_state.v_bat + 50) / 1000;
            uint16_t mvolt = ((last_state.v_bat - volt * 1000) + 50) / 100;
            sniprintf(buf, max_len, "%d.%dV", volt, mvolt);
        }
            break;
        case 2: // Battery charge
            sniprintf(buf, max_len, "%d%%", last_state.charge);
            break;
        case 3: // RSSI
            sniprintf(buf, max_len, "%"PRIi32"dBm", last_state.rssi);
            break;
        case 4: // Heap usage
            sniprintf(buf, max_len, "%dB", getHeapSize() - getCurrentFreeHeap());
            break;
        case 5: // Band
            sniprintf(buf, max_len, "%s %s", hwinfo->vhf_band ? currentLanguage->VHF : "", hwinfo->uhf_band ? currentLanguage->UHF : "");
            break;
        case 6: // VHF
            sniprintf(buf, max_len, "%d - %d", hwinfo->vhf_minFreq, hwinfo->vhf_maxFreq);
            break;
        case 7: // UHF
            sniprintf(buf, max_len, "%d - %d", hwinfo->uhf_minFreq, hwinfo->uhf_maxFreq);
            break;
        case 8: // LCD Type
            sniprintf(buf, max_len, "%d", hwinfo->hw_version);
            break;
        #ifdef PLATFORM_TTWRPLUS
        case 9: // Radio model
            strncpy(buf, sa8x8_getModel(), max_len);
            break;
        case 10: // Radio firmware version
        {
            // Get FW version string, skip the first nine chars ("sa8x8-fw/")
            uint8_t major, minor, patch, release;
            const char *fwVer = sa8x8_getFwVersion();

            sscanf(fwVer, "sa8x8-fw/v%hhu.%hhu.%hhu.r%hhu", &major, &minor, &patch, &release);
            sniprintf(buf, max_len,"v%hhu.%hhu.%hhu.r%hhu", major, minor, patch, release);
        }
            break;
        #endif
    }
    return 0;
}

int _ui_getBankName(char *buf, uint8_t max_len, uint8_t index)
{
    int result = 0;
    // First bank "All channels" is not read from flash
    if(index == 0)
    {
#ifdef CONFIG_CHLIST
        strncpy(buf, "No zone", max_len);
#else
        strncpy(buf, currentLanguage->allChannels, max_len);
#endif
    }
    else
    {
        bankHdr_t bank;
        result = cps_readBankHeader(&bank, index - 1);
        if(result != -1)
            sniprintf(buf, max_len, "%s", bank.name);
    }
    return result;
}

int _ui_getChannelName(char *buf, uint8_t max_len, uint8_t index)
{
    channel_t channel;
    int result = cps_readChannel(&channel, index);
    if(result != -1)
        sniprintf(buf, max_len, "%s", channel.name);
    return result;
}

/*
 * Menu > Channels, by mode: first the modes that have channels, then the
 * channels of the one picked. Analog is FM.
 */
static const uint8_t channelModes[] = { OPMODE_FM, OPMODE_DMR, OPMODE_M17,
                                        OPMODE_TETRA,
#ifdef CONFIG_NXDN_RX
                                        OPMODE_NXDN,
#endif
#ifdef CONFIG_P25_RX
                                        OPMODE_P25,
#endif
                                      };
static const char *channelModeNames[] = { "Analog", "DMR", "M17", "TETRA",
#ifdef CONFIG_NXDN_RX
                                          "NXDN",
#endif
#ifdef CONFIG_P25_RX
                                          "P25",
#endif
                                        };
#define CHANNEL_MODES (sizeof(channelModes) / sizeof(channelModes[0]))
/* Channels looked at, at most: the list, then the saved FM channels */
#define CHANNELS_MAX 4096

/** @return the number of channels of a mode */
static int _ui_channelCountOfMode(uint8_t mode)
{
    channel_t ch;
    int count = 0;
    for (int i = 0; i < CHANNELS_MAX && cps_readChannel(&ch, i) != -1; i++)
        if (ch.mode == mode)
            count++;
    return count;
}

int _ui_channelOfMode(uint8_t mode, uint8_t n)
{
    channel_t ch;
    unsigned seen = 0;
    for (int i = 0; i < CHANNELS_MAX && cps_readChannel(&ch, i) != -1; i++) {
        if (ch.mode != mode)
            continue;
        if (seen++ == n)
            return i;
    }
    return -1;
}

int _ui_channelModeAt(uint8_t n)
{
    unsigned seen = 0;
    for (size_t m = 0; m < CHANNEL_MODES; m++) {
        if (_ui_channelCountOfMode(channelModes[m]) == 0)
            continue;
        if (seen++ == n)
            return channelModes[m];
    }
    return -1;
}

int _ui_channelModeIndex(uint8_t mode)
{
    for (uint8_t n = 0; n < CHANNEL_MODES; n++)
        if (_ui_channelModeAt(n) == (int)mode)
            return n;
    return 0;
}

static const char *_ui_channelModeName(uint8_t mode)
{
    for (size_t m = 0; m < CHANNEL_MODES; m++)
        if (channelModes[m] == mode)
            return channelModeNames[m];
    return "";
}

static int _ui_getChannelModeEntry(char *buf, uint8_t max_len, uint8_t index)
{
    int mode = _ui_channelModeAt(index);
    if (mode < 0)
        return -1;
    sniprintf(buf, max_len, "%s (%d)", _ui_channelModeName((uint8_t)mode),
              _ui_channelCountOfMode((uint8_t)mode));
    return 0;
}

/* The mode whose channels are listed, for the entry function below */
static uint8_t listedMode;

static int _ui_getChannelOfModeName(char *buf, uint8_t max_len, uint8_t index)
{
    int i = _ui_channelOfMode(listedMode, index);
    if (i < 0)
        return -1;
    /* With the number memory mode shows for it: its place in the mode */
    channel_t ch;
    if (cps_readChannel(&ch, i) == -1)
        return -1;
    sniprintf(buf, max_len, "%u  %s", (unsigned)index + 1, ch.name);
    return 0;
}

#if defined(CONFIG_CHLIST) && defined(CONFIG_DMR_RX)
/**
 * A contact of the channel list for a mode, the talkgroups transmit can
 * call: in P mode the P25 talkgroups (P25_TG), in N mode the NXDN names
 * (NXDN_ID), else the DMR contacts.
 *
 * @param mode: the mode in use.
 * @param index: 0 onwards, among that mode's.
 * @param tg: destination, the talkgroup or ID.
 * @param name: destination, its name.
 * @return false past the last one.
 */
bool _ui_contactAt(uint8_t mode, uint8_t index, uint32_t *tg,
                   const char **name)
{
    uint32_t want = (mode == OPMODE_P25)  ? CHLIST_P25_NAME :
                    (mode == OPMODE_NXDN) ? CHLIST_NXDN_NAME :
                                            0;
    uint32_t id;
    uint8_t n = 0;

    /* Talkgroups only mean something in D, N and P */
    if ((mode != OPMODE_DMR) && (mode != OPMODE_NXDN) && (mode != OPMODE_P25))
        return false;

    /* All the list's names: DMR_ID, and NXDN_ID / P25_TG by their type bits
     * (chlist_dmrContact() gives only the DMR ones) */
    for (size_t i = 0; chlist_nameAt(i, &id, name); i++) {
        if ((id & (CHLIST_P25_NAME | CHLIST_NXDN_NAME)) != want)
            continue;
        if (n++ == index) {
            *tg = (want == 0) ? (id & 0xFFFFFFu) : (id & 0xFFFFu);
            return true;
        }
    }
    return false;
}

/** @return the talkgroup transmit calls in a mode now */
static uint32_t _ui_txTalkgroup(uint8_t mode)
{
    switch (mode) {
#ifdef CONFIG_DMR_TX
        case OPMODE_DMR:
            return dmrTx_talkgroup(last_state.settings.dmrTxTg);
#endif
#ifdef CONFIG_NXDN_TX
        case OPMODE_NXDN:
            return nxdnTx_talkgroup(last_state.settings.nxdnTxTg);
#endif
#ifdef CONFIG_P25_TX
        case OPMODE_P25:
            return p25Tx_talkgroup(last_state.settings.p25TxTg);
#endif
        default:
            return 0;
    }
}
#endif

int _ui_getContactName(char *buf, uint8_t max_len, uint8_t index)
{
#if defined(CONFIG_CHLIST) && defined(CONFIG_DMR_RX)
    /* The channel list's talkgroups of the mode in use: name and number,
     * marked if transmit calls it */
    uint8_t mode = last_state.channel.mode;
    uint32_t tg;
    const char *name;
    if (!_ui_contactAt(mode, index, &tg, &name))
        return -1;
    sniprintf(buf, max_len, "%s%s  %lu", (tg == _ui_txTalkgroup(mode)) ?
              "> " : "", name, (unsigned long)tg);
    return 0;
#else
    contact_t contact;
    int result = cps_readContact(&contact, index);
    if(result != -1)
        sniprintf(buf, max_len, "%s", contact.name);
    return result;
#endif
}

void _ui_drawMenuTop(ui_state_t* ui_state)
{
    gfx_clearScreen();
    // Print "Menu" on top bar
    gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
              color_white, currentLanguage->menu);
    // Print menu entries
    _ui_drawMenuList(ui_state->menu_selected, _ui_getMenuTopEntryName);
}

void _ui_drawMenuBank(ui_state_t* ui_state)
{
    gfx_clearScreen();
    // Print "Bank" on top bar
    gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
              color_white, currentLanguage->banks);
    // Print bank entries
    _ui_drawMenuList(ui_state->menu_selected, _ui_getBankName);
}

void _ui_drawMenuChannel(ui_state_t* ui_state)
{
    gfx_clearScreen();
    if (ui_state->channel_mode == 0) {
        // The modes that have channels
        gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
                  color_white, currentLanguage->channels);
        _ui_drawMenuList(ui_state->menu_selected, _ui_getChannelModeEntry);
        return;
    }
    // The channels of the mode picked
    listedMode = ui_state->channel_mode - 1;
    gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
              color_white, "%s %s", _ui_channelModeName(listedMode),
              currentLanguage->channels);
    _ui_drawMenuList(ui_state->menu_selected, _ui_getChannelOfModeName);
}

#ifdef UI_CALL_HISTORY
/* In ui_modes.c */
extern int _ui_historyCount(uint8_t mode);

/* Menu > Saved calls: each mode's calls; TETRA's are the calls list */
/* As historyModes in ui.c, in the order of the modes */
const uint8_t callsMenuModes[] = { OPMODE_FM, OPMODE_M17,
#ifdef CONFIG_TETRA
                                   OPMODE_TETRA,
#endif
                                   OPMODE_DMR,
#ifdef CONFIG_NXDN_RX
                                   OPMODE_NXDN,
#endif
#ifdef CONFIG_P25_RX
                                   OPMODE_P25,
#endif
                                 };
static const char *callsMenuNames[] = { "FM", "M17",
#ifdef CONFIG_TETRA
                                        "TETRA",
#endif
                                        "DMR",
#ifdef CONFIG_NXDN_RX
                                        "NXDN",
#endif
#ifdef CONFIG_P25_RX
                                        "P25",
#endif
                                      };
#define CALLS_MENU_MODES (sizeof(callsMenuModes) / sizeof(callsMenuModes[0]))

int _ui_getCallsMenuEntry(char *buf, uint8_t max_len, uint8_t index)
{
    if (index < CALLS_MENU_MODES) {
        sniprintf(buf, max_len, "%s calls (%d)", callsMenuNames[index],
                  _ui_historyCount(callsMenuModes[index]));
        return 0;
    }
    return -1;
}

void _ui_drawCallsMenu(ui_state_t *ui_state)
{
    gfx_clearScreen();
    gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
              color_white, "Saved calls");
    _ui_drawMenuList(ui_state->menu_selected, _ui_getCallsMenuEntry);
}
#endif

void _ui_drawMenuContacts(ui_state_t* ui_state)
{
    gfx_clearScreen();
    // Print "Contacts" on top bar
    gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
              color_white, currentLanguage->contacts);
    char first[2];
    if (_ui_getContactName(first, sizeof(first), 0) < 0) {
        /* Nothing to list: say why, not a blank screen */
#if defined(CONFIG_CHLIST) && defined(CONFIG_DMR_RX)
        uint8_t mode = last_state.channel.mode;
        bool tgMode = (mode == OPMODE_DMR) || (mode == OPMODE_NXDN) ||
                      (mode == OPMODE_P25);
#else
        bool tgMode = true;
#endif
        point_t p1 = {0, (int16_t)(CONFIG_SCREEN_HEIGHT * 2 / 5)};
        point_t p2 = {0, (int16_t)(CONFIG_SCREEN_HEIGHT * 3 / 5)};
        gfx_print(p1, layout.menu_font, TEXT_ALIGN_CENTER, color_white,
                  "No talkgroups");
        gfx_print(p2, FONT_SIZE_6PT, TEXT_ALIGN_CENTER, color_grey,
                  tgMode ? "None in the channel list for this mode"
                         : "Contacts list D, N and P talkgroups");
        return;
    }
    // Print contact entries
    _ui_drawMenuList(ui_state->menu_selected, _ui_getContactName);
}

#ifdef CONFIG_GPS
void _ui_drawMenuGPS()
{
    char *fix_buf, *type_buf;
    gfx_clearScreen();
    // Print "GPS" on top bar
    gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
              color_white, currentLanguage->gps);
    point_t fix_pos = {layout.line2_pos.x, CONFIG_SCREEN_HEIGHT * 2 / 5};
    // Print GPS status, if no fix, hide details
    if(!last_state.gpsDetected)
        gfx_print(fix_pos, layout.line3_large_font, TEXT_ALIGN_CENTER,
                  color_white, currentLanguage->noGps);
    else if(!last_state.settings.gps_enabled)
        gfx_print(fix_pos, layout.line3_large_font, TEXT_ALIGN_CENTER,
                  color_white, currentLanguage->gpsOff);
    else if (last_state.gps_data.fix_quality == FIX_QUALITY_NO_FIX)
        gfx_print(fix_pos, layout.line3_large_font, TEXT_ALIGN_CENTER,
                  color_white, currentLanguage->noFix);
    else if (last_state.gps_data.fix_quality == FIX_QUALITY_ESTIMATED)
        gfx_print(fix_pos, layout.line3_large_font, TEXT_ALIGN_CENTER,
                  color_white, currentLanguage->fixLost);
    else
    {
        switch(last_state.gps_data.fix_quality)
        {
            case FIX_QUALITY_GPS:
                fix_buf = "GPS";
                break;
            case FIX_QUALITY_DGPS:
                fix_buf = "DGPS";
                break;
            case FIX_QUALITY_PPS:
                fix_buf = "PPS";
                break;
            case FIX_QUALITY_RTK:
            case FIX_QUALITY_RTK_FLOAT:
                fix_buf = "RTK";
                break;
            default:
                fix_buf = (char*)currentLanguage->error;
                break;
        }

        switch(last_state.gps_data.fix_type)
        {
            case FIX_TYPE_NOT_AVAIL:
                type_buf = "";
                break;
            case FIX_TYPE_2D:
                type_buf = "2D";
                break;
            case FIX_TYPE_3D:
                type_buf = "3D";
                break;
            default:
                type_buf = (char*)currentLanguage->error;
                break;
        }
        gfx_print(layout.line1_pos, layout.top_font, TEXT_ALIGN_LEFT,
                  color_white, fix_buf);

        // Convert from signed longitude, to unsigned + direction
        int32_t latitude     = abs(last_state.gps_data.latitude);
        uint8_t latitude_int = latitude / 1000000;
        int32_t latitude_dec = latitude % 1000000;
        char *direction_lat  = (last_state.gps_data.latitude < 0) ? "S     " : "N     ";

        gfx_print(layout.line1_pos, layout.top_font, TEXT_ALIGN_CENTER,
                  color_white, direction_lat);
        gfx_print(layout.line1_pos, layout.top_font, TEXT_ALIGN_RIGHT,
                  color_white, "%d.%.6d", latitude_int, latitude_dec);
        gfx_print(layout.line2_pos, layout.top_font, TEXT_ALIGN_LEFT,
                  color_white, type_buf);

        // Convert from signed longitude, to unsigned + direction
        int32_t longitude     = abs(last_state.gps_data.longitude);
        uint8_t longitude_int = longitude / 1000000;
        int32_t longitude_dec = longitude % 1000000;
        char *direction_lon   = (last_state.gps_data.longitude < 0) ? "W     " : "E     ";

        gfx_print(layout.line2_pos, layout.top_font, TEXT_ALIGN_CENTER,
                  color_white, direction_lon);
        gfx_print(layout.line2_pos, layout.top_font, TEXT_ALIGN_RIGHT,
                  color_white, "%d.%.6d", longitude_int, longitude_dec);
        gfx_print(layout.bottom_pos, layout.bottom_font, TEXT_ALIGN_CENTER,
                  color_white, "S %dkm/h  A %dm",
                  last_state.gps_data.speed,
                  last_state.gps_data.altitude);
    }
    // Draw compass
    point_t compass_pos = {layout.horizontal_pad * 2, CONFIG_SCREEN_HEIGHT / 2};
    gfx_drawGPScompass(compass_pos,
                       CONFIG_SCREEN_WIDTH / 9 + 2,
                       last_state.gps_data.tmg_true,
                       last_state.gps_data.fix_quality != 0 &&
                       last_state.gps_data.fix_quality != 6);
    // Draw satellites bar graph
    point_t bar_pos = {layout.line3_large_pos.x + CONFIG_SCREEN_WIDTH * 1 / 3, CONFIG_SCREEN_HEIGHT / 2};
    gfx_drawGPSgraph(bar_pos,
                     (CONFIG_SCREEN_WIDTH * 2 / 3) - layout.horizontal_pad,
                     CONFIG_SCREEN_HEIGHT / 3,
                     last_state.gps_data.satellites,
                     last_state.gps_data.active_sats);
}
#endif

void _ui_drawMenuSettings(ui_state_t* ui_state)
{
    gfx_clearScreen();
    // Print "Settings" on top bar
    gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
              color_white, currentLanguage->settings);
    // Print menu entries
    _ui_drawMenuList(ui_state->menu_selected, _ui_getSettingsEntryName);
}

void _ui_drawMenuBackupRestore(ui_state_t* ui_state)
{
    gfx_clearScreen();
    // Print "Backup & Restore" on top bar
    gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
              color_white, currentLanguage->backupAndRestore);
    // Print menu entries
    _ui_drawMenuList(ui_state->menu_selected, _ui_getBackupRestoreEntryName);
}

void _ui_drawMenuBackup(ui_state_t* ui_state)
{
    (void) ui_state;

    gfx_clearScreen();
    // Print "Flash Backup" on top bar
    gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
              color_white, currentLanguage->flashBackup);
    // Print backup message
    point_t line = layout.line2_pos;
    gfx_print(line, FONT_SIZE_8PT, TEXT_ALIGN_CENTER,
              color_white, currentLanguage->connectToRTXTool);
    line.y += 18;
    gfx_print(line, FONT_SIZE_8PT, TEXT_ALIGN_CENTER,
              color_white, currentLanguage->toBackupFlashAnd);
    line.y += 18;
    gfx_print(line, FONT_SIZE_8PT, TEXT_ALIGN_CENTER,
              color_white, currentLanguage->pressPTTToStart);

   if (!platform_getPttStatus())
        return;

    state.devStatus     = DATATRANSFER;
    state.backup_eflash = true;
}

void _ui_drawMenuRestore(ui_state_t* ui_state)
{
    (void) ui_state;

    gfx_clearScreen();
    // Print "Flash Restore" on top bar
    gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
              color_white, currentLanguage->flashRestore);
    // Print backup message
    point_t line = layout.line2_pos;
    gfx_print(line, FONT_SIZE_8PT, TEXT_ALIGN_CENTER,
              color_white, currentLanguage->connectToRTXTool);
    line.y += 18;
    gfx_print(line, FONT_SIZE_8PT, TEXT_ALIGN_CENTER,
              color_white, currentLanguage->toRestoreFlashAnd);
    line.y += 18;
    gfx_print(line, FONT_SIZE_8PT, TEXT_ALIGN_CENTER,
              color_white, currentLanguage->pressPTTToStart);

    if (!platform_getPttStatus())
        return;

    state.devStatus      = DATATRANSFER;
    state.restore_eflash = true;
}

void _ui_drawMenuInfo(ui_state_t* ui_state)
{
    gfx_clearScreen();
    // Print "Info" on top bar
    gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
              color_white, currentLanguage->info);
    // Print menu entries
    _ui_drawMenuListValue(ui_state, ui_state->menu_selected, _ui_getInfoEntryName,
                           _ui_getInfoValueName);
}

void _ui_drawMenuAbout(ui_state_t* ui_state)
{
    gfx_clearScreen();
#if defined(CONFIG_UI_STATUS_BAR) && defined(CONFIG_TETRA)
    {
        /* As the splash: the badge, the name, version, website and author;
         * under a rule, the credits, which up and down scroll */
        static const color_t red = { 240, 64, 56, 255 };
        static const color_t site = { 255, 150, 140, 255 };
        static const color_t grey = { 130, 130, 140, 255 };
        const uint16_t pad = layout.horizontal_pad;
        const uint16_t left = pad;
        uint16_t y = 24;
        uint16_t w1 = gfx_getTextWidth(FONT_SIZE_12PT, "Super");
        gfx_print((point_t){ left, y }, FONT_SIZE_12PT, TEXT_ALIGN_LEFT, red,
                  "Super");
        gfx_print((point_t){ (uint16_t)(left + w1), y }, FONT_SIZE_12PT,
                  TEXT_ALIGN_LEFT, color_white, "62");
#ifdef GIT_VERSION
        {
            const char *gv = GIT_VERSION;
            if (strncmp(gv, "super62-", 8) == 0)
                gv += 8;
            char ver[24];
            snprintf(ver, sizeof(ver), "%s", gv);
            char *dash;
            while (gfx_getTextWidth(FONT_SIZE_6PT, ver)
                       > CONFIG_SCREEN_WIDTH - left - pad
                   && (dash = strrchr(ver, '-')) != NULL)
                *dash = '\0';
            gfx_print((point_t){ left, 38 }, FONT_SIZE_6PT, TEXT_ALIGN_LEFT,
                      grey, "%s", ver);
        }
#endif
        gfx_drawRect((point_t){ pad, 46 }, CONFIG_SCREEN_WIDTH - 2 * pad, 1,
                     color_grey, true);
        uint16_t wn = gfx_getTextWidth(FONT_SIZE_6PT, "Jackson Zhou  ");
        gfx_print((point_t){ pad, 58 }, FONT_SIZE_6PT, TEXT_ALIGN_LEFT,
                  color_white, "Jackson Zhou");
        gfx_print((point_t){ (uint16_t)(pad + wn), 58 }, FONT_SIZE_6PT,
                  TEXT_ALIGN_LEFT, site, "jkzhou.ca");

        /* The credits: the C62's, then OpenRTX's team (authors[] from 5) */
        static const char *const head[] = { "C62 & TETRA", "SP5WWP",
                                            "OpenRTX" };
        const uint8_t first = 6;
        const uint8_t total = 3 + (author_num - first);
        const uint8_t rows = 5;
        uint8_t top = ui_state->menu_selected;
        if (top + rows > total)
            top = total - rows;
        ui_state->menu_selected = top;
        y = 72;
        for (uint8_t r = 0; r < rows; r++) {
            uint8_t i = top + r;
            bool label = (i == 0) || (i == 2);
            const char *t = (i < 3) ? head[i] : authors[first + i - 3];
            gfx_print((point_t){ pad, y }, FONT_SIZE_6PT, TEXT_ALIGN_LEFT,
                      label ? grey : color_white, "%s", t);
            y += 11;
        }
        if (total > rows)
            gfx_print((point_t){ pad, (uint16_t)(y - 11) }, FONT_SIZE_6PT,
                      TEXT_ALIGN_RIGHT, grey, "%s",
                      (top + rows < total) ? "more v" : "^");
        return;
    }
#endif

    point_t logo_pos;
    if(CONFIG_SCREEN_HEIGHT >= 100)
    {
        logo_pos.x = 0;
        logo_pos.y = CONFIG_SCREEN_HEIGHT / 5;
#ifdef CONFIG_SPLASH_LOGO
        // The firmware's own logo, as on the start screen
        gfx_print(logo_pos, FONT_SIZE_12PT, TEXT_ALIGN_CENTER, yellow_fab413,
                  CONFIG_SPLASH_LOGO);
#else
        gfx_print(logo_pos, FONT_SIZE_12PT, TEXT_ALIGN_CENTER, yellow_fab413,
                  "O P N\nR T X");
#endif
    }
    else
    {
        logo_pos.x = layout.horizontal_pad;
        logo_pos.y = layout.line3_large_h;
        gfx_print(logo_pos, layout.line3_large_font, TEXT_ALIGN_CENTER,
                  yellow_fab413, currentLanguage->openRTX);
    }

    point_t pos = {CONFIG_SCREEN_WIDTH / 7, CONFIG_SCREEN_HEIGHT - (layout.menu_h * 3) - 5};
    uint8_t entries_in_screen = (CONFIG_SCREEN_HEIGHT - 1 - pos.y) / layout.menu_h + 1;
    uint8_t max_scroll = author_num - entries_in_screen;

    if(ui_state->menu_selected >= max_scroll)
        ui_state->menu_selected = max_scroll;

    for(uint8_t item = 0; item < entries_in_screen; item++)
    {
        uint8_t elem = ui_state->menu_selected + item;
        gfx_print(pos, layout.menu_font, TEXT_ALIGN_LEFT, color_white, authors[elem]);
        pos.y += layout.menu_h;
    }
}

void _ui_drawSettingsDisplay(ui_state_t* ui_state)
{
    gfx_clearScreen();
    // Print "Display" on top bar
    gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
              color_white, currentLanguage->display);
    // Print display settings entries
    _ui_drawMenuListValue(ui_state, ui_state->menu_selected, _ui_getDisplayEntryName,
                           _ui_getDisplayValueName);
}

#ifdef CONFIG_GPS
void _ui_drawSettingsGPS(ui_state_t* ui_state)
{
    gfx_clearScreen();
    // Print "GPS Settings" on top bar
    gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
              color_white, currentLanguage->gpsSettings);
    // Print display settings entries
    _ui_drawMenuListValue(ui_state, ui_state->menu_selected,
                          _ui_getSettingsGPSEntryName,
                          _ui_getSettingsGPSValueName);
}
#endif

#ifdef CONFIG_RTC
void _ui_drawSettingsTimeDate()
{
    gfx_clearScreen();
    datetime_t local_time = utcToLocalTime(last_state.time,
                                           last_state.settings.utc_timezone);
    // Print "Time&Date" on top bar
    gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
              color_white, currentLanguage->timeAndDate);
    // Print current time and date
    gfx_print(layout.line2_pos, layout.input_font, TEXT_ALIGN_CENTER,
              color_white, "%02d/%02d/%02d",
              local_time.date, local_time.month, local_time.year);
    gfx_print(layout.line3_large_pos, layout.input_font, TEXT_ALIGN_CENTER,
              color_white, "%02d:%02d:%02d",
              local_time.hour, local_time.minute, local_time.second);
}

void _ui_drawSettingsTimeDateSet(ui_state_t* ui_state)
{
    (void) last_state;

    gfx_clearScreen();
    // Print "Time&Date" on top bar
    gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
              color_white, currentLanguage->timeAndDate);
    if(ui_state->input_position <= 0)
    {
        strcpy(ui_state->new_date_buf, "__/__/__");
        strcpy(ui_state->new_time_buf, "__:__:00");
    }
    else
    {
        char input_char = ui_state->input_number + '0';
        // Insert date digit
        if(ui_state->input_position <= 6)
        {
            uint8_t pos = ui_state->input_position -1;
            // Skip "/"
            if(ui_state->input_position > 2) pos += 1;
            if(ui_state->input_position > 4) pos += 1;
            ui_state->new_date_buf[pos] = input_char;
        }
        // Insert time digit
        else
        {
            uint8_t pos = ui_state->input_position -7;
            // Skip ":"
            if(ui_state->input_position > 8) pos += 1;
            ui_state->new_time_buf[pos] = input_char;
        }
    }
    gfx_print(layout.line2_pos, layout.input_font, TEXT_ALIGN_CENTER,
              color_white, ui_state->new_date_buf);
    gfx_print(layout.line3_large_pos, layout.input_font, TEXT_ALIGN_CENTER,
              color_white, ui_state->new_time_buf);
}
#endif

#ifdef CONFIG_M17
void _ui_drawSettingsM17(ui_state_t* ui_state)
{
    gfx_clearScreen();
    // Print "M17 Settings" on top bar
    gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
              color_white, currentLanguage->m17settings);
    if((ui_state->edit_meta_text) && (ui_state->menu_selected == M17_METATEXT))
    {
        const uint8_t BOX_PAD = 2;
        uint16_t rect_width = CONFIG_SCREEN_WIDTH - (layout.horizontal_pad * 2);
        uint16_t rect_height = (CONFIG_SCREEN_HEIGHT - (layout.top_h + layout.bottom_h))/2;
        point_t rect_origin = {(CONFIG_SCREEN_WIDTH - rect_width) / 2,
            (CONFIG_SCREEN_HEIGHT - rect_height) / 2};

        gfx_printLine(1, 4, layout.top_h, CONFIG_SCREEN_HEIGHT - layout.bottom_h,
                    layout.horizontal_pad, layout.menu_font,
                    TEXT_ALIGN_LEFT, color_white, currentLanguage->metaText);
        gfx_drawRect(rect_origin, rect_width, rect_height, color_white, false);

        // Print the M17 meta text being typed inside the box, shifted up so
        // that the character being edited stays visible once the text grows
        // past the bottom of the box. Left alignment is required: the scroll
        // offset is computed from the same wrap decisions gfx_measureText()
        // makes, and those only match the rendered layout for left-aligned
        // text.
        uint8_t font_h    = gfx_getFontHeight(layout.message_font);
        int16_t text_x    = rect_origin.x + BOX_PAD;
        uint16_t max_x    = rect_origin.x + rect_width - BOX_PAD;
        int16_t clip_top  = rect_origin.y + 1;
        int16_t clip_bot  = rect_origin.y + rect_height - 1;
        int16_t scroll    = gfx_scrollOffsetForCursor(layout.message_font,
                                ui_state->new_meta_text,
                                ui_state->input_position, text_x, max_x,
                                clip_bot - clip_top);
        point_t text_start = {text_x, clip_top + font_h - scroll};

        gfx_printBufferClipped(text_start, layout.message_font, TEXT_ALIGN_LEFT,
                               color_white, ui_state->new_meta_text, max_x,
                               clip_top, clip_bot);
        ui_drawTypingCursorBox(ui_state, layout.message_font,
                               ui_state->new_meta_text, text_start, max_x,
                               clip_top, clip_bot);
    }
    else
    {
        _ui_drawMenuListValue(ui_state, ui_state->menu_selected, _ui_getM17EntryName,
                              _ui_getM17ValueName);
    }
}
#endif

void _ui_drawSettingsFM(ui_state_t* ui_state)
{
    gfx_clearScreen();
    // Print "FM Settings" on top bar
    gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER, color_white,
              currentLanguage->fm);
    // Print FM settings entries
    _ui_drawMenuListValue(ui_state, ui_state->menu_selected, _ui_getFMEntryName,
                          _ui_getFMValueName);
}

void _ui_drawSettingsAccessibility(ui_state_t* ui_state)
{
    gfx_clearScreen();
    // Print "Accessibility" on top bar
    gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
              color_white, currentLanguage->accessibility);
    // Print accessibility settings entries
    _ui_drawMenuListValue(ui_state, ui_state->menu_selected, _ui_getAccessibilityEntryName,
                           _ui_getAccessibilityValueName);
}

#ifdef CONFIG_TETRA
void _ui_drawSettingsTetra(ui_state_t* ui_state)
{
    gfx_clearScreen();
    gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
              color_white, "TETRA");
    _ui_drawMenuListValue(ui_state, ui_state->menu_selected,
                          _ui_getTetraEntryName, _ui_getTetraValueName);
}
#endif

#ifdef CONFIG_DMR_RX
void _ui_drawSettingsDmr(ui_state_t* ui_state)
{
    gfx_clearScreen();
    gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
              color_white, "DMR");
    _ui_drawMenuListValue(ui_state, ui_state->menu_selected,
                          _ui_getDmrEntryName, _ui_getDmrValueName);
}
#endif

#ifdef CONFIG_NXDN_RX
extern const char *settings_nxdn_items[];

static int _ui_getNxdnEntryName(char *buf, uint8_t max_len, uint8_t index)
{
    if(index >= settings_nxdn_num) return -1;
    sniprintf(buf, max_len, "%s", settings_nxdn_items[index]);
    return 0;
}

static int _ui_getNxdnValueName(char *buf, uint8_t max_len, uint8_t index)
{
    if(index >= settings_nxdn_num) return -1;
    switch(index)
    {
        case NXDN_RAN:
            if(last_state.settings.nxdnRan == 0)
                sniprintf(buf, max_len, "Any");
            else
                sniprintf(buf, max_len, "%u", last_state.settings.nxdnRan - 1);
            break;
        case NXDN_FOLLOW:
            sniprintf(buf, max_len, "%s", last_state.settings.nxdnNoFollow ?
                          currentLanguage->off : currentLanguage->on);
            break;
        case NXDN_ENCRYPTED:
            sniprintf(buf, max_len, "%s",
                      last_state.settings.nxdnHideEnc ? "Hide" : "Show");
            break;
#ifdef CONFIG_NXDN_TX
        case NXDN_TX_RAN:
            sniprintf(buf, max_len, "%u",
                      nxdnTx_ran(last_state.settings.nxdnTxRan));
            break;
        case NXDN_TX_TG:
            sniprintf(buf, max_len, "%u",
                      nxdnTx_talkgroup(last_state.settings.nxdnTxTg));
            break;
        case NXDN_TX_ID:
            sniprintf(buf, max_len, "%u",
                      nxdnTx_unitId(last_state.settings.nxdnTxId));
            break;
        case NXDN_POWER: {
            uint32_t p = last_state.channel.power;
            if (p % 1000 == 0)
                sniprintf(buf, max_len, "%lu W", (unsigned long)(p / 1000));
            else
                sniprintf(buf, max_len, "%lu.%lu W", (unsigned long)(p / 1000),
                          (unsigned long)(p % 1000 / 100));
            break;
        }
#endif
#ifdef CONFIG_TETRA_CALLREC
        case NXDN_SAVE_CALLS:
            sniprintf(buf, max_len, "%s",
                      (last_state.settings.saveModes & (1u << OPMODE_NXDN)) ?
                          currentLanguage->on : currentLanguage->off);
            break;
#endif
    }
    return 0;
}

void _ui_drawSettingsNxdn(ui_state_t* ui_state)
{
    gfx_clearScreen();
    gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
              color_white, "NXDN");
    _ui_drawMenuListValue(ui_state, ui_state->menu_selected,
                          _ui_getNxdnEntryName, _ui_getNxdnValueName);
}
#endif

#ifdef CONFIG_P25_RX
extern const char *settings_p25_items[];

static int _ui_getP25EntryName(char *buf, uint8_t max_len, uint8_t index)
{
    if(index >= settings_p25_num) return -1;
    sniprintf(buf, max_len, "%s", settings_p25_items[index]);
    return 0;
}

static int _ui_getP25ValueName(char *buf, uint8_t max_len, uint8_t index)
{
    if(index >= settings_p25_num) return -1;
    switch(index)
    {
        case P25_FOLLOW:
            sniprintf(buf, max_len, "%s", last_state.settings.p25NoFollow ?
                          currentLanguage->off : currentLanguage->on);
            break;
        case P25_ENCRYPTED:
            sniprintf(buf, max_len, "%s",
                      last_state.settings.p25HideEnc ? "Hide" : "Show");
            break;
        case P25_LISTED:
            sniprintf(buf, max_len, "%s",
                      last_state.settings.p25Listed ? "Listed" : "All");
            break;
#ifdef CONFIG_P25_TX
        case P25_TX_TG:
            sniprintf(buf, max_len, "%u",
                      p25Tx_talkgroup(last_state.settings.p25TxTg));
            break;
        case P25_TX_ID:
            sniprintf(buf, max_len, "%lu", (unsigned long)
                      p25Tx_radioId(last_state.settings.p25TxId));
            break;
        case P25_POWER: {
            uint32_t p = last_state.channel.power;
            if (p % 1000 == 0)
                sniprintf(buf, max_len, "%lu W", (unsigned long)(p / 1000));
            else
                sniprintf(buf, max_len, "%lu.%lu W", (unsigned long)(p / 1000),
                          (unsigned long)(p % 1000 / 100));
            break;
        }
#endif
#ifdef CONFIG_TETRA_CALLREC
        case P25_SAVE_CALLS:
            sniprintf(buf, max_len, "%s",
                      (last_state.settings.saveModes & (1u << OPMODE_P25)) ?
                          currentLanguage->on : currentLanguage->off);
            break;
#endif
    }
    return 0;
}

void _ui_drawSettingsP25(ui_state_t* ui_state)
{
    gfx_clearScreen();
    gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
              color_white, "P25");
    _ui_drawMenuListValue(ui_state, ui_state->menu_selected,
                          _ui_getP25EntryName, _ui_getP25ValueName);
}
#endif

void _ui_drawSettingsReset2Defaults(ui_state_t* ui_state)
{
    (void) ui_state;

    static int drawcnt = 0;
    static long long lastDraw = 0;

    gfx_clearScreen();
    gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
              color_white, currentLanguage->resetToDefaults);

    // Make text flash yellow once every 1s
    color_t textcolor = drawcnt % 2 == 0 ? color_white : yellow_fab413;
    gfx_printLine(1, 4, layout.top_h, CONFIG_SCREEN_HEIGHT - layout.bottom_h,
                  layout.horizontal_pad, layout.top_font,
                  TEXT_ALIGN_CENTER, textcolor, currentLanguage->toReset);
    gfx_printLine(2, 4, layout.top_h, CONFIG_SCREEN_HEIGHT - layout.bottom_h,
                  layout.horizontal_pad, layout.top_font,
                  TEXT_ALIGN_CENTER, textcolor, currentLanguage->pressEnterTwice);

    if((getTick() - lastDraw) > 1000)
    {
        drawcnt++;
        lastDraw = getTick();
    }

    drawcnt++;
}

void _ui_drawSettingsRadio(ui_state_t* ui_state)
{
    gfx_clearScreen();

    uint8_t item = _ui_radioItemAt(last_state.ui_screen,
                                   ui_state->menu_selected);

    // The group's name on the top bar; the setting's, its choices open
    char title[32];
    if (ui_state->picker)
        _ui_getRadioEntryName(title, sizeof(title), ui_state->menu_selected);
    else
        sniprintf(title, sizeof(title), "%s", _ui_radioGroupTitle());
    gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
              color_white, "%s", title);

    if (ui_state->picker)
    {
        pickerRow = ui_state->menu_selected;
        _ui_drawMenuList(ui_state->picker_sel, _ui_getPickerEntry);
        return;
    }

    // Handle the special case where a frequency is being input
    if ((item == R_OFFSET) && (ui_state->edit_mode))
    {
        char buf[17] = { 0 };
        uint16_t rect_width = CONFIG_SCREEN_WIDTH - (layout.horizontal_pad * 2);
        uint16_t rect_height = (CONFIG_SCREEN_HEIGHT - (layout.top_h + layout.bottom_h))/2;
        point_t rect_origin = {(CONFIG_SCREEN_WIDTH - rect_width) / 2,
                               (CONFIG_SCREEN_HEIGHT - rect_height) / 2};

        gfx_drawRect(rect_origin, rect_width, rect_height, color_white, false);

        // Print frequency with the most sensible unit
        char     prefix = ' ';
        uint32_t div    = 1;
        if(ui_state->new_offset >= 1000000)
        {
            prefix = 'M';
            div    = 1000000;
        }
        else if(ui_state->new_offset >= 1000)
        {
            prefix = 'k';
            div    = 1000;
        }

        // NOTE: casts are there only to squelch -Wformat warnings on the
        // sniprintf.
        sniprintf(buf, sizeof(buf), "%u.%u", (unsigned int)(ui_state->new_offset / div),
                                            (unsigned int)(ui_state->new_offset % div));
        stripTrailingZeroes(buf);

        gfx_printLine(1, 1, layout.top_h, CONFIG_SCREEN_HEIGHT - layout.bottom_h,
                      layout.horizontal_pad, layout.input_font,
                      TEXT_ALIGN_CENTER, color_white, "%s%cHz", buf, prefix);
    }
    else if ((ui_state->edit_mode) && (item == R_BOOT_MSG))
    {
        uint16_t rect_width = CONFIG_SCREEN_WIDTH - (layout.horizontal_pad * 2);
        uint16_t rect_height = (CONFIG_SCREEN_HEIGHT - (layout.top_h + layout.bottom_h))/2;
        point_t rect_origin = {(CONFIG_SCREEN_WIDTH - rect_width) / 2,
                               (CONFIG_SCREEN_HEIGHT - rect_height) / 2};

        gfx_printLine(1, 4, layout.top_h, CONFIG_SCREEN_HEIGHT - layout.bottom_h,
                      layout.horizontal_pad, layout.menu_font,
                      TEXT_ALIGN_LEFT, color_white, "Boot message");
        gfx_drawRect(rect_origin, rect_width, rect_height, color_white, false);
        gfx_printLine(1, 1, layout.top_h, CONFIG_SCREEN_HEIGHT - layout.bottom_h,
                      layout.horizontal_pad, FONT_SIZE_8PT,
                      TEXT_ALIGN_CENTER, color_white, ui_state->new_meta_text);
        _ui_drawTypingCursor(ui_state, FONT_SIZE_8PT, ui_state->new_meta_text);
#ifdef CONFIG_UI_STATUS_BAR
        _ui_drawFooter("Set", "Cancel");
#endif
    }
    else if ((ui_state->edit_mode) && (item == R_CALLSIGN))
    {
        uint16_t rect_width = CONFIG_SCREEN_WIDTH - (layout.horizontal_pad * 2);
        uint16_t rect_height = (CONFIG_SCREEN_HEIGHT - (layout.top_h + layout.bottom_h))/2;
        point_t rect_origin = {(CONFIG_SCREEN_WIDTH - rect_width) / 2,
                               (CONFIG_SCREEN_HEIGHT - rect_height) / 2};

        gfx_printLine(1, 4, layout.top_h, CONFIG_SCREEN_HEIGHT - layout.bottom_h,
                    layout.horizontal_pad, layout.menu_font,
                    TEXT_ALIGN_LEFT, color_white, currentLanguage->callsign);
        gfx_drawRect(rect_origin, rect_width, rect_height, color_white, false);
        gfx_printLine(1, 1, layout.top_h, CONFIG_SCREEN_HEIGHT - layout.bottom_h,
                      layout.horizontal_pad, layout.input_font,
                      TEXT_ALIGN_CENTER, color_white, ui_state->new_callsign);
        _ui_drawTypingCursor(ui_state, layout.input_font,
                             ui_state->new_callsign);
    }
    else
    {
        // Print radio settings entries
        _ui_drawMenuListValue(ui_state, ui_state->menu_selected, _ui_getRadioEntryName,
                               _ui_getRadioValueName);
    }
}

void _ui_drawMacroTop()
{
    gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
                color_white, currentLanguage->macroMenu);
    if (macro_latched)
    {
        gfx_drawSymbol(layout.top_pos, layout.top_symbol_size, TEXT_ALIGN_LEFT,
                       color_white, SYMBOL_ALPHA_M_BOX_OUTLINE);
    }
    if(last_state.settings.gps_enabled)
    {
        if(last_state.gps_data.fix_quality > 0)
        {
            gfx_drawSymbol(layout.top_pos, layout.top_symbol_size, TEXT_ALIGN_RIGHT,
                           color_white, SYMBOL_CROSSHAIRS_GPS);
        }
        else
        {
            gfx_drawSymbol(layout.top_pos, layout.top_symbol_size, TEXT_ALIGN_RIGHT,
                           color_white, SYMBOL_CROSSHAIRS);
        }
    }
}

#ifdef CONFIG_UI_MACRO_GRID
/*
 * Shortcut menu laid out like the keypad: a 3 x 4 grid with, in each box,
 * the key, what it does and the current value. Keys that do nothing in the
 * current mode are left out, their box empty. Pairs of keys (tone down / up, brightness down /
 * up) share one box, their keys at either end. Up / Down change the
 * squelch while the menu is open.
 */

#define MACRO_ROWS 4
#define MACRO_COLS 3

static const color_t macro_line  = {45, 45, 45, 255};
static const color_t macro_label = {150, 150, 150, 255};

typedef struct
{
    uint8_t     col;
    uint8_t     row;
    uint8_t     span;       // Boxes wide
    const char *key;        // Key on the left, NULL for none
    const char *keyRight;   // Second key on the right, NULL for none
    const char *label;
    const char *value;      // NULL for none
    bool        active;
    int8_t      selected;   // Index in macro_menu_selected, -1 for none
}
macroCell_t;

static uint16_t macroColX(uint8_t col)
{
    return (uint16_t) ((CONFIG_SCREEN_WIDTH * col) / MACRO_COLS);
}

static uint16_t macroRowY(uint8_t row)
{
    return (uint16_t) ((CONFIG_SCREEN_HEIGHT * row) / MACRO_ROWS);
}

static void _ui_drawMacroCell(const ui_state_t *ui_state, const macroCell_t *c)
{
    uint16_t x = macroColX(c->col);
    uint16_t w = macroColX(c->col + c->span) - x;
    uint16_t y = macroRowY(c->row);
    uint16_t h = macroRowY(c->row + 1) - y;
    const uint16_t pad = 3;

    // Lines between the boxes, as on a keypad
    if((c->col + c->span) < MACRO_COLS)
    {
        point_t a = {(int16_t) (x + w - 1), (int16_t) y};
        point_t b = {(int16_t) (x + w - 1), (int16_t) (y + h - 1)};
        gfx_drawLine(a, b, macro_line);
    }
    if((c->row + 1) < MACRO_ROWS)
    {
        point_t a = {(int16_t) x, (int16_t) (y + h - 1)};
        point_t b = {(int16_t) (x + w - 1), (int16_t) (y + h - 1)};
        gfx_drawLine(a, b, macro_line);
    }

    // Nothing to do in this mode: an empty box, not a greyed out one
    if(!c->active)
        return;

#if defined(CONFIG_UI_NO_KEYBOARD)
    if((c->selected >= 0) && (c->selected == ui_state->macro_menu_selected))
    {
        point_t o = {(int16_t) x, (int16_t) y};
        gfx_drawRect(o, w - 1, h - 1, yellow_fab413, false);
    }
#else
    (void) ui_state;
#endif

    const fontSize_t small = FONT_SIZE_6PT;
    const fontSize_t large = FONT_SIZE_8PT;
    int16_t labelY = (int16_t) (y + pad + gfx_getFontHeight(small));
    int16_t valueY = (int16_t) (y + h - pad - 2);
    color_t keyColor   = yellow_fab413;
    color_t labelColor = macro_label;

    uint16_t labelLeft  = x + pad;
    uint16_t labelRight = x + w - pad;
    if(c->key != NULL)
    {
        point_t p = {(int16_t) (x + pad), labelY};
        gfx_print(p, small, TEXT_ALIGN_LEFT, keyColor, "%s", c->key);
        labelLeft += gfx_getTextWidth(small, c->key) + pad;
    }
    if(c->keyRight != NULL)
    {
        uint16_t kw = gfx_getTextWidth(small, c->keyRight);
        point_t p = {(int16_t) (x + w - pad - kw), labelY};
        gfx_print(p, small, TEXT_ALIGN_LEFT, keyColor, "%s", c->keyRight);
        labelRight -= kw + pad;
    }

    // A box with two keys centres its label between them
    uint16_t lw = gfx_getTextWidth(small, c->label);
    uint16_t lx = labelLeft;
    if((c->keyRight != NULL) && ((labelRight - labelLeft) > lw))
        lx = labelLeft + ((labelRight - labelLeft) - lw) / 2;
    point_t lp = {(int16_t) lx, labelY};
    gfx_print(lp, small, TEXT_ALIGN_LEFT, labelColor, "%s", c->label);

    if(c->value != NULL)
    {
        /* Too wide for its box (D-STAR): the small font */
        fontSize_t vf = large;
        uint16_t vw = gfx_getTextWidth(large, c->value);
        if(vw + 4 > w)
        {
            vf = small;
            vw = gfx_getTextWidth(small, c->value);
        }
        uint16_t vx = x + ((w > vw) ? (w - vw) / 2 : 0);
        point_t vp = {(int16_t) vx, valueY};
        gfx_print(vp, vf, TEXT_ALIGN_LEFT, color_white, "%s", c->value);
    }
}

static bool _ui_drawMacroGrid(ui_state_t *ui_state)
{
    // No title: the grid takes the whole screen, and the last box says
    // whether the side key is held or latched
    const channel_t *ch = &last_state.channel;
    bool fm = (ch->mode == OPMODE_FM);
    // Power for the modes that transmit: T only receives
    bool tx = fm;
#ifdef CONFIG_M17
    tx = tx || (ch->mode == OPMODE_M17);
#endif
#ifdef CONFIG_DMR_TX
    tx = tx || (ch->mode == OPMODE_DMR);
#endif
#ifdef CONFIG_NXDN_TX
    tx = tx || (ch->mode == OPMODE_NXDN);
#endif
#ifdef CONFIG_P25_TX
    tx = tx || (ch->mode == OPMODE_P25);
#endif
#ifdef CONFIG_DV_TX
    tx = tx || (ch->mode == OPMODE_DSTAR) || (ch->mode == OPMODE_YSF);
#endif
    // 4: the width in FM, the timeslot shown in DMR
    bool dmr = (ch->mode == OPMODE_DMR);
    const char *key4 = "width";

    char tone[12]  = "";
    char width[8]  = "";
    char power[8]  = "-";
    char light[8]  = "";
    char sql[8]    = "";
    const char *mode = "";

    uint16_t t = ctcss_tone[ch->fm.txTone];
    sniprintf(tone, sizeof(tone), "%u.%u", t / 10, t % 10);
    // 1: the tone on or off in FM; in DMR the colour code received, any or
    // one
    const char *key1 = "tone";
    const char *val1 =
        _ui_getToneEnabledString(ch->fm.txToneEn, ch->fm.rxToneEn, false);
    char rxcc[8] = "";
    bool cc1 = false;
#ifdef CONFIG_DMR_RX
    if(ch->mode == OPMODE_DMR)
    {
        cc1  = true;
        key1 = "rx cc";
        if(last_state.settings.dmrColourCode == 0)
            sniprintf(rxcc, sizeof(rxcc), "Any");
        else
            sniprintf(rxcc, sizeof(rxcc), "CC%u",
                      last_state.settings.dmrColourCode - 1);
        val1 = rxcc;
    }
#endif
    // 2-/+3: the tone in FM, the colour code sent in DMR
    const char *key2 = "tone";
    bool cc = false;
#ifdef CONFIG_DMR_TX
    if(ch->mode == OPMODE_DMR)
    {
        cc   = true;
        key2 = "tx cc";
        sniprintf(tone, sizeof(tone), "CC%u",
                  dmrTx_colourCode(last_state.settings.dmrTxCc));
    }
#endif
    sniprintf(width, sizeof(width), "%s",
              (ch->bandwidth == BW_25) ? "25k" : "12.5k");
#ifdef CONFIG_DMR_RX
    if(dmr)
    {
        static const char *const slots[] = { "both", "TS1", "TS2" };
        key4 = "slot";
        sniprintf(width, sizeof(width), "%s",
                  slots[last_state.settings.dmrSlotFilter % 3]);
    }
#else
    dmr = false;
#endif
    sniprintf(sql, sizeof(sql), "%u", last_state.settings.sqlLevel);

    if(ch->power > 0)
    {
        unsigned int w = ch->power / 1000;
        unsigned int d = (ch->power % 1000) / 100;
        if(d == 0)
            sniprintf(power, sizeof(power), "%uW", w);
        else
            sniprintf(power, sizeof(power), "%u.%uW", w, d);
    }

    switch(ch->mode)
    {
        case OPMODE_FM:    mode = "FM";    break;
        case OPMODE_DMR:   mode = "DMR";   break;
#ifdef CONFIG_NXDN_RX
        case OPMODE_NXDN:  mode = "NXDN";  break;
#endif
#ifdef CONFIG_P25_RX
        case OPMODE_P25:   mode = "P25";   break;
#endif
#ifdef CONFIG_M17
        case OPMODE_M17:   mode = "M17";   break;
#endif
#ifdef CONFIG_TETRA
        case OPMODE_TETRA: mode = "TETRA"; break;
#endif
#ifdef CONFIG_DSTAR
        case OPMODE_DSTAR: mode = "D-STAR"; break;
#endif
#ifdef CONFIG_YSF
        case OPMODE_YSF:   mode = "YSF";   break;
#endif
        default: break;
    }

    bool hasLight = false;
#ifdef CONFIG_SCREEN_BRIGHTNESS
    hasLight = true;
    sniprintf(light, sizeof(light), "%u%%", state.settings.brightness);
#endif

    const macroCell_t cells[] =
    {
        {0, 0, 1, "1", NULL, key1, val1, fm || cc1, 0},
        {1, 0, 2, "2-", "+3", key2, tone, fm || cc, 1},
        {0, 1, 1, "4", NULL, key4, width, fm || dmr, 3},
        {1, 1, 1, "5", NULL, "mode", mode, true, 4},
        {2, 1, 1, "6", NULL, "power", power, tx, 5},
        {0, 2, 2, "7-", "+8", "light", light, hasLight, 6},
        {2, 2, 1, "9", NULL, "keypad",
         ui_state->input_locked ? "unlock" : "lock", true, 8},
        {0, 3, 1, NULL, NULL, "squelch", sql, fm, -1},
#if defined(CONFIG_SPECTRUM) && defined(CONFIG_TETRA_LOG)
        // 0: the spectrum view in FM, else sending the TETRA log
        {1, 3, 1, "0", NULL, fm ? "scope" : "log", fm ? "band" : "send",
         true, -1},
#elif defined(CONFIG_SPECTRUM)
        {1, 3, 1, "0", NULL, "scope", "band", fm, -1},
#elif defined(CONFIG_TETRA_LOG)
        {1, 3, 1, "0", NULL, "log", "send", true, -1},
#else
        {1, 3, 1, NULL, NULL, "", NULL, false, -1},
#endif
        {2, 3, 1, NULL, NULL, "side key",
         macro_latched ? "latched" : "held", true, -1},
    };

    for(size_t i = 0; i < sizeof(cells) / sizeof(cells[0]); i++)
        _ui_drawMacroCell(ui_state, &cells[i]);

    return true;
}
#endif // CONFIG_UI_MACRO_GRID

bool _ui_drawMacroMenu(ui_state_t* ui_state)
{
#ifdef CONFIG_UI_MACRO_GRID
    return _ui_drawMacroGrid(ui_state);
#endif
    // Header
    _ui_drawMacroTop();
    // First row
    if (last_state.channel.mode == OPMODE_FM)
    {
/*
 * If we have a keyboard installed draw all numbers, otherwise draw only the
 * currently selected number.
 */
#if defined(CONFIG_UI_NO_KEYBOARD)
        if (ui_state->macro_menu_selected == 0)
#endif  // CONFIG_UI_NO_KEYBOARD
            gfx_print(layout.line1_pos, layout.top_font, TEXT_ALIGN_LEFT,
                      yellow_fab413, "1");
        if (last_state.channel.mode == OPMODE_FM)
        {
            char encdec_str[9]  = {0};
            sniprintf(encdec_str, 9, "  %s",
                    _ui_getToneEnabledString(last_state.channel.fm.txToneEn,
                                             last_state.channel.fm.rxToneEn,
                                             true));

            gfx_print(layout.line1_pos, layout.top_font, TEXT_ALIGN_LEFT,
                      color_white, encdec_str);
            uint16_t tone = ctcss_tone[last_state.channel.fm.txTone];
            gfx_print(layout.line1_pos, layout.top_font, TEXT_ALIGN_LEFT,
                      color_white, "       %d.%d", (tone / 10), (tone % 10));
#if defined(CONFIG_UI_NO_KEYBOARD)
        if (ui_state->macro_menu_selected == 1)
#endif // CONFIG_UI_NO_KEYBOARD
        gfx_print(layout.line1_pos, layout.top_font, TEXT_ALIGN_CENTER,
                  yellow_fab413, "2");
        gfx_print(layout.line1_pos, layout.top_font, TEXT_ALIGN_CENTER,
                  color_white,   "       T-");
    }
#ifdef CONFIG_M17
    else if (last_state.channel.mode == OPMODE_M17)
    {
        gfx_print(layout.line1_pos, layout.top_font, TEXT_ALIGN_LEFT,
                  yellow_fab413, "1");
        gfx_print(layout.line1_pos, layout.top_font, TEXT_ALIGN_LEFT,
                  color_white, "          ");
        gfx_print(layout.line1_pos, layout.top_font, TEXT_ALIGN_CENTER,
                  yellow_fab413, "2");
    }
#endif
#if defined(CONFIG_UI_NO_KEYBOARD)
        if (ui_state->macro_menu_selected == 2)
#endif  // CONFIG_UI_NO_KEYBOARD
            gfx_print(layout.line1_pos, layout.top_font, TEXT_ALIGN_RIGHT,
                      yellow_fab413, "3        ");
        gfx_print(layout.line1_pos, layout.top_font, TEXT_ALIGN_RIGHT,
                  color_white, " T+");
    }
#ifdef CONFIG_M17
    else if (last_state.channel.mode == OPMODE_M17)
    {
        char encdec_str[9] = "        ";
        gfx_print(layout.line1_pos, layout.top_font, TEXT_ALIGN_CENTER,
                  color_white, encdec_str);
    }
#endif

    // Second row
    // Calculate symmetric second row position, line2_pos is asymmetric like main screen
    point_t pos_2 = {layout.line1_pos.x, layout.line1_pos.y +
                    (layout.line3_large_pos.y - layout.line1_pos.y)/2};

#if defined(CONFIG_UI_NO_KEYBOARD)
        if (ui_state->macro_menu_selected == 3)
#endif // CONFIG_UI_NO_KEYBOARD
    gfx_print(pos_2, layout.top_font, TEXT_ALIGN_LEFT,
              yellow_fab413, "4");

    if (last_state.channel.mode == OPMODE_FM)
    {
        char bw_str[12] = { 0 };
        switch (last_state.channel.bandwidth)
        {
            case BW_12_5:
                sniprintf(bw_str, 12, "  BW12.5");
                break;
            case BW_25:
                sniprintf(bw_str, 12, "  BW   25");
                break;
        }

        gfx_print(pos_2, layout.top_font, TEXT_ALIGN_LEFT,
                  color_white, bw_str);
    }
#ifdef CONFIG_M17
    else if (last_state.channel.mode == OPMODE_M17)
    {
        gfx_print(pos_2, layout.top_font, TEXT_ALIGN_LEFT,
                  color_white, "       ");

    }
#endif

#if defined(CONFIG_UI_NO_KEYBOARD)
        if (ui_state->macro_menu_selected == 4)
#endif // CONFIG_UI_NO_KEYBOARD
    gfx_print(pos_2, layout.top_font, TEXT_ALIGN_CENTER,
              yellow_fab413, "5");

    char mode_str[12] = "";
    switch(last_state.channel.mode)
    {
        case OPMODE_FM:
            gfx_print(pos_2, layout.top_font, TEXT_ALIGN_CENTER, color_white, "         FM");
            break;
        case OPMODE_DMR:
            gfx_print(pos_2, layout.top_font, TEXT_ALIGN_CENTER, color_white, "          DMR");
            break;
#ifdef CONFIG_NXDN_RX
        case OPMODE_NXDN:
            gfx_print(pos_2, layout.top_font, TEXT_ALIGN_CENTER, color_white, "         NXDN");
            break;
#endif
#ifdef CONFIG_P25_RX
        case OPMODE_P25:
            gfx_print(pos_2, layout.top_font, TEXT_ALIGN_CENTER, color_white, "          P25");
            break;
#endif
#ifdef CONFIG_M17
        case OPMODE_M17:
            gfx_print(pos_2, layout.top_font, TEXT_ALIGN_CENTER, color_white, "          M17");
            break;
#endif
#ifdef CONFIG_TETRA
        case OPMODE_TETRA:
            gfx_print(pos_2, layout.top_font, TEXT_ALIGN_CENTER, color_white, "          T");
            break;
#endif
    }

    gfx_print(pos_2, layout.top_font, TEXT_ALIGN_CENTER,
              color_white, mode_str);

#if defined(CONFIG_UI_NO_KEYBOARD)
        if (ui_state->macro_menu_selected == 5)
#endif // CONFIG_UI_NO_KEYBOARD
    gfx_print(pos_2, layout.top_font, TEXT_ALIGN_RIGHT,
              yellow_fab413, "6        ");

    // Compute x.y format for TX power avoiding to pull in floating point math.
    // Remember that power is expressed in mW!
    unsigned int power_int = (last_state.channel.power / 1000);
    unsigned int power_dec = (last_state.channel.power % 1000) / 100;

    if (power_dec == 0)
    {
        // Print power output as an integer without a decimal (i.e "5W")
        gfx_print(pos_2, layout.top_font, TEXT_ALIGN_RIGHT,
                  color_white, "%dW", power_int);
    }
    else
    {
        // Smaller font to fit larger strings on screen (i.e "2.5W")
        gfx_print(pos_2, layout.top_font - 1, TEXT_ALIGN_RIGHT,
                  color_white, "%d.%dW", power_int, power_dec);
    }

    // Third row
#if defined(CONFIG_UI_NO_KEYBOARD)
        if (ui_state->macro_menu_selected == 6)
#endif // CONFIG_UI_NO_KEYBOARD
    gfx_print(layout.line3_large_pos, layout.top_font, TEXT_ALIGN_LEFT,
              yellow_fab413, "7");
#ifdef CONFIG_SCREEN_BRIGHTNESS
    gfx_print(layout.line3_large_pos, layout.top_font, TEXT_ALIGN_LEFT,
              color_white, "  B-");
    gfx_print(layout.line3_large_pos, layout.top_font, TEXT_ALIGN_LEFT,
              color_white, "       %5d",
              state.settings.brightness);
#endif

#if defined(CONFIG_UI_NO_KEYBOARD)
        if (ui_state->macro_menu_selected == 7)
#endif // CONFIG_UI_NO_KEYBOARD
    gfx_print(layout.line3_large_pos, layout.top_font, TEXT_ALIGN_CENTER,
              yellow_fab413, "8");
#ifdef CONFIG_SCREEN_BRIGHTNESS
    gfx_print(layout.line3_large_pos, layout.top_font, TEXT_ALIGN_CENTER,
              color_white, "        B+");
#endif

#if defined(CONFIG_UI_NO_KEYBOARD)
        if (ui_state->macro_menu_selected == 8)
#endif // CONFIG_UI_NO_KEYBOARD
    gfx_print(layout.line3_large_pos, layout.top_font, TEXT_ALIGN_RIGHT,
              yellow_fab413, "9        ");
    if( ui_state->input_locked == true )
        gfx_print(layout.line3_large_pos, layout.top_font, TEXT_ALIGN_RIGHT,
                  color_white, "Unlk");
    else
        gfx_print(layout.line3_large_pos, layout.top_font, TEXT_ALIGN_RIGHT,
                    color_white, "Lck");

    // Draw S-meter bar
    _ui_drawMainBottom();
    return true;
}

/*
 * Custom Keys > Key map: what each key does on the main screens, in the
 * mode in use. Up / Down scroll it.
 */
struct keyMapLine {
    const char *key;
    const char *does;
};

#define KEY_MAP_MAX 32

/** The key map's lines for the mode in use: @return how many */
static uint8_t _ui_keyMap(struct keyMapLine *l)
{
    uint8_t n = 0;
    uint8_t mode = last_state.channel.mode;
    bool fm = (mode == OPMODE_FM);
#define KM(k, d) do { if (n < KEY_MAP_MAX) { l[n].key = k; l[n].does = d; n++; } } while (0)

    KM("Green", "Menu");
    if (!fm)
        KM("Red in call", "Stop the call");
    KM("Up/Down", "Freq / channel");
    KM("1-9", "Type freq / ch.");
    KM("Long 1-9", "Its shortcut");
    KM("0", (mode == OPMODE_TETRA) ? "Calls list" : "Call history");
    if (fm)
        KM("Long 0", "Scan");
    else if (mode == OPMODE_TETRA)
        KM("Long 0", "Best signal");
    else
        KM("Long 0", "Scan / sites");

    if (mode == OPMODE_TETRA) {
        KM("#", "Next filter");
        KM("*", "Prev. filter");
        KM("Long #", "Hold talkgroup");
        KM("Long *", "Call / signal");
    } else if (mode == OPMODE_DMR) {
        KM("#", "Timeslot");
        KM("*", "CC filter");
        KM("Long *", "Fast copy");
    } else if (mode == OPMODE_NXDN || mode == OPMODE_P25) {
        KM("# / *", "TG filter");
        if (mode == OPMODE_NXDN)
            KM("Long #", "Strongest ch.");
        KM("Long *", "Fast copy");
    } else if (fm) {
#ifdef CONFIG_SCAN
        if (last_state.settings.dwEnabled && last_state.settings.dwFreq != 0)
            KM("* / #", "TX on A / B");
#endif
        KM("Long *", "Fast copy");
    }

#ifdef CONFIG_REPLAY
#ifdef CONFIG_TORCH
    KM("P1", p2Names[settings_p1Short(&last_state.settings)]);
    if (settings_keyLong(last_state.settings.p1Long) != P2_NONE)
        KM("Long P1", p2Names[settings_keyLong(last_state.settings.p1Long)]);
#endif
    KM("P2", p2Names[last_state.settings.p2Key % P2_KEYS]);
    if (settings_keyLong(last_state.settings.p2Long) != P2_NONE)
        KM("Long P2", p2Names[settings_keyLong(last_state.settings.p2Long)]);
    else if (last_state.settings.p2Key == P2_REPLAY)
        KM("Long P2", "Stop replay");
    KM("Red", p2Names[settings_redShort(&last_state.settings)]);
    if (settings_redLong(&last_state.settings) != P2_NONE)
        KM("Long Red", p2Names[settings_redLong(&last_state.settings)]);
#endif

#ifdef CONFIG_CHLIST
    if (chlist_zoneCount() > 0)
        KM("Long Up/Down", "Zone");
#endif
    KM("Side+5", "Change mode");
    if (fm) {
        KM("Side+1", "CTCSS mode");
        KM("Side+2/3", "Tone down / up");
        KM("Side+4", "Bandwidth");
    } else if (mode == OPMODE_DMR) {
        KM("Side+1", "RX colour code");
        KM("Side+2/3", "TX colour code");
    }
    KM("Side+6", "Power");
    KM("Side+7/8", "Brightness");
    KM("Side+9", "Key lock");
    if (fm)
        KM("Side+0", "Spectrum");
    KM("Long side", "Latch shortcuts");
#undef KM
    return n;
}

uint8_t _ui_keyMapLines(void)
{
    struct keyMapLine l[KEY_MAP_MAX];
    return _ui_keyMap(l);
}

void _ui_drawKeyMap(ui_state_t *ui_state)
{
    static const color_t keyColor = { 255, 200, 90, 255 };
    struct keyMapLine l[KEY_MAP_MAX];
    uint8_t n = _ui_keyMap(l);

    gfx_clearScreen();
    gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER, color_white,
              "Key map");

    const fontSize_t font = FONT_SIZE_6PT;
    const uint16_t rowH = 11;
    uint16_t top = layout.top_h + 12;
#ifdef CONFIG_UI_STATUS_BAR
    uint16_t bottom = UI_FOOTER_Y - 2;
#else
    uint16_t bottom = CONFIG_SCREEN_HEIGHT - layout.bottom_h;
#endif
    uint8_t rows = (uint8_t)((bottom - top) / rowH + 1);
    uint8_t first = ui_state->picker_sel;
    if (n > rows && first > n - rows)
        first = n - rows;
    if (n <= rows)
        first = 0;

    for (uint8_t r = 0; r < rows && first + r < n; r++) {
        point_t pos = { layout.horizontal_pad, (uint16_t)(top + r * rowH) };
        gfx_print(pos, font, TEXT_ALIGN_LEFT, keyColor, "%s", l[first + r].key);
        pos.x = 58;
        gfx_print(pos, font, TEXT_ALIGN_LEFT, color_white, "%s",
                  l[first + r].does);
    }
#ifdef CONFIG_UI_STATUS_BAR
    _ui_drawFooter(NULL, "Back");
#endif
}
