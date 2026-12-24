/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 * 
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef UI_DEFAULT_H
#define UI_DEFAULT_H

#include <stdbool.h>
#include "core/state.h"
#include "core/graphics.h"
#include "interfaces/keyboard.h"
#include <stdint.h>
#include "core/event.h"
#include "hwconfig.h"
#include "core/ui.h"
#ifdef CONFIG_SCAN
#include "core/scan_watch.h"
#endif
#ifdef CONFIG_MEMCH
#include "core/memch.h"
#endif
#ifdef CONFIG_SELFTEST
#include "interfaces/selftest.h"

/* Self test results kept for the parts page */
#define SELFTEST_ITEMS 16
#endif

// Maximum menu entry length
#define MAX_ENTRY_LEN 21
// Frequency digits
/* Digits of a typed frequency, from the 100 MHz one: 8 reach 10 Hz
 * (420.05625 MHz), 7 stop at 100 Hz */
#ifdef CONFIG_UI_FM_SCREEN
#define FREQ_DIGITS 8
#else
#define FREQ_DIGITS 7
#endif
// Time & Date digits
#define TIMEDATE_DIGITS 10
// Max number of UI events
#define MAX_NUM_EVENTS 16

enum uiScreen
{
    MAIN_VFO = 0,
    MAIN_VFO_INPUT,
    MAIN_MEM,
    MODE_VFO,
    MODE_MEM,
    MENU_TOP,
    MENU_BANK,
    MENU_CHANNEL,
    MENU_CONTACTS,
    MENU_GPS,
    MENU_SETTINGS,
    MENU_BACKUP_RESTORE,
    MENU_BACKUP,
    MENU_RESTORE,
    MENU_INFO,
    MENU_ABOUT,
    SETTINGS_TIMEDATE,
    SETTINGS_TIMEDATE_SET,
    SETTINGS_DISPLAY,
    SETTINGS_GPS,
    SETTINGS_RADIO,
    SETTINGS_M17,
    SETTINGS_FM,
    SETTINGS_ACCESSIBILITY,
    SETTINGS_RESET2DEFAULTS,
    LOW_BAT,
    TETRA_RECENT,
    TETRA_RECENT_DETAIL,
    TETRA_FIELD_TEST,
    SETTINGS_TETRA,
    FAST_COPY,
    SETTINGS_MEMORY,
    SPECTRUM,
    TONE_PICK,
    BCAST_FM,
    TETRA_MESSAGES,
    TETRA_MESSAGE,
    TETRA_ACTIVITY,
    TETRA_ACTIVITY_DETAIL,
    SELF_TEST,
    DMR_RECENT,
    SETTINGS_DMR,
    CALL_HISTORY,
    CALL_HISTORY_DETAIL,
    CALLS_MENU,
    SETTINGS_NXDN,
    SETTINGS_REPEATER,
    SETTINGS_P25,
    SETTINGS_KEYMAP   /* Custom Keys > Key map: what each key does */
};

/*
 * The groups of Settings that share the Settings > Radio screen, each a
 * list of its items (enum settingsRadioItems): _ui_radioItemAt()
 */
enum radioGroup
{
    RG_GENERAL = 0,
    RG_SOUND,
    RG_KEYS,
    RG_TRANSMIT,
#ifdef CONFIG_SCAN
    RG_SCAN,
#endif
    RG_COUNT
};

/* The call history (0 on the main screens): the calls saved on the radio,
 * a page a mode (protocols/TETRA/TetraCallStore.h) */
#if defined(CONFIG_REPLAY) && defined(CONFIG_DMR_RX) \
    && defined(CONFIG_TETRA_CALLREC)
#define UI_CALL_HISTORY
#endif

/* FM scan: what it does after stopping on a signal (settings.scanResume) */
enum scanResume
{
    SCAN_RESUME_CARRIER = 0, // Goes on once the signal has gone a while
    SCAN_RESUME_TIME,        // Goes on after a few seconds, signal or not
    SCAN_RESUME_STOP,        // Ends the scan there
    SCAN_RESUME_NUM
};

enum SetRxTx
{
    SET_RX = 0,
    SET_TX
};

