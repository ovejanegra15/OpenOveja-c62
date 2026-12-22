/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 * 
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "interfaces/platform.h"
#include "core/tx_band.h"
#include "interfaces/cps_io.h"
#include "interfaces/delays.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdint.h>
#include "ui/ui_default.h"
#include "ui/splash_badge.h"
#include <string.h>
#include "ui/ui_strings.h"
#include "core/utils.h"
#include "ui/utils.h"
#include "rtx/rtx.h"

/* Room left on the top bar between its left part (status, lock) and its
 * right part (signal, battery), set by _ui_drawMainTop() */
static uint16_t topFreeLeft, topFreeRight = CONFIG_SCREEN_WIDTH;

#ifdef CONFIG_TETRA
#include "protocols/TETRA/TetraIds.h"
#include "protocols/TETRA/TetraRoam.h"
#include "protocols/TETRA/TetraActivity.h"
#include "protocols/TETRA/TetraStatus.h"
#ifdef CONFIG_DMR_RX
#include "protocols/DMR/DmrStatus.h"
#endif
#ifdef CONFIG_NXDN_RX
#include "protocols/NXDN/NxdnStatus.h"
#endif
#ifdef CONFIG_P25_RX
#include "protocols/P25/P25Status.h"
#endif
#include "protocols/TETRA/TetraCallRec.h"
#include "protocols/TETRA/TetraSpeech.h"
#ifdef CONFIG_TETRA_CALLREC
#include "protocols/TETRA/TetraCallStore.h"
#endif
#ifdef CONFIG_CHLIST
#include "core/chlist.h"
#endif

/* An SDS text stays on the main screen this long */
#define TETRA_SDS_SHOW_MS 30000
/* After a move to another cell, its location is highlighted this long */
#define TETRA_CELL_SHOW_MS 5000

/* Colours of the TETRA screens */
static const color_t tetraGroup = { 90, 200, 255, 255 };   /* Sky blue */
static const color_t tetraPlace = { 110, 220, 110, 255 };  /* Green */
static const color_t tetraStation = { 255, 255, 255, 255 }; /* White */
static const color_t tetraVoice = { 60, 255, 120, 255 };   /* Bright green */
static const color_t tetraTalk = { 255, 191, 0, 255 };     /* Amber */
static const color_t tetraMuted = { 150, 150, 150, 255 };  /* Grey */
static const color_t tetraWarn = { 255, 150, 30, 255 };    /* Orange */
static const color_t tetraText = { 255, 230, 140, 255 };   /* Light yellow */
static const color_t tetraHeld = { 255, 80, 170, 255 };    /* Pink: held */
#ifdef CONFIG_UI_STATUS_BAR
/* Not all in blue: the last caller and a private call lavender, the group
 * called white */
static const color_t tetraHeard = { 200, 150, 255, 255 }; /* Lavender */
static const color_t tetraCalled = { 255, 255, 255, 255 };
#else
#define tetraHeard tetraGroup
#define tetraCalled tetraGroup
#endif

/* The meter: a traffic light */
static const color_t tetraGood = { 60, 230, 90, 255 };
static const color_t tetraFair = { 250, 200, 40, 255 };
static const color_t tetraPoor = { 240, 60, 50, 255 };

/**
 * Traffic light colour of a reading: green from good, yellow from fair,
 * red below.
 */
static color_t _ui_tetraTraffic(unsigned value, unsigned good, unsigned fair)
{
    if (value >= good)
        return tetraGood;
    if (value >= fair)
        return tetraFair;
    return tetraPoor;
}

/* On the red alarm screen everything is white */
static bool tetraAlarmScreen;

static color_t _ui_tetraColor(color_t c)
{
    return tetraAlarmScreen ? color_white : c;
}

/**
 * Width of a text in pixels. gfx_getTextWidth() stops counting at the
 * screen width, so a text a little too wide would seem to fit: measure it
 * a few letters at a time.
 */
static uint16_t _ui_tetraTextWidth(fontSize_t font, const char *text)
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
 * An SSI as text: its name from the built-in list, else the number after
 * a prefix.
 *
 * @return false if the SSI is not known (0).
 */
static bool _ui_tetraSsiText(char *buf, size_t len, const char *prefix,
                             uint32_t ssi)
{
    if (ssi == 0)
        return false;
    if (!tetraIds_nameOf(ssi, buf, len))
        snprintf(buf, len, "%s%lu", prefix, (unsigned long)ssi);
    return true;
}

/**
 * Draw a radio mast sending a signal, as a symbol of the line font, at the
 * left of a line: a tower, a dot at its top and two arcs on either side.
 */
static void _ui_tetraDrawTower(point_t pos, color_t color)
{
    static const char *const tower[] = {
        ".#.........#.",
        "#..#.....#..#",
        "#.#..###..#.#",
        "#.#..###..#.#",
        "#..#..#..#..#",
        ".#....#....#.",
        ".....#.#.....",
        ".....#.#.....",
        "....#####....",
        "....#...#....",
        "...#.....#...",
        "...#.....#...",
        "..#.......#..",
    };
    const size_t rows = sizeof(tower) / sizeof(tower[0]);

    for (size_t y = 0; y < rows; y++) {
        for (size_t x = 0; tower[y][x] != '\0'; x++) {
            if (tower[y][x] != '#')
                continue;
            point_t px = { (uint16_t)(pos.x + x),
                           (uint16_t)(pos.y - rows + 1 + y) };
            gfx_setPixel(px, color);
        }
    }
}

/**
 * Draw a loudspeaker, as a symbol of the line font, at the left of a line.
 */
static void _ui_tetraDrawSpeaker(point_t pos, fontSize_t font, color_t color)
{
    int16_t cy = pos.y - gfx_getFontHeight(font) / 2;
    int16_t x = pos.x;

    point_t body = { (uint16_t)x, (uint16_t)(cy - 2) };
    gfx_drawRect(body, 3, 5, color, true);
    for (int i = 0; i < 4; i++) {
        point_t a = { (uint16_t)(x + 3 + i), (uint16_t)(cy - 2 - i) };
        point_t b = { (uint16_t)(x + 3 + i), (uint16_t)(cy + 2 + i) };
        gfx_drawLine(a, b, color);
    }
    // Two sound waves
    for (int w = 0; w < 2; w++) {
        int16_t wx = x + 9 + 3 * w;
        int16_t r = 2 + 2 * w;
        point_t a = { (uint16_t)wx, (uint16_t)(cy - r) };
        point_t b = { (uint16_t)wx, (uint16_t)(cy + r) };
        gfx_drawLine(a, b, color);
        point_t ta = { (uint16_t)(wx - 1), (uint16_t)(cy - r - 1) };
        point_t ba = { (uint16_t)(wx - 1), (uint16_t)(cy + r + 1) };
        gfx_setPixel(ta, color);
        gfx_setPixel(ba, color);
    }
}

/**
 * Print two pieces of text centred together on a line, each in its colour.
 */
static void _ui_print2(point_t pos, fontSize_t font, const char *a,
                       color_t ca, const char *b, color_t cb)
{
    uint16_t wa = _ui_tetraTextWidth(font, a);
    uint16_t wb = _ui_tetraTextWidth(font, b);
    int x = ((int)CONFIG_SCREEN_WIDTH - wa - wb) / 2;

    pos.x = (uint16_t)(x < 0 ? 0 : x);
    if (ui_left)
        pos.x = layout.horizontal_pad;
    gfx_print(pos, font, TEXT_ALIGN_LEFT, _ui_tetraColor(ca), "%s", a);
    pos.x += wa;
    gfx_print(pos, font, TEXT_ALIGN_LEFT, _ui_tetraColor(cb), "%s", b);
}

/**
 * Check whether a TETRA call takes over the main screen.
 */
static bool _ui_tetraCallShown(const struct tetraStatus *ts)
{
    return ts->sync && ts->call;
}

/* Line 1 in VFO mode: signal figures instead of the last call heard */
static bool tetraShowSignal;

/**
 * Switch line 1 between the last call heard and the signal figures.
 */
void _ui_tetraToggleLine1(void)
{
    tetraShowSignal = !tetraShowSignal;
}

/* Notices closed with red: the SDS and the cell move they were, by tick */
static long long tetraSdsClosed = -1;
static long long tetraMoveClosed = -1;

static bool _ui_tetraSdsShown(const struct tetraStatus *ts, long long now)
{
    return (ts->sdsSrc != 0) && (now - ts->sdsTime < TETRA_SDS_SHOW_MS)
        && (ts->sdsTime != tetraSdsClosed);
}

static bool _ui_tetraMoveShown(const struct tetraStatus *ts, long long now)
{
    return (ts->cellChanged != 0)
        && (now - ts->cellChanged < TETRA_CELL_SHOW_MS)
        && (ts->cellChanged != tetraMoveClosed);
}

/**
 * Red on the main screen: close the notice shown, the SDS on line 1 first,
 * then the cell just moved to.
 *
 * @return true if one was closed.
 */
bool _ui_tetraClosePopup(void)
{
    struct tetraStatus ts;
    tetra_getStatus(&ts);
    long long now = getTick();

    if (_ui_tetraSdsShown(&ts, now)) {
        tetraSdsClosed = ts.sdsTime;
        return true;
    }
    if (_ui_tetraMoveShown(&ts, now)) {
        tetraMoveClosed = ts.cellChanged;
        return true;
    }
    return false;
}

/**
 * Format a time since, e.g. 45s, 12m, 3h.
 */
static void _ui_tetraAge(char *buf, size_t len, long long ms)
{
    long long s = ms / 1000;

    if (s < 60)
        snprintf(buf, len, "%llds", s);
    else if (s < 3600)
        snprintf(buf, len, "%lldm", s / 60);
    else
        snprintf(buf, len, "%lldh", s / 3600);
}

/**
 * Print "prefix name suffix" into out, shortening the name until the text
 * fits a width in pixels.
 */
static void _ui_tetraFit(char *out, size_t len, fontSize_t font,
                         uint16_t width, const char *prefix, const char *name,
                         const char *suffix)
{
    int n = (int)strlen(name);

    for (;;) {
        snprintf(out, len, "%s%.*s%s", prefix, n, name, suffix);
        if (n == 0 || _ui_tetraTextWidth(font, out) <= width)
            return;
        n--;
        while (n > 0 && name[n - 1] == ' ')
            n--;
    }
}

#ifdef CONFIG_UI_STATUS_BAR
static void _ui_frameNoteHeld(void);
static void _ui_frameNoteZone(void);
#endif

/* Scrolling of a name too long for its room: still at the start, then a
 * letter at a time, still at the end, and again */
#define SCROLL_PAUSE_MS 1500
#define SCROLL_STEP_MS  300

/**
 * The first letter of a name to show, scrolled by the time, when only
 * shown letters of it fit (the rest hidden).
 */
static int _ui_scrollStart(int hidden)
{
    if (hidden <= 0)
        return 0;
    long long period = 2 * SCROLL_PAUSE_MS + (long long)hidden * SCROLL_STEP_MS;
    long long t = getTick() % period - SCROLL_PAUSE_MS;
    if (t <= 0)
        return 0;
    int start = (int)(t / SCROLL_STEP_MS);
    return start > hidden ? hidden : start;
}

/**
 * As _ui_tetraFit, but a name too long scrolls through instead of being
 * cut: the part of it shown moves on with the time.
 */
static void _ui_scrollFit(char *out, size_t len, fontSize_t font,
                          uint16_t width, const char *prefix,
                          const char *name, const char *suffix)
{
    int total = (int)strlen(name);

    _ui_tetraFit(out, len, font, width, prefix, name, suffix);
    int shown = (int)strlen(out) - (int)strlen(prefix) - (int)strlen(suffix);
    if (shown >= total || shown <= 0)
        return;

    /* As many letters as fit from where it starts now */
    int start = _ui_scrollStart(total - shown);
    int n = total - start;
    for (;;) {
        snprintf(out, len, "%s%.*s%s", prefix, n, name + start, suffix);
        if (n <= 1 || _ui_tetraTextWidth(font, out) <= width)
            return;
        n--;
    }
}

/**
 * Print "prefix name" in the top bar, in a small font: centred on the
 * screen, or as near the centre as the parts of the bar leave room for.
 * Short of room the prefix goes ("TG ", "Hold ": the colour tells),
 * then the name is shortened.
 */
static void _ui_tetraTopText(const char *prefix, const char *name,
                             color_t color)
{
#ifdef CONFIG_UI_STATUS_BAR
    /* A note on the status bar, active (amber) when not white */
    char note[40];
    snprintf(note, sizeof(note), "%s%s", prefix, name);
    _ui_frameNote(note, (color.r != 255) || (color.g != 255)
                            || (color.b != 255));
    if (strcmp(prefix, "Hold ") == 0)
        _ui_frameNoteHeld();
    if (strcmp(prefix, "Zone ") == 0)
        _ui_frameNoteZone();
    return;
#endif
    uint16_t room = (topFreeRight > topFreeLeft + 4)
                  ? topFreeRight - topFreeLeft - 4 : 0;
    point_t pos = { 0, layout.top_pos.y - 2 };
    char text[40];

    _ui_tetraFit(text, sizeof(text), FONT_SIZE_6PT, room, prefix, name, "");
    if (strlen(text) < strlen(prefix) + strlen(name))
        _ui_tetraFit(text, sizeof(text), FONT_SIZE_6PT, room, "", name, "");
    uint16_t w = gfx_getTextWidth(FONT_SIZE_6PT, text);
    /* Centred on the screen, moved only as far as the battery or the
     * lock needs */
    int x = ((int)CONFIG_SCREEN_WIDTH - w) / 2;
    if (x + w > (int)topFreeRight - 5)
        x = (int)topFreeRight - 5 - w;
    if (x < (int)topFreeLeft + 2)
        x = (int)topFreeLeft + 2;
    pos.x = (uint16_t)x;
    gfx_print(pos, FONT_SIZE_6PT, TEXT_ALIGN_LEFT, color, "%s", text);
}

/**
 * Name of a talkgroup or radio from the built-in list, or its number.
 */
static void _ui_tetraSsiName(char *buf, size_t len, uint32_t ssi, bool group)
{
    if (!tetraIds_nameOf(ssi, buf, len))
        snprintf(buf, len, "%s%lu", group ? "G " : "", (unsigned long)ssi);
}

/**
 * Name of a cell: the name of its location area from the built-in list,
 * else the channel of the list on its main carrier if there is only one
 * (without a trailing carrier number), else the location area.
 */
static void _ui_tetraCellName(uint16_t laNum, uint32_t dlFreq, char *buf,
                              size_t len)
{
    const char *la = tetraIds_laName(laNum);

    if (la != NULL) {
        snprintf(buf, len, "%s", la);
        return;
    }

    channel_t ch;
    unsigned matches = 0;
    for (uint16_t i = 0; cps_readChannel(&ch, i) == 0; i++) {
        if (ch.mode != OPMODE_TETRA || ch.rx_frequency != dlFreq)
            continue;
        if (matches++ == 0)
            snprintf(buf, len, "%s", ch.name);
    }

    if (matches == 1) {
        size_t n = strlen(buf);
        if (n > 2 && buf[n - 2] == ' ' && buf[n - 1] >= '0' && buf[n - 1] <= '9')
            buf[n - 2] = '\0';
        return;
    }

    snprintf(buf, len, "LA %u", laNum);
}

/**
 * @return true if an identity was called as a group, in the current call
 * or a recent one.
 */
static bool _ui_tetraIsGroup(uint32_t ssi)
{
    struct tetraStatus ts;
    tetra_getStatus(&ts);

    if (ts.call && ts.callDst == ssi)
        return ts.callGroup;
    for (uint8_t i = 0; i < ts.recent.count; i++) {
        if (ts.recent.entry[i].dst == ssi)
            return ts.recent.entry[i].group;
    }
    return false;
}

/**
 * TETRA direct mode: how the channel is relayed, and the network.
 */
static void _ui_formatDmo(char *buf, size_t len, const struct tetraStatus *ts)
{
    static const char *const relays[] = { "Direct", "Repeater", "Gateway",
                                          "Rep/Gate" };
    if (ts->relay == 0)
        snprintf(buf, len, "DMO %s", relays[0]);
    else
        snprintf(buf, len, "%s %u", relays[ts->relay & 3], ts->relayAddr);
}

/**
 * Where the radio is: the name of the current cell, or the network before
 * the cell is known; in direct mode, how the channel is relayed.
 */
static void _ui_tetraLocation(const struct tetraStatus *ts, char *buf,
                              size_t len)
{
    if (ts->dmo)
        _ui_formatDmo(buf, len, ts);
    else if (ts->sysinfo)
        _ui_tetraCellName(ts->la, ts->dlFreq, buf, len);
    else
        snprintf(buf, len, "%u-%u", ts->mcc, ts->mnc);
}

/**
 * Name of the channel on a frequency: the selected channel, else the first
 * of the list.
 *
 * @return false if there is none.
 */
static bool _ui_tetraChannelName(uint32_t freq, char *buf, size_t len)
{
    channel_t ch;

    // Channels can share a frequency: the selected one first
    if (last_state.channel.rx_frequency == freq
        && last_state.channel.name[0] != '\0') {
        snprintf(buf, len, "%s", last_state.channel.name);
        return true;
    }

    for (uint16_t i = 0; cps_readChannel(&ch, i) == 0; i++) {
        if (ch.rx_frequency == freq) {
            snprintf(buf, len, "%s", ch.name);
            return true;
        }
    }
    return false;
}

/**
 * Draw a right arrow, like a letter of a font of the given height, from
 * the left end of its baseline.
 *
 * @return its width.
 */
static uint16_t _ui_tetraDrawArrow(point_t pos, uint8_t height, color_t color)
{
    uint16_t size = height * 2 / 3;
    uint16_t half = size / 2;
    int16_t mid = pos.y - (height * 2 / 5);

    for (int t = -1; t <= 1; t++) {
        point_t a = { pos.x, (uint16_t)(mid + t) };
        point_t b = { (uint16_t)(pos.x + size), (uint16_t)(mid + t) };
        gfx_drawLine(a, b, color);
        point_t tip = { (uint16_t)(pos.x + size + t), (uint16_t)mid };
        point_t up = { (uint16_t)(pos.x + size - half + t),
                       (uint16_t)(mid - half) };
        point_t down = { (uint16_t)(pos.x + size - half + t),
                         (uint16_t)(mid + half) };
        gfx_drawLine(up, tip, color);
        gfx_drawLine(down, tip, color);
    }
    return size + 2;
}

/**
 * Print a large line of text, centred: a prefix (or a right arrow if it is
 * NULL), then the text, each in its colour, in the largest font up to the
 * given one that fits between the line symbols on either side.
 */
static void _ui_tetraBigLine(point_t pos, fontSize_t largest,
                             const char *prefix, color_t cp,
                             const char *text, color_t ct)
{
    static const fontSize_t fonts[] = { FONT_SIZE_16PT, FONT_SIZE_12PT,
                                        FONT_SIZE_10PT, FONT_SIZE_8PT };
    uint16_t room = CONFIG_SCREEN_WIDTH - 2 * (layout.horizontal_pad
                                               + gfx_getFontHeight(layout.line2_font)
                                               + 2);
    fontSize_t font = FONT_SIZE_8PT;
    uint16_t wp = 0, wt = 0;
    uint8_t height = 0;
    const char *num = ui_bigNum;
    ui_bigNum = NULL;
    if (ui_left) {
        room = CONFIG_SCREEN_WIDTH - 2 * layout.horizontal_pad;
        if (num != NULL)
            room -= _ui_tetraTextWidth(FONT_SIZE_6PT, num) + 11;
    }

    for (size_t i = 0; i < sizeof(fonts) / sizeof(fonts[0]); i++) {
        if (fonts[i] > largest)
            continue;
        font = fonts[i];
        height = gfx_getFontHeight(font);
        wp = (prefix != NULL) ? _ui_tetraTextWidth(font, prefix)
                              : height * 2 / 3 + 2
                                    + _ui_tetraTextWidth(font, " ");
        wt = _ui_tetraTextWidth(font, text);
        if (wp + wt <= room)
            break;
    }

    /* Too long even in the smallest font: it scrolls */
    char shown[48];
    if (wp + wt > room) {
        _ui_scrollFit(shown, sizeof(shown), font,
                      (uint16_t)(room > wp ? room - wp : 0), "", text, "");
        text = shown;
        wt = _ui_tetraTextWidth(font, text);
    }

    int x = ((int)CONFIG_SCREEN_WIDTH - wp - wt) / 2;
    pos.x = (uint16_t)(x < 0 ? 0 : x);
    if (ui_left) {
        pos.x = layout.horizontal_pad;
        if (num != NULL)
            pos.x += _ui_numChip(pos, font, num);
    }
    if (prefix != NULL)
        gfx_print(pos, font, TEXT_ALIGN_LEFT, _ui_tetraColor(cp), "%s",
                  prefix);
    else
        _ui_tetraDrawArrow(pos, height, _ui_tetraColor(cp));
    pos.x += wp;
    gfx_print(pos, font, TEXT_ALIGN_LEFT, _ui_tetraColor(ct), "%s", text);
}

/**
 * TETRA main screen when no call is shown: the station large, with the
 * frequency, channel, previous station or channel being tried below it in
 * small grey text.
 *
 * @param memory: memory mode, where the channel number is shown.
 */
/*
 * With the status bar the mode is named there: no T before the station,
 * and no mast beside it (it stays on the call screen's bottom line)
 */
#ifdef CONFIG_UI_STATUS_BAR
#define TETRA_BIG_PREFIX ""
#else
#define TETRA_BIG_PREFIX "T "
#endif

/* The idle cell screen left its small line free (no frequency): the last
 * call goes there, the talkgroup filter on line 1 (_ui_drawTetraMain) */
static bool tetraLineFree;
static bool tetraLineCall; /* The small line is the last call's */
static bool tetraLineAtSmall; /* _ui_drawTetraLine1() draws it there */
static uint16_t tetraLineY;

/** The line below the station: grey, the frequency's last 2 digits small */
static void _ui_tetraSmallLine(point_t pos, color_t color, const char *text)
{
#ifdef CONFIG_UI_STATUS_BAR
    pos.x = 0;
    _ui_freqTailLine(pos, layout.line4_font, color, text);
#else
    gfx_print(pos, layout.line4_font, TEXT_ALIGN_CENTER, color, "%s", text);
#endif
}

/* How far the idle screen's body sits lower, under the header (px) */
#ifdef CONFIG_UI_STATUS_BAR
/* Only under a header that shows something: no gap above the body */
static bool tetraHdr = true;
#define TETRA_BODY_DOWN (tetraHdr ? 10 : -4)
#else
#define TETRA_BODY_DOWN 0
#endif