// This enum is needed to have item numbers that match
// menu elements even if some elements may be missing (GPS)
enum menuItems
{
    M_SETTINGS = 0,
#ifndef CONFIG_CHLIST
    M_BANK,   /* The channel list has no banks */
#endif
    M_CHANNEL,
#ifdef CONFIG_MEMCH
    M_CHEDIT,
#endif
    M_CONTACTS,
#ifdef CONFIG_GPS
    M_GPS,
#endif
#ifdef CONFIG_BCAST_FM
    M_BCAST,
#endif
#ifdef CONFIG_TETRA
    M_MESSAGES,
    M_ACTIVITY,
#endif
#ifdef CONFIG_SELFTEST
    M_SELF_TEST,
#endif
#ifdef CONFIG_TETRA
    M_FIELD_TEST,
#endif
    M_INFO,
    M_ABOUT
};

enum settingsItems
{
    S_DISPLAY = 0,
#ifdef CONFIG_RTC
    S_TIMEDATE,
#endif
#ifdef CONFIG_GPS
    S_GPS,
#endif
    S_RADIO,       /* General */
    S_SOUND,
    S_KEYS,        /* Custom Keys */
    S_TRANSMIT,
#ifdef CONFIG_SCAN
    S_SCAN,
#endif
#ifdef CONFIG_M17
    S_M17,
#endif
    S_FM,
#ifdef CONFIG_TETRA
    S_TETRA,
#endif
#ifdef CONFIG_DMR_RX
    S_DMR,
#endif
#ifdef CONFIG_NXDN_RX
    S_NXDN,
#endif
#ifdef CONFIG_P25_RX
    S_P25,
#endif
    S_ACCESSIBILITY,
    S_RESET2DEFAULTS,
};

enum backupRestoreItems
{
    BR_BACKUP = 0,
    BR_RESTORE
};

enum displayItems
{
#ifdef CONFIG_SCREEN_BRIGHTNESS
    D_BRIGHTNESS = 0,
#endif
#ifdef CONFIG_SCREEN_CONTRAST
    D_CONTRAST,
#endif
    D_TIMER,
    D_DIM_TIMER,
    D_DIM_LEVEL,
    D_BATTERY,
    D_KEYPAD,
};

#ifdef CONFIG_GPS
enum settingsGPSItems
{
    G_ENABLED = 0,
#ifdef CONFIG_RTC
    G_SET_TIME,
    G_TIMEZONE
#endif
};
#endif

enum settingsAccessibilityItems
{
    A_MACRO_LATCH = 0,
    A_LEVEL,
    A_PHONETIC,
};

#ifdef CONFIG_TETRA
enum settingsTetraItems
{
    T_FOLLOW = 0,
    T_JOIN,
    T_ROAM,
    T_ALARM_BEEP,
    T_KEEP_FILTER,
    T_LAST_CALL,
#ifdef CONFIG_TETRA_CALLREC
    T_SAVE_CALLS,
#endif
#ifdef CONFIG_TETRA_AFC
    T_AFC,
#endif
    T_SHOW_FREQ,   // The frequency in memory mode too (tetraFreqAlways)
};
#endif

enum settingsRadioItems
{
    R_OFFSET,
    R_DIRECTION,
    R_CALLSIGN,    // settings.callsign, used by every mode that sends one
    R_STEP,
#ifdef CONFIG_SPK_BOOST
    R_SPK_BOOST,
#endif
#ifdef CONFIG_TORCH
    R_P1_KEY,      // What P1 does (settings.p1Key)
#endif
#ifdef CONFIG_ROGER_BEEP
    R_TALK_PERMIT,
    R_ROGER_BEEP,
#endif
#ifdef CONFIG_VOX
    R_VOX,
    R_VOX_DELAY,
#endif
#ifdef CONFIG_SCAN
    R_SCAN_RESUME,
    R_SCAN_MODES,
    R_SCAN_LO,     // Range scan: from (settings.scanRangeLo)
    R_SCAN_HI,     // ... to
    R_SCAN_STEP,   // ... in steps of
    R_DW,          // Dual-Watch on or off
    R_DW_FREQ,     // Dual-Watch frequency
#endif
    /* Modes on or off (settings.modesOff) */
#ifdef CONFIG_M17
    R_MODE_M17,
#endif
#ifdef CONFIG_TETRA
    R_MODE_TETRA,
#endif
#ifdef CONFIG_DMR_RX
    R_MODE_DMR,
#endif
#ifdef CONFIG_NXDN_RX
    R_MODE_NXDN,
#endif
#ifdef CONFIG_P25_RX
    R_MODE_P25,
#endif
#ifdef CONFIG_DSTAR
    R_MODE_DSTAR,
#endif
#ifdef CONFIG_YSF
    R_MODE_YSF,
#endif
    /* Added with the settings rework */
    R_BOOT_MSG,    // A line under the splash (settings.bootMsg)
    R_LOW_BAT,     // Low battery warning, %
#ifdef CONFIG_STARTUP_SOUND
    R_BOOT_SOUND,  // Startup sound style
#endif
    R_KEY_BEEP,    // A beep for each key
    R_VOICE,       // Voice prompts (was Accessibility)
    R_PHONETIC,    // ... spelled phonetically
    R_KEY_MAP,     // Opens the key map
#ifdef CONFIG_REPLAY
    R_P2_KEY,      // What P2 does (settings.p2Key)
#endif
    R_MACRO_LATCH, // Shortcut mode latched (was Accessibility)
    R_AUTO_LOCK,   // Keys lock after this idle, s
    R_TX_TIMEOUT,  // Transmit stops after
#ifdef CONFIG_REPLAY
#ifdef CONFIG_TORCH
    R_P1_LONG,     // P1 held (settings.p1Long)
#endif
    R_P2_LONG,     // P2 held (settings.p2Long)
    R_RED_SHORT,   // Red pressed (settings.redShort)
    R_RED_LONG,    // Red held (settings.redLong)
#endif
    R_TX_OFF,      // Transmit on or off, every mode (settings.txOff)
    R_KEEP_FREQ,   // Mode change: keep the VFO frequency or not
};

enum settingsM17Items
{
    M17_METATEXT = 0,
    M17_CAN,
    M17_CAN_RX,
#ifdef CONFIG_TETRA_CALLREC
    M17_SAVE_CALLS,
#endif
};

#ifdef CONFIG_MEMCH
/*
 * What can be done with a slot (Menu > Channel edit): a saved channel's
 * four, an empty slot's MEM_EDIT (New) and MEM_SAVE
 */
enum memoryActions
{
    MEM_EDIT = 0, // Its form (New: one from the channel in use)
    MEM_GO,       // Go to it (a saved channel only)
    MEM_SAVE,     // Save the channel in use to it
    MEM_DELETE    // Clear it, after a second green (a saved channel only)
};

/* The rows of a slot's form, those of its mode (_ui_memFormRows()) */
enum memFormRows
{
    MF_NAME = 0,
    MF_MODE,
    MF_RX,
    MF_TX,
    MF_WIDTH,
    MF_POWER,
    MF_RX_TONE,
    MF_TX_TONE,
    MF_RX_CODE,   // DMR colour code, NXDN RAN, M17 CAN
    MF_TX_CODE,   // The one sent: DMR, NXDN
    MF_TX_TG,     // Talkgroup called: DMR, NXDN
    MF_RX_ONLY,
    MF_SAVE,
    MF_NUM
};

/**
 * The rows of a channel's form in Menu > Channel edit.
 *
 * @param ch: the channel.
 * @param out: MF_NUM entries, enum memFormRows.
 * @return how many.
 */
uint8_t _ui_memFormRows(const channel_t *ch, uint8_t *out);
#endif

enum settingsFMItems
{
    FM_SQUELCH = 0,
    FM_WIDTH,
    FM_POWER,
    FM_TONE_MODE,
    FM_TX_TONE,
    FM_RX_TONE,
#ifdef CONFIG_DTMF
    FM_TX_HASH,
#endif
#ifdef CONFIG_TETRA_CALLREC
    FM_SAVE_CALLS,
#endif
};

#ifdef CONFIG_NXDN_RX
enum settingsNxdnItems
{
    NXDN_RAN = 0,
    NXDN_FOLLOW,
    NXDN_ENCRYPTED,
#ifdef CONFIG_NXDN_TX
    NXDN_TX_RAN,
    NXDN_TX_TG,
    NXDN_TX_ID,
    NXDN_POWER,
#endif
#ifdef CONFIG_TETRA_CALLREC
    NXDN_SAVE_CALLS,
#endif
};
#endif

#ifdef CONFIG_P25_RX
enum settingsP25Items
{
    P25_FOLLOW = 0,
    P25_ENCRYPTED,
    P25_LISTED,
#ifdef CONFIG_P25_TX
    P25_TX_TG,
    P25_TX_ID,
    P25_POWER,
#endif
#ifdef CONFIG_TETRA_CALLREC
    P25_SAVE_CALLS,
#endif
};
#endif

#ifdef CONFIG_DMR_RX
enum settingsDmrItems
{
    DMR_TIMESLOT = 0,
    DMR_COLOUR_CODE,
#ifdef CONFIG_DMR_TX
    DMR_TX_CC,
    DMR_TX_TG,
    DMR_TX_ID,
    DMR_POWER,
#endif
#ifdef CONFIG_TETRA_CALLREC
    DMR_SAVE_CALLS,
#endif
};
#endif