static void _ui_drawTetraIdle(const struct tetraStatus *ts, bool memory)
{
    point_t big = layout.line3_pos;
    point_t small = layout.line4_pos;
    char where[CPS_STR_SIZE], text[48], freqStr[16], channel[12] = "";
    uint32_t freq = (ts->tunedHz != 0) ? ts->tunedHz
                                       : last_state.channel.rx_frequency;

#if CONFIG_SCREEN_HEIGHT > 127
    big.y -= 6;
    small.y -= 3;
#endif
#ifdef CONFIG_UI_STATUS_BAR
    /* Lower, under the header: less black at the bottom */
    big.y += TETRA_BODY_DOWN;
    small.y += TETRA_BODY_DOWN;
    /* Line 1 is the filter's, the small line the last call's unless it
     * says something else (scanning, the cell just left) */
    tetraLineFree = true;
    tetraLineCall = true;
    tetraLineY = small.y;
#endif

    snprintf(freqStr, sizeof(freqStr), "%lu.%05lu",
             (unsigned long)(freq / 1000000),
             (unsigned long)(freq % 1000000 / 10));
    /* The channel number is in the header */
    (void)memory;
    uint16_t width = CONFIG_SCREEN_WIDTH - 2 * layout.horizontal_pad;

#ifdef CONFIG_UI_STATUS_BAR
    if (ts->searching || !ts->sync)
        _ui_framePill(UI_PILL_SCAN);
#endif
    if (!ts->sync) {
        // The channel being tried, by name if it is in the list; no
        // channel number, the radio is not on that channel
        ui_bigNum = NULL;
        _ui_tetraBigLine(big, FONT_SIZE_16PT, TETRA_BIG_PREFIX, tetraMuted,
                         ts->searching ? "scanning" : "searching",
                         ts->searching ? tetraWarn : tetraMuted);
        if (_ui_tetraChannelName(freq, where, sizeof(where)))
            _ui_scrollFit(text, sizeof(text), layout.line4_font, width, "",
                          where, "");
        else
            snprintf(text, sizeof(text), "%s%s", channel, freqStr);
#ifdef CONFIG_UI_STATUS_BAR
        /* Not scanning: the last call below, not the frequency */
        if (!ts->searching)
            return;
        tetraLineCall = false;
#endif
        _ui_tetraSmallLine(small, tetraMuted, text);
        return;
    }

#ifndef CONFIG_UI_STATUS_BAR
    _ui_tetraDrawTower(big, tetraPlace);
#endif

    /* Direct mode: no cell; how the channel is relayed, and its address */
    if (ts->dmo) {
        _ui_formatDmo(text, sizeof(text), ts);
        _ui_tetraBigLine(big, FONT_SIZE_16PT, TETRA_BIG_PREFIX, tetraMuted,
                         text, tetraStation);
#ifndef CONFIG_UI_STATUS_BAR
        snprintf(text, sizeof(text), "%s%s", channel, freqStr);
        _ui_tetraSmallLine(small, tetraMuted, text);
#endif
        return;
    }

    if (!ts->sysinfo) {
        snprintf(text, sizeof(text), "%u-%u CC %u", ts->mcc, ts->mnc,
                 ts->colourCode);
        _ui_tetraBigLine(big, FONT_SIZE_16PT, TETRA_BIG_PREFIX, tetraMuted,
                         text, tetraStation);
#ifndef CONFIG_UI_STATUS_BAR
        snprintf(text, sizeof(text), "%s%s", channel, freqStr);
        _ui_tetraSmallLine(small, tetraMuted, text);
#endif
        return;
    }

    // Just moved to another cell: an arrow to it, highlighted, and where
    // from
    bool moved = _ui_tetraMoveShown(ts, getTick());

    _ui_tetraLocation(ts, where, sizeof(where));
    if (moved) {
        _ui_tetraBigLine(big, FONT_SIZE_16PT, NULL, tetraVoice, where, tetraVoice);
        char prev[CPS_STR_SIZE];
        _ui_tetraCellName(ts->prevLa, ts->prevDlFreq, prev, sizeof(prev));
        if (ts->prevDlFreq != 0)
            _ui_scrollFit(text, sizeof(text), layout.line4_font, width,
                          "from ", prev, "");
        else
            snprintf(text, sizeof(text), "%s%s", channel, freqStr);
    } else {
        _ui_tetraBigLine(big, FONT_SIZE_16PT, TETRA_BIG_PREFIX, tetraMuted,
                         where, tetraStation);
        snprintf(text, sizeof(text), "%s%s", channel, freqStr);
    }

    // Looking for a better signal (long 0), still on this cell meanwhile
    if (ts->searching && !moved) {
#ifdef CONFIG_UI_STATUS_BAR
        tetraLineCall = false;
#endif
        _ui_tetraSmallLine(small, tetraWarn, "scanning");
        return;
    }

#ifdef CONFIG_UI_STATUS_BAR
    /* No frequency: the line is the last call's (_ui_drawTetraMain) */
    if (!moved)
        return;
    tetraLineCall = false;
#endif
    _ui_tetraSmallLine(small, tetraMuted, text);

    if (ts->airEncryption)
        gfx_print(small, layout.line4_font, TEXT_ALIGN_RIGHT, tetraWarn,
                  "enc");
}

/**
 * TETRA cell or call information: from line 1 to line 4 during a call,
 * else the station large and the frequency below it.
 *
 * @param memory: memory mode, where the channel number is shown.
 */
static void _ui_drawTetraInfo(bool memory)
{
    tetraLineFree = false;
    struct tetraStatus ts;
    tetra_getStatus(&ts);

    if (_ui_tetraCallShown(&ts)) {
#ifdef CONFIG_UI_STATUS_BAR
        /*
         * Read from the left: the kind of call and how long it talks, the
         * called group large, its name and who talks; the cell and the
         * carrier at the bottom
         */
        char dst[24], name[32] = "", src[32], place[48], state[24];
        bool group = ts.callGroup;
        _ui_framePill(UI_PILL_CALL);
        if (ts.callDst != 0) {
            snprintf(dst, sizeof(dst), "%s%lu", group ? "G " : "",
                     (unsigned long)ts.callDst);
            if (!tetraIds_nameOf(ts.callDst, name, sizeof(name)))
                name[0] = '\0';
        } else {
            snprintf(dst, sizeof(dst), "%s-", group ? "G " : "");
        }
        bool talker = _ui_tetraSsiText(src, sizeof(src), "",
                                       ts.talker ? ts.talker : ts.lastTalker);

        char cell[CPS_STR_SIZE];
        uint32_t hz = (ts.followHz != 0) ? ts.followHz
                    : (ts.tunedHz != 0)  ? ts.tunedHz
                                         : last_state.channel.rx_frequency;
        _ui_tetraLocation(&ts, cell, sizeof(cell));
        snprintf(place, sizeof(place), "%.24s  %lu.%05lu", cell,
                 (unsigned long)(hz / 1000000),
                 (unsigned long)(hz % 1000000 / 10));

        struct uiCallCard c = {
            .label = ts.callAlarm ? "ALARM CALL" :
                     group        ? "GROUP CALL" :
                                    "PRIVATE CALL",
            .labelColor = _ui_tetraColor(group ? tetraGroup : tetraHeard),
            .dst = dst,
            .dstColor = _ui_tetraColor(tetraCalled),
            .name = name,
            .src = talker ? src : NULL,
            .place = place,
            .plain = tetraAlarmScreen,
        };
        if (ts.callEncrypted) {
            c.state = "Encrypted";
            c.stateColor = _ui_tetraColor(tetraWarn);
            c.lock = true;
        } else if (ts.voice) {
            long long talk = (getTick() - ts.txStart) / 1000;
            snprintf(state, sizeof(state), "%lld:%02lld", talk / 60,
                     talk % 60);
            c.state = state;
            c.stateColor = _ui_tetraColor(tetraTalk);
            c.speaker = true;
        } else {
            c.state = "Idle";
            c.stateColor = _ui_tetraColor(tetraMuted);
        }
        _ui_drawCallCard(&c);
        return;
#endif
        /*
         * Four lines of call information: the called group large, then
         * who talks, where and for how long, kept clear of the meter
         */
        point_t l1 = layout.line1_pos, l2 = layout.line2_pos;
        point_t l3 = layout.line3_pos, l4 = layout.line4_pos;
#if CONFIG_SCREEN_HEIGHT > 127
        l1.y += 3;
        l2.y += 1;
        l3.y -= 1;
        l4.y -= 3;
#endif
        char text[32];

        // Called group or individual
        point_t sym = l1;
        sym.y -= (gfx_getFontHeight(FONT_SIZE_12PT)
                  - gfx_getFontHeight(layout.line1_font)) / 2;
        gfx_drawSymbol(sym, layout.line1_symbol_size, TEXT_ALIGN_LEFT,
                       _ui_tetraColor(tetraGroup), SYMBOL_CALL_RECEIVED);
        if (!_ui_tetraSsiText(text, sizeof(text), ts.callGroup ? "G " : "",
                              ts.callDst))
            snprintf(text, sizeof(text), "%s-", ts.callGroup ? "G " : "");
        _ui_tetraBigLine(l1, FONT_SIZE_12PT, "", tetraGroup, text,
                         tetraGroup);

        // Talking party
        gfx_drawSymbol(l2, layout.line2_symbol_size, TEXT_ALIGN_LEFT,
                       _ui_tetraColor(color_white), SYMBOL_CALL_MADE);
        if (_ui_tetraSsiText(text, sizeof(text), "",
                             ts.talker ? ts.talker : ts.lastTalker))
            gfx_print(l2, layout.line2_font, TEXT_ALIGN_CENTER,
                      _ui_tetraColor(color_white), "%s", text);
        else
            gfx_print(l2, layout.line2_font, TEXT_ALIGN_CENTER,
                      _ui_tetraColor(tetraMuted), "unknown");

        // Cell, and the traffic carrier the call was followed to, small
        char where[CPS_STR_SIZE];
        _ui_tetraLocation(&ts, where, sizeof(where));
        _ui_tetraDrawTower(l3, _ui_tetraColor(tetraPlace));
        if (ts.followHz != 0) {
            char carrier[16];
            snprintf(carrier, sizeof(carrier), " %lu.%04lu",
                     (unsigned long)(ts.followHz / 1000000),
                     (unsigned long)(ts.followHz % 1000000 / 100));
            // Centred if it can be, else from the right of the symbol
            uint16_t left = layout.horizontal_pad
                          + gfx_getFontHeight(layout.line3_font) + 4;
            uint16_t wc = _ui_tetraTextWidth(FONT_SIZE_6PT, carrier);
            _ui_scrollFit(text, sizeof(text), layout.line3_font,
                          CONFIG_SCREEN_WIDTH - left - layout.horizontal_pad
                              - wc,
                          "", where, "");
            uint16_t wt = _ui_tetraTextWidth(layout.line3_font, text);
            int x = ((int)CONFIG_SCREEN_WIDTH - wt - wc) / 2;
            point_t pos = { (uint16_t)(x < left ? left : x), l3.y };
            gfx_print(pos, layout.line3_font, TEXT_ALIGN_LEFT,
                      _ui_tetraColor(tetraStation), "%s", text);
            pos.x += wt;
            gfx_print(pos, FONT_SIZE_6PT, TEXT_ALIGN_LEFT,
                      _ui_tetraColor(tetraMuted), "%s", carrier);
        } else {
            gfx_print(l3, layout.line3_font, TEXT_ALIGN_CENTER,
                      _ui_tetraColor(tetraStation), "%s", where);
        }

        // Call state
        if (ts.callEncrypted) {
            gfx_drawSymbol(l4, layout.line4_symbol_size, TEXT_ALIGN_LEFT,
                           _ui_tetraColor(tetraWarn), SYMBOL_LOCK);
            gfx_print(l4, layout.line4_font, TEXT_ALIGN_CENTER,
                      _ui_tetraColor(tetraWarn), "Encrypted");
        } else if (ts.voice) {
            // Length of the current transmission
            long long talk = (getTick() - ts.txStart) / 1000;
            _ui_tetraDrawSpeaker(l4, layout.line4_font,
                                 _ui_tetraColor(tetraTalk));
            gfx_print(l4, layout.line4_font, TEXT_ALIGN_CENTER,
                      _ui_tetraColor(tetraTalk), "%lld:%02lld",
                      talk / 60, talk % 60);
        } else {
            gfx_print(l4, layout.line4_font, TEXT_ALIGN_CENTER,
                      _ui_tetraColor(tetraMuted), "Idle");
        }
        return;
    }

    static char num[8];
    /* Scanning or searching: not on the channel, so no number */
    if (memory && ui_left && ts.sync && !ts.searching) {
        snprintf(num, sizeof(num), "%u", last_state.channel_number);
        ui_bigNum = num;
    }
    _ui_drawTetraIdle(&ts, memory);
    ui_bigNum = NULL;
#ifdef CONFIG_UI_STATUS_BAR
    /* The detail line: the frequency (in VFO mode, or always with Show
     * freq) or the network, then the colour code, cell load and
     * neighbours as they fit; the frequency correction on the right,
     * green while it is measuring */
    {
        char d[48] = "", r[16] = "";
        point_t pos = { layout.horizontal_pad, (uint16_t)(tetraLineY + 13) };
        uint16_t room = CONFIG_SCREEN_WIDTH - 2 * layout.horizontal_pad;
        bool afcWorking = false;
#ifdef CONFIG_TETRA_AFC
        if (ts.sync || ts.tunedHz != 0) {
            if (last_state.settings.tetraAfcOff)
                snprintf(r, sizeof(r), "AFC off");
            else
                snprintf(r, sizeof(r), "AFC %+ld",
                         (long)tetra_afcHz(&afcWorking));
        }
#endif
        if (r[0])
            room -= (uint16_t)(gfx_getTextWidth(FONT_SIZE_6PT, r) + 8);

        size_t n = 0;
        if (!memory || last_state.settings.tetraFreqAlways) {
            uint32_t hz = (ts.tunedHz != 0) ? ts.tunedHz
                                            : last_state.channel.rx_frequency;
            n = (size_t)snprintf(d, sizeof(d), "%lu.%05lu",
                                 (unsigned long)(hz / 1000000),
                                 (unsigned long)(hz % 1000000 / 10));
        }
        if (ts.sync && ts.dmo) {
            if (n == 0)
                snprintf(d, sizeof(d), "Direct mode");
        } else if (ts.sync && ts.cell) {
            static const char *const load[] = { "", "low", "med", "high" };
            char seg[4][16];
            uint8_t k = 0;
            if (n == 0)
                snprintf(seg[k++], 16, "%u-%u", ts.mcc, ts.mnc);
            snprintf(seg[k++], 16, "CC %u", ts.colourCode);
            if (ts.load > 0 && ts.load < 4)
                snprintf(seg[k++], 16, "%s", load[ts.load]);
            if (ts.nNeighbours > 0)
                snprintf(seg[k++], 16, "%u nb", ts.nNeighbours);
            /* As many as fit, in order */
            for (uint8_t i = 0; i < k; i++) {
                char t[48];
                snprintf(t, sizeof(t), "%s%s%s", d, d[0] ? "  " : "", seg[i]);
                if (gfx_getTextWidth(FONT_SIZE_6PT, t) > room)
                    break;
                memcpy(d, t, sizeof(d));
            }
        }
        if (d[0])
            gfx_print(pos, FONT_SIZE_6PT, TEXT_ALIGN_LEFT,
                      _ui_tetraColor(tetraMuted), "%s", d);
        if (r[0]) {
            pos.x = CONFIG_SCREEN_WIDTH - layout.horizontal_pad
                  - gfx_getTextWidth(FONT_SIZE_6PT, r);
            gfx_print(pos, FONT_SIZE_6PT, TEXT_ALIGN_LEFT,
                      _ui_tetraColor(afcWorking ? tetraVoice : tetraMuted),
                      "%s", r);
        }
    }
#endif
#ifdef CONFIG_UI_STATUS_BAR
    /* The header: TETRA and the channel number, the talkgroup filter,
     * the zone (_ui_mdHeader) */
    {
        char mode[20], filt[32] = "";
        /* The mode is on the status bar; with text from the left the
         * channel number is a chip by the big line */
        if (memory && ui_left)
            mode[0] = '\0';
        else if (memory)
            snprintf(mode, sizeof(mode), "Ch %u", last_state.channel_number);
        else
            mode[0] = '\0';
        if (tetraIds_held() == 0 && tetraIds_filterCount() > 1) {
            size_t f = tetraIds_selectedFilter();
            if (f != 0 && f < tetraIds_filterCount()
                && tetraIds_filterApplies(f))
                snprintf(filt, sizeof(filt), "TG %s", tetraIds_filterName(f));
        }
        /* With the small line free the filter is on line 1 instead */
        _ui_mdHeader(mode, tetraLineFree ? "" : filt);
    }
#endif
}

/**
 * TETRA line 1, when no call is shown: the last SDS, its sender named and
 * its text scrolling, else the last call heard or the demodulator figures.
 */
static void _ui_drawTetraLine1(ui_state_t *ui_state)
{
    struct tetraStatus ts;
    tetra_getStatus(&ts);

    if (_ui_tetraCallShown(&ts))
        return;

    long long now = getTick();
    if (_ui_tetraSdsShown(&ts, now)) {
        // Sender named as in the calls, held on the left, in white
        char sender[24], label[32];
        uint16_t width = CONFIG_SCREEN_WIDTH - 2 * layout.horizontal_pad;
        _ui_tetraSsiName(sender, sizeof(sender), ts.sdsSrc, false);
        _ui_tetraFit(label, sizeof(label), layout.line1_font, width / 2, "",
                     sender, ":");
        uint16_t wl = _ui_tetraTextWidth(layout.line1_font, label)
                    + _ui_tetraTextWidth(layout.line1_font, " ");
        point_t pos = layout.line1_pos;
        gfx_print(pos, layout.line1_font, TEXT_ALIGN_LEFT, color_white, "%s",
                  label);

        // The text scrolls in yellow in the rest of the line: as many
        // letters as fit, about, then trimmed to fit
        char text[72], msg[32];
        uint16_t room = width - wl;
        size_t window = room / _ui_tetraTextWidth(layout.line1_font, "0");
        if (window > sizeof(msg) - 1)
            window = sizeof(msg) - 1;
        if (window < 1)
            window = 1;
        snprintf(text, sizeof(text), "%s   ", ts.sds);
        scrollTextPeek(text, msg, window + 1,
                       ui_state->m17_meta_text_scroll_position);
        if (now - ui_state->m17_meta_text_last_scroll_tick >= 100) {
            scrollTextAdvance(text, window + 1,
                              &ui_state->m17_meta_text_scroll_position);
            ui_state->m17_meta_text_last_scroll_tick = now;
        }
        size_t n = strlen(msg);
        while (n > 0 && _ui_tetraTextWidth(layout.line1_font, msg) > room)
            msg[--n] = '\0';
        pos.x += wl;
        gfx_print(pos, layout.line1_font, TEXT_ALIGN_LEFT, tetraText, "%s",
                  msg);
        return;
    }

    ui_state->m17_meta_text_scroll_position = 0;

    // The last call heard (Settings > TETRA > Last call), unless switched
    // to the signal figures
    if (!tetraShowSignal && last_state.settings.tetraLastCallOff)
        return;
    if (!tetraShowSignal && ts.recent.count > 0) {
        const struct tetraCallEntry *e = &ts.recent.entry[0];
        uint32_t ssi = (e->dst != 0) ? e->dst : e->src;
        char name[24], age[16], suffix[24];
        _ui_tetraSsiName(name, sizeof(name), ssi, (e->dst != 0) && e->group);
        _ui_tetraAge(age, sizeof(age), now - e->time);
        snprintf(suffix, sizeof(suffix), " %s ago", age);
        /* The held talkgroup in its own colour */
        const color_t heard = (ssi == tetraIds_held()) ? tetraHeld : tetraHeard;

        uint16_t width = CONFIG_SCREEN_WIDTH - 2 * layout.horizontal_pad;
        uint16_t ws = _ui_tetraTextWidth(layout.line1_font, suffix);
        uint16_t wn = _ui_tetraTextWidth(layout.line1_font, name);
        if (wn + ws <= width) {
            // The name in the talkgroup colour, the age in grey, centred
            _ui_print2(layout.line1_pos, layout.line1_font, name, heard,
                       suffix, tetraMuted);
            return;
        }

        // Too long: the age held on the right, the name scrolling in the
        // rest of the line, from the start again for another call
        static uint32_t scrollSsi;
        static size_t scrollPos;
        static long long scrollTick;
        if (ssi != scrollSsi) {
            scrollSsi = ssi;
            scrollPos = 0;
            scrollTick = now;
        }
        uint16_t room = width - ws;
        // As many letters as fit, by the name's own average letter width
        size_t window = (size_t)room * strlen(name) / wn;
        char shown[24];
        if (window > sizeof(shown) - 1)
            window = sizeof(shown) - 1;
        if (window < 1)
            window = 1;
        scrollTextPeek(name, shown, window + 1, scrollPos);
        if (now - scrollTick >= 250) {
            scrollTextAdvance(name, window + 1, &scrollPos);
            scrollTick = now;
        }
        size_t n = strlen(shown);
        while (n > 0 && _ui_tetraTextWidth(layout.line1_font, shown) > room)
            shown[--n] = '\0';

        point_t pos = layout.line1_pos;
        pos.x = layout.horizontal_pad;
        gfx_print(pos, layout.line1_font, TEXT_ALIGN_LEFT,
                  _ui_tetraColor(heard), "%s", shown);
        pos.x = layout.horizontal_pad + width - ws;
        gfx_print(pos, layout.line1_font, TEXT_ALIGN_LEFT,
                  _ui_tetraColor(tetraMuted), "%s", suffix);
        return;
    }

    uint16_t width = CONFIG_SCREEN_WIDTH - 2 * layout.horizontal_pad;
    if (!tetraShowSignal && tetraLineAtSmall) {
        /* Nothing heard yet */
        {
            point_t at = layout.line1_pos;
            if (ui_left)
                at.x = layout.horizontal_pad;
            gfx_print(at, layout.line1_font,
                      ui_left ? TEXT_ALIGN_LEFT : TEXT_ALIGN_CENTER,
                      _ui_tetraColor(tetraMuted), "No calls yet");
        }
        return;
    }
    if (!tetraShowSignal) {
        /*
         * Nothing heard yet: what the radio hears, in words. No signal, a
         * signal it cannot lock to, or a cell with no calls yet and how
         * well it decodes (good, fair or poor, as the DEC bar)
         */
        unsigned slevel = rssiToSlevel(last_state.rssi);
        if (ts.sync) {
            /*
             * Good, fair or poor, held: a level changes only once the phase
             * error is 3 points past its boundary (15 and 30 %) and has
             * stayed there 2 s, so that a signal on the edge does not flash
             * between two
             */
            static uint8_t level;
            static uint8_t want;
            static long long wantSince;
            const uint16_t edge[2] = { 15, 30 };
            uint8_t raw = level;
            while (raw > 0 && ts.phaseErr + 3 <= edge[raw - 1])
                raw--;
            while (raw < 2 && ts.phaseErr >= edge[raw] + 3)
                raw++;
            static long long drawnAt;
            if (now - drawnAt > 1000) {
                /* Not shown just before: straight to the level heard */
                level = raw;
                want = raw;
            }
            drawnAt = now;
            if (raw == level) {
                want = level;
            } else if (raw != want) {
                want = raw;
                wantSince = now;
            } else if (now - wantSince >= 2000) {
                level = want;
            }
            static const char *const words[3] = { "signal good", "signal fair",
                                                  "signal poor" };
            const color_t colors[3] = { tetraGood, tetraFair, tetraPoor };
            /* Nothing heard yet: line 1 stays clear (the bars show the
             * signal) */
            (void)words;
            (void)colors;
        } else if (slevel >= 2) {
            char sig[16];
            snprintf(sig, sizeof(sig), "Signal S%u", slevel);
            _ui_print2(layout.line1_pos, layout.line1_font, sig, tetraWarn,
                       ", not TETRA", tetraMuted);
        } else {
            gfx_print(layout.line1_pos, layout.line1_font, TEXT_ALIGN_CENTER,
                      _ui_tetraColor(tetraMuted), "No signal");
        }
        return;
    }

    /*
     * Signal figures (toggled on the keypad): phase error, carrier offset,
     * sample blocks lost and resyncs, shortened until they fit as the
     * counters grow (gfx_print() does not clip)
     */
    char demod[4][48];
    snprintf(demod[0], sizeof(demod[0]), "Err %u%%  Off %+dHz  Lost %u  Rs %u",
             ts.phaseErr, ts.carrierHz, ts.overruns, ts.resyncs);
    snprintf(demod[1], sizeof(demod[1]), "Err %u%%  Off %+dHz  Lost %u",
             ts.phaseErr, ts.carrierHz, ts.overruns);
    snprintf(demod[2], sizeof(demod[2]), "Err %u%%  Off %+dHz", ts.phaseErr,
             ts.carrierHz);
    snprintf(demod[3], sizeof(demod[3]), "Err %u%%", ts.phaseErr);
    size_t i = 0;
    while (i < 3 && gfx_getTextWidth(layout.line1_font, demod[i]) > width)
        i++;
    gfx_print(layout.line1_pos, layout.line1_font, TEXT_ALIGN_CENTER,
              _ui_tetraColor(tetraMuted), "%s", demod[i]);
}

/**
 * TETRA main screen, in VFO or memory mode: the call, else line 1 and the
 * station.
 */
static void _ui_drawTetraMain(ui_state_t *ui_state, bool memory)
{
    _ui_drawTetraInfo(memory);
    /* Line 1 a little lower: room for the header above it */
#if defined(CONFIG_UI_STATUS_BAR) && defined(CONFIG_CHLIST)
    /* The header is empty on a channel (its number is by the name) with
     * no zones and nothing held */
    tetraHdr = !ui_left
             || (last_state.ui_screen == MAIN_MEM && last_state.bank_enabled
                 && chlist_zoneName(last_state.bank) != NULL);
#endif
    const int16_t down = tetraHdr ? 17 : 0;
    layout.line1_pos.y = (uint16_t)(layout.line1_pos.y + down);
    if (tetraLineFree) {
        /* Above the cell: the last call, else "No calls yet" */
        tetraLineAtSmall = true;
        _ui_drawTetraLine1(ui_state);
        tetraLineAtSmall = false;
        /* Below it, where the frequency was: the talkgroup filter, else
         * all talkgroups (not while that line says something else) */
        if (tetraLineCall) {
            char filt[32] = "";
            color_t c = tetraMuted;
            if (tetraIds_held() == 0 && tetraIds_filterCount() > 1) {
                size_t f = tetraIds_selectedFilter();
                if (f != 0 && f < tetraIds_filterCount()
                    && tetraIds_filterApplies(f)) {
                    snprintf(filt, sizeof(filt), "TG %s",
                             tetraIds_filterName(f));
                    c = (color_t){ 245, 181, 36, 255 };
                }
            }
            if (tetraIds_held() != 0) {
                /* Held: in place of the filter, pink as on the calls */
                char name[24];
                _ui_tetraSsiName(name, sizeof(name), tetraIds_held(),
                                 _ui_tetraIsGroup(tetraIds_held()));
                snprintf(filt, sizeof(filt), "Hold %s", name);
                c = tetraHeld;
                _ui_frameDropHeld();
            } else if (filt[0] == '\0')
                snprintf(filt, sizeof(filt), "All talkgroups");
            size_t len = strlen(filt);
            while (len > 0
                   && _ui_tetraTextWidth(layout.line4_font, filt)
                          > CONFIG_SCREEN_WIDTH - 2 * layout.horizontal_pad)
                filt[--len] = '\0';
            point_t pos = { layout.horizontal_pad, tetraLineY };
            gfx_print(pos, layout.line4_font,
                      ui_left ? TEXT_ALIGN_LEFT : TEXT_ALIGN_CENTER,
                      _ui_tetraColor(c), "%s", filt);
        }
    } else {
        _ui_drawTetraLine1(ui_state);
    }
    layout.line1_pos.y = (uint16_t)(layout.line1_pos.y - down);
}

#ifdef CONFIG_TETRA_CALLREC
/** A day of the year as "Nov 19" */
static void _ui_tetraDate(char *buf, size_t len, uint16_t year, uint16_t day)
{
    static const char *names[12] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                     "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };
    static const uint8_t days[12] = { 31, 28, 31, 30, 31, 30,
                                      31, 31, 30, 31, 30, 31 };
    bool leap = (year % 4 == 0) && (year % 100 != 0 || year % 400 == 0);
    unsigned m = 0;

    while (m < 11) {
        unsigned d = days[m] + (m == 1 && leap);
        if (day < d)
            break;
        day -= d;
        m++;
    }
    snprintf(buf, len, "%s %u", names[m], day + 1);
}

/**
 * How long ago a saved call was heard, if it was today: from when it was
 * recorded if that was since power on, else from the network's clock.
 *
 * @return false if not known, or a day or more ago.
 */
static bool _ui_tetraSavedAge(char *buf, size_t len,
                              const struct callStoreInfo *ci)
{
    long long tick;
    long long s = -1;

    if (tetraCallRec_heardAt(ci->seq, &tick)) {
        s = (getTick() - tick) / 1000;
    } else if (ci->year != 0) {
        uint16_t year, day;
        uint32_t sec;
        bool local;
        if (tetraStatus_timeNow(&year, &day, &sec, &local)) {
            long long days = (long long)day - ci->dayOfYear;
            if (year == ci->year + 1)
                days += (ci->year % 4 == 0) ? 366 : 365;
            else if (year != ci->year)
                return false;
            s = days * 86400 + (long long)sec - ci->secOfDay;
        }
    }
    if (s < 0 || s >= 86400)
        return false;

    if (s < 60)
        snprintf(buf, len, "just now");
    else if (s < 3600)
        snprintf(buf, len, "%lld min ago", s / 60);
    else
        snprintf(buf, len, "%lld h ago", s / 3600);
    return true;
}

#endif

/**
 * Talk time: 0:45, 12:03, 1:02:03.
 */
static void _ui_activityTime(char *buf, size_t len, uint32_t ms)
{
    uint32_t s = ms / 1000;

    if (s < 3600)
        snprintf(buf, len, "%lu:%02lu", (unsigned long)(s / 60),
                 (unsigned long)(s % 60));
    else
        snprintf(buf, len, "%lu:%02lu:%02lu", (unsigned long)(s / 3600),
                 (unsigned long)(s / 60 % 60), (unsigned long)(s % 60));
}

/** Calls and when last heard: "12 calls, 3m ago" or "talking now" */
static void _ui_activityLine(char *buf, size_t len,
                             const struct tetraActivityEntry *e,
                             long long now)
{
    char age[12];

    if (e->talking) {
        snprintf(buf, len, "%u call%s, talking now", e->calls,
                 e->calls == 1 ? "" : "s");
        return;
    }
    _ui_tetraAge(age, sizeof(age), now - e->last);
    snprintf(buf, len, "%u call%s, %s ago", e->calls,
             e->calls == 1 ? "" : "s", age);
}

/**
 * Activity: talkgroups and radios called since power on, the busiest
 * first, with their talk time. Menu > Activity.
 */
void _ui_drawTetraActivity(ui_state_t *ui_state)
{
    const uint16_t rowH = layout.menu_h + 9;
    uint8_t count = tetraStatus_activityCount();
    long long now = getTick();

    gfx_clearScreen();
    gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER, color_white,
              "Activity");
    if (count == 0) {
        gfx_print(layout.line2_pos, layout.line2_font, TEXT_ALIGN_CENTER,
                  color_white, "None yet");
        gfx_print(layout.line3_pos, FONT_SIZE_6PT, TEXT_ALIGN_CENTER,
                  tetraMuted, "calls heard since power on");
        return;
    }

    uint16_t rows = (CONFIG_SCREEN_HEIGHT - layout.line1_pos.y + layout.menu_h)
                  / rowH;
    if (rows == 0)
        rows = 1;
    if (ui_state->activity_sel >= count)
        ui_state->activity_sel = count - 1;
    uint8_t sel = ui_state->activity_sel;
    uint8_t first = (uint8_t)_ui_listFirst(sel, rows, count);
    point_t pos = layout.line1_pos;

    for (uint8_t n = first; n < count && n < first + rows; n++) {
        struct tetraActivityEntry e;
        if (!tetraStatus_activity(n, &e))
            break;
        bool selected = n == sel;
        color_t ink = selected ? color_black : color_white;
        color_t small = selected ? color_black
                      : e.talking ? tetraVoice
                                  : tetraMuted;
        char name[24], talk[12], fitted[32], line[40];

        if (selected) {
            point_t bar = { 0, (uint16_t)(pos.y - layout.menu_h + 3) };
            gfx_drawRect(bar, CONFIG_SCREEN_WIDTH, rowH, color_white, true);
        }

        _ui_activityTime(talk, sizeof(talk), e.talkMs);
        point_t right = { layout.horizontal_pad, pos.y };
        gfx_print(right, layout.menu_font, TEXT_ALIGN_RIGHT, ink, "%s", talk);
        uint16_t room = CONFIG_SCREEN_WIDTH - 2 * layout.horizontal_pad - 6
                      - _ui_tetraTextWidth(layout.menu_font, talk);
        _ui_tetraSsiName(name, sizeof(name), e.dst, e.group);
        _ui_tetraFit(fitted, sizeof(fitted), layout.menu_font, room, "", name,
                     "");
        point_t left = { layout.horizontal_pad, pos.y };
        gfx_print(left, layout.menu_font, TEXT_ALIGN_LEFT, ink, "%s", fitted);

        _ui_activityLine(line, sizeof(line), &e, now);
        point_t sub = { layout.horizontal_pad, (uint16_t)(pos.y + 9) };
        gfx_print(sub, FONT_SIZE_6PT, TEXT_ALIGN_LEFT, small, "%s", line);
        pos.y += rowH;
    }
}

/**
 * One talkgroup's activity: talk time, calls, transmissions, and a bar for
 * the talk time of each of the last 24 hours.
 */
void _ui_drawTetraActivityDetail(ui_state_t *ui_state)
{
    struct tetraActivityEntry e;
    char name[24], fitted[32], talk[12], line[40];
    uint16_t width = CONFIG_SCREEN_WIDTH - 2 * layout.horizontal_pad;
    long long now = getTick();

    gfx_clearScreen();
    if (!tetraStatus_activity(ui_state->activity_sel, &e)) {
        gfx_print(layout.line2_pos, layout.line2_font, TEXT_ALIGN_CENTER,
                  color_white, "Gone");
        return;
    }

    _ui_tetraSsiName(name, sizeof(name), e.dst, e.group);
    _ui_scrollFit(fitted, sizeof(fitted), layout.top_font, width, "", name,
                  "");
    gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
              e.group ? tetraGroup : color_white, "%s", fitted);

    point_t pos = { layout.horizontal_pad, layout.line1_pos.y };
    _ui_activityTime(talk, sizeof(talk), e.talkMs);
    gfx_print(pos, layout.menu_font, TEXT_ALIGN_LEFT, color_white,
              "Talk time %s", talk);

    pos.y += 11;
    snprintf(line, sizeof(line), "%u call%s, %u transmission%s", e.calls,
             e.calls == 1 ? "" : "s", e.talks, e.talks == 1 ? "" : "s");
    gfx_print(pos, FONT_SIZE_6PT, TEXT_ALIGN_LEFT, tetraMuted, "%s", line);

    pos.y += 9;
    if (e.talking) {
        gfx_print(pos, FONT_SIZE_6PT, TEXT_ALIGN_LEFT, tetraVoice,
                  "Talking now");
    } else {
        char age[12];
        _ui_tetraAge(age, sizeof(age), now - e.last);
        gfx_print(pos, FONT_SIZE_6PT, TEXT_ALIGN_LEFT, tetraMuted,
                  "Last heard %s ago", age);
    }

    /* The last 24 hours, the oldest on the left, scaled to the busiest
     * hour, at least 5 minutes */
    uint16_t labelY = CONFIG_SCREEN_HEIGHT - 2;
    uint16_t base = labelY - 9;
    uint16_t top = pos.y + 6;
    uint16_t height = (base > top) ? base - top : 1;
    uint16_t barW = width / TETRA_ACTIVITY_HOURS;
    uint16_t left = layout.horizontal_pad
                  + (width - barW * TETRA_ACTIVITY_HOURS) / 2;
    uint16_t peak = 300;

    for (unsigned k = 0; k < TETRA_ACTIVITY_HOURS; k++)
        if (e.hourSec[k] > peak)
            peak = e.hourSec[k];

    point_t axis = { left, base };
    gfx_drawRect(axis, barW * TETRA_ACTIVITY_HOURS, 1, tetraMuted, true);
    for (unsigned k = 0; k < TETRA_ACTIVITY_HOURS; k++) {
        uint16_t sec = e.hourSec[k];
        if (sec == 0)
            continue;
        uint16_t h = (uint16_t)((uint32_t)sec * height / peak);
        if (h == 0)
            h = 1;
        point_t bar = { (uint16_t)(left + (TETRA_ACTIVITY_HOURS - 1 - k) * barW),
                        (uint16_t)(base - h) };
        gfx_drawRect(bar, barW > 1 ? barW - 1 : 1, h,
                     k == 0 ? tetraTalk : tetraGroup, true);
    }

    point_t l = { left, labelY };
    gfx_print(l, FONT_SIZE_6PT, TEXT_ALIGN_LEFT, tetraMuted, "24h ago");
    point_t r = { layout.horizontal_pad, labelY };
    gfx_print(r, FONT_SIZE_6PT, TEXT_ALIGN_RIGHT, tetraMuted, "now");
    snprintf(line, sizeof(line), "%u/%u", ui_state->activity_sel + 1,
             tetraStatus_activityCount());
    point_t c = { 0, labelY };
    gfx_print(c, FONT_SIZE_6PT, TEXT_ALIGN_CENTER, tetraMuted, "%s", line);
}

/**
 * Messages (SDS) received, newest first: on each, the sender and how long
 * ago, then the start of the text. Menu > Messages.
 */
void _ui_drawTetraMessages(ui_state_t *ui_state)
{
    const uint16_t rowH = layout.menu_h + 9;
    uint8_t count = tetraStatus_messageCount();
    long long now = getTick();

    gfx_clearScreen();
    gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER, color_white,
              "Messages");
    if (count == 0) {
        gfx_print(layout.line2_pos, layout.line2_font, TEXT_ALIGN_CENTER,
                  color_white, "None yet");
        gfx_print(layout.line3_pos, FONT_SIZE_6PT, TEXT_ALIGN_CENTER,
                  tetraMuted, "text and status messages heard");
        return;
    }

    uint16_t rows = (CONFIG_SCREEN_HEIGHT - layout.line1_pos.y + layout.menu_h)
                  / rowH;
    if (rows == 0)
        rows = 1;
    uint8_t sel = ui_state->msg_sel;
    uint8_t first = (uint8_t)_ui_listFirst(sel, rows, count);
    point_t pos = layout.line1_pos;

    for (uint8_t n = first; n < count && n < first + rows; n++) {
        struct tetraMessage m;
        if (!tetraStatus_message(n, &m))
            break;
        bool selected = n == sel;
        color_t ink = selected ? color_black : color_white;
        color_t small = selected ? color_black : tetraMuted;
        char name[24], age[12], fitted[32];

        if (selected) {
            point_t bar = { 0, (uint16_t)(pos.y - layout.menu_h + 3) };
            gfx_drawRect(bar, CONFIG_SCREEN_WIDTH, rowH, color_white, true);
        }

        _ui_tetraAge(age, sizeof(age), now - m.time);
        point_t right = { layout.horizontal_pad, pos.y };
        gfx_print(right, layout.menu_font, TEXT_ALIGN_RIGHT, small, "%s", age);
        uint16_t room = CONFIG_SCREEN_WIDTH - 2 * layout.horizontal_pad - 6
                      - _ui_tetraTextWidth(layout.menu_font, age);
        _ui_tetraSsiName(name, sizeof(name), m.src, false);
        _ui_tetraFit(fitted, sizeof(fitted), layout.menu_font, room, "", name,
                     "");
        point_t left = { layout.horizontal_pad, pos.y };
        gfx_print(left, layout.menu_font, TEXT_ALIGN_LEFT, ink, "%s", fitted);

        point_t sub = { layout.horizontal_pad, (uint16_t)(pos.y + 9) };
        _ui_tetraFit(fitted, sizeof(fitted), FONT_SIZE_6PT,
                     CONFIG_SCREEN_WIDTH - 2 * layout.horizontal_pad, "",
                     m.text, "");
        gfx_print(sub, FONT_SIZE_6PT, TEXT_ALIGN_LEFT, small, "%s", fitted);
        pos.y += rowH;
    }
}

/**
 * One message in full: from, to and when, then its text wrapped on as many
 * lines as it takes. Up / Down go to the next and previous ones.
 */
void _ui_drawTetraMessage(ui_state_t *ui_state)
{
    struct tetraMessage m;
    char name[24], to[24], age[12], line[128];
    uint16_t width = CONFIG_SCREEN_WIDTH - 2 * layout.horizontal_pad;

    gfx_clearScreen();
    if (!tetraStatus_message(ui_state->msg_sel, &m)) {
        gfx_print(layout.line2_pos, layout.line2_font, TEXT_ALIGN_CENTER,
                  color_white, "Gone");
        return;
    }

    gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER, color_white,
              "Message %u/%u", ui_state->msg_sel + 1,
              tetraStatus_messageCount());

    _ui_tetraSsiName(name, sizeof(name), m.src, false);
    _ui_tetraSsiName(to, sizeof(to), m.dst, false);
    _ui_tetraAge(age, sizeof(age), getTick() - m.time);

    /* The sender, then to whom and when */
    point_t pos = layout.line1_pos;
    char fitted[48];
    _ui_tetraFit(fitted, sizeof(fitted), FONT_SIZE_8PT, width, "", name, "");
    gfx_print(pos, FONT_SIZE_8PT, TEXT_ALIGN_LEFT, color_white, "%s", fitted);
    pos.y += 11;
    char tail[24];
    if (m.repeats > 0)
        snprintf(tail, sizeof(tail), ", %s ago, x%u", age, m.repeats + 1);
    else
        snprintf(tail, sizeof(tail), ", %s ago", age);
    _ui_tetraFit(fitted, sizeof(fitted), FONT_SIZE_6PT, width, "to ", to,
                 tail);
    gfx_print(pos, FONT_SIZE_6PT, TEXT_ALIGN_LEFT, tetraMuted, "%s", fitted);

    /* The text, word wrapped */
    pos.y += 14;
    const char *t = m.text;
    while (*t != '\0' && pos.y < CONFIG_SCREEN_HEIGHT) {
        while (*t == ' ')
            t++;
        size_t n = strlen(t), fit = 0, lastSpace = 0;
        for (size_t i = 1; i <= n && i < sizeof(line); i++) {
            snprintf(line, sizeof(line), "%.*s", (int)i, t);
            if (_ui_tetraTextWidth(FONT_SIZE_8PT, line) > width)
                break;
            fit = i;
            if (t[i] == ' ' || t[i] == '\0')
                lastSpace = i;
        }
        if (fit == 0)
            break;
        size_t take = (fit < n && lastSpace > 0) ? lastSpace : fit;
        snprintf(line, sizeof(line), "%.*s", (int)take, t);
        gfx_print(pos, FONT_SIZE_8PT, TEXT_ALIGN_LEFT, color_white, "%s",
                  line);
        t += take;
        pos.y += 12;
    }
}

/**
 * Recent calls, newest first.
 */
/* One list of the calls heard and saved, rebuilt when drawn */
#ifdef CONFIG_UI_CALLS_SECTION
static struct uiCall callList[UI_CALLS_MAX]
    __attribute__((section(CONFIG_UI_CALLS_SECTION)));
#else
static struct uiCall callList[UI_CALLS_MAX];
#endif

/* The mode whose calls are listed */
static uint8_t callsMode = OPMODE_TETRA;
#ifdef UI_CALL_HISTORY
/* In ui.c: the mode * (-1) or # (+1) goes to */
extern uint8_t _ui_historyNeighbour(uint8_t mode, int dir);
#endif

void _ui_callListMode(uint8_t mode)
{
    callsMode = mode;
}

uint8_t _ui_callListModeGet(void)
{
    return callsMode;
}

#ifdef CONFIG_TETRA_CALLREC
/** The saved calls of a mode other than TETRA, newest first */
static uint16_t _ui_callListOther(struct uiCall *out, uint16_t max)
{
    uint16_t n = 0;
    uint16_t count = callStore_count();
    for (uint16_t k = 0; k < count && n < max; k++) {
        struct callStoreInfo ci;
        if (!callStore_info(k, &ci))
            break;
        if (callStore_mode(&ci) != callsMode)
            continue;
        struct uiCall *c = &out[n++];
        memset(c, 0, sizeof(*c));
        c->mode = callsMode;
        c->dst = ci.dst;
        c->src = ci.talkers[0];
        if (callsMode == OPMODE_M17) {
            c->dstHi = ci.la;
            c->srcHi = (uint16_t)ci.talkers[1];
        }
        c->group = (ci.flags & CALLSTORE_GROUP) != 0;
        c->voice = true;
        c->recent = -1;
        long long tick = 0;
        c->tick = tetraCallRec_heardAt(ci.seq, &tick) ? tick : 0;
        c->saved = true;
        c->seq = ci.seq;
        c->frames = ci.frames;
        c->year = ci.year;
        c->day = ci.dayOfYear;
        c->sec = ci.secOfDay;
        c->hz = ci.hz;
        memcpy(c->channel, ci.channel, sizeof(c->channel));
    }
    return n;
}
#endif