/**
 * Struct containing a set of positions and sizes that get
 * calculated for the selected display size.
 * Using these parameters make the UI automatically adapt
 * To displays of different sizes
 */
typedef struct layout_t
{
    uint16_t hline_h;
    uint16_t top_h;
    uint16_t line1_h;
    uint16_t line2_h;
    uint16_t line3_h;
    uint16_t line3_large_h;
    uint16_t line4_h;
    uint16_t menu_h;
    uint16_t bottom_h;
    uint16_t bottom_pad;
    uint16_t status_v_pad;
    uint16_t horizontal_pad;
    uint16_t text_v_offset;
    point_t top_pos;
    point_t line1_pos;
    point_t line2_pos;
    point_t line3_pos;
    point_t line3_large_pos;
    point_t line4_pos;
    point_t bottom_pos;
    fontSize_t top_font;
    symbolSize_t top_symbol_size;
    fontSize_t line1_font;
    symbolSize_t line1_symbol_size;
    fontSize_t line2_font;
    symbolSize_t line2_symbol_size;
    fontSize_t line3_font;
    symbolSize_t line3_symbol_size;
    fontSize_t line3_large_font;
    fontSize_t line4_font;
    symbolSize_t line4_symbol_size;
    fontSize_t bottom_font;
    fontSize_t input_font;
    fontSize_t menu_font;
    fontSize_t message_font;
} layout_t;

/**
 * This structs contains state variables internal to the
 * UI that need to be kept between executions of the UI
 * This state does not need to be saved on device poweroff
 */
typedef struct ui_state_t
{
    // Index of the currently selected menu entry
    uint8_t menu_selected;
    // A setting's choices open as a list of their own: the one highlighted
    bool picker;
    uint8_t picker_sel;
    // If true we can change a menu entry value with UP/DOWN
    bool edit_mode;
    bool input_locked;
    // Variables used for VFO input
    uint8_t input_number;
    uint8_t input_position;
    uint8_t input_set;
    long long last_keypress;
    freq_t new_rx_frequency;
    freq_t new_tx_frequency;
    char new_rx_freq_buf[14];
    char new_tx_freq_buf[14];
    size_t m17_meta_text_scroll_position;
    long long m17_meta_text_last_scroll_tick;
    char new_meta_text[53];
    bool edit_meta_text;
#ifdef CONFIG_RTC
    // Variables used for Time & Date input
    datetime_t new_timedate;
    char new_date_buf[9];
    char new_time_buf[9];
#endif
    char new_callsign[10];
    freq_t new_offset;
    // Memory channel number being typed, 0 digits when none
    uint16_t ch_entry;
    uint8_t ch_entry_digits;
    long long ch_entry_tick;
    // Which state to return to when we exit menu
    uint8_t last_main_state;
    // Menu > Channels: 0 while the modes are listed, else the mode listed
    // plus 1 (its channels)
    uint8_t channel_mode;
    // Call history: the saved call shown, the mode listed, and the screen
    // to go back to
    uint32_t history_seq;
    uint8_t history_mode;
    uint8_t history_back;
#ifdef CONFIG_MEMCH
    // Menu > Channel edit: the slot selected in the list, its actions open
    // and the one selected, a name being typed, and what the last action
    // did; its form open, the row selected, the channel and codes edited,
    // a number being typed in a row (MF_RX, MF_TX, MF_TX_TG, else 0) and
    // its digits
    uint8_t mem_slot;
    bool mem_actions;
    uint8_t mem_action;
    char new_name[16];
    bool mem_naming;
    bool mem_delete_armed;
    const char *mem_status;
    bool mem_form;
    uint8_t mem_row;
    channel_t mem_ch;
    struct memchCodes mem_codes;
    uint8_t mem_typing;
    char mem_digits[10];
#endif
    // Tone picker: TX or RX tone, the kind selected (TP_KIND_...), whether
    // its list is open, the choice selected in it (_ui_tonePick...()),
    // digits typed to jump and when the last one was
    bool tone_pick_tx;
    uint8_t tone_pick_kind;
    bool tone_pick_list;
    uint16_t tone_pick_pos;
    char tone_pick_digits[4];
    long long tone_pick_tick;
#ifdef CONFIG_TETRA
    // Messages: the one selected or shown, 0 the newest
    uint8_t msg_sel;
    // Activity: the talkgroup selected or shown, 0 the busiest
    uint8_t activity_sel;
#endif
#ifdef CONFIG_SELFTEST
    // Self test: the page (SELFTEST_PAGE_...), the first line shown, the
    // results of the checks, and on the keys page the keys seen so far,
    // the last ones pressed and whether long
    uint8_t selftest_page;
    uint16_t selftest_scroll;
    uint8_t selftest_count;
    struct selftestItem selftest_items[SELFTEST_ITEMS];
    uint32_t selftest_keys_seen;
    uint32_t selftest_keys_last;
    bool selftest_keys_long;
#endif
#ifdef CONFIG_TETRA_CALLREC
    // A saved call's delete waiting for a second long press
    bool saved_delete_armed;
#endif
#ifdef CONFIG_TETRA
    // The calls list was opened from the menu (Menu > Saved calls), not
    // with 0 on the main screen: red goes back there
    bool calls_from_menu;
#endif
#ifdef CONFIG_SCAN
    // FM scan: running, its direction (+1 or -1), listening or stopped on a
    // signal, when it last hopped or stopped, when the squelch was last
    // open, checks in a row with the squelch open, and memory channels
    bool scan_on;
    int8_t scan_dir;
    bool scan_stopped;
    long long scan_tick;
    long long scan_heard;
    uint8_t scan_opens;
    uint16_t scan_count;
    uint8_t scan_mode;     // Mode it started in: its channels are scanned
    bool scan_switched;    // The last hop changed the mode: longer settle
    int16_t scan_from_index; // Where it started: memory channel, or ...
    channel_t scan_from;     // ... the VFO channel
    struct dualWatch dw;     // Dual-Watch (core/scan_watch.h)
#endif
#ifdef CONFIG_BCAST_FM
    // Broadcast FM screen: digits of a frequency being typed, a number or
    // arrow key waiting for its release (its long press does more), and a
    // short message ("saved P3") with when it was shown
    char bcast_digits[5];
    uint32_t bcast_pending;
    const char *bcast_note;
    long long bcast_note_tick;
#endif
#ifdef CONFIG_SPECTRUM
    // Spectrum view: the frequency in the middle and the zoom
    uint32_t spec_center;
    uint8_t spec_zoom;
    // A frequency being typed on the keypad, MHz digits then the rest
    char spec_digits[9];
#endif
#if defined(CONFIG_UI_NO_KEYBOARD)
    uint8_t macro_menu_selected;
#endif // UI_NO_KEYBOARD
}
ui_state_t;

#ifdef CONFIG_SPECTRUM
/* Spectrum view zooms (ui_modes.c): the first is the narrowest */
#define SPECTRUM_ZOOMS 8
#define SPECTRUM_ZOOM_START 3

struct spectrumSweep;

/** @return the distance between the points at a zoom, Hz. */
uint32_t _ui_spectrumStep(uint8_t zoom);

/** @return the strongest point of a sweep, or -1 before the first. */
int _ui_spectrumPeak(const struct spectrumSweep *s);
#endif

#ifdef CONFIG_SELFTEST
/* Self test pages */
enum {
    SELFTEST_PAGE_PARTS = 0, /**< Each part answers or not */
    SELFTEST_PAGE_LIVE,      /**< Signal, battery, audio levels, now */
    SELFTEST_PAGE_KEYS,      /**< Each key, lit once pressed */
    SELFTEST_PAGE_REGS,      /**< Radio chip registers */
    SELFTEST_PAGES
};

/** Draw the self test (ui_menu.c). */
void _ui_drawSelfTest(ui_state_t *ui_state);
#endif

#ifdef CONFIG_TETRA
/* Calls heard and saved, as one list (_ui_callList()) */
#define UI_CALLS_MAX 48

struct uiCall {
    uint8_t mode;      /**< enum opmode */
    uint32_t dst;      /**< Called talkgroup or radio, 0 if unknown; FM:
                            the frequency; M17: the callsign's low 32 bits */
    uint32_t src;      /**< Who talked, 0 if unknown */
    uint16_t dstHi;    /**< M17: the callsigns' high 16 bits */
    uint16_t srcHi;
    bool group;        /**< Group call */
    bool encrypted;    /**< Encryption was signalled */
    bool voice;        /**< Clear speech was heard */
    int8_t recent;     /**< Index in the recent calls, -1 if not there */
    long long tick;    /**< Last heard since power on, 0 if before */
    long long first;   /**< First heard since power on, 0 if not known */
    uint16_t heard;    /**< Transmissions heard, 0 if not known */
    bool saved;        /**< A recording is kept */
    uint32_t seq;      /**< Its number in the store */
    uint32_t frames;   /**< Its frame slots (callStore_slotUs()) */
    uint16_t year;     /**< Its start, network time; 0 if not known */
    uint16_t day;      /**< Day of the year, 0 for 1 January */
    uint32_t sec;      /**< Seconds since midnight */
    uint32_t hz;       /**< Saved: the frequency heard on, 0 if not known */
    char channel[16];  /**< Saved: the channel's name, empty in VFO */
};