/** An M17 callsign from its base 40 code; "ALL" for none */
static void _ui_m17Callsign(char *buf, size_t len, uint64_t code)
{
    static const char alphabet[] = " ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-/.";
    size_t i = 0;
    if (code == 0 || code >= 0xEE6B28000000ull) {
        snprintf(buf, len, "ALL");
        return;
    }
    while (code > 0 && i + 1 < len) {
        buf[i++] = alphabet[code % 40];
        code /= 40;
    }
    buf[i] = '\0';
}

/**
 * A party of a call as shown, by its mode: the called one (dst) or the one
 * who talked. TETRA and DMR by name from the channel list, M17 by callsign,
 * FM by channel name or frequency.
 */
static void _ui_callParty(char *buf, size_t len, const struct uiCall *c,
                          bool dst)
{
    uint32_t id = dst ? c->dst : c->src;
    switch (c->mode) {
        case OPMODE_FM:
            buf[0] = '\0';
            if (!dst || id == 0)
                return;
#ifdef CONFIG_CHLIST
            for (size_t i = 0; i < chlist_channelCount(); i++) {
                struct chlistChannel ch;
                if (chlist_channel(i, &ch) && ch.mode == OPMODE_FM
                    && ch.rxHz == id) {
                    snprintf(buf, len, "%s", ch.name);
                    return;
                }
            }
#endif
            snprintf(buf, len, "%lu.%05lu", (unsigned long)(id / 1000000),
                     (unsigned long)(id % 1000000 / 10));
            return;
        case OPMODE_M17:
            _ui_m17Callsign(buf, len,
                            id | ((uint64_t)(dst ? c->dstHi : c->srcHi)
                                  << 32));
            return;
        case OPMODE_DMR:
        case OPMODE_NXDN: {
#ifdef CONFIG_CHLIST
            const char *name = chlist_dmrName(id);
            if (c->mode == OPMODE_DMR && name != NULL) {
                snprintf(buf, len, "%s", name);
                return;
            }
#endif
            snprintf(buf, len, "%s%lu", (dst && c->group) ? "TG " : "",
                     (unsigned long)id);
            return;
        }
#ifdef CONFIG_P25_RX
        case OPMODE_P25: {
#ifdef CONFIG_CHLIST
            const char *name = NULL;
            if (dst && c->group && chlist_p25Talkgroup(id, &name, NULL, NULL,
                                                       NULL)) {
                snprintf(buf, len, "%s", name);
                return;
            }
#endif
            snprintf(buf, len, "%s%lu", (dst && c->group) ? "TG " : "",
                     (unsigned long)id);
            return;
        }
#endif
        default:
            _ui_tetraSsiName(buf, len, id, dst && c->group);
            return;
    }
}

/** The mode of a calls list, as shown */
static const char *_ui_callModeName(uint8_t mode)
{
    switch (mode) {
        case OPMODE_FM:
            return "FM";
        case OPMODE_DMR:
            return "DMR";
        case OPMODE_M17:
            return "M17";
        case OPMODE_NXDN:
            return "NXDN";
        case OPMODE_P25:
            return "P25";
        default:
            return "TETRA";
    }
}

/** A mode's letter, for the footer when its name does not fit */
static const char *_ui_callModeShort(uint8_t mode)
{
    switch (mode) {
        case OPMODE_FM:
            return "FM";
        case OPMODE_DMR:
            return "D";
        case OPMODE_M17:
            return "M";
        case OPMODE_NXDN:
            return "N";
        case OPMODE_P25:
            return "P";
        default:
            return "T";
    }
}

uint16_t _ui_callList(struct uiCall *out, uint16_t max)
{
    if (callsMode == OPMODE_NONE)
        return 0; /* No mode's calls are saved */
#ifdef CONFIG_TETRA_CALLREC
    if (callsMode != OPMODE_TETRA)
        return _ui_callListOther(out, max);
#endif
    struct tetraStatus ts;
    uint16_t n = 0;

    tetra_getStatus(&ts);
    for (uint8_t i = 0; i < ts.recent.count && n < max; i++) {
        const struct tetraCallEntry *e = &ts.recent.entry[i];
        struct uiCall *c = &out[n++];
        memset(c, 0, sizeof(*c));
        c->mode = OPMODE_TETRA;
        c->dst = e->dst;
        c->src = e->src;
        c->group = e->group;
        c->encrypted = e->encrypted;
        c->voice = e->voice;
        c->recent = (int8_t)i;
        c->tick = e->time;
        c->first = e->first;
        c->heard = e->heard;
    }

#ifdef CONFIG_TETRA_CALLREC
    uint16_t recent = n;
    uint16_t count = callStore_count();
    for (uint16_t k = 0; k < count && n < max; k++) {
        struct callStoreInfo ci;
        if (!callStore_info(k, &ci))
            break;
        // The other modes' saved calls are in their call history pages
        if (callStore_mode(&ci) != OPMODE_TETRA)
            continue;

        // Heard since power on: the same call as a recent one of that
        // talkgroup then, if there is one
        long long tick = 0;
        bool heard = tetraCallRec_heardAt(ci.seq, &tick);
        struct uiCall *c = NULL;
        for (uint16_t r = 0; heard && r < recent && c == NULL; r++) {
            struct uiCall *m = &out[r];
            if (!m->saved && m->dst == ci.dst && tick >= m->first - 5000
                && tick <= m->tick + 5000)
                c = m;
        }
        if (c == NULL) {
            c = &out[n++];
            memset(c, 0, sizeof(*c));
            c->mode = OPMODE_TETRA;
            c->dst = ci.dst;
            c->group = (ci.flags & CALLSTORE_GROUP) != 0;
            c->voice = true;
            c->recent = -1;
            c->tick = heard ? tick : 0;
        }
        if (c->src == 0)
            c->src = ci.talkers[0];
        c->saved = true;
        c->seq = ci.seq;
        c->frames = ci.frames;
        c->year = ci.year;
        c->day = ci.dayOfYear;
        c->sec = ci.secOfDay;
        c->hz = ci.hz;
        memcpy(c->channel, ci.channel, sizeof(c->channel));
    }
#endif

    // Newest first; the saved calls of before power on keep their order
    for (uint16_t i = 1; i < n; i++) {
        struct uiCall t = out[i];
        uint16_t j = i;
        while (j > 0 && out[j - 1].tick < t.tick) {
            out[j] = out[j - 1];
            j--;
        }
        out[j] = t;
    }
    return n;
}

bool _ui_callAt(uint16_t n, struct uiCall *out)
{
    uint16_t count = _ui_callList(callList, UI_CALLS_MAX);
    if (n >= count)
        return false;
    *out = callList[n];
    return true;
}

uint16_t _ui_callCount(void)
{
    return _ui_callList(callList, UI_CALLS_MAX);
}

/*
 * The call selected in the calls list, so that it stays selected when new
 * calls come in above it. Taken again when menu_selected no longer is the
 * row it was taken at (a key moved it, or the list was opened anew).
 */
static struct {
    bool valid;
    uint16_t row;
    uint8_t mode;
    bool saved;
    uint32_t seq;
    uint32_t dst;
    long long first;
} callSel;

static bool _ui_callIsSelected(const struct uiCall *c)
{
    if (c->mode != callSel.mode)
        return false;
    if (callSel.saved && c->saved)
        return c->seq == callSel.seq;
    // Heard since power on: the same talkgroup and first heard; still that
    // call once its recording is kept
    return callSel.first != 0 && c->first == callSel.first
           && c->dst == callSel.dst;
}

void _ui_callForget(void)
{
    callSel.valid = false;
}

uint16_t _ui_callTrack(ui_state_t *ui_state)
{
    uint16_t count = _ui_callList(callList, UI_CALLS_MAX);
    uint16_t sel = ui_state->menu_selected;

    if (callSel.valid && sel == callSel.row) {
        for (uint16_t i = 0; i < count; i++) {
            if (_ui_callIsSelected(&callList[i])) {
                sel = i;
                break;
            }
        }
    }
    if (count > 0 && sel >= count)
        sel = count - 1;
    ui_state->menu_selected = sel;

    callSel.valid = sel < count;
    if (callSel.valid) {
        const struct uiCall *c = &callList[sel];
        callSel.row = sel;
        callSel.mode = c->mode;
        callSel.saved = c->saved;
        callSel.seq = c->seq;
        callSel.dst = c->dst;
        callSel.first = c->first;
    }
    return count;
}

/**
 * When a call was heard: "2m ago" since power on, else the network's date
 * and time it was saved, "Nov 19 14:02".
 */
static void _ui_callWhen(char *buf, size_t len, const struct uiCall *c,
                         long long now)
{
    if (c->tick != 0) {
        char age[16];
        _ui_tetraAge(age, sizeof(age), now - c->tick);
        snprintf(buf, len, "%s ago", age);
        return;
    }
#ifdef CONFIG_TETRA_CALLREC
    // Saved today: how long ago, from the network's clock
    struct callStoreInfo ci;
    memset(&ci, 0, sizeof(ci));
    ci.seq = c->seq;
    ci.year = c->year;
    ci.dayOfYear = c->day;
    ci.secOfDay = c->sec;
    if (c->saved && _ui_tetraSavedAge(buf, len, &ci))
        return;
    if (c->year != 0) {
        char date[10];
        _ui_tetraDate(date, sizeof(date), c->year, c->day);
        snprintf(buf, len, "%s %02lu:%02lu", date,
                 (unsigned long)(c->sec / 3600),
                 (unsigned long)(c->sec / 60 % 60));
        return;
    }
#endif
    snprintf(buf, len, "earlier");
}

/**
 * The calls, laid out as the saved calls: on each the name and, for a
 * recorded one, its length; below it when and who talked. Short 0 in T
 * mode, or Menu > Saved calls.
 */
void _ui_drawTetraRecent(ui_state_t *ui_state)
{
    static const color_t green = { 60, 255, 120, 255 };
    static const color_t alarm = { 240, 60, 50, 255 };
    const uint16_t rowH = layout.menu_h + 9;
    uint16_t count = _ui_callTrack(ui_state);
    uint32_t playSeq = 0;
    uint16_t played = 0, length = 0;
    bool playing = false;
#ifdef CONFIG_TETRA_CALLREC
    playing = tetraCallRec_playing(&playSeq, &played, &length);
#endif

    gfx_clearScreen();
#ifdef CONFIG_UI_STATUS_BAR
    /* The status bar names the list and what plays; the footer the keys,
     * and in its middle the modes * and # go to */
    static char title[16];
    char text[24];
    point_t mid = { 0, (uint16_t)(layout.top_h
                                  + (UI_FOOTER_Y - layout.top_h) / 2) };
    snprintf(title, sizeof(title), "%s calls", _ui_callModeName(callsMode));
    _ui_frameMode(callsMode == OPMODE_NONE ? "Calls" : title);
    if (playing) {
        _ui_framePill(UI_PILL_RX);
        snprintf(text, sizeof(text), "Playing %u:%02u/%u:%02u", played / 60,
                 played % 60, length / 60, length % 60);
        _ui_frameNote(text, true);
    }
    const char *keyG = count > 0 ? "Open" : NULL;
    const char *keyR = playing ? "Stop" : "Back";
    _ui_frameKeys(keyG, keyR);
#ifdef UI_CALL_HISTORY
    if (callsMode != OPMODE_NONE
        && _ui_historyNeighbour(callsMode, 1) != callsMode) {
        uint8_t prev = _ui_historyNeighbour(callsMode, -1);
        uint8_t next = _ui_historyNeighbour(callsMode, 1);
        snprintf(text, sizeof(text), "*%s %s#", _ui_callModeName(prev),
                 _ui_callModeName(next));
        /* Between the keys' labels, or the modes' letters */
        if (!_ui_frameCentreFits(text, keyG, keyR))
            snprintf(text, sizeof(text), "*%s %s#",
                     _ui_callModeShort(prev), _ui_callModeShort(next));
        _ui_frameCentre(text);
    }
#endif
    if (callsMode == OPMODE_NONE || count == 0) {
        bool none = callsMode == OPMODE_NONE;
        gfx_print(mid, FONT_SIZE_8PT, TEXT_ALIGN_CENTER, color_white, "%s",
                  none ? "No mode saves calls" : "None yet");
        point_t hint = { 0, (uint16_t)(mid.y + 16) };
        const char *h1 = none ? "Turn on Save calls in" : NULL;
        const char *h2 = none ? "a mode's settings" : NULL;
#ifdef CONFIG_TETRA_CALLREC
        if (!none && callsMode == OPMODE_TETRA
            && !last_state.settings.tetraSaveCalls) {
            h1 = "To keep calls, turn on Save";
            h2 = "calls in TETRA settings";
        }
#endif
        if (h1 != NULL) {
            gfx_print(hint, FONT_SIZE_6PT, TEXT_ALIGN_CENTER, tetraMuted,
                      "%s", h1);
            hint.y += 11;
            gfx_print(hint, FONT_SIZE_6PT, TEXT_ALIGN_CENTER, tetraMuted,
                      "%s", h2);
        }
        _ui_frameDraw(ui_state);
        return;
    }
#else
    if (playing) {
        gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER, green,
                  "Playing %u:%02u/%u:%02u", played / 60, played % 60,
                  length / 60, length % 60);
    } else if (callsMode == OPMODE_NONE) {
        gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
                  color_white, "Calls");
        gfx_print(layout.line2_pos, layout.line2_font, TEXT_ALIGN_CENTER,
                  color_white, "No mode is saving");
        gfx_print(layout.line3_pos, layout.line2_font, TEXT_ALIGN_CENTER,
                  color_white, "any calls");
        point_t hint = layout.line4_pos;
        gfx_print(hint, FONT_SIZE_6PT, TEXT_ALIGN_CENTER, tetraMuted,
                  "Turn on Save calls in");
        hint.y += 12;
        gfx_print(hint, FONT_SIZE_6PT, TEXT_ALIGN_CENTER, tetraMuted,
                  "a mode's settings");
        return;
    } else {
        /* The mode's calls; at the sides, the modes' that * and # go to,
         * if there are others */
        char title[16];
        snprintf(title, sizeof(title), "%s calls", _ui_callModeName(callsMode));
#ifdef UI_CALL_HISTORY
        if (_ui_historyNeighbour(callsMode, 1) != callsMode) {
        char left[8], right[8];
        snprintf(left, sizeof(left), "*%s",
                 _ui_callModeName(_ui_historyNeighbour(callsMode, -1)));
        snprintf(right, sizeof(right), "%s#",
                 _ui_callModeName(_ui_historyNeighbour(callsMode, 1)));
        point_t side = { layout.horizontal_pad, layout.top_pos.y };
        gfx_print(side, FONT_SIZE_6PT, TEXT_ALIGN_LEFT, tetraMuted, "%s",
                  left);
        gfx_print(side, FONT_SIZE_6PT, TEXT_ALIGN_RIGHT, tetraMuted, "%s",
                  right);
        uint16_t sideW = _ui_tetraTextWidth(FONT_SIZE_6PT, left);
        uint16_t rightW = _ui_tetraTextWidth(FONT_SIZE_6PT, right);
        if (rightW > sideW)
            sideW = rightW;
        uint16_t roomT = CONFIG_SCREEN_WIDTH
                       - 2 * (layout.horizontal_pad + sideW + 3);
        if (_ui_tetraTextWidth(layout.top_font, title) > roomT)
            snprintf(title, sizeof(title), "%s", _ui_callModeName(callsMode));
        }
#endif
        gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
                  color_white, "%s", title);
    }

    if (count == 0) {
        gfx_print(layout.line2_pos, layout.line2_font, TEXT_ALIGN_CENTER,
                  color_white, "None yet");
#ifdef CONFIG_TETRA_CALLREC
        if (callsMode == OPMODE_TETRA && !last_state.settings.tetraSaveCalls) {
            gfx_print(layout.line3_pos, FONT_SIZE_6PT, TEXT_ALIGN_CENTER,
                      tetraMuted, "to keep calls, turn on");
            gfx_print(layout.line4_pos, FONT_SIZE_6PT, TEXT_ALIGN_CENTER,
                      tetraMuted, "Settings > TETRA > Save calls");
        }
#endif
        return;
    }
#endif /* CONFIG_UI_STATUS_BAR */

#ifdef CONFIG_UI_STATUS_BAR
    /* Rows from under the status bar to the footer */
    uint16_t rows = (UI_FOOTER_Y - layout.top_h - 2) / rowH;
#else
    uint16_t rows = (CONFIG_SCREEN_HEIGHT - layout.line1_pos.y + layout.menu_h)
                  / rowH;
#endif
    if (rows == 0)
        rows = 1;
    if (ui_state->menu_selected >= count)
        ui_state->menu_selected = count - 1;
    uint16_t sel = ui_state->menu_selected;
    uint16_t first = _ui_listFirst(sel, rows, count);
    point_t pos = layout.line1_pos;
#ifdef CONFIG_UI_STATUS_BAR
    pos.y = (uint16_t)(layout.top_h + 2 + layout.menu_h - 3);
#endif
    long long now = getTick();

    for (uint16_t n = first; n < count && n < first + rows; n++) {
        const struct uiCall *c = &callList[n];
        bool selected = n == sel;
        bool on = playing && c->saved && c->seq == playSeq;
        bool isAlarm = c->mode == OPMODE_TETRA
                    && (tetraIds_isAlarm(c->dst) || tetraIds_isAlarm(c->src));
        color_t ink = selected ? color_black :
                      on       ? green :
                      isAlarm  ? alarm :
                                 color_white;
        color_t small = selected ? color_black : tetraMuted;
        char name[24], when[24], who[24], len[12], fitted[32];

        if (selected) {
            point_t bar = { 0, (uint16_t)(pos.y - layout.menu_h + 3) };
            gfx_drawRect(bar, CONFIG_SCREEN_WIDTH, rowH, color_white, true);
        }

        // A recorded call: its length on the right, green while it plays
        uint16_t room = CONFIG_SCREEN_WIDTH - 2 * layout.horizontal_pad;
        if (c->saved) {
            uint32_t sec = (uint32_t)((uint64_t)c->frames * callStore_slotUs(c->mode) / 1000000);
            snprintf(len, sizeof(len), "%lu:%02lu", (unsigned long)(sec / 60),
                     (unsigned long)(sec % 60));
            point_t right = { layout.horizontal_pad, pos.y };
            gfx_print(right, layout.menu_font, TEXT_ALIGN_RIGHT,
                      selected ? color_black : (on ? green : tetraVoice),
                      "%s", len);
            room -= 6 + _ui_tetraTextWidth(layout.menu_font, len);
        }

        point_t left = { layout.horizontal_pad, pos.y };
        if (c->encrypted) {
            gfx_drawSymbol(left, layout.line1_symbol_size, TEXT_ALIGN_LEFT,
                           selected ? color_black : tetraWarn, SYMBOL_LOCK);
            uint16_t lock = gfx_getFontHeight(layout.menu_font) + 2;
            left.x += lock;
            room -= lock;
        }
        _ui_callParty(name, sizeof(name), c,
                      c->dst != 0 || c->mode == OPMODE_M17);
        _ui_tetraFit(fitted, sizeof(fitted), layout.menu_font, room, "", name,
                     "");
        gfx_print(left, layout.menu_font, TEXT_ALIGN_LEFT, ink, "%s", fitted);

        // When, and who talked
        _ui_callWhen(when, sizeof(when), c, now);
        who[0] = '\0';
        if (c->mode == OPMODE_M17 && (c->src != 0 || c->srcHi != 0))
            _ui_callParty(who, sizeof(who), c, false);
        else if (c->src != 0 && c->dst != 0)
            _ui_callParty(who, sizeof(who), c, false);
        else if (c->encrypted)
            snprintf(who, sizeof(who), "encrypted");
        point_t sub = { layout.horizontal_pad, (uint16_t)(pos.y + 9) };
        gfx_print(sub, FONT_SIZE_6PT, TEXT_ALIGN_LEFT, small, "%s  %s", when,
                  who);
        pos.y += rowH;
    }
#ifdef CONFIG_UI_STATUS_BAR
    _ui_frameDraw(ui_state);
#endif
}

/**
 * @return the identity to hold: the shown call's talkgroup, or its radio
 * for a call between radios, else the last call heard. 0 if none.
 */
uint32_t _ui_tetraHoldCandidate(void)
{
    struct tetraStatus ts;
    tetra_getStatus(&ts);

    if (_ui_tetraCallShown(&ts)) {
        if (ts.callDst != 0 && (ts.callGroup || tetraIds_name(ts.callDst)))
            return ts.callDst;
        return ts.talker != 0 ? ts.talker : ts.callDst;
    }

    if (ts.recent.count > 0) {
        const struct tetraCallEntry *e = &ts.recent.entry[0];
        return e->dst != 0 ? e->dst : e->src;
    }

    return 0;
}

/**
 * @return true while a TETRA call is heard: the screen stays on (and the dim
 * and standby timers start again). Only a call whose speech plays: on a busy
 * network the calls filtered out come every few seconds, and the screen
 * never dimmed or went to sleep.
 */
bool _ui_tetraCallActive(void)
{
    struct tetraStatus ts;

    if (last_state.channel.mode != OPMODE_TETRA)
        return false;
    tetra_getStatus(&ts);
#ifdef CONFIG_TETRA_SPEECH
    return _ui_tetraCallShown(&ts) && tetraSpeech_playing();
#else
    return _ui_tetraCallShown(&ts);
#endif
}

#ifdef CONFIG_UI_STATUS_BAR
/**
 * One call in detail, on the card of a call heard: what it was and how long
 * it is saved (or how far it played), who was called, who talked, and at the
 * bottom how often and when it was heard.
 */