/**
 * The calls of the mode listed (_ui_callListMode()), newest first. TETRA:
 * the calls heard since power on and the calls saved on the radio, as one
 * list, a saved call heard since power on the same row as its call, older
 * saved calls after. The other modes: their saved calls.
 *
 * @param out: the list.
 * @param max: room in it.
 * @return the number of calls.
 */
uint16_t _ui_callList(struct uiCall *out, uint16_t max);

/**
 * One call of _ui_callList().
 *
 * @return false if there are not that many.
 */
bool _ui_callAt(uint16_t n, struct uiCall *out);

/** @return the number of calls in _ui_callList(). */
uint16_t _ui_callCount(void);

/**
 * Build the calls list and keep ui_state->menu_selected on the call it was
 * on, when calls came in above it since.
 *
 * @return the number of calls.
 */
uint16_t _ui_callTrack(ui_state_t *ui_state);

/** The calls list is opened anew: select by row, not the last call. */
void _ui_callForget(void);

/** The mode whose calls are listed (enum opmode); TETRA at first. */
void _ui_callListMode(uint8_t mode);

/** @return the mode whose calls are listed. */
uint8_t _ui_callListModeGet(void);
#endif

/**
 * First row of a list on screen: the list scrolls only when the selection
 * would leave the screen, so moving back up moves the selection bar, not
 * the list.
 *
 * @param sel: selected row.
 * @param rows: rows on the screen.
 * @param count: rows in the list, 0 if not known.
 * @return the first row to draw.
 */
uint16_t _ui_listFirst(uint16_t sel, uint16_t rows, uint16_t count);

extern layout_t layout;
extern state_t last_state;
extern bool    macro_latched;
extern const char *menu_items[];
extern const char *settings_items[];
extern const char *display_items[];
extern const char *settings_gps_items[];
extern const char *settings_radio_items[];
extern const char *settings_m17_items[];
extern const char *settings_fm_items[];
#ifdef CONFIG_MEMCH
extern const char *settings_memory_items[];
extern const uint8_t settings_memory_num;
#endif
extern const char * settings_accessibility_items[];
#ifdef CONFIG_TETRA
extern const char *settings_tetra_items[];
extern const uint8_t settings_tetra_num;
#endif
/**
 * The Settings menu item on a row: the modes first, the one in use at the
 * top, then the rest.
 *
 * @param row: the row shown.
 * @param mode: the mode in use.
 * @return enum settingsItems.
 */
uint8_t _ui_settingsItemAt(uint8_t row, uint8_t mode);
#ifdef CONFIG_DMR_RX
extern const char *settings_dmr_items[];
extern const uint8_t settings_dmr_num;
extern const uint8_t settings_nxdn_num;
extern const uint8_t settings_p25_num;
#endif
extern const char *backup_restore_items[];

/**
 * A channel's FM tone as text: a CTCSS tone, e.g. 88.5, or a DCS code,
 * e.g. D023N (CONFIG_DCS).
 */
void _ui_toneName(char *buf, size_t len, uint8_t index, bool dcs, bool inv);

/**
 * Step an FM tone through the CTCSS tones, then (CONFIG_DCS) the DCS codes,
 * normal then inverted.
 */
void _ui_stepTone(uint8_t *index, bool *dcs, bool *inv, int step);

/*
 * Tone picker: the kind first, then its tones or codes. Every choice has a
 * position: Off, the CTCSS tones, then the DCS codes normal and inverted.
 */

enum {
    TP_KIND_OFF = 0,
    TP_KIND_CTCSS,
    TP_KIND_DCS,     //< CONFIG_DCS
    TP_KIND_DCS_INV, //< CONFIG_DCS
};

/** @return the number of choices. */
uint16_t _ui_tonePickCount(void);

/** @return the number of kinds: Off, CTCSS, with CONFIG_DCS DCS normal and
 * inverted. */
uint8_t _ui_tonePickKinds(void);