static void _ui_callDetailCard(ui_state_t *ui_state, const struct uiCall *c,
                               bool playing, uint16_t played, uint16_t length)
{
    static const color_t green = { 60, 255, 120, 255 };
    static char mode[16];
    char dst[40], src[24], state[24], place[48], age[24];
    long long now = getTick();
    bool tetra = c->mode == OPMODE_TETRA;

    struct uiCallCard card;
    memset(&card, 0, sizeof(card));
    if (c->mode == OPMODE_FM || c->mode == OPMODE_M17)
        card.label = (c->mode == OPMODE_FM) ? "FM CALL" : "M17 CALL";
    else
        card.label = (c->dst == 0) ? "CALL" :
                     c->group      ? "GROUP CALL" :
                                     "RADIO CALL";
    card.labelColor = (c->group || c->dst == 0) ? tetraGroup : tetraHeard;

    // Playing: how far; saved: how long; else encrypted or nothing
    state[0] = '\0';
    if (playing) {
        snprintf(state, sizeof(state), "%u:%02u/%u:%02u", played / 60,
                 played % 60, length / 60, length % 60);
        card.stateColor = tetraTalk;
        card.speaker = true;
    } else if (c->saved) {
        uint32_t sec = (uint32_t)((uint64_t)c->frames
                                  * callStore_slotUs(c->mode) / 1000000);
        snprintf(state, sizeof(state), "Saved %lu:%02lu",
                 (unsigned long)(sec / 60), (unsigned long)(sec % 60));
        card.stateColor = green;
    } else if (c->encrypted) {
        snprintf(state, sizeof(state), "Encrypted");
        card.stateColor = tetraWarn;
        card.lock = true;
    }
    card.state = (state[0] != '\0') ? state : NULL;

    if (c->dst != 0 || c->mode == OPMODE_M17)
        _ui_callParty(dst, sizeof(dst), c, true);
    else
        snprintf(dst, sizeof(dst), "-");
    card.dst = dst;
    card.dstColor = tetraCalled;
    if (c->src != 0 || (c->mode == OPMODE_M17 && c->srcHi != 0)) {
        _ui_callParty(src, sizeof(src), c, false);
        card.src = src;
    }

    // How often and when it was heard; FM: and on what frequency
    _ui_callWhen(age, sizeof(age), c, now);
    if (c->heard != 0)
        snprintf(place, sizeof(place), "Heard %ux, %s", c->heard, age);
    else if (c->recent >= 0 && !c->encrypted)
        snprintf(place, sizeof(place), "No voice, %s", age);
    else
        snprintf(place, sizeof(place), "%s", age);
    /* Where it was heard: the frequency, then the channel (or for TETRA
     * the location area) */
    static char where[40];
    if (c->hz != 0) {
        int w = snprintf(where, sizeof(where), "%lu.%05lu",
                         (unsigned long)(c->hz / 1000000),
                         (unsigned long)(c->hz % 1000000 / 10));
        if (c->channel[0] != '\0' && w > 0 && (size_t)w < sizeof(where))
            snprintf(where + w, sizeof(where) - w, "  %s", c->channel);
        card.where = where;
    }
    if (card.where == NULL && c->mode == OPMODE_FM && c->dst != 0
        && (dst[0] < '0' || dst[0] > '9')) {
        size_t used = strlen(place);
        snprintf(place + used, sizeof(place) - used, "  %lu.%05lu",
                 (unsigned long)(c->dst / 1000000),
                 (unsigned long)(c->dst % 1000000 / 10));
    }
    card.place = place;
    card.noMast = true;
    _ui_drawCallCard(&card);

    snprintf(mode, sizeof(mode), "%s", _ui_callModeName(c->mode));
    _ui_frameMode(mode);
    if (playing)
        _ui_framePill(UI_PILL_RX);
    if (ui_state->saved_delete_armed && !playing)
        _ui_frameNote("Hold green: delete", true);
    const char *greenKey = c->saved ? (playing ? "Stop" : "Play") :
                           tetra    ? "Hold" :
                                      NULL;
    _ui_frameKeys(greenKey, playing ? "Stop" : "Back");
    if (tetra && c->saved)
        _ui_frameCentre("# Hold");
    _ui_frameDraw(ui_state);
}
#endif

/**
 * One call in detail: who was called, who talked, how often and when it was
 * heard, and whether it is saved; a saved one plays from here.
 */
void _ui_drawTetraRecentDetail(ui_state_t *ui_state)
{
    static const color_t green = { 60, 255, 120, 255 };
    struct uiCall c;
    char name[24], text[40], age[24];
    long long now = getTick();

    gfx_clearScreen();
    _ui_callTrack(ui_state);
    if (!_ui_callAt(ui_state->menu_selected, &c)) {
        gfx_print(layout.line2_pos, layout.line2_font, TEXT_ALIGN_CENTER,
                  color_white, "Gone");
        return;
    }

    // Top bar: playing, a delete waiting, or what the call was
    uint32_t playSeq = 0;
    uint16_t played = 0, length = 0;
    bool playing = false;
#ifdef CONFIG_TETRA_CALLREC
    playing = tetraCallRec_playing(&playSeq, &played, &length)
           && c.saved && playSeq == c.seq;
#endif
#ifdef CONFIG_UI_STATUS_BAR
    _ui_callDetailCard(ui_state, &c, playing, played, length);
    return;
#endif
#ifdef CONFIG_TETRA_CALLREC
    if (!playing && ui_state->saved_delete_armed)
        gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
                  tetraWarn, "Hold green: delete");
    else
#endif
    if (playing)
        gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER, green,
                  "Playing %u:%02u/%u:%02u", played / 60, played % 60,
                  length / 60, length % 60);
    else if (c.mode == OPMODE_FM || c.mode == OPMODE_M17)
        gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
                  tetraMuted, "%s call", _ui_callModeName(c.mode));
    else
        gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
                  tetraMuted, "%s", c.dst == 0 ? "Call" : c.group ? "Group call"
                                                                  : "Radio call");

    // Called talkgroup or radio, large
    point_t l1 = layout.line1_pos;
#if CONFIG_SCREEN_HEIGHT > 127
    l1.y += 3;
#endif
    point_t sym = l1;
    sym.y -= (gfx_getFontHeight(FONT_SIZE_12PT)
              - gfx_getFontHeight(layout.line1_font)) / 2;
    gfx_drawSymbol(sym, layout.line1_symbol_size, TEXT_ALIGN_LEFT, tetraGroup,
                   SYMBOL_CALL_RECEIVED);
    if (c.dst != 0 || c.mode == OPMODE_M17)
        _ui_callParty(text, sizeof(text), &c, true);
    else
        snprintf(text, sizeof(text), "-");
    _ui_tetraBigLine(l1, FONT_SIZE_12PT, "", tetraGroup, text, tetraGroup);

    // Who talked
    point_t l2 = layout.line2_pos;
#if CONFIG_SCREEN_HEIGHT > 127
    l2.y += 1;
#endif
    if (c.mode == OPMODE_FM) {
        /* FM: no one named; the frequency, under a channel's name */
        if (c.dst != 0 && (text[0] < '0' || text[0] > '9'))
            gfx_print(l2, layout.line2_font, TEXT_ALIGN_CENTER, color_white,
                      "%lu.%05lu MHz", (unsigned long)(c.dst / 1000000),
                      (unsigned long)(c.dst % 1000000 / 10));
    } else if (c.src != 0 || (c.mode == OPMODE_M17 && c.srcHi != 0)) {
        gfx_drawSymbol(l2, layout.line2_symbol_size, TEXT_ALIGN_LEFT,
                       color_white, SYMBOL_CALL_MADE);
        _ui_callParty(name, sizeof(name), &c, false);
        gfx_print(l2, layout.line2_font, TEXT_ALIGN_CENTER, color_white,
                  "%s", name);
    } else {
        gfx_drawSymbol(l2, layout.line2_symbol_size, TEXT_ALIGN_LEFT,
                       color_white, SYMBOL_CALL_MADE);
        gfx_print(l2, layout.line2_font, TEXT_ALIGN_CENTER, tetraMuted,
                  "unknown");
    }

    // How often and when; then saved, or when first heard
    _ui_callWhen(age, sizeof(age), &c, now);
    if (c.heard != 0)
        gfx_print(layout.line3_pos, layout.line3_font, TEXT_ALIGN_CENTER,
                  tetraVoice, "Heard %ux, %s", c.heard, age);
    else if (c.recent >= 0)
        gfx_print(layout.line3_pos, layout.line3_font, TEXT_ALIGN_CENTER,
                  c.encrypted ? tetraWarn : tetraMuted, "%s, %s",
                  c.encrypted ? "Encrypted" : "No voice", age);
    else
        gfx_print(layout.line3_pos, layout.line3_font, TEXT_ALIGN_CENTER,
                  tetraMuted, "%s", age);

    if (c.saved) {
        uint32_t sec = (uint32_t)((uint64_t)c.frames * callStore_slotUs(c.mode) / 1000000);
        gfx_print(layout.line4_pos, layout.line4_font, TEXT_ALIGN_CENTER,
                  green, "Saved, %lu:%02lu", (unsigned long)(sec / 60),
                  (unsigned long)(sec % 60));
    } else if (c.first != 0) {
        _ui_tetraAge(age, sizeof(age), now - c.first);
        gfx_print(layout.line4_pos, layout.line4_font, TEXT_ALIGN_CENTER,
                  tetraMuted, "First %s ago", age);
    }

    // What the keys do here
    point_t hint = { 0, CONFIG_SCREEN_HEIGHT - 3 };
    const char *keys;
    if (c.mode != OPMODE_TETRA)
        keys = playing ? "green: stop   red: back" : "green: play   red: back";
    else if (c.saved)
        keys = playing ? "green: stop   #: hold" : "green: play   #: hold";
    else
        keys = "green: hold   red: back";
    gfx_print(hint, FONT_SIZE_6PT, TEXT_ALIGN_CENTER, tetraText, "%s", keys);
}

/* Lines of the field test screen, in a small font */
#define FIELD_TEST_FONT FONT_SIZE_6PT
#define FIELD_TEST_ROWS 36
#define FIELD_TEST_TEXT 40

struct fieldTestRow {
    char text[FIELD_TEST_TEXT];
    color_t color;
};

static struct fieldTestRow fieldTest[FIELD_TEST_ROWS];
static uint8_t fieldTestRows;

/** Add a line to the field test screen */
static void _ui_fieldTestRow(color_t color, const char *fmt, ...)
{
    if (fieldTestRows >= FIELD_TEST_ROWS)
        return;

    struct fieldTestRow *r = &fieldTest[fieldTestRows++];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(r->text, sizeof(r->text), fmt, ap);
    va_end(ap);
    r->color = color;

    /* Cut what does not fit the screen's width */
    size_t n = strlen(r->text);
    while (n > 0
           && _ui_tetraTextWidth(FIELD_TEST_FONT, r->text)
                  > CONFIG_SCREEN_WIDTH - 2 * layout.horizontal_pad)
        r->text[--n] = '\0';
}

/** A frequency in MHz, to 10 Hz */
static const char *_ui_fieldTestMhz(char *buf, size_t len, uint32_t hz)
{
    snprintf(buf, len, "%lu.%05lu", (unsigned long)(hz / 1000000),
             (unsigned long)(hz % 1000000 / 10));
    return buf;
}

/** Cell load as a word */
static const char *_ui_fieldTestLoad(uint8_t load)
{
    static const char *const names[] = { "", "low", "medium", "high" };
    return names[load & 3];
}

/**
 * The lines of the field test screen, from the TETRA status.
 */
static void _ui_fieldTestFill(const struct tetraStatus *ts, rssi_t rssi,
                              long long now)
{
    char f[16], name[32], age[24];
    uint16_t room = CONFIG_SCREEN_WIDTH - 2 * layout.horizontal_pad;

    fieldTestRows = 0;

    // Reception
    if (ts->sync)
        _ui_fieldTestRow(ts->phaseErr <= 10   ? tetraGood
                         : ts->phaseErr < 45 ? tetraFair
                                             : tetraPoor,
                         "Locked, phase error %u%%", ts->phaseErr);
    else
        _ui_fieldTestRow(tetraPoor, "No lock");
    unsigned slevel = rssiToSlevel(rssi);
    _ui_fieldTestRow(_ui_tetraTraffic(slevel, 7, 4), "Signal %ld dBm",
                     (long)rssi);
    _ui_fieldTestRow(color_white, "Offset %d Hz", ts->carrierHz);
    _ui_fieldTestRow(ts->overruns != 0 ? tetraWarn : color_white,
                     "Resyncs %u, lost %u", ts->resyncs,
                     ts->overruns);

    // Serving cell
    if (!ts->cell) {
        _ui_fieldTestRow(tetraMuted, "No cell yet");
    } else {
        _ui_fieldTestRow(color_white, "Network %u-%u, CC %u", ts->mcc,
                         ts->mnc, ts->colourCode);
        if (ts->sysinfo) {
            const char *place = tetraIds_laName(ts->la);
            char prefix[16];
            snprintf(prefix, sizeof(prefix), "LA %u%s", ts->la,
                     place ? " " : "");
            _ui_tetraFit(name, sizeof(name), FIELD_TEST_FONT, room, prefix,
                         place ? place : "", "");
            _ui_fieldTestRow(tetraPlace, "%s", name);
            _ui_fieldTestRow(color_white, "Main %s",
                             _ui_fieldTestMhz(f, sizeof(f), ts->dlFreq));
        }
        if (ts->load != 0)
            _ui_fieldTestRow(color_white, "Load %s",
                             _ui_fieldTestLoad(ts->load));
        if (ts->airEncryption)
            _ui_fieldTestRow(tetraWarn, "Air encryption");
    }
    if (ts->tunedHz != 0 && ts->tunedHz != ts->dlFreq)
        _ui_fieldTestRow(color_white, "Tuned %s",
                         _ui_fieldTestMhz(f, sizeof(f), ts->tunedHz));
    if (ts->followHz != 0)
        _ui_fieldTestRow(tetraVoice, "Following %s",
                         _ui_fieldTestMhz(f, sizeof(f), ts->followHz));

    // Cell tracking
    if (ts->roamState != TETRA_STATUS_NO_ROAM) {
        static const char *const states[] = {
            "on the cell", "checking neighbours", "measuring all",
            "trying a carrier", "nothing found, waiting",
        };
        _ui_fieldTestRow(ts->roamState == TETRA_ROAM_LOCKED ? color_white
                                                            : tetraWarn,
                         "Tracking: %s",
                         ts->roamState < sizeof(states) / sizeof(states[0])
                             ? states[ts->roamState]
                             : "?");
    }

    // Network time
    if (ts->time) {
        uint32_t t = (uint32_t)((ts->timeOfDay + (now - ts->timeTick) / 1000)
                                % 86400);
        _ui_fieldTestRow(color_white, "Time %02lu:%02lu:%02lu%s",
                         (unsigned long)(t / 3600),
                         (unsigned long)(t / 60 % 60),
                         (unsigned long)(t % 60),
                         ts->timeLocal ? "" : " UTC");
    }

    // Neighbour cells
    if (ts->nNeighbours != 0) {
        _ui_fieldTestRow(tetraMuted, "Neighbours: %u", ts->nNeighbours);
        for (uint8_t i = 0; i < ts->nNeighbours; i++) {
            const struct tetraStatusNeighbour *nb = &ts->neighbour[i];
            char prefix[32];
            const char *place = NULL;

            if (nb->freq != 0)
                _ui_fieldTestMhz(f, sizeof(f), nb->freq);
            else
                snprintf(f, sizeof(f), "carrier %u", nb->carrier);
            if (nb->other)
                place = "other net";
            else if (nb->la != 0xffff)
                place = tetraIds_laName(nb->la);
            if (place == NULL && nb->la != 0xffff) {
                snprintf(prefix, sizeof(prefix), "%s LA %u", f, nb->la);
                _ui_fieldTestRow(color_white, "%s", prefix);
                continue;
            }
            snprintf(prefix, sizeof(prefix), "%s%s", f, place ? " " : "");
            _ui_tetraFit(name, sizeof(name), FIELD_TEST_FONT, room, prefix,
                         place ? place : "", "");
            _ui_fieldTestRow(nb->other ? tetraMuted : color_white, "%s",
                             name);
        }
    }

    // Last measurement by cell tracking
    if (ts->nMeasured != 0) {
        _ui_tetraAge(age, sizeof(age), now - ts->measuredTime);
        _ui_fieldTestRow(tetraMuted, "Measured %s ago", age);
        for (uint8_t i = 0; i < ts->nMeasured; i++) {
            const struct tetraStatusMeasured *m = &ts->measured[i];
            bool serving = m->freq == ts->tunedHz;
            _ui_fieldTestRow(serving ? tetraGood : color_white, "%s %d dBm%s",
                             _ui_fieldTestMhz(f, sizeof(f), m->freq), m->rssi,
                             serving ? " *" : "");
        }
    } else if (ts->roamState != TETRA_STATUS_NO_ROAM) {
        _ui_fieldTestRow(tetraMuted, "Not measured yet");
    }
}

/**
 * Field test: what the receiver knows about the cell, its neighbours and
 * the signal, for checking reception. Scrolls; Enter searches for the best
 * signal, as long 0 does.
 */
void _ui_drawTetraFieldTest(ui_state_t *ui_state)
{
    struct tetraStatus ts;

    gfx_clearScreen();
    gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER, color_white,
              "TETRA test");
    if (last_state.channel.mode != OPMODE_TETRA) {
        gfx_print(layout.line2_pos, layout.line2_font, TEXT_ALIGN_CENTER,
                  tetraMuted, "Use in TETRA mode");
        return;
    }

    tetra_getStatus(&ts);
    _ui_fieldTestFill(&ts, last_state.rssi, getTick());

    // Rows that fit, scrolled without going past the last one
    uint16_t rowH = gfx_getFontHeight(FIELD_TEST_FONT) + 3;
    point_t pos = { layout.horizontal_pad,
                    (uint16_t)(layout.top_h + rowH + 1) };
    uint8_t rows = (CONFIG_SCREEN_HEIGHT - 1 - pos.y) / rowH + 1;
    uint8_t maxFirst = fieldTestRows > rows ? fieldTestRows - rows : 0;
    if (ui_state->menu_selected > maxFirst)
        ui_state->menu_selected = maxFirst;

    for (uint8_t i = ui_state->menu_selected;
         i < fieldTestRows && pos.y < CONFIG_SCREEN_HEIGHT; i++) {
        gfx_print(pos, FIELD_TEST_FONT, TEXT_ALIGN_LEFT, fieldTest[i].color,
                  "%s", fieldTest[i].text);
        pos.y += rowH;
    }
}

/**
 * One labelled bar of the TETRA meter: the label on the left, then a track
 * filled to value / max.
 */
static void _ui_drawTetraBar(point_t pos, uint16_t width, uint16_t height,
                             uint16_t labelWidth, const char *label,
                             unsigned value, unsigned max, color_t color)
{
    static const color_t track = { 45, 45, 45, 255 };
    static const color_t alarmTrack = { 120, 0, 0, 255 };
    point_t text = { pos.x, (uint16_t)(pos.y + height) };
    point_t bar = { (uint16_t)(pos.x + labelWidth), pos.y };
    uint16_t barWidth = width - labelWidth;

    gfx_print(text, FONT_SIZE_5PT, TEXT_ALIGN_LEFT,
              _ui_tetraColor(tetraMuted), "%s", label);
    gfx_drawRect(bar, barWidth, height, tetraAlarmScreen ? alarmTrack : track,
                 true);
    if (value > max)
        value = max;
    if (value != 0)
        gfx_drawRect(bar, (uint16_t)(barWidth * value / max), height,
                     _ui_tetraColor(color), true);
}

/**
 * The TETRA meter: speaker volume, signal strength and decoding quality,
 * each on a labelled bar. Signal and decoding are a traffic light: green
 * when good, yellow when fair, red when poor.
 */
static void _ui_drawTetraMeter(point_t pos, uint16_t width, uint16_t height,
                               rssi_t rssi, uint8_t volume)
{
    struct tetraStatus ts;
    tetra_getStatus(&ts);

    // Decoding quality: full at 10% phase error or better, empty at 45%,
    // where decoding fails
    unsigned quality = 0;
    if (ts.sync && ts.phaseErr < 45)
        quality = (ts.phaseErr <= 10) ? 255
                                       : (45 - ts.phaseErr) * 255 / 35;
    unsigned slevel = rssiToSlevel(rssi);

#ifdef CONFIG_UI_STATUS_BAR
    /* No meter: the bars of the status bar, coloured by the phase error
     * (good under 15 %, fair under 30 %) */
    (void)pos;
    (void)width;
    (void)height;
    (void)volume;
    (void)quality;
    enum uiDecode d = !ts.sync             ? UI_DECODE_NONE :
                      (ts.phaseErr < 15)   ? UI_DECODE_GOOD :
                      (ts.phaseErr < 30)   ? UI_DECODE_FAIR :
                                             UI_DECODE_POOR;
    _ui_frameSignal(slevel, d);
    return;
#endif

    // A thin volume bar, then the two readings, evenly spaced
    const uint16_t gap = 3;
    uint16_t label = gfx_getTextWidth(FONT_SIZE_5PT, "VOL") + 4;
#ifdef CONFIG_VOLUME_NOT_READ
    // The knob sets the volume in hardware: nothing to show
    (void)volume;
    uint16_t bar = (height - gap) / 2;
#else
    uint16_t vol = height / 8;
    uint16_t bar = (height - vol - 2 * gap) / 2;

    _ui_drawTetraBar(pos, width, vol, label, "VOL", volume, 255,
                     tetraMuted);
    pos.y += vol + gap;
#endif
    _ui_drawTetraBar(pos, width, bar, label, "SIG", slevel, 11,
                     _ui_tetraTraffic(slevel, 7, 4));
    pos.y += bar + gap;
    _ui_drawTetraBar(pos, width, bar, label, "DEC", quality, 255,
                     _ui_tetraTraffic(quality, 170, 90));
}

/**
 * During a call to or from an alarm talkgroup, paint the screen red.
 */
static void _ui_drawTetraAlarm(void)
{
    static const color_t alarmRed = { 170, 0, 0, 255 };
    struct tetraStatus ts;

    tetraAlarmScreen = false;
    if (last_state.channel.mode != OPMODE_TETRA)
        return;
    tetra_getStatus(&ts);
    tetraAlarmScreen = _ui_tetraCallShown(&ts) && ts.callAlarm;
    if (tetraAlarmScreen) {
        point_t origin = { 0, 0 };
        gfx_drawRect(origin, CONFIG_SCREEN_WIDTH, CONFIG_SCREEN_HEIGHT,
                     alarmRed, true);
    }
}
#endif

/**
 * Check whether the current mode shows a call instead of the frequency.
 * TETRA draws its own main screen.
 */
static bool _ui_callShown(void)
{
#ifdef CONFIG_M17
    rtxStatus_t status = rtx_getCurrentStatus();
    if ((status.opMode == OPMODE_M17) && status.lsfOk)
        return true;
#endif
    return false;
}

#ifdef CONFIG_UI_STATUS_BAR
/*
 * The status bar and the soft key footer of the main screens. What the
 * screen tells while drawing its body, forgotten after each frame.
 */
static struct {
    unsigned slevel;
    enum uiDecode decode;
    bool signal;
    enum uiPill pill;
    char note[24];
    bool noteActive;
    bool noteHeld; /* A held talkgroup: its own colour */
    bool noteZone; /* The zone memory mode is in: its own colour */
    bool lock;     /* A privacy key applies: a padlock by the mode */
    const char *mode;
    bool keysSet;
    const char *green;
    const char *red;
    char centre[16];
    int mic; /* -1: none */
} frame = { .mic = -1 };

/* The main screen drawn is the memory one (red goes back to VFO) */
static bool frameMemory;