/** @return the first position of a kind. */
uint16_t _ui_tonePickStart(uint8_t kind);

/** @return the position after the last of a kind. */
uint16_t _ui_tonePickEnd(uint8_t kind);

/** @return the kind of a position. */
uint8_t _ui_tonePickKind(uint16_t pos);

/** @return the position of a channel's tone setting. */
uint16_t _ui_tonePickPos(bool enabled, uint8_t index, bool dcs, bool inv);

/** The tone setting at a position. */
void _ui_tonePickGet(uint16_t pos, bool *enabled, uint8_t *index, bool *dcs,
                     bool *inv);

/**
 * @param kind: the kind searched.
 * @param digits: digits typed: the whole Hz of a CTCSS tone, or the octal
 * digits of a DCS code.
 * @return the first position of the kind starting with them, or -1.
 */
int _ui_tonePickFind(uint8_t kind, const char *digits);

/** Draw the picker. */
void _ui_drawTonePick(ui_state_t *ui_state);
extern const char *info_items[];
extern const char *authors[];
extern const uint8_t menu_num;
extern const uint8_t settings_num;
extern const uint8_t display_num;
extern const uint8_t settings_gps_num;
extern const uint8_t settings_radio_num;

/**
 * Settings > Radio and Settings > Repeater show the items of
 * enum settingsRadioItems: Repeater the offset and its direction, Radio the
 * others.
 *
 * @param screen: SETTINGS_RADIO or SETTINGS_REPEATER.
 * @param row: the row shown.
 * @return the item, enum settingsRadioItems.
 */
uint8_t _ui_radioItemAt(uint8_t screen, uint8_t row);

/** @return the rows of Settings > Radio or Settings > Repeater */
uint8_t _ui_radioRows(uint8_t screen);

/**
 * A Radio settings row that turns a mode on or off.
 *
 * @param item: enum settingsRadioItems.
 * @return the mode, or OPMODE_NONE for another row.
 */
uint8_t _ui_radioItemMode(uint8_t item);

/** @return false for a mode turned off in Settings > Radio (never FM) */
bool _ui_modeOn(uint8_t mode);
extern const uint8_t settings_m17_num;
extern const uint8_t settings_fm_num;
extern const uint8_t settings_accessibility_num;
extern const uint8_t backup_restore_num;
extern const uint8_t info_num;
extern const uint8_t author_num;
extern const color_t color_black;
extern const color_t color_grey;
extern const color_t color_white;
extern const color_t yellow_fab413;

#ifdef CONFIG_UI_STATUS_BAR
/*
 * Status bar and soft key footer of the main screens (ui_main.c): a grey
 * bar on top with what the radio is doing (a coloured tag), the mode, the
 * signal as cellular bars coloured by how well it decodes, and the battery;
 * a dark footer naming what the green (left) and red (right) keys do.
 * The screen draws its body, telling the frame what it knows on the way,
 * then _ui_frameDraw() draws both bars over it.
 */

/** Height of the footer, and the y where it starts */
#define UI_FOOTER_H 12
#define UI_FOOTER_Y (CONFIG_SCREEN_HEIGHT - UI_FOOTER_H)

/** What the tag of the status bar says */
enum uiPill {
    UI_PILL_IDLE = 0, /* Listening */
    UI_PILL_RX,       /* Receiving, with no call to name (FM, M17) */
    UI_PILL_CALL,     /* A call the radio names */
    UI_PILL_SCAN,     /* Scanning or searching */
    UI_PILL_TX,       /* Transmitting */
    UI_PILL_NOTX,     /* PTT held where the radio may not transmit */
};

/** How well the signal decodes: the colour of the bars */
enum uiDecode {
    UI_DECODE_NONE = 0, /* A signal, but no sync: grey */
    UI_DECODE_GOOD,     /* Green */
    UI_DECODE_FAIR,     /* Amber */
    UI_DECODE_POOR,     /* Red */
    UI_DECODE_PLAIN,    /* Nothing to decode (FM): black */
};

/** The signal: S-level (0 to 11) and how well it decodes */
void _ui_frameSignal(unsigned slevel, enum uiDecode decode);

/** The decode colour of a quality from 0 to 255 (as the old DEC bar) */
enum uiDecode _ui_frameDecode(unsigned quality);

/** Raise the tag: a call, receiving, scanning (never lowers it) */
void _ui_framePill(enum uiPill pill);
/** A footer centre text clears the green and red keys' labels */
bool _ui_frameCentreFits(const char *text, const char *green,
                         const char *red);