static const color_t barBg = { 52, 52, 58, 255 };    /* Dark grey */
static const color_t barText = { 235, 235, 240, 255 };
static const color_t barEmpty = { 88, 88, 96, 255 };
static const color_t footBg = { 36, 36, 40, 255 };
static const color_t footText = { 180, 180, 186, 255 };
static const color_t keyGreen = { 61, 220, 95, 255 };
static const color_t keyRed = { 255, 90, 82, 255 };

void _ui_frameSignal(unsigned slevel, enum uiDecode decode)
{
    frame.slevel = slevel;
    frame.decode = decode;
    frame.signal = true;
}

enum uiDecode _ui_frameDecode(unsigned quality)
{
    if (quality == 0)
        return UI_DECODE_NONE;
    if (quality >= 170)
        return UI_DECODE_GOOD;
    if (quality >= 90)
        return UI_DECODE_FAIR;
    return UI_DECODE_POOR;
}

void _ui_framePill(enum uiPill pill)
{
    if (pill > frame.pill)
        frame.pill = pill;
}

void _ui_frameNote(const char *text, bool active)
{
    snprintf(frame.note, sizeof(frame.note), "%s", text);
    frame.noteActive = active;
    frame.noteHeld = false;
    frame.noteZone = false;
}

void _ui_frameDropHeld(void)
{
    if (frame.noteHeld) {
        frame.note[0] = '\0';
        frame.noteHeld = false;
    }
}

bool _ui_heldText(char *buf, size_t len)
{
    uint32_t held = 0;
    switch (last_state.channel.mode) {
#ifdef CONFIG_DMR_RX
        case OPMODE_DMR: held = dmrStatus_hold(); break;
#endif
#ifdef CONFIG_NXDN_RX
        case OPMODE_NXDN: held = nxdnStatus_hold(); break;
#endif
#ifdef CONFIG_P25_RX
        case OPMODE_P25: held = p25Status_hold(); break;
#endif
        default: break;
    }
    if (held == 0)
        return false;
    snprintf(buf, len, "Hold %lu", (unsigned long)held);
    return true;
}

/** The status bar's note is the zone: its own colour */
static void _ui_frameNoteZone(void)
{
    frame.noteZone = true;
}

/** The status bar's note is a held talkgroup: its own colour */
static void _ui_frameNoteHeld(void)
{
    frame.noteHeld = true;
}

void _ui_frameKeyed(void)
{
    frame.lock = true;
}

void _ui_frameMode(const char *name)
{
    frame.mode = name;
}

void _ui_frameKeys(const char *green, const char *red)
{
    frame.keysSet = true;
    frame.green = green;
    frame.red = red;
}

void _ui_frameCentre(const char *text)
{
    snprintf(frame.centre, sizeof(frame.centre), "%s", text);
}

void _ui_frameMic(unsigned level)
{
    frame.mic = (level > 255) ? 255 : (int)level;
}

/** Width of a text, a few letters at a time (see _ui_tetraTextWidth) */
static uint16_t _ui_frameTextWidth(fontSize_t font, const char *text)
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

/** The name of a mode, as on the status bar */
static const char *_ui_frameModeName(uint8_t mode)
{
    switch (mode) {
        case OPMODE_FM:
            return "FM";
        case OPMODE_DMR:
            return "DMR";
        case OPMODE_M17:
            return "M17";
#ifdef CONFIG_TETRA
        case OPMODE_TETRA:
            return "TETRA";
#endif
#ifdef CONFIG_NXDN_RX
        case OPMODE_NXDN:
            return "NXDN";
#endif
#ifdef CONFIG_P25_RX
        case OPMODE_P25:
            return "P25";
#endif
#ifdef CONFIG_DSTAR
        case OPMODE_DSTAR:
            return "D-STAR";
#endif
#ifdef CONFIG_YSF
        case OPMODE_YSF:
            return "YSF";
#endif
        default:
            return "";
    }
}

/*
 * The colour of the bars, held: it changes only once the new one has
 * stayed 2 s, so that a signal on the edge does not flash between two
 * (as the "signal good" words of the TETRA screen)
 */
#define FRAME_DECODE_HOLD_MS 2000

static enum uiDecode _ui_frameHeldDecode(enum uiDecode now)
{
    static enum uiDecode shown, want;
    static long long wantSince, drawnAt;
    long long t = getTick();

    if (t - drawnAt > 1000 || t == drawnAt) {
        /* Not drawn just before (or a still clock, as the host preview's):
         * straight to the one heard */
        shown = now;
        want = now;
    }
    drawnAt = t;
    if (now == shown) {
        want = shown;
    } else if (now != want) {
        want = now;
        wantSince = t;
    } else if (t - wantSince >= FRAME_DECODE_HOLD_MS) {
        shown = want;
    }
    return shown;
}

/**
 * The signal as five bars, rising left to right, 15 x 10 pixels, its
 * bottom right corner at (right, bottom).
 *
 * @return the x where it starts.
 */
static uint16_t _ui_frameBars(uint16_t right, uint16_t bottom)
{
    static const uint8_t heights[5] = { 2, 4, 6, 8, 10 };
    const uint16_t w = 2, step = 3;
    unsigned bars = 0;
    color_t fill = barText;

    if (frame.signal) {
        /* S8 (-79 dBm) and up: all five; one less each S-level, as the
         * thresholds -80, -86, -92, -98 and -104 dBm of the design */
        bars = (frame.slevel >= 8) ? 5 :
               (frame.slevel > 3)  ? frame.slevel - 3 : 0;
        static const color_t colors[] = {
            { 150, 150, 158, 255 }, /* No sync */
            { 61, 220, 95, 255 },   /* Good */
            { 245, 181, 36, 255 },  /* Fair */
            { 255, 90, 82, 255 },   /* Poor */
            { 235, 235, 240, 255 }, /* Plain */
        };
        fill = colors[_ui_frameHeldDecode(frame.decode)];
    }

    uint16_t x = right - 5 * step + 1;
    for (unsigned i = 0; i < 5; i++) {
        point_t p = { (uint16_t)(x + i * step),
                      (uint16_t)(bottom - heights[i] + 1) };
        gfx_drawRect(p, w, heights[i], (i < bars) ? fill : barEmpty, true);
    }
    return x;
}

/**
 * The battery, drawn in pixels as on the old top bar but smaller: an
 * outline 13 x 7 with its tip, filled to the charge, red when low.
 *
 * @return the x where it starts.
 */
static uint16_t _ui_frameBattery(uint16_t right, uint16_t top, uint8_t charge)
{
    static const color_t low = { 255, 90, 82, 255 };
    const uint16_t w = 13, h = 7;

    if (charge > 100)
        charge = 100;
    point_t body = { (uint16_t)(right - 1 - w), top };
    gfx_drawRect(body, w, h, barText, false);
    point_t tip = { (uint16_t)(body.x + w), (uint16_t)(top + 2) };
    gfx_drawRect(tip, 1, 3, barText, true);
    uint16_t fw = (uint16_t)(((w - 4) * charge + 50) / 100);
    if (charge > 0 && fw == 0)
        fw = 1;
    point_t f = { (uint16_t)(body.x + 2), (uint16_t)(top + 2) };
    if (fw > 0)
        gfx_drawRect(f, fw, h - 4, (charge < 20) ? low : barText, true);
    return body.x;
}

/**
 * Settings > Display > Battery "% in icon": a larger battery, 26 x 14,
 * filled green, amber or red to the charge, the number in it outlined dark
 * so that it reads on the fill and on the empty part alike.
 *
 * @return the x where it starts.
 */
static uint16_t _ui_frameBatteryPercent(uint16_t right, uint8_t charge)
{
    static const color_t green = { 61, 220, 95, 255 };
    static const color_t amber = { 245, 181, 36, 255 };
    static const color_t red = { 255, 90, 82, 255 };
    static const color_t dark = { 20, 20, 24, 255 };
    const uint16_t w = 26, h = 14, top = 1;

    if (charge > 100)
        charge = 100;
    point_t body = { (uint16_t)(right - 2 - w), top };
    gfx_drawRect(body, w, h, barText, false);
    /* Rounded corners */
    point_t c = body;
    gfx_setPixel(c, barBg);
    c.x = body.x + w - 1;
    gfx_setPixel(c, barBg);
    c.y = body.y + h - 1;
    gfx_setPixel(c, barBg);
    c.x = body.x;
    gfx_setPixel(c, barBg);
    point_t tip = { (uint16_t)(body.x + w), (uint16_t)(top + 3) };
    gfx_drawRect(tip, 2, h - 6, barText, true);

    uint16_t fw = (uint16_t)(((w - 4) * charge + 50) / 100);
    if (charge > 0 && fw == 0)
        fw = 1;
    point_t f = { (uint16_t)(body.x + 2), (uint16_t)(top + 2) };
    if (fw > 0)
        gfx_drawRect(f, fw, h - 4, (charge < 20) ? red
                                   : (charge < 50) ? amber : green, true);

    char text[4];
    snprintf(text, sizeof(text), "%u", charge);
    uint16_t tw = _ui_frameTextWidth(FONT_SIZE_6PT, text);
    point_t t = { (uint16_t)(body.x + (w - tw) / 2 + 1),
                  (uint16_t)(top + h - 3) };
    static const int8_t around[4][2] = { { -1, 0 }, { 1, 0 }, { 0, -1 },
                                         { 0, 1 } };
    for (int i = 0; i < 4; i++) {
        point_t o = { (uint16_t)(t.x + around[i][0]),
                      (uint16_t)(t.y + around[i][1]) };
        gfx_print(o, FONT_SIZE_6PT, TEXT_ALIGN_LEFT, dark, "%s", text);
    }
    gfx_print(t, FONT_SIZE_6PT, TEXT_ALIGN_LEFT, color_white, "%s", text);
    return body.x;
}

/** A small padlock, 5 x 6, its bottom left corner at pos */
static void _ui_frameLock(point_t pos, color_t color)
{
    point_t body = { pos.x, (uint16_t)(pos.y - 3) };
    gfx_drawRect(body, 5, 4, color, true);
    point_t a = { (uint16_t)(pos.x + 1), (uint16_t)(pos.y - 4) };
    point_t b = { (uint16_t)(pos.x + 1), (uint16_t)(pos.y - 5) };
    gfx_drawLine(a, b, color);
    a.x = b.x = (uint16_t)(pos.x + 3);
    gfx_drawLine(a, b, color);
    point_t top = { (uint16_t)(pos.x + 2), (uint16_t)(pos.y - 5) };
    gfx_setPixel(top, color);
}

/* Baseline of the text in the status bar */
#define BAR_TEXT_Y 12

void _ui_drawStatusBar(ui_state_t *ui_state)
{
    static const color_t pillBg[] = {
        { 200, 200, 206, 255 }, /* Idle */
        { 61, 220, 95, 255 },   /* RX */
        { 90, 200, 250, 255 },  /* Call */
        { 245, 181, 36, 255 },  /* Scan */
        { 229, 72, 77, 255 },   /* TX */
        { 110, 36, 40, 255 },   /* No TX */
    };
    static const char *const pillText[] = { "IDLE", "RX", "CALL", "SCAN",
                                            "TX", "NO TX" };
    const fontSize_t font = FONT_SIZE_6PT;
    const uint16_t h = layout.top_h;

    point_t origin = { 0, 0 };
    gfx_drawRect(origin, CONFIG_SCREEN_WIDTH, h, barBg, true);

    /* Left: the tag, square on the left, its right corners cut a pixel */
    const char *pt = pillText[frame.pill];
    uint16_t pw = _ui_frameTextWidth(font, pt) + 9;
    gfx_drawRect(origin, pw, h, pillBg[frame.pill], true);
    point_t corner = { (uint16_t)(pw - 1), 0 };
    gfx_setPixel(corner, barBg);
    corner.y = h - 1;
    gfx_setPixel(corner, barBg);
    point_t text = { 4, BAR_TEXT_Y };
    color_t pf = (frame.pill >= UI_PILL_TX) ? color_white : color_black;
    gfx_print(text, font, TEXT_ALIGN_LEFT, pf, "%s", pt);
    /* Twice, a pixel apart: a little heavier than the other text */
    text.x++;
    gfx_print(text, font, TEXT_ALIGN_LEFT, pf, "%s", pt);

    /* Right: the battery as set (Settings > Display > Battery), the bars,
     * the keypad lock */
    char pct[6];
    uint8_t charge = (last_state.charge > 100) ? 100 : last_state.charge;
    snprintf(pct, sizeof(pct), "%u%%", charge);
    uint16_t right = CONFIG_SCREEN_WIDTH - 3;
    uint8_t style = last_state.settings.batteryStyle;
    if (style == BATTERY_PERCENT_IN_ICON) {
        right = _ui_frameBatteryPercent(right + 1, charge);
    } else {
        if (style != BATTERY_ICON) {
            uint16_t wp = _ui_frameTextWidth(font, pct);
            point_t pp = { (uint16_t)(right - wp), BAR_TEXT_Y };
            gfx_print(pp, font, TEXT_ALIGN_LEFT, barText, "%s", pct);
            right = pp.x - 3;
        }
        if (style != BATTERY_PERCENT)
            right = _ui_frameBattery(right, 4, charge);
    }
    /* The bars only where there is a signal to show (not the spectrum) */
    if (frame.signal)
        right = _ui_frameBars(right - 5, 12);
    if (ui_state->input_locked) {
        point_t lp = { (uint16_t)(right - 9), 11 };
        _ui_frameLock(lp, barText);
        right = lp.x;
    }

    /*
     * Middle: the mode, then the note; when both do not fit, the note
     * alone (a held talkgroup matters more than the mode, which the
     * screen shows), shortened if it must be
     */
    const char *mode = (frame.mode != NULL)
                     ? frame.mode
                     : (last_state.channel.mode == OPMODE_FM
                        && last_state.channel.am)
                     ? "AM" : _ui_frameModeName(last_state.channel.mode);
    point_t mp = { (uint16_t)(pw + 4), BAR_TEXT_Y };
    int room = (int)right - 4 - (int)mp.x;
    uint16_t wm = _ui_frameTextWidth(font, mode);
    uint16_t wn = _ui_frameTextWidth(font, frame.note);
    /* The mode (or the screen's title) next to the tag; the note after it
     * in what is left */
    (void)wn;
    {
        gfx_print(mp, font, TEXT_ALIGN_LEFT, barText, "%s", mode);
        mp.x += wm + 5;
        room -= wm + 5;
    }
    if (frame.lock && room > 12) {
        /* A padlock, 9 x 10, amber, on the text's baseline */
        static const color_t lockAmber = { 255, 191, 0, 255 };
        uint16_t x = mp.x, y = mp.y;
        gfx_drawRect((point_t){ (uint16_t)(x + 2), (uint16_t)(y - 10) }, 5,
                     5, lockAmber, false);
        gfx_drawRect((point_t){ (uint16_t)(x + 3), (uint16_t)(y - 9) }, 3, 4,
                     lockAmber, false);
        gfx_drawRect((point_t){ x, (uint16_t)(y - 5) }, 9, 6, lockAmber,
                     true);
        mp.x += 14;
        room -= 14;
    }
    if (frame.note[0] != '\0') {
        static const color_t noteActive = { 245, 181, 36, 255 };
        static const color_t noteMuted = { 160, 160, 168, 255 };
        static const color_t noteHeld = { 255, 80, 170, 255 }; /* Pink */
        static const color_t noteZone = { 90, 200, 255, 255 }; /* Cyan */
        char note[sizeof(frame.note)];
        snprintf(note, sizeof(note), "%s", frame.note);
        /* Short of room the prefix goes first ("Hold ", "TG "): the colour
         * tells; then the rest scrolls through */
        const char *space = strchr(note, ' ');
        if ((int)_ui_frameTextWidth(font, note) > room && space != NULL)
            memmove(note, space + 1, strlen(space));
        char shown[sizeof(frame.note)];
        _ui_scrollFit(shown, sizeof(shown), font,
                      (uint16_t)(room > 0 ? room : 0), "", note, "");
        color_t c = frame.noteHeld ? noteHeld
                  : frame.noteZone ? noteZone
                  : frame.noteActive ? noteActive : noteMuted;
        if (room > 0 && shown[0] != '\0')
            gfx_print(mp, font, TEXT_ALIGN_LEFT, c, "%s", shown);
    }
}

bool _ui_frameCentreFits(const char *text, const char *green,
                         const char *red)
{
    const fontSize_t font = FONT_SIZE_6PT;
    /* As _ui_drawFooter() lays the labels out, 8 px clear of each */
    int left = green != NULL ? 11 + _ui_frameTextWidth(font, green) + 8 : 4;
    int right = CONFIG_SCREEN_WIDTH - 4;
    if (red != NULL)
        right -= _ui_frameTextWidth(font, red) + 7 + 8;
    int w = _ui_frameTextWidth(font, text);
    int x = (CONFIG_SCREEN_WIDTH - w) / 2;
    return x >= left && x + w <= right;
}

void _ui_drawFooter(const char *green, const char *red)
{
    const fontSize_t font = FONT_SIZE_6PT;
    const uint16_t baseline = CONFIG_SCREEN_HEIGHT - 3;

    point_t origin = { 0, UI_FOOTER_Y };
    gfx_drawRect(origin, CONFIG_SCREEN_WIDTH, UI_FOOTER_H, footBg, true);

    /* Green on the left, red on the right, as the keys */
    if (green != NULL) {
        point_t sq = { 4, (uint16_t)(UI_FOOTER_Y + 4) };
        gfx_drawRect(sq, 4, 4, keyGreen, true);
        point_t t = { 11, baseline };
        gfx_print(t, font, TEXT_ALIGN_LEFT, footText, "%s", green);
    }
    if (red != NULL) {
        uint16_t w = _ui_frameTextWidth(font, red);
        point_t t = { (uint16_t)(CONFIG_SCREEN_WIDTH - 4 - w), baseline };
        gfx_print(t, font, TEXT_ALIGN_LEFT, footText, "%s", red);
        point_t sq = { (uint16_t)(t.x - 7), (uint16_t)(UI_FOOTER_Y + 4) };
        gfx_drawRect(sq, 4, 4, keyRed, true);
    }
}

/** What red does on the main screen now */
static const char *_ui_frameRedLabel(const ui_state_t *ui_state)
{
#ifdef CONFIG_SCAN
    if (ui_state->scan_on)
        return "Stop";
#endif
#ifdef CONFIG_TETRA
    if (last_state.channel.mode == OPMODE_TETRA) {
        struct tetraStatus ts;
        tetra_getStatus(&ts);
        long long now = getTick();
        if (ts.call || tetraSpeech_playing())
            return "Stop";
        if (_ui_tetraSdsShown(&ts, now) || _ui_tetraMoveShown(&ts, now))
            return "Close";
    }
#endif
    /* DMR, NXDN and P25 stop the call shown first */
    if (frame.pill == UI_PILL_CALL && last_state.channel.mode != OPMODE_M17
        && last_state.channel.mode != OPMODE_TETRA)
        return "Stop";
#ifdef CONFIG_REPLAY
    /* Red's own short action (settings.redShort) */
    switch (settings_redShort(&last_state.settings)) {
        case P2_CHAN_VFO: break;
        case P2_SCAN:
            return (last_state.channel.mode == OPMODE_TETRA) ? "Search"
                                                             : "Scan";
        case P2_NONE:     return NULL;
        case P2_REPLAY:   return "Replay";
        case P2_MONITOR:  return "Monitor";
        case P2_REVERSE:  return "Reverse";
        case P2_DUAL_WATCH: return "D-Watch";
        case P2_POWER:    return "Power";
        case P2_LOCK:     return "Lock";
        case P2_SPECTRUM: return "Scope";
        case P2_TORCH:    return "Torch";
        case P2_TG_HOLD:  return "Hold";
        case P2_DW_SWAP:  return "A/B";
        case P2_STEP:     return "Step";
        case P2_ZONES:    return "Zones";
        case P2_KEEP_FREQ: return "Keep f";
        default:          break;
    }
#endif
    return frameMemory ? "VFO" : "Memory";
}

void _ui_frameDraw(ui_state_t *ui_state)
{
    rtxStatus_t rtx = rtx_getCurrentStatus();

    /* What the radio does, from what the body told and what is known */
    if (rtx.opStatus == TX)
        frame.pill = UI_PILL_TX;
    /* PTT held on a channel, or at a moment, the radio may not transmit */
    else if (platform_getPttStatus()
             && (last_state.channel.rx_only || last_state.txDisable
                 || last_state.txTimedOut || last_state.settings.txOff
                 || !txBand_rated(last_state.channel.tx_frequency)
#ifdef CONFIG_SCAN
                 || (last_state.watchHz != 0 && !last_state.watchTxOk)
#endif
                 ))
        frame.pill = UI_PILL_NOTX;
#ifdef CONFIG_SCAN
    if (ui_state->scan_on)
        _ui_framePill(UI_PILL_SCAN);
#endif
    if ((last_state.channel.mode == OPMODE_FM
         || last_state.channel.mode == OPMODE_M17)
        && rtx_rxSquelchOpen())
        _ui_framePill(UI_PILL_RX);

    _ui_drawStatusBar(ui_state);

    const char *green = "Menu";
    const char *red = _ui_frameRedLabel(ui_state);
#ifdef CONFIG_SCAN
    if (ui_state->scan_on)
        green = ui_state->scan_stopped ? "Stay" : NULL;
#endif
    if (frame.keysSet) {
        green = frame.green;
        red = frame.red;
    }
    _ui_drawFooter(green, red);

    /* The middle of the footer: the microphone, or a short text */
    if (frame.mic >= 0) {
        static const color_t track = { 70, 70, 76, 255 };
        static const color_t mic = { 229, 72, 77, 255 };
        const uint16_t w = 40, h = 4;
        point_t p = { (uint16_t)((CONFIG_SCREEN_WIDTH - w) / 2),
                      (uint16_t)(UI_FOOTER_Y + 4) };
        gfx_drawRect(p, w, h, track, true);
        if (frame.mic > 0)
            gfx_drawRect(p, (uint16_t)(w * frame.mic / 255), h, mic, true);
    } else if (frame.centre[0] != '\0') {
        point_t p = { 0, CONFIG_SCREEN_HEIGHT - 3 };
        gfx_print(p, FONT_SIZE_6PT, TEXT_ALIGN_CENTER, footText, "%s",
                  frame.centre);
    }

    memset(&frame, 0, sizeof(frame));
    frame.mic = -1;
}

/* A small loudspeaker, 9 x 7, its bottom left corner at pos */
static void _ui_cardSpeaker(point_t pos, color_t color)
{
    point_t body = { pos.x, (uint16_t)(pos.y - 4) };
    gfx_drawRect(body, 2, 3, color, true);
    for (int i = 0; i < 3; i++) {
        point_t a = { (uint16_t)(pos.x + 2 + i), (uint16_t)(pos.y - 4 - i) };
        point_t b = { (uint16_t)(pos.x + 2 + i), (uint16_t)(pos.y - 2 + i) };
        gfx_drawLine(a, b, color);
    }
    point_t a = { (uint16_t)(pos.x + 7), (uint16_t)(pos.y - 5) };
    point_t b = { (uint16_t)(pos.x + 7), (uint16_t)(pos.y - 1) };
    gfx_drawLine(a, b, color);
    a.x = b.x = (uint16_t)(pos.x + 9);
    a.y = (uint16_t)(pos.y - 6);
    b.y = pos.y;
    gfx_drawLine(a, b, color);
}