/** A short note after the mode (a filter, a held talkgroup, VOX) */
void _ui_frameNote(const char *text, bool active);

/** The mode name, in place of the channel's mode */
void _ui_frameMode(const char *name);
/** A privacy key applies to the channel: a padlock by the mode */
void _ui_frameKeyed(void);
/** What the last main screen showed, for the PC link: a privacy key applies
 * to the channel; the channel's place in its zone ("3/12", empty none) */
extern bool ui_keyedShown;
extern char ui_zonePlaceShown[12];

/** The soft key labels, in place of the main screen's own (NULL: none) */
void _ui_frameKeys(const char *green, const char *red);

/** A short text in the middle of the footer (the squelch level) */
void _ui_frameCentre(const char *text);

/** The microphone level, 0 to 255, as a bar in the middle of the footer */
void _ui_frameMic(unsigned level);

/** Draw the status bar and the footer, and forget what was told */
void _ui_frameDraw(ui_state_t *ui_state);

/** Only the footer, with these labels (lists and menus) */
void _ui_drawFooter(const char *green, const char *red);

/** Only the status bar */
void _ui_drawStatusBar(ui_state_t *ui_state);

/**
 * A call, read from the left: what it is and how long it has been talking
 * on the first line, then who is called large, its name, who talks, and
 * at the bottom, centred under a rule, where it is heard.
 */
struct uiCallCard {
    const char *label;  /* GROUP CALL, PRIVATE CALL, EMERGENCY */
    color_t labelColor;
    const char *state;  /* 0:12, Encrypted, Ended */
    color_t stateColor;
    bool speaker;       /* A speaker before the state (voice heard) */
    bool lock;          /* A lock before the state (encrypted) */
    const char *dst;    /* G 9001, TG 1201 */
    color_t dstColor;
    const char *name;   /* Its name from the list, or NULL */
    const char *src;    /* The talker, or NULL: unknown */
    const char *place;  /* LA 1  392.51250, NAC 293  Phase 1 */
    const char *where;  /* A saved call: 462.70000  Home Channel, or NULL */
    bool plain;         /* Grey and green in white (the red alarm screen) */
    bool noMast;        /* The place line is not a place (a saved call) */
};

void _ui_drawCallCard(const struct uiCallCard *c);

/** A mode's header under the status bar: mode, filter, zone (ui_modes.c) */
void _ui_mdHeader(const char *mode, const char *filter);
/* The main screens' text from the left, not centred */
extern bool ui_left;
/* The channel number, small in a chip left of the next big line */
extern const char *ui_bigNum;
uint16_t _ui_numChip(point_t pos, fontSize_t big, const char *num);
/* The header row drew something: the body sits lower under it */
extern bool ui_headerShown;
/* The talkgroup held in D, N or P mode: "Hold 20"; false with none */
bool _ui_heldText(char *buf, size_t len);
/* The idle screen shows the held talkgroup: not on the status bar too */
void _ui_frameDropHeld(void);
/* The splash's badge (ui_main.c), its top left at x, y */
void _ui_drawBadge(uint16_t x, uint16_t y, uint16_t scale);
/* The header's filter is a held talkgroup: pink */
extern bool ui_headerHeld;

/** N and P mode's talkgroup filter in use, "TG Bus"; empty with none */
void _ui_tgFilterText(char *buf, size_t len);

/** The start screen (ui_main.c) */
void _ui_drawSplash(void);

/**
 * A line in a font, from pos.x, or centred when pos.x is 0; when it ends
 * with a frequency (MHz with 5 decimals) its last 2 digits go a size
 * smaller (ui_modes.c).
 */
void _ui_freqTailLine(point_t pos, fontSize_t font, color_t color,
                      const char *text);
#endif

/**
 * The cursor of a text typed on the keypad (ui_menu.c): blinking yellow under
 * the letter while the key's letters still cycle, then steady white where the
 * next letter goes. For one centred line, lead (e.g. "M17 #") then buf, its
 * baseline at the given y.
 */
void ui_drawTypingCursorLine(const ui_state_t *ui_state, fontSize_t font,
                             const char *lead, const char *buf,
                             uint16_t baseline);

/**
 * The same for a text wrapped left-aligned in a box, drawn from start (the
 * first line's baseline) by gfx_printBufferClipped().
 */
void ui_drawTypingCursorBox(const ui_state_t *ui_state, fontSize_t font,
                            const char *buf, point_t start, uint16_t max_x,
                            int16_t clip_top, int16_t clip_bot);

#endif /* UI_DEFAULT_H */