/* The radio mast of the TETRA screens, smaller: 9 x 9 */
static void _ui_cardTower(point_t pos, color_t color)
{
    static const char *const tower[] = {
        "#.......#", "#.#...#.#", "#.#.#.#.#", ".#..#..#.", "....#....",
        "...#.#...", "...###...", "..#...#..", "..#...#..",
    };
    for (size_t y = 0; y < 9; y++) {
        for (size_t x = 0; x < 9; x++) {
            if (tower[y][x] != '#')
                continue;
            point_t px = { (uint16_t)(pos.x + x), (uint16_t)(pos.y - 8 + y) };
            gfx_setPixel(px, color);
        }
    }
}

/** Shorten a text, in place, until it fits in width pixels */
static void _ui_cardFit(char *text, fontSize_t font, uint16_t width)
{
    size_t n = strlen(text);
    while (n > 0 && _ui_frameTextWidth(font, text) > width)
        text[--n] = '\0';
}

void _ui_drawCallCard(const struct uiCallCard *c)
{
    static const color_t grey = { 150, 150, 150, 255 };
    static const color_t darkRule = { 46, 46, 51, 255 };
    static const color_t green = { 61, 220, 95, 255 };
    const color_t muted = c->plain ? color_white : grey;
    const color_t rule = c->plain ? color_white : darkRule;
    const color_t mast = c->plain ? color_white : green;
    const uint16_t left = 5;
    const uint16_t width = CONFIG_SCREEN_WIDTH - 2 * left;
    char buf[48];
    uint16_t y = layout.top_h + 10;

    /* First line: what it is, left; how long, right */
    point_t p = { left, y };
    snprintf(buf, sizeof(buf), "%s", (c->label != NULL) ? c->label : "");
    uint16_t ws = 0;
    if (c->state != NULL) {
        ws = _ui_frameTextWidth(FONT_SIZE_6PT, c->state);
        uint16_t sx = CONFIG_SCREEN_WIDTH - left - ws;
        point_t sp = { sx, y };
        gfx_print(sp, FONT_SIZE_6PT, TEXT_ALIGN_LEFT, c->stateColor, "%s",
                  c->state);
        if (c->speaker) {
            point_t ic = { (uint16_t)(sx - 13), y };
            _ui_cardSpeaker(ic, c->stateColor);
            ws += 13;
        } else if (c->lock) {
            point_t ic = { (uint16_t)(sx - 8), y };
            _ui_frameLock(ic, c->stateColor);
            ws += 8;
        }
    }
    _ui_cardFit(buf, FONT_SIZE_6PT, width - ws - 4);
    gfx_print(p, FONT_SIZE_6PT, TEXT_ALIGN_LEFT, c->labelColor, "%s", buf);

    /* Who is called, large, in the largest font it fits: the name from the
     * contacts when there is one, as the number tells nothing more */
    static const fontSize_t fonts[] = { FONT_SIZE_16PT, FONT_SIZE_12PT,
                                        FONT_SIZE_10PT, FONT_SIZE_8PT };
    fontSize_t big = FONT_SIZE_8PT;
    const bool named = (c->name != NULL) && (c->name[0] != '\0');
    snprintf(buf, sizeof(buf), "%s",
             named ? c->name : ((c->dst != NULL) ? c->dst : ""));
    for (size_t i = 0; i < sizeof(fonts) / sizeof(fonts[0]); i++) {
        big = fonts[i];
        if (_ui_frameTextWidth(big, buf) <= width)
            break;
    }
    _ui_cardFit(buf, big, width);
    y += gfx_getFontHeight(FONT_SIZE_16PT) + 3;
    p.x = left - 1;
    p.y = y;
    gfx_print(p, big, TEXT_ALIGN_LEFT, c->dstColor, "%s", buf);

    /* Then who talks */
    p.x = left;
    y += gfx_getFontHeight(FONT_SIZE_8PT) + 4;
    p.y = y;
    gfx_print(p, FONT_SIZE_6PT, TEXT_ALIGN_LEFT, muted, "from ");
    p.x += _ui_frameTextWidth(FONT_SIZE_6PT, "from ");
    if (c->src != NULL) {
        snprintf(buf, sizeof(buf), "%s", c->src);
        _ui_cardFit(buf, FONT_SIZE_8PT, width - (p.x - left));
        gfx_print(p, FONT_SIZE_8PT, TEXT_ALIGN_LEFT, color_white, "%s", buf);
    } else {
        gfx_print(p, FONT_SIZE_8PT, TEXT_ALIGN_LEFT, muted, "unknown");
    }

    /* A saved call: where it was heard */
    if (c->where != NULL) {
        p.x = left;
        y += gfx_getFontHeight(FONT_SIZE_8PT) + 1;
        p.y = y;
        snprintf(buf, sizeof(buf), "%s", c->where);
        _ui_cardFit(buf, FONT_SIZE_6PT, width);
        _ui_freqTailLine(p, FONT_SIZE_6PT, muted, buf);
    }

    /* Where: centred under a rule, above the footer, with the mast */
    if (c->place != NULL) {
        uint16_t ry = UI_FOOTER_Y - 15;
        point_t ra = { left, ry };
        gfx_drawRect(ra, width, 1, rule, true);
        char place[40];
        snprintf(place, sizeof(place), "%s", c->place);
        const uint16_t icon = c->noMast ? 0 : 12;
        _ui_cardFit(place, FONT_SIZE_6PT, width - icon);
        uint16_t wt = _ui_frameTextWidth(FONT_SIZE_6PT, place);
        int x = ((int)CONFIG_SCREEN_WIDTH - (int)wt - icon) / 2;
        point_t tp = { (uint16_t)(x < 0 ? 0 : x), (uint16_t)(UI_FOOTER_Y - 3) };
        if (!c->noMast)
            _ui_cardTower(tp, mast);
        tp.x += icon;
        _ui_freqTailLine(tp, FONT_SIZE_6PT, muted, place);
    }
}
#endif

#ifdef CONFIG_UI_STATUS_BAR
/** The splash's badge, its top left at x, y, each pixel scale wide */
void _ui_drawBadge(uint16_t bx, uint16_t by, uint16_t scale)
{
    for (uint16_t y = 0; y < SPLASH_BADGE_SIZE; y++) {
        for (uint16_t x = 0; x < SPLASH_BADGE_SIZE; x++) {
            uint8_t i = splashBadge[y][x];
            if (i == 0)
                continue;
            color_t c = { splashBadgePalette[i][0], splashBadgePalette[i][1],
                          splashBadgePalette[i][2], 255 };
            point_t px = { (uint16_t)(bx + x * scale),
                           (uint16_t)(by + y * scale) };
            gfx_drawRect(px, scale, scale, c, true);
        }
    }
}

/* The radio's start screen: the badge on the left, the name, website and
 * author on the right, the version at the bottom */
void _ui_drawSplash(void)
{
    static const color_t red = { 240, 64, 56, 255 };
    static const color_t site = { 255, 150, 140, 255 };
    static const color_t grey = { 130, 130, 140, 255 };

    gfx_clearScreen();

    /* The badge at 2x, in the space above the footer */
    const uint16_t scale = 2;
    const uint16_t side = SPLASH_BADGE_SIZE * scale;
    const uint16_t bx = 4;
    const uint16_t by = (uint16_t)((UI_FOOTER_Y - side) / 2);
    _ui_drawBadge(bx, by, scale);

    /* On the right, each in the largest font that fits: "Super" red, "62"
     * white, a rule, the website and the name */
    const uint16_t left = bx + side + 4;
    const uint16_t width = CONFIG_SCREEN_WIDTH - left - 2;
    const uint16_t cx = left + width / 2;
    fontSize_t big = FONT_SIZE_16PT;
    while (big > FONT_SIZE_5PT && gfx_getTextWidth(big, "Super62") > width)
        big--;
    fontSize_t small = FONT_SIZE_8PT;
    while (small > FONT_SIZE_5PT
           && gfx_getTextWidth(small, "Jackson Zhou") > width)
        small--;
    const uint16_t hs = gfx_getFontHeight(small);
    uint16_t w1 = gfx_getTextWidth(big, "Super");
    uint16_t w2 = gfx_getTextWidth(big, "62");
    uint16_t x = (uint16_t)(cx - (w1 + w2) / 2);
    uint16_t y = by + 30; /* Baseline */
    gfx_print((point_t){ x, y }, big, TEXT_ALIGN_LEFT, red, "Super");
    gfx_print((point_t){ (uint16_t)(x + w1), y }, big, TEXT_ALIGN_LEFT,
              color_white, "62");
    gfx_drawRect((point_t){ (uint16_t)(cx - 24), (uint16_t)(y + 6) }, 48, 1,
                 red, true);
    y += 9 + hs + 4;
    gfx_print((point_t){ (uint16_t)(cx - gfx_getTextWidth(small, "jkzhou.ca")
                                            / 2),
                         y },
              small, TEXT_ALIGN_LEFT, site, "jkzhou.ca");
    y += hs + 4;
    gfx_print((point_t){ (uint16_t)(cx - gfx_getTextWidth(small,
                                                          "Jackson Zhou")
                                            / 2),
                         y },
              small, TEXT_ALIGN_LEFT, color_white, "Jackson Zhou");

    /* General > Boot message, its own line under the name */
    if (state.settings.bootMsg[0] != '\0') {
        static const color_t amber = { 255, 190, 60, 255 };
        y += hs + 6;
        gfx_print((point_t){ (uint16_t)(cx - gfx_getTextWidth(small,
                                          state.settings.bootMsg) / 2), y },
                  small, TEXT_ALIGN_LEFT, amber, "%s", state.settings.bootMsg);
    }

#ifdef GIT_VERSION
    /* Without the name before it; too long, its parts after the last dash
     * go (the commits since, the build) */
    char ver[40];
    const char *gv = GIT_VERSION;
    if (strncmp(gv, "super62-", 8) == 0)
        gv += 8;
    snprintf(ver, sizeof(ver), "%s", gv);
    char *dash;
    while (gfx_getTextWidth(FONT_SIZE_6PT, ver) > CONFIG_SCREEN_WIDTH - 8
           && (dash = strrchr(ver, '-')) != NULL)
        *dash = '\0';
    gfx_print((point_t){ 0, (uint16_t)(CONFIG_SCREEN_HEIGHT - 3) },
              FONT_SIZE_6PT, TEXT_ALIGN_CENTER, grey, "%s", ver);
#endif
}
#endif

void _ui_drawMainBackground()
{
    // Print top bar line of hline_h pixel height
    gfx_drawHLine(layout.top_h, layout.hline_h, color_grey);
    // Print bottom bar line of 1 pixel height
    gfx_drawHLine(CONFIG_SCREEN_HEIGHT - layout.bottom_h - 1, layout.hline_h, color_grey);
}

#if defined(CONFIG_BATTERY_PERCENT_ICON) && !defined(CONFIG_UI_STATUS_BAR)
/*
 * The battery icon of the top bar: a wide, low battery with its tip, the
 * charge as a coloured fill and as a number in the middle
 */
#define BAT_W 32 /* Body, tip excluded */
#define BAT_H 12
#define BAT_TIP_W 2
#define BAT_TIP_H 4

/** @return the x where it starts */
static uint16_t _ui_drawBatteryPercent(uint16_t right, uint8_t charge)
{
    const color_t white = { 255, 255, 255, 255 };
    const color_t black = { 0, 0, 0, 255 };
    const color_t green = { 60, 220, 90, 255 };
    const color_t amber = { 250, 190, 30, 255 };
    const color_t red = { 240, 60, 50, 255 };

    if (charge > 100)
        charge = 100;
    color_t fill = (charge < 20) ? red : (charge < 50) ? amber : green;

    point_t body = { (uint16_t)(right - BAT_TIP_W - BAT_W),
                     (uint16_t)((layout.top_h - BAT_H) / 2) };

    /* Outline with rounded corners, and the tip */
    gfx_drawRect(body, BAT_W, BAT_H, white, false);
    point_t corner = body;
    gfx_setPixel(corner, black);
    corner.x = body.x + BAT_W - 1;
    gfx_setPixel(corner, black);
    corner.y = body.y + BAT_H - 1;
    gfx_setPixel(corner, black);
    corner.x = body.x;
    gfx_setPixel(corner, black);
    point_t tip = { (uint16_t)(body.x + BAT_W),
                    (uint16_t)(body.y + (BAT_H - BAT_TIP_H) / 2) };
    gfx_drawRect(tip, BAT_TIP_W, BAT_TIP_H, white, true);

    /* The fill, inside a one pixel gap */
    uint16_t inner = BAT_W - 4;
    uint16_t w = (uint16_t)((inner * charge + 50) / 100);
    if (charge > 0 && w == 0)
        w = 1;
    point_t f = { (uint16_t)(body.x + 2), (uint16_t)(body.y + 2) };
    if (w > 0)
        gfx_drawRect(f, w, BAT_H - 4, fill, true);

    /* The percentage in the middle, white with a dark outline: it reads on
     * the fill and on the empty part alike */
    char text[4];
    snprintf(text, sizeof(text), "%u", charge);
    uint16_t tw = gfx_getTextWidth(FONT_SIZE_6PT, text);
    point_t t = { (uint16_t)(body.x + (BAT_W - tw) / 2 + 1),
                  (uint16_t)(body.y + BAT_H - 3) };
    static const int8_t around[4][2] = { { -1, 0 }, { 1, 0 }, { 0, -1 },
                                         { 0, 1 } };
    for (int i = 0; i < 4; i++) {
        point_t o = { (uint16_t)(t.x + around[i][0]),
                      (uint16_t)(t.y + around[i][1]) };
        gfx_print(o, FONT_SIZE_6PT, TEXT_ALIGN_LEFT, black, "%s", text);
    }
    gfx_print(t, FONT_SIZE_6PT, TEXT_ALIGN_LEFT, white, "%s", text);
    return body.x;
}
#endif

#if CONFIG_SCREEN_HEIGHT > 127 && !defined(CONFIG_UI_STATUS_BAR)
/*
 * Top bar parts of the 128-line screens: the battery on the right
 */
static const color_t topLow = { 240, 60, 50, 255 };

/**
 * The battery: an outline filled to the charge, red when low.
 *
 * @return the x where it starts.
 */
static uint16_t _ui_drawTopBatteryIcon(uint16_t right, uint8_t charge)
{
    const uint16_t w = 20, h = 10, tipW = 2, tipH = 4;
    if (charge > 100)
        charge = 100;
    point_t body = { (uint16_t)(right - tipW - w),
                     (uint16_t)((layout.top_h - h) / 2) };
    color_t fill = (charge < 20) ? topLow : color_white;

    gfx_drawRect(body, w, h, color_white, false);
    point_t tip = { (uint16_t)(body.x + w),
                    (uint16_t)(body.y + (h - tipH) / 2) };
    gfx_drawRect(tip, tipW, tipH, color_white, true);
    uint16_t fw = (uint16_t)(((w - 4) * charge + 50) / 100);
    if (charge > 0 && fw == 0)
        fw = 1;
    point_t f = { (uint16_t)(body.x + 2), (uint16_t)(body.y + 2) };
    if (fw > 0)
        gfx_drawRect(f, fw, h - 4, fill, true);
    return body.x;
}

/**
 * The percentage, right-aligned, in the small font of the talkgroup filter
 * beside it, on the same line. @return the x where it starts
 */
static uint16_t _ui_drawTopPercent(uint16_t right, uint8_t charge)
{
    char text[6];
    snprintf(text, sizeof(text), "%u%%", (charge > 100) ? 100 : charge);
    uint16_t w = gfx_getTextWidth(FONT_SIZE_6PT, text);
    point_t p = { (uint16_t)(right - w), (uint16_t)(layout.top_pos.y - 2) };
    gfx_print(p, FONT_SIZE_6PT, TEXT_ALIGN_LEFT,
              (charge < 20) ? topLow : color_white, "%s", text);
    return p.x;
}
#endif

void _ui_drawMainTop(ui_state_t * ui_state)
{
#ifdef CONFIG_RTC
    // Print clock on top bar
    datetime_t local_time = utcToLocalTime(last_state.time,
                                           last_state.settings.utc_timezone);
    gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
              color_white, "%02d:%02d:%02d", local_time.hour,
              local_time.minute, local_time.second);
#endif
    topFreeLeft = layout.horizontal_pad;
    topFreeRight = CONFIG_SCREEN_WIDTH - layout.horizontal_pad;

#ifdef CONFIG_UI_STATUS_BAR
    /* The status bar is drawn last, by _ui_frameDraw(): only the note */
    (void)ui_state;
    uint16_t right = topFreeRight;
#else
#if CONFIG_SCREEN_HEIGHT > 127
    // Left: the keypad lock
    if (ui_state->input_locked == true) {
        point_t p = { topFreeLeft, layout.top_pos.y };
        gfx_drawSymbol(p, layout.top_symbol_size, TEXT_ALIGN_LEFT,
                       color_white, SYMBOL_LOCK);
        topFreeLeft += 12;
    }
#endif

    // Right: the battery, as set, and the signal bars left of it
    uint16_t right = CONFIG_SCREEN_WIDTH - layout.horizontal_pad;
#ifdef CONFIG_BAT_NONE
    // If the radio has no built-in battery, print input voltage
    gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_RIGHT,
              color_white,"%u.%uV", last_state.v_bat/1000, (last_state.v_bat % 1000) /100);
    right -= gfx_getTextWidth(layout.top_font, "00.0V");
#elif CONFIG_SCREEN_HEIGHT > 127
    uint8_t charge = last_state.charge;
    switch (last_state.settings.batteryStyle) {
        case BATTERY_ICON:
            right = _ui_drawTopBatteryIcon(right, charge);
            break;
        case BATTERY_PERCENT:
            right = _ui_drawTopPercent(right, charge);
            break;
        case BATTERY_PERCENT_IN_ICON:
#ifdef CONFIG_BATTERY_PERCENT_ICON
            right = _ui_drawBatteryPercent(right, charge);
#else
            right = _ui_drawTopBatteryIcon(right, charge);
#endif
            break;
        default:
            right = _ui_drawTopPercent(right, charge);
            right = _ui_drawTopBatteryIcon(right - 3, charge);
            break;
    }
#else
    // print battery icon on top bar, use 4 px padding
    uint16_t bat_width = CONFIG_SCREEN_WIDTH / 9;
    uint16_t bat_height = layout.top_h - (layout.status_v_pad * 2);
    point_t bat_pos = {CONFIG_SCREEN_WIDTH - bat_width - layout.horizontal_pad,
                    layout.status_v_pad};
    gfx_drawBattery(bat_pos, bat_width, bat_height, last_state.charge);
    right = bat_pos.x;
#endif
#endif /* CONFIG_UI_STATUS_BAR */
    // T mode: the talkgroup filter, if the built-in list defines any,
    // yellow while it holds calls back; or a held talkgroup, named as in
    // the calls
#ifdef CONFIG_TETRA
    const char *tgPrefix = NULL;
    char tgName[24] = "";
    color_t tgColor = yellow_fab413;
    if ((last_state.channel.mode == OPMODE_TETRA) && (tetraIds_held() != 0)) {
        tgPrefix = "Hold ";
        _ui_tetraSsiName(tgName, sizeof(tgName), tetraIds_held(),
                         _ui_tetraIsGroup(tetraIds_held()));
    } else if ((last_state.channel.mode == OPMODE_TETRA)
               && (tetraIds_filterCount() > 1)
               && (last_state.ui_screen != MAIN_MEM)
               && (last_state.ui_screen != MAIN_VFO)) {
        size_t filter = tetraIds_selectedFilter();
        /* One of only NXDN or P25 talkgroups lets everything through here */
        if (filter < tetraIds_filterCount()
            && !tetraIds_filterApplies(filter))
            filter = 0;
        tgPrefix = "TG ";
        snprintf(tgName, sizeof(tgName), "%s", tetraIds_filterName(filter));
        if (filter == 0)
            tgColor = color_white;
    }
#ifdef CONFIG_CHLIST
    /* N and P mode: the talkgroup filter, when one holds their talkgroups;
     * on the idle main screens it is in the header (_ui_tgFilterText) */
    if ((last_state.channel.mode == OPMODE_NXDN
         || last_state.channel.mode == OPMODE_P25)
        && last_state.ui_screen != MAIN_MEM
        && last_state.ui_screen != MAIN_VFO
        && tetraIds_selectedFilter() < tetraIds_filterCount()) {
        size_t filter = tetraIds_selectedFilter();
        uint32_t m = (last_state.channel.mode == OPMODE_NXDN)
                   ? CHLIST_NXDN_NAME : CHLIST_P25_NAME;
        if (chlist_filterUsed(m, filter)) {
            tgPrefix = "TG ";
            snprintf(tgName, sizeof(tgName), "%s",
                     tetraIds_filterName(filter));
        }
    }
#endif
#endif

    topFreeRight = right;

#ifdef CONFIG_TETRA
    /* D, N and P mode: a held talkgroup, in its own colour */
    {
        uint32_t held = 0;
        switch (last_state.channel.mode) {
#ifdef CONFIG_DMR_RX
            case OPMODE_DMR: held = dmrStatus_hold(); break;
#endif
#ifdef CONFIG_NXDN_RX
            case OPMODE_NXDN: held = nxdnStatus_hold(); break;
#endif
#ifdef CONFIG_P25_RX
            case OPMODE_P25: held = p25Status_hold(); break;
#endif
            default: break;
        }
        if (held != 0) {
            tgPrefix = "Hold ";
            snprintf(tgName, sizeof(tgName), "%lu", (unsigned long)held);
            tgColor = tetraHeld;
        }
    }
#ifdef CONFIG_CHLIST
    /* The zone: in the header row (_ui_mdHeader), not here */
#endif
    if (tgPrefix != NULL)
        _ui_tetraTopText(tgPrefix, tgName, tgColor);
#endif
#if CONFIG_SCREEN_HEIGHT <= 127
    if (ui_state->input_locked == true)
      gfx_drawSymbol(layout.top_pos, layout.top_symbol_size, TEXT_ALIGN_LEFT,
                     color_white, SYMBOL_LOCK);
#endif
}

void _ui_tgFilterText(char *buf, size_t len)
{
    buf[0] = '\0';
#if defined(CONFIG_TETRA) && defined(CONFIG_CHLIST)
    if ((last_state.channel.mode != OPMODE_NXDN
         && last_state.channel.mode != OPMODE_P25)
        || tetraIds_selectedFilter() >= tetraIds_filterCount())
        return;
    size_t filter = tetraIds_selectedFilter();
    uint32_t m = (last_state.channel.mode == OPMODE_NXDN) ? CHLIST_NXDN_NAME
                                                          : CHLIST_P25_NAME;
    if (filter != 0 && chlist_filterUsed(m, filter))
        snprintf(buf, len, "TG %s", tetraIds_filterName(filter));
#else
    (void)len;
#endif
}

void _ui_drawBankChannel()
{
    // Print Bank number, channel number and Channel name
    uint16_t b = (last_state.bank_enabled) ? last_state.bank : 0;
    gfx_print(layout.line1_pos, layout.line1_font, TEXT_ALIGN_CENTER,
              color_white, "%01d-%03d: %.12s",
              b, last_state.channel_number, last_state.channel.name);
}

const char* _ui_getToneEnabledString(bool tone_tx_enable, bool tone_rx_enable,
        bool use_abbreviation)
{
    const char *strings[2][4] = {
        {
            currentLanguage->None,
            currentLanguage->Encode,
            currentLanguage->Decode,
            currentLanguage->Both,
        }, {
            "N",
            "T",
            "R",
            "B"
        }
    };


    uint8_t index = (tone_rx_enable << 1) | (tone_tx_enable);
    return strings[use_abbreviation][index];
}

void _ui_drawModeInfo(ui_state_t* ui_state)
{
    char bw_str[8] = { 0 };

    switch(last_state.channel.mode)
    {
        case OPMODE_FM:

            // Get Bandwidth string
            if(last_state.channel.bandwidth == BW_12_5)
                sniprintf(bw_str, 8, "NFM");
            else if(last_state.channel.bandwidth == BW_25)
                sniprintf(bw_str, 8, "FM");

            // Get encdec string
            bool tone_tx_enable = last_state.channel.fm.txToneEn;
            bool tone_rx_enable = last_state.channel.fm.rxToneEn;
            // Print Bandwidth, Tone and encdec info
            if (tone_tx_enable || tone_rx_enable)
            {
                uint16_t tone = ctcss_tone[last_state.channel.fm.txTone];
                gfx_print(layout.line2_pos, layout.line2_font, TEXT_ALIGN_CENTER,
                          color_white, "%s %d.%d %s", bw_str, (tone / 10),
                          (tone % 10), _ui_getToneEnabledString(tone_tx_enable, tone_rx_enable, true));
            }
            else
            {
                gfx_print(layout.line2_pos, layout.line2_font, TEXT_ALIGN_CENTER,
                          color_white, "%s", bw_str );
            }
            break;

        case OPMODE_DMR:
            // Print talkgroup
            gfx_print(layout.line2_pos, layout.line2_font, TEXT_ALIGN_CENTER,
                    color_white, "DMR TG%s", "");
            break;

        #ifdef CONFIG_M17
        case OPMODE_M17:
        {
            // Print M17 Destination ID on line 3 of 3
            rtxStatus_t rtxStatus = rtx_getCurrentStatus();

            if(rtxStatus.lsfOk)
            {
                // Destination address
                gfx_drawSymbol(layout.line2_pos, layout.line2_symbol_size, TEXT_ALIGN_LEFT,
                               color_white, SYMBOL_CALL_RECEIVED);

                gfx_print(layout.line2_pos, layout.line2_font, TEXT_ALIGN_CENTER,
                          color_white, "%s", rtxStatus.M17_dst);

                // Source address
                gfx_drawSymbol(layout.line1_pos, layout.line1_symbol_size, TEXT_ALIGN_LEFT,
                               color_white, SYMBOL_CALL_MADE);

                gfx_print(layout.line1_pos, layout.line2_font, TEXT_ALIGN_CENTER,
                          color_white, "%s", rtxStatus.M17_src);

                // RF link (if present)
                if(rtxStatus.M17_link[0] != '\0')
                {
                    gfx_drawSymbol(layout.line4_pos, layout.line3_symbol_size, TEXT_ALIGN_LEFT,
                                   color_white, SYMBOL_ACCESS_POINT);

                    gfx_print(layout.line4_pos, layout.line2_font, TEXT_ALIGN_CENTER,
                              color_white, "%s", rtxStatus.M17_link);
                }

                // Meta text (if present)
                if(rtxStatus.M17_meta_text[0] != '\0')
                {
                    char msg[14];
                    
                    // Always display current position
                    scrollTextPeek(rtxStatus.M17_meta_text, msg, sizeof(msg),
                                   ui_state->m17_meta_text_scroll_position);
                    // Only advance scroll every 100ms
                    long long now = getTick();
                    if(now - ui_state->m17_meta_text_last_scroll_tick >= 100)
                    {
                        scrollTextAdvance(rtxStatus.M17_meta_text, sizeof(msg),
                                          &ui_state->m17_meta_text_scroll_position);
                        ui_state->m17_meta_text_last_scroll_tick = now;
                    }
                    gfx_print(layout.line3_pos, layout.line2_font, TEXT_ALIGN_CENTER,
                              color_white, "%s", msg);
                }
                // Reflector (if present)
                else if(rtxStatus.M17_refl[0] != '\0')
                {                    
                    gfx_drawSymbol(layout.line3_pos, layout.line4_symbol_size, TEXT_ALIGN_LEFT,
                                   color_white, SYMBOL_NETWORK);

                    gfx_print(layout.line3_pos, layout.line2_font, TEXT_ALIGN_CENTER,
                              color_white, "%s", rtxStatus.M17_refl);
                }
                
                // Reset scroll position when meta text becomes empty
                if(rtxStatus.M17_meta_text[0] == '\0')
                {
                    ui_state->m17_meta_text_scroll_position = 0;
                }
            }
            else
            {
                const char *dst = NULL;
                if(ui_state->edit_mode)
                {
                    dst = ui_state->new_callsign;
                }
                else
                {
                    if(strnlen(rtxStatus.destination_address, 10) == 0)
                        dst = currentLanguage->broadcast;
                    else
                        dst = rtxStatus.destination_address;
                }

                gfx_print(layout.line2_pos, layout.line2_font, TEXT_ALIGN_CENTER,
                          color_white, "M17 #%s", dst);
                if(ui_state->edit_mode)
                    ui_drawTypingCursorLine(ui_state, layout.line2_font,
                                            "M17 #", dst,
                                            layout.line2_pos.y);
            }
            break;
        }
        #endif

        #ifdef CONFIG_TETRA
        case OPMODE_TETRA:
            // Drawn by _ui_drawTetraMain()
            break;
        #endif
    }
}

void _ui_drawFrequency()
{
    freq_t freq = platform_getPttStatus() ? last_state.channel.tx_frequency
                                          : last_state.channel.rx_frequency;
    char freq_str[16] = {0};
    sniprintf(freq_str, sizeof(freq_str), "%03lu.%05lu",
              (freq / 1000000lu), (freq % 1000000lu) / 10);

    size_t len = strlen(freq_str);
    char main_str[16] = {0};
    char small_str[3] = {0};
    strncpy(main_str, freq_str, len - 2);
    strncpy(small_str, freq_str + len - 2, 2);

    fontSize_t small_font = FONT_SIZE_5PT;
    if (layout.line3_large_font > FONT_SIZE_6PT)
    {
        small_font = (fontSize_t)(layout.line3_large_font - 2);
    }

    uint16_t main_width = gfx_getTextWidth(layout.line3_large_font, main_str);
    uint16_t small_width = gfx_getTextWidth(small_font, small_str);
    uint16_t total_width = main_width + small_width;
    int16_t start_x = (CONFIG_SCREEN_WIDTH - total_width) / 2;

    point_t main_pos = { (uint16_t)start_x, layout.line3_large_pos.y };
    gfx_print(main_pos, layout.line3_large_font, TEXT_ALIGN_LEFT,
              color_white, "%s", main_str);

    point_t small_pos = { (uint16_t)(start_x + main_width), layout.line3_large_pos.y };
    gfx_print(small_pos, small_font, TEXT_ALIGN_LEFT,
              color_white, "%s", small_str);
}

void _ui_drawVFOMiddleInput(ui_state_t* ui_state)
{
    // Add inserted number to string, skipping "Rx: "/"Tx: " and "."
    uint8_t insert_pos = ui_state->input_position + 3;
    if(ui_state->input_position > 3) insert_pos += 1;
    char input_char = ui_state->input_number + '0';

    if(ui_state->input_set == SET_RX)
    {
        if(ui_state->input_position == 0)
        {
            gfx_print(layout.line2_pos, layout.input_font, TEXT_ALIGN_CENTER,
                      color_white, ">Rx:%03lu.%04lu",
                      (unsigned long)ui_state->new_rx_frequency/1000000,
                      (unsigned long)(ui_state->new_rx_frequency%1000000)/100);
        }
        else
        {
            // Replace Rx frequency with underscorses
            if(ui_state->input_position == 1)
                strcpy(ui_state->new_rx_freq_buf, ">Rx:___.____");
            ui_state->new_rx_freq_buf[insert_pos] = input_char;
            gfx_print(layout.line2_pos, layout.input_font, TEXT_ALIGN_CENTER,
                      color_white, ui_state->new_rx_freq_buf);
        }
        gfx_print(layout.line3_large_pos, layout.input_font, TEXT_ALIGN_CENTER,
                  color_white, " Tx:%03lu.%04lu",
                  (unsigned long)last_state.channel.tx_frequency/1000000,
                  (unsigned long)(last_state.channel.tx_frequency%1000000)/100);
    }
    else if(ui_state->input_set == SET_TX)
    {
        gfx_print(layout.line2_pos, layout.input_font, TEXT_ALIGN_CENTER,
                  color_white, " Rx:%03lu.%04lu",
                  (unsigned long)ui_state->new_rx_frequency/1000000,
                  (unsigned long)(ui_state->new_rx_frequency%1000000)/100);
        // Replace Rx frequency with underscorses
        if(ui_state->input_position == 0)
        {
            gfx_print(layout.line3_large_pos, layout.input_font, TEXT_ALIGN_CENTER,
                      color_white, ">Tx:%03lu.%04lu",
                      (unsigned long)ui_state->new_rx_frequency/1000000,
                      (unsigned long)(ui_state->new_rx_frequency%1000000)/100);
        }
        else
        {
            if(ui_state->input_position == 1)
                strcpy(ui_state->new_tx_freq_buf, ">Tx:___.____");
            ui_state->new_tx_freq_buf[insert_pos] = input_char;
            gfx_print(layout.line3_large_pos, layout.input_font, TEXT_ALIGN_CENTER,
                      color_white, ui_state->new_tx_freq_buf);
        }
    }
}

void _ui_drawMainBottom()
{
    // Squelch bar
    rssi_t   rssi = last_state.rssi;
    uint8_t  squelch = last_state.settings.sqlLevel;
    uint8_t  volume = last_state.volume;
    uint16_t meter_width = CONFIG_SCREEN_WIDTH - 2 * layout.horizontal_pad;
    uint16_t meter_height = layout.bottom_h;
    point_t meter_pos = { layout.horizontal_pad,
                          CONFIG_SCREEN_HEIGHT - meter_height - layout.bottom_pad};
    uint8_t mic_level = platform_getMicLevel();
    switch(last_state.channel.mode)
    {
        case OPMODE_FM:
            gfx_drawSmeter(meter_pos,
                           meter_width,
                           meter_height,
                           rssi,
                           squelch,
                           volume,
                           true,
                           yellow_fab413);
            break;
        case OPMODE_DMR:
            gfx_drawSmeterLevel(meter_pos,
                                meter_width,
                                meter_height,
                                rssi,
                                mic_level,
                                volume,
                                true);
            break;
        #ifdef CONFIG_M17
        case OPMODE_M17:
            gfx_drawSmeterLevel(meter_pos,
                                meter_width,
                                meter_height,
                                rssi,
                                mic_level,
                                volume,
                                true);
            break;
        #endif
        #ifdef CONFIG_TETRA
        case OPMODE_TETRA:
            _ui_drawTetraMeter(meter_pos, meter_width, meter_height, rssi,
                               volume);
            (void) mic_level;
            break;
        #endif
    }
}

#ifdef CONFIG_UI_FM_SCREEN
extern void _ui_drawFmMain(ui_state_t *ui_state, bool memory);
#ifdef CONFIG_M17
extern void _ui_drawM17Main(ui_state_t *ui_state, bool memory);
#endif
#endif
#ifdef CONFIG_DMR_RX
extern void _ui_drawDmrMain(ui_state_t *ui_state, bool memory);
#endif
#ifdef CONFIG_NXDN_RX
extern void _ui_drawNxdnMain(ui_state_t *ui_state, bool memory);
#endif
#ifdef CONFIG_P25_RX
extern void _ui_drawP25Main(ui_state_t *ui_state, bool memory);
#endif
#if defined(CONFIG_DSTAR) || defined(CONFIG_YSF)
extern void _ui_drawDvMain(ui_state_t *ui_state, bool memory);
#endif

/**
 * Main screens drawn by ui_modes.c: FM, M17 and DMR.
 *
 * @return true if drawn.
 */
static bool _ui_drawModeMain(ui_state_t *ui_state, bool memory)
{
    switch(last_state.channel.mode)
    {
        #ifdef CONFIG_UI_FM_SCREEN
        case OPMODE_FM:
            _ui_drawFmMain(ui_state, memory);
            return true;
        #endif
        #ifdef CONFIG_DMR_RX
        case OPMODE_DMR:
            _ui_drawDmrMain(ui_state, memory);
            return true;
        #endif
        #ifdef CONFIG_NXDN_RX
        case OPMODE_NXDN:
            _ui_drawNxdnMain(ui_state, memory);
            return true;
        #endif
        #ifdef CONFIG_P25_RX
        case OPMODE_P25:
            _ui_drawP25Main(ui_state, memory);
            return true;
        #endif
        #if defined(CONFIG_DSTAR) || defined(CONFIG_YSF)
        case OPMODE_DSTAR:
        case OPMODE_YSF:
            _ui_drawDvMain(ui_state, memory);
            return true;
        #endif
        #if defined(CONFIG_UI_FM_SCREEN) && defined(CONFIG_M17)
        case OPMODE_M17:
            _ui_drawM17Main(ui_state, memory);
            return true;
        #endif
        default:
            (void) ui_state;
            (void) memory;
            return false;
    }
}

/** The status bar and the footer, over the main screen just drawn */
static void _ui_mainFrame(ui_state_t *ui_state, bool memory)
{
#ifdef CONFIG_UI_STATUS_BAR
    frameMemory = memory;
    _ui_frameDraw(ui_state);
#else
    (void)ui_state;
    (void)memory;
#endif
}

/*
 * The main screens' body from the top, under the status bar (or the header),
 * as the call and transmit screens: their lines moved up this far (px)
 */
#ifdef CONFIG_UI_STATUS_BAR
#define UI_BODY_UP 13
#else
#define UI_BODY_UP 0
#endif
static void _ui_bodyUp(int dir)
{
    layout.line1_pos.y = (uint16_t)(layout.line1_pos.y - dir * UI_BODY_UP);
    layout.line2_pos.y = (uint16_t)(layout.line2_pos.y - dir * UI_BODY_UP);
    layout.line3_pos.y = (uint16_t)(layout.line3_pos.y - dir * UI_BODY_UP);
    layout.line3_large_pos.y = (uint16_t)(layout.line3_large_pos.y
                                          - dir * UI_BODY_UP);
    layout.line4_pos.y = (uint16_t)(layout.line4_pos.y - dir * UI_BODY_UP);
}

static void _ui_drawMainVFOBody(ui_state_t* ui_state);
void _ui_drawMainVFO(ui_state_t* ui_state)
{
    _ui_bodyUp(1);
    _ui_drawMainVFOBody(ui_state);
    _ui_bodyUp(-1);
}

static void _ui_drawMainVFOBody(ui_state_t* ui_state)
{
    gfx_clearScreen();
    #ifdef CONFIG_TETRA
    _ui_drawTetraAlarm();
    #endif
    _ui_drawMainTop(ui_state);
    #ifdef CONFIG_TETRA
    if(last_state.channel.mode == OPMODE_TETRA)
    {
        _ui_drawTetraMain(ui_state, false);
        _ui_drawMainBottom();
        _ui_mainFrame(ui_state, false);
        return;
    }
    #endif
    if(_ui_drawModeMain(ui_state, false))
    {
        _ui_mainFrame(ui_state, false);
        return;
    }
    _ui_drawModeInfo(ui_state);

    // Show VFO frequency unless the mode shows a call (M17 LSF)
    if(_ui_callShown() == false)
        _ui_drawFrequency();

    _ui_drawMainBottom();
    _ui_mainFrame(ui_state, false);
}

#ifdef CONFIG_UI_FM_SCREEN
/**
 * The frequency being typed, over the middle of the VFO screen (the mode's
 * lines cleared, so that a call shown does not show through): what is
 * typed, the digits typed so far with a dash under each one still to type,
 * and the keys.
 */
static void _ui_drawFreqEntry(const ui_state_t *ui_state)
{
    const fontSize_t font = FONT_SIZE_16PT;
    point_t pos = layout.line3_pos;
#if CONFIG_SCREEN_HEIGHT > 127
    pos.y -= 6; /* As the big line of the FM and T screens */
#endif
    uint16_t wd = gfx_getTextWidth(font, "0");
    uint16_t wp = gfx_getTextWidth(font, ".");

    /* Everything between the top bar and the meter (the footer) */
#ifdef CONFIG_UI_STATUS_BAR
    int16_t meterY = UI_FOOTER_Y + 1;
#else
    int16_t meterY = (int16_t)(CONFIG_SCREEN_HEIGHT - layout.bottom_h
                               - layout.bottom_pad);
#endif
    point_t box = { 0, (int16_t)layout.top_h };
    gfx_drawRect(box, CONFIG_SCREEN_WIDTH, (uint16_t)(meterY - box.y - 1),
                 color_black, true);

    point_t l1 = layout.line1_pos;
    point_t small = layout.line4_pos;
#if CONFIG_SCREEN_HEIGHT > 127
    l1.y += 2;
    small.y -= 3;
#endif
    gfx_print(l1, FONT_SIZE_6PT, TEXT_ALIGN_CENTER, color_grey,
              "Frequency, MHz");
#ifndef CONFIG_UI_STATUS_BAR
    gfx_print(small, FONT_SIZE_6PT, TEXT_ALIGN_CENTER, color_grey,
              "green sets, red cancels");
#else
    (void)small;
#endif

    uint32_t place = 100000000;   /* The 100 MHz digit first */

    int x = ((int)CONFIG_SCREEN_WIDTH - FREQ_DIGITS * wd - wp) / 2;
    pos.x = (uint16_t)(x < 0 ? 0 : x);
    for (uint8_t i = 1; i <= FREQ_DIGITS; i++) {
        if (i == 4) {
            gfx_print(pos, font, TEXT_ALIGN_LEFT, yellow_fab413, ".");
            pos.x += wp;
        }
        if (i <= ui_state->input_position) {
            gfx_print(pos, font, TEXT_ALIGN_LEFT, yellow_fab413, "%u",
                      (unsigned)(ui_state->new_rx_frequency / place % 10));
        } else {
            point_t dash = { (uint16_t)(pos.x + 2), (uint16_t)(pos.y + 1) };
            gfx_drawRect(dash, wd - 4, 3, yellow_fab413, true);
        }
        pos.x += wd;
        place /= 10;
    }
}
#endif

void _ui_drawMainVFOInput(ui_state_t* ui_state)
{
#ifdef CONFIG_UI_FM_SCREEN
    // The VFO screen as it is, the frequency being typed over it
#ifdef CONFIG_UI_STATUS_BAR
    _ui_frameKeys("Set", "Cancel");
#endif
    _ui_drawMainVFO(ui_state);
    _ui_drawFreqEntry(ui_state);
    return;
#endif
    gfx_clearScreen();
    _ui_drawMainTop(ui_state);
    _ui_drawVFOMiddleInput(ui_state);
    _ui_drawMainBottom();
}

/**
 * The memory channel number being typed, over the middle of the screen.
 */
static void _ui_drawChannelEntry(const ui_state_t *ui_state)
{
    if (ui_state->ch_entry_digits == 0)
        return;

#ifdef CONFIG_UI_STATUS_BAR
    /* The whole body, as the frequency typed in VFO mode, and its keys */
    point_t body = { 0, (int16_t)layout.top_h };
    gfx_drawRect(body, CONFIG_SCREEN_WIDTH, UI_FOOTER_Y - layout.top_h,
                 color_black, true);
    point_t hint = { 0, (uint16_t)(layout.line1_pos.y + 2) };
    gfx_print(hint, FONT_SIZE_6PT, TEXT_ALIGN_CENTER, color_grey, "Channel");
    point_t num = { 0, (uint16_t)(layout.line3_pos.y - 6) };
    gfx_print(num, FONT_SIZE_16PT, TEXT_ALIGN_CENTER, yellow_fab413, "%u",
              ui_state->ch_entry);
    _ui_drawFooter("Go", "Cancel");
    return;
#endif

    uint16_t h = gfx_getFontHeight(layout.line3_large_font);
    point_t box = { 0, (int16_t)(layout.line3_large_pos.y - h - 8) };

    gfx_drawRect(box, CONFIG_SCREEN_WIDTH, h + 10, color_black, true);
    gfx_print(layout.line3_large_pos, layout.line3_large_font,
              TEXT_ALIGN_CENTER, yellow_fab413, "Ch %u", ui_state->ch_entry);
}

static void _ui_drawMainMEMBody(ui_state_t* ui_state);
void _ui_drawMainMEM(ui_state_t* ui_state)
{
    _ui_bodyUp(1);
    _ui_drawMainMEMBody(ui_state);
    _ui_bodyUp(-1);
}

static void _ui_drawMainMEMBody(ui_state_t* ui_state)
{
    gfx_clearScreen();
    #ifdef CONFIG_TETRA
    _ui_drawTetraAlarm();
    #endif
    _ui_drawMainTop(ui_state);
    #ifdef CONFIG_TETRA
    if(last_state.channel.mode == OPMODE_TETRA)
    {
        _ui_drawTetraMain(ui_state, true);
        _ui_drawMainBottom();
        _ui_mainFrame(ui_state, true);
        _ui_drawChannelEntry(ui_state);
        return;
    }
    #endif
    if(_ui_drawModeMain(ui_state, true))
    {
        _ui_mainFrame(ui_state, true);
        _ui_drawChannelEntry(ui_state);
        return;
    }
    _ui_drawModeInfo(ui_state);

    // Show channel data unless the mode shows a call (M17 LSF)
    if(_ui_callShown() == false)
    {
        _ui_drawBankChannel();
        _ui_drawFrequency();
    }

    _ui_drawMainBottom();
    _ui_mainFrame(ui_state, true);
    _ui_drawChannelEntry(ui_state);
}
