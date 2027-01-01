/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * Main screens of FM (CONFIG_UI_FM_SCREEN) and of DMR receive
 * (CONFIG_DMR_RX), drawn like the TETRA ones: the station large, what is
 * heard above it, and a meter of labelled bars at the bottom. For colour
 * screens of 128 lines or more.
 */

#include <math.h>
#include <stdio.h>
#include <string.h>
#include "ui/ui_default.h"
#include "ui/utils.h"
#include "ui/ui_strings.h"

#if defined(CONFIG_UI_FM_SCREEN) || defined(CONFIG_DMR_RX)

#include "core/utils.h"
#include "interfaces/delays.h"
#include "interfaces/platform.h"
#include "interfaces/cps_io.h"
#include "rtx/rtx.h"
#include "interfaces/audio.h"
#include "core/bcast.h"
#include "core/dtmf.h"
#include "core/replay.h"
#ifdef CONFIG_FAST_COPY
#include "core/fast_copy.h"
#include "core/fast_copy_ids.h"
/* In ui.c: a digital copy reading on the frequency it found */
extern bool _ui_fastCopyReading(uint32_t *hz, uint8_t *mode);
extern bool _ui_fastCopyTrying(uint8_t *n, uint8_t *of);
#endif
#ifdef CONFIG_SPECTRUM
#include "core/spectrum.h"
#endif
#ifdef CONFIG_DMR_RX
#include "protocols/DMR/DmrStatus.h"
#ifdef CONFIG_CHLIST
#include "core/chlist.h"
#include "core/keyring.h"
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
#if defined(CONFIG_DSTAR) || defined(CONFIG_YSF)
#include "protocols/DV/DvStatus.h"
#endif
#ifdef CONFIG_P25_RX
#include "protocols/P25/P25Status.h"
#endif
#ifdef CONFIG_NXDN_RX
#include "protocols/NXDN/NxdnStatus.h"
#endif
#endif
#ifdef UI_CALL_HISTORY
#include "protocols/TETRA/TetraCallStore.h"
#endif

/* Colours, as on the TETRA screens */
static const color_t mdGroup = { 90, 200, 255, 255 };  /* Sky blue */
static const color_t mdPlace = { 110, 220, 110, 255 }; /* Green */
static const color_t mdVoice = { 60, 255, 120, 255 };  /* Bright green */
static const color_t mdTalk = { 255, 191, 0, 255 };    /* Amber */
static const color_t mdMuted = { 150, 150, 150, 255 }; /* Grey */
static const color_t mdWarn = { 255, 150, 30, 255 };   /* Orange */
static const color_t mdTx = { 240, 60, 50, 255 };      /* Red */
static const color_t mdTrack = { 45, 45, 45, 255 };
static const color_t mdGood = { 60, 230, 90, 255 };
static const color_t mdFair = { 250, 200, 40, 255 };
static const color_t mdPoor = { 240, 60, 50, 255 };
#ifdef CONFIG_UI_STATUS_BAR
/* Not all in blue: blue is a group call; the last caller lavender, the
 * talkgroup itself white, details (tones, M17 destination) light yellow */
static const color_t mdHeard = { 200, 150, 255, 255 };   /* Lavender */
static const color_t mdPrivate = { 200, 150, 255, 255 }; /* Lavender */
static const color_t mdCalled = { 255, 255, 255, 255 };  /* White */
static const color_t mdDetail = { 255, 230, 140, 255 };  /* Light yellow */
#else
#define mdHeard mdGroup
#define mdPrivate mdGroup
#define mdCalled mdGroup
#define mdDetail mdGroup
#endif

/** Traffic light colour of a reading */
static color_t _ui_mdTraffic(unsigned value, unsigned good, unsigned fair)
{
    if (value >= good)
        return mdGood;
    if (value >= fair)
        return mdFair;
    return mdPoor;
}

/**
 * Width of a text in pixels, measured a few letters at a time:
 * gfx_getTextWidth() stops counting at the screen width.
 */
static uint16_t _ui_mdTextWidth(fontSize_t font, const char *text)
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

bool ui_left = true;
const char *ui_bigNum = NULL;
bool ui_headerShown = false;
bool ui_headerHeld = false;

/**
 * The channel number, small and white in a grey chip, its middle level
 * with a big line's (pos: that line's left end and baseline).
 *
 * @return the width it takes, with the gap after it.
 */
uint16_t _ui_numChip(point_t pos, fontSize_t big, const char *num)
{
    /* Small and grey, on the big line's baseline */
    static const color_t numGrey = { 115, 115, 120, 255 };
    (void)big;
    gfx_print(pos, FONT_SIZE_6PT, TEXT_ALIGN_LEFT, numGrey, "%s", num);
    return _ui_mdTextWidth(FONT_SIZE_6PT, num) + 4;
}

/** Shorten a text, in place, until it fits in width pixels */
static void _ui_mdFit(char *text, fontSize_t font, uint16_t width)
{
    size_t n = strlen(text);

    while (n > 0 && _ui_mdTextWidth(font, text) > width)
        text[--n] = '\0';
}

/**
 * A large line, centred: an optional prefix in its colour, then the text,
 * in the largest font up to the given one that fits the screen, less a
 * margin on each side (for a symbol).
 */
/* Columns a shrunken large line is drawn in, to look bold (_ui_mdBigLine) */
#define BIG_BOLD_WIDTH 2

static void _ui_mdBigLine(point_t pos, fontSize_t largest, uint16_t margin,
                          const char *prefix, color_t cp, const char *text,
                          color_t ct)
{
    static const fontSize_t fonts[] = { FONT_SIZE_16PT, FONT_SIZE_12PT,
                                        FONT_SIZE_10PT, FONT_SIZE_8PT };
    uint16_t room = CONFIG_SCREEN_WIDTH - 2 * (layout.horizontal_pad + margin);
    fontSize_t font = FONT_SIZE_8PT;
    uint16_t wp = 0, wt = 0;
    char fitted[40];
    /* From the left: the room is the screen less the chip */
    const char *num = ui_bigNum;
    ui_bigNum = NULL;
    uint16_t chip = 0;
    if (ui_left) {
        room = CONFIG_SCREEN_WIDTH - 2 * layout.horizontal_pad;
        if (num != NULL)
            chip = _ui_mdTextWidth(FONT_SIZE_6PT, num) + 4;
        room -= chip;
    }

    /*
     * A text that does not fit the largest font takes a smaller one, drawn
     * a few times a pixel apart: as heavy as the largest (the fonts have no
     * bold), a pixel wider
     */
    uint16_t bold = 0;
    snprintf(fitted, sizeof(fitted), "%s", text);
    for (size_t i = 0; i < sizeof(fonts) / sizeof(fonts[0]); i++) {
        if (fonts[i] > largest)
            continue;
        font = fonts[i];
        bold = (font < largest) ? BIG_BOLD_WIDTH - 1 : 0;
        wp = (prefix != NULL) ? _ui_mdTextWidth(font, prefix) : 0;
        wt = _ui_mdTextWidth(font, fitted) + bold;
        if (wp + wt <= room)
            break;
    }
    if (wp + wt > room) {
        _ui_mdFit(fitted, font, room - wp - bold);
        wt = _ui_mdTextWidth(font, fitted) + bold;
    }

    int x = ((int)CONFIG_SCREEN_WIDTH - wp - wt) / 2;
    pos.x = (uint16_t)(x < 0 ? 0 : x);
    if (ui_left) {
        pos.x = layout.horizontal_pad;
        if (num != NULL)
            pos.x += _ui_numChip(pos, font, num);
    }
    if (prefix != NULL)
        gfx_print(pos, font, TEXT_ALIGN_LEFT, cp, "%s", prefix);
    pos.x += wp;
    gfx_print(pos, font, TEXT_ALIGN_LEFT, ct, "%s", fitted);
    if (bold) {
        /* Two columns, two rows: strokes about as thick as the largest font's */
        point_t at = pos;
        for (uint16_t dy = 0; dy <= 1; dy++) {
            for (uint16_t dx = 0; dx < BIG_BOLD_WIDTH; dx++) {
                if (dx == 0 && dy == 0)
                    continue;
                at.x = (uint16_t)(pos.x + dx);
                at.y = (uint16_t)(pos.y + dy);
                gfx_print(at, font, TEXT_ALIGN_LEFT, ct, "%s", fitted);
            }
        }
    }
}

/** Pieces of a line of text, each in its colour */
struct mdPiece {
    char text[24];
    color_t color;
};

/** Print pieces centred on a line, two spaces apart */
static void _ui_mdPieces(point_t pos, fontSize_t font, const struct mdPiece *p,
                         size_t n)
{
    uint16_t gap = _ui_mdTextWidth(font, "  ");
    uint16_t total = 0;

    for (size_t i = 0; i < n; i++)
        total += _ui_mdTextWidth(font, p[i].text) + ((i > 0) ? gap : 0);

    int x = ((int)CONFIG_SCREEN_WIDTH - total) / 2;
    pos.x = (uint16_t)(x < 0 ? 0 : x);
    if (ui_left)
        pos.x = layout.horizontal_pad;
    for (size_t i = 0; i < n; i++) {
        if (i > 0)
            pos.x += gap;
        gfx_print(pos, font, TEXT_ALIGN_LEFT, p[i].color, "%s", p[i].text);
        pos.x += _ui_mdTextWidth(font, p[i].text);
    }
}

#if defined(CONFIG_DMR_RX) || defined(CONFIG_NXDN_RX)
/**
 * The DMR, NXDN and P25 "last heard" line, too wide for the screen (a long
 * name): "ago" goes first, then the mode, then the colour code, RAN or NAC;
 * the caller stays.
 *
 * @param mode: the first piece is the mode, which may go.
 * @return the pieces left.
 */
static size_t _ui_mdFitHeard(struct mdPiece *p, size_t n, bool mode)
{
    for (int step = 0; step < 3; step++) {
        uint16_t gap = _ui_mdTextWidth(FONT_SIZE_6PT, "  ");
        uint16_t total = 0;
        for (size_t i = 0; i < n; i++)
            total += _ui_mdTextWidth(FONT_SIZE_6PT, p[i].text)
                   + ((i > 0) ? gap : 0);
        if (total <= CONFIG_SCREEN_WIDTH - 2 * layout.horizontal_pad)
            break;
        if (step == 0) {
            for (size_t i = 0; i < n; i++) {
                char *ago = strstr(p[i].text, " ago");
                if (ago != NULL)
                    *ago = '\0';
            }
        } else if (step == 1 && n > 1 && mode) {
            memmove(&p[0], &p[1], (n - 1) * sizeof(p[0]));
            n--;
        } else if (step == 2 && n > 1
                   && (strncmp(p[n - 1].text, "CC", 2) == 0
                       || strncmp(p[n - 1].text, "RAN", 3) == 0
                       || strncmp(p[n - 1].text, "NAC", 3) == 0)) {
            n--;
        }
    }
    return n;
}
#endif

/** Text in the top bar, left, in the small font of the battery figure */
static void _ui_mdTopText(const char *label, const char *text, color_t color)
{
    point_t pos = { layout.horizontal_pad, (uint16_t)(layout.top_pos.y - 2) };
    char buf[32];

    snprintf(buf, sizeof(buf), "%s%s", label, text);
#ifdef CONFIG_UI_STATUS_BAR
    (void)pos;
    _ui_frameNote(buf,
                  (color.r != 255) || (color.g != 255) || (color.b != 255));
    return;
#endif
    gfx_print(pos, FONT_SIZE_6PT, TEXT_ALIGN_LEFT, color, "%s", buf);
}

/**
 * One labelled bar of the meter: the label on the left, then a track
 * filled to value / max.
 */
#ifndef CONFIG_UI_STATUS_BAR
static void _ui_mdBar(point_t pos, uint16_t width, uint16_t height,
                      uint16_t labelWidth, const char *label, unsigned value,
                      unsigned max, color_t color)
{
    point_t text = { pos.x, (uint16_t)(pos.y + height) };
    point_t bar = { (uint16_t)(pos.x + labelWidth), pos.y };
    uint16_t barWidth = width - labelWidth;

    gfx_print(text, FONT_SIZE_5PT, TEXT_ALIGN_LEFT, mdMuted, "%s", label);
    gfx_drawRect(bar, barWidth, height, mdTrack, true);
    if (value > max)
        value = max;
    if (value != 0)
        gfx_drawRect(bar, (uint16_t)(barWidth * value / max), height, color,
                     true);
}

/** Where the meter goes: as the S-meter of the other modes */
static void _ui_mdMeterArea(point_t *pos, uint16_t *width, uint16_t *height)
{
    *width = CONFIG_SCREEN_WIDTH - 2 * layout.horizontal_pad;
    *height = layout.bottom_h;
    pos->x = layout.horizontal_pad;
    pos->y = CONFIG_SCREEN_HEIGHT - *height - layout.bottom_pad;
}
#endif

/*
 * The microphone's level for its bar, in decibels as a recording meter:
 * speech sits far below full scale (peaks of 1500 to 5000 of 32767 logged,
 * -27 to -16 dB), and on a straight scale the bar barely moved. Empty at
 * MIC_BAR_FLOOR_DB, full at MIC_BAR_TOP_DB below full scale: normal speech
 * fills it about half to nine tenths.
 */
#define MIC_BAR_FLOOR_DB 44.0f
#define MIC_BAR_TOP_DB 14.0f

static unsigned _ui_micBar(void)
{
    unsigned level = platform_getMicLevel(); /* Peak / 128, 0 to 255 */
    if (level == 0)
        return 0;
    float db = 20.0f * log10f((float)level / 255.0f);
    float bar = (db + MIC_BAR_FLOOR_DB) / (MIC_BAR_FLOOR_DB - MIC_BAR_TOP_DB)
              * 255.0f;
    return (bar <= 0.0f) ? 0 : (bar >= 255.0f) ? 255 : (unsigned)bar;
}

/**
 * The meter: a thin volume bar, then two readings.
 *
 * @param mark: on the first reading, a tick at this value (0: none).
 */
static void _ui_mdMeter(const char *l1, unsigned v1, unsigned max1, color_t c1,
                        unsigned mark, const char *l2, unsigned v2,
                        unsigned max2, color_t c2)
{
#ifdef CONFIG_UI_STATUS_BAR
    /*
     * No meter: the signal goes to the bars of the status bar, coloured by
     * the decoding quality; the squelch level and the microphone to the
     * middle of the footer
     */
    (void)c1;
    (void)c2;
    (void)mark;
    if (strcmp(l1, "SIG") == 0) {
        unsigned slevel = (max1 == 11) ? v1 : v1 * 11 / max1;
        enum uiDecode d = (strcmp(l2, "DEC") == 0) ? _ui_frameDecode(v2) :
                                                     UI_DECODE_PLAIN;
        _ui_frameSignal(slevel, d);
    }
    if (strcmp(l2, "SQL") == 0) {
        char t[12];
        snprintf(t, sizeof(t), "SQL %u", v2);
        _ui_frameCentre(t);
    }
    if (strcmp(l2, "MIC") == 0 && rtx_getCurrentStatus().opStatus == TX)
        _ui_frameMic(v2 * 255 / max2);
    return;
#else
    point_t pos;
    uint16_t width, height;
    const uint16_t gap = 3;

    _ui_mdMeterArea(&pos, &width, &height);
    uint16_t label = gfx_getTextWidth(FONT_SIZE_5PT, "VOL") + 4;
#ifdef CONFIG_VOLUME_NOT_READ
    /* The knob sets the volume in hardware: nothing to show */
    uint16_t bar = (height - gap) / 2;
#else
    uint16_t vol = height / 8;
    uint16_t bar = (height - vol - 2 * gap) / 2;

    _ui_mdBar(pos, width, vol, label, "VOL", last_state.volume, 255, mdMuted);
    pos.y += vol + gap;
#endif
    _ui_mdBar(pos, width, bar, label, l1, v1, max1, c1);
    if (mark > 0 && mark <= max1) {
        uint16_t x = pos.x + label + (width - label - 1) * mark / max1;
        point_t top = { x, (uint16_t)(pos.y - 1) };
        point_t bottom = { x, (uint16_t)(pos.y + bar) };
        gfx_drawLine(top, bottom, yellow_fab413);
        top.x++;
        bottom.x++;
        gfx_drawLine(top, bottom, yellow_fab413);
    }
    pos.y += bar + gap;
    _ui_mdBar(pos, width, bar, label, l2, v2, max2, c2);
#endif
}

/** A frequency as text, MHz with 5 decimals */
static void _ui_mdFreq(char *buf, size_t len, uint32_t hz)
{
    snprintf(buf, len, "%lu.%05lu", (unsigned long)(hz / 1000000),
             (unsigned long)(hz % 1000000 / 10));
}

/**
 * A frequency on the big line as on a Motorola: MHz with 3 decimals in the
 * big font, the last 2 (10 Hz) smaller after them, all centred.
 */
static void _ui_mdBigFreq(point_t pos, uint32_t hz, color_t color)
{
    char big[12], small[4];
    snprintf(big, sizeof(big), "%lu.%03lu", (unsigned long)(hz / 1000000),
             (unsigned long)(hz % 1000000 / 1000));
    snprintf(small, sizeof(small), "%02lu", (unsigned long)(hz % 1000 / 10));

    uint16_t wb = _ui_mdTextWidth(FONT_SIZE_16PT, big);
    uint16_t ws = _ui_mdTextWidth(FONT_SIZE_10PT, small);
    int x = ((int)CONFIG_SCREEN_WIDTH - wb - ws - 2) / 2;
    pos.x = (uint16_t)(x < 0 ? 0 : x);
    if (ui_left)
        pos.x = layout.horizontal_pad;
    gfx_print(pos, FONT_SIZE_16PT, TEXT_ALIGN_LEFT, color, "%s", big);
    pos.x += wb + 2;
    gfx_print(pos, FONT_SIZE_10PT, TEXT_ALIGN_LEFT, color, "%s", small);
}

/**
 * The line below the big one, centred. When it ends with a frequency (MHz
 * with 5 decimals, "Ch 3  146.52000"), its last 2 digits are smaller, as on
 * the big line in VFO mode.
 */
#ifdef CONFIG_UI_STATUS_BAR
void _ui_freqTailLine(point_t pos, fontSize_t font, color_t color,
                      const char *text)
#else
static void _ui_freqTailLine(point_t pos, fontSize_t font, color_t color,
                             const char *text)
#endif
{
    const fontSize_t tail = (font > FONT_SIZE_5PT) ? (fontSize_t)(font - 1) :
                                                     font;
    bool centre = (pos.x == 0);
    if (centre && ui_left) {
        centre = false;
        pos.x = layout.horizontal_pad;
    }
    size_t n = strlen(text);
    bool freq = (n >= 9) && (text[n - 6] == '.');
    for (size_t i = n - 5; freq && i < n; i++)
        freq = (text[i] >= '0') && (text[i] <= '9');
    if (!freq) {
        gfx_print(pos, font, centre ? TEXT_ALIGN_CENTER : TEXT_ALIGN_LEFT,
                  color, "%s", text);
        return;
    }

    char head[64];
    snprintf(head, sizeof(head), "%.*s", (int)(n - 2), text);
    uint16_t wh = _ui_mdTextWidth(font, head);
    uint16_t wt = _ui_mdTextWidth(tail, text + n - 2);
    if (centre) {
        int x = ((int)CONFIG_SCREEN_WIDTH - wh - wt - 1) / 2;
        pos.x = (uint16_t)(x < 0 ? 0 : x);
    }
    gfx_print(pos, font, TEXT_ALIGN_LEFT, color, "%s", head);
    pos.x += wh + 1;
    gfx_print(pos, tail, TEXT_ALIGN_LEFT, color, "%s", text + n - 2);
}

static void _ui_mdSmallLine(point_t pos, color_t color, const char *text)
{
    pos.x = 0;
    _ui_freqTailLine(pos, layout.line4_font, color, text);
}

/**
 * The line under the big one with nothing else to say: a channel's
 * frequency (its name is the big line), or the VFO's step.
 */
/**
 * The detail line under the frequency on an idle main screen: what the
 * channel sends and how, on the left; the signal in dBm on the right.
 */
static void _ui_mdDetail(point_t small, bool memory)
{
    char t[40];
    const channel_t *ch = &last_state.channel;
    point_t pos = { layout.horizontal_pad, (uint16_t)(small.y + 13) };
    t[0] = 0;
    switch (ch->mode) {
    case OPMODE_FM:
        if (ch->am) {
            /* Line 1 says AM, receive only */
        } else if (ch->rx_only) {
            snprintf(t, sizeof(t), "RX only");
        } else if (ch->tx_frequency != ch->rx_frequency) {
            char f[16];
            _ui_mdFreq(f, sizeof(f), ch->tx_frequency);
            snprintf(t, sizeof(t), "TX %s", f);
        } else {
            snprintf(t, sizeof(t), "Simplex");
        }
        break;
#ifdef CONFIG_DMR_RX
    case OPMODE_DMR: {
        unsigned ts = ch->dmr.dmr_timeslot ? ch->dmr.dmr_timeslot : 1;
#ifdef CONFIG_DMR_TX
        if (ch->rx_only)
            snprintf(t, sizeof(t), "TS%u  RX only", ts);
        else
            snprintf(t, sizeof(t), "TS%u  TG %lu  ID %lu", ts,
                     (unsigned long)dmrTx_talkgroup(last_state.settings.dmrTxTg),
                     (unsigned long)dmrTx_radioId(last_state.settings.dmrTxId));
#else
        snprintf(t, sizeof(t), "TS%u  RX only", ts);
#endif
        break;
    }
#endif
#ifdef CONFIG_NXDN_RX
    case OPMODE_NXDN:
#ifdef CONFIG_NXDN_TX
        if (ch->rx_only)
            snprintf(t, sizeof(t), "RX only");
        else
            snprintf(t, sizeof(t), "RAN %u  TG %u  ID %u",
                     nxdnTx_ran(last_state.settings.nxdnTxRan),
                     nxdnTx_talkgroup(last_state.settings.nxdnTxTg),
                     nxdnTx_unitId(last_state.settings.nxdnTxId));
#else
        snprintf(t, sizeof(t), "RX only");
#endif
        break;
#endif
#ifdef CONFIG_P25_RX
    case OPMODE_P25: {
#ifdef CONFIG_P25_TX
        uint16_t tg = p25Tx_talkgroup(last_state.settings.p25TxTg);
        uint32_t id = p25Tx_radioId(last_state.settings.p25TxId);
        bool tx = !ch->rx_only;
#ifdef CONFIG_CHLIST
        if (memory) {
            uint16_t ltg;
            uint32_t lid;
            if (chlist_p25ChannelTx(ch->name, ch->rx_frequency, &ltg, &lid)) {
                if (ltg) tg = ltg;
                if (lid) id = lid;
            }
        }
#endif
        if (tx)
            snprintf(t, sizeof(t), "TG %u  ID %lu", tg, (unsigned long)id);
        else
            snprintf(t, sizeof(t), "RX only");
#else
        snprintf(t, sizeof(t), "RX only");
#endif
        break;
    }
#endif
    default:
        if (last_state.settings.callsign[0])
            snprintf(t, sizeof(t), "Call %.9s", last_state.settings.callsign);
        break;
    }
    (void)memory;
    if (t[0])
        gfx_print(pos, FONT_SIZE_6PT, TEXT_ALIGN_LEFT, mdMuted, "%s", t);
}

#ifdef CONFIG_CHLIST
/** Does a privacy key apply to the channel in use (list index ch)? */
static bool _ui_mdKeyed(int ch)
{
    static int lastCh = -2;
    static uint8_t lastMode = 0xff;
    static bool keyed;
    uint8_t mode = last_state.channel.mode;
    if (ch == lastCh && mode == lastMode)
        return keyed;
    lastCh = ch;
    lastMode = mode;
    keyed = false;
    if (ch < 0)
        return keyed;
    uint8_t proto = (mode == OPMODE_DMR)  ? KEYRING_PROTO_DMR :
                    (mode == OPMODE_NXDN) ? KEYRING_PROTO_NXDN :
                                            KEYRING_PROTO_P25;
    if (mode == OPMODE_DMR) {
        uint8_t k[5], id;
        if (chlist_dmrKey((size_t)ch, k, &id))
            return keyed = true;
    }
    for (unsigned id = 0; id < 256 && !keyed; id++) {
        uint8_t alg, key[32];
        if (chlist_key((size_t)ch, proto, (uint8_t)id, &alg, key))
            keyed = true;
    }
    return keyed;
}
#endif

/** "3/12": the channel's place among all the channels of the zone. In a
 * zone, channel_index is the place in it (ui.c _ui_fsm_loadChannel), so a
 * zone holding the same name and frequency in several modes counts right. */
static bool _ui_mdZonePlace(char *buf, size_t len)
{
    if (last_state.ui_screen != MAIN_MEM || !last_state.bank_enabled)
        return false;
    static int lastBank = -1;
    static uint16_t total;
    if ((int)last_state.bank != lastBank) {
        lastBank = last_state.bank;
        bankHdr_t bank = { 0 };
        total = (cps_readBankHeader(&bank, last_state.bank) == 0)
                    ? bank.ch_count
                    : 0;
    }
    uint16_t place = (uint16_t)(last_state.channel_index + 1);
    if (total == 0 || place > total)
        return false;
    snprintf(buf, len, "%u/%u", place, total);
    return true;
}

static void _ui_mdIdleSmall(point_t pos, bool memory, const char *freq)
{
    char text[24];
    if (memory) {
        _ui_mdSmallLine(pos, mdMuted, freq);
        uint16_t x = layout.horizontal_pad +
                     _ui_mdTextWidth(layout.line4_font, freq) + 5;
        /* The mode's code */
        text[0] = 0;
        if (last_state.channel.mode == OPMODE_DMR) {
            snprintf(text, sizeof(text), "CC%u",
                     last_state.channel.dmr.rxColorCode);
        }
#ifdef CONFIG_CHLIST
        else if (last_state.channel.mode == OPMODE_P25) {
            uint16_t nac;
            if (chlist_p25ChannelNac(last_state.channel.name,
                                     last_state.channel.rx_frequency, &nac))
                snprintf(text, sizeof(text), "NAC %03X", nac);
        }
#endif
        if (text[0]) {
            gfx_print((point_t){ x, pos.y }, FONT_SIZE_6PT, TEXT_ALIGN_LEFT,
                      mdMuted, "%s", text);
            x += _ui_mdTextWidth(FONT_SIZE_6PT, text) + 5;
        }
        return;
    }
    uint32_t step = freq_steps[last_state.step_index];
    if (step % 1000 == 0)
        snprintf(text, sizeof(text), "Step %luk",
                 (unsigned long)(step / 1000));
    else
        snprintf(text, sizeof(text), "Step %lu.%02luk",
                 (unsigned long)(step / 1000),
                 (unsigned long)(step % 1000 / 10));
    _ui_mdSmallLine(pos, mdMuted, text);
}

/**
 * The scan line: which way, then where. In a zone its name and the place in
 * it ("Scan up  Home 3/5"), else the channel ("Scan up  Ch 3"); stopped on
 * a signal, its S level too ("Paused  S7  Home 3/5").
 */
static void _ui_mdScanLine(const ui_state_t *ui_state, bool memory,
                           char *text, size_t len)
{
#ifdef CONFIG_SCAN
    const char *what = ui_state->scan_stopped   ? "Paused" :
                       (ui_state->scan_dir > 0) ? "Scan up" :
                                                  "Scan down";
    char level[8] = "";
    uint8_t sl = rssiToSlevel(last_state.rssi);
    if (ui_state->scan_stopped && sl > 0)
        snprintf(level, sizeof(level), " S%u", sl);
    if (!memory) {
        snprintf(text, len, "%s%s", what, level);
        return;
    }
#ifdef CONFIG_CHLIST
    const char *z = last_state.bank_enabled
                        ? chlist_zoneName(last_state.bank)
                        : NULL;
    char place[12];
    if (z != NULL && _ui_mdZonePlace(place, sizeof(place))) {
        char zone[9]; /* The line has room for 8 of its characters */
        snprintf(zone, sizeof(zone), "%s", z);
        snprintf(text, len, "%s%s  %s %s", what, level, zone, place);
        return;
    }
#endif
    snprintf(text, len, "%s%s  Ch %u", what, level,
             last_state.channel_number);
#else
    (void)ui_state;
    (void)memory;
    (void)text;
    (void)len;
#endif
}

/**
 * While scanning: the scan line (_ui_mdScanLine) for the line below the big
 * one, in yellow.
 *
 * @return false when not scanning.
 */
static bool _ui_mdScanText(const ui_state_t *ui_state, bool memory, char *text,
                           size_t len)
{
#ifdef CONFIG_SCAN
    if (!ui_state->scan_on)
        return false;
    _ui_mdScanLine(ui_state, memory, text, len);
    return true;
#else
    (void)ui_state;
    (void)memory;
    (void)text;
    (void)len;
    return false;
#endif
}

/** Big and small line positions, a little apart on a 128-line screen */
static void _ui_mdLines(point_t *big, point_t *small)
{
    *big = layout.line3_pos;
    *small = layout.line4_pos;
#if CONFIG_SCREEN_HEIGHT > 127
    big->y -= 6;
    small->y -= 3;
#endif
}

#ifdef CONFIG_UI_FM_SCREEN

/** Tone index as text, e.g. 67.0 */
static void _ui_mdTone(char *buf, size_t len, uint8_t index)
{
    uint16_t tone = ctcss_tone[(index < CTCSS_FREQ_NUM) ? index : 0];
    snprintf(buf, len, "%u.%u", tone / 10, tone % 10);
}

/**
 * The FM settings in effect, small, on line 1: channel width, tones,
 * repeater shift and power.
 */
static void _ui_drawFmInfo(void)
{
    const channel_t *ch = &last_state.channel;
    struct mdPiece p[5];
    size_t n = 0;
    char t[10], r[10];

    snprintf(p[n].text, sizeof(p[n].text), "%s",
             ch->am ? "AM" : (ch->bandwidth == BW_12_5) ? "12.5k" : "25k");
    p[n++].color = mdMuted;

    _ui_toneName(t, sizeof(t), ch->fm.txTone, ch->txDcs, ch->txDcsInv);
    _ui_toneName(r, sizeof(r), ch->fm.rxTone, ch->rxDcs, ch->rxDcsInv);
    bool same = (ch->fm.txTone == ch->fm.rxTone) && (ch->txDcs == ch->rxDcs)
             && (!ch->txDcs || ch->txDcsInv == ch->rxDcsInv);
    if (ch->fm.txToneEn && ch->fm.rxToneEn && same)
        snprintf(p[n].text, sizeof(p[n].text), "%s%s", ch->txDcs ? "" : "TSQ ",
                 t);
    else if (ch->fm.txToneEn && ch->fm.rxToneEn)
        snprintf(p[n].text, sizeof(p[n].text), "T%s R%s", t, r);
    else if (ch->fm.txToneEn)
        snprintf(p[n].text, sizeof(p[n].text), "T %s", t);
    else if (ch->fm.rxToneEn)
        snprintf(p[n].text, sizeof(p[n].text), "R %s", r);
    else
        p[n].text[0] = '\0';
    if (p[n].text[0] != '\0')
        p[n++].color = mdDetail;

    /* Repeater shift, in MHz, or kHz under 1 MHz */
    int32_t shift = (int32_t)(ch->tx_frequency - ch->rx_frequency);
    if (shift != 0) {
        int32_t a = (shift < 0) ? -shift : shift;
        char sign = (shift < 0) ? '-' : '+';
        if (a >= 1000000)
            snprintf(p[n].text, sizeof(p[n].text), "%c%ld.%ldM", sign,
                     (long)(a / 1000000), (long)(a % 1000000 / 100000));
        else
            snprintf(p[n].text, sizeof(p[n].text), "%c%ldk", sign,
                     (long)(a / 1000));
        p[n++].color = yellow_fab413;
    }

    uint32_t mw = ch->power;
    if (ch->rx_only || ch->am)
        snprintf(p[n].text, sizeof(p[n].text), "RX only");
    else if (mw % 1000 == 0)
        snprintf(p[n].text, sizeof(p[n].text), "%luW",
                 (unsigned long)(mw / 1000));
    else
        snprintf(p[n].text, sizeof(p[n].text), "%lu.%luW",
                 (unsigned long)(mw / 1000), (unsigned long)(mw % 1000 / 100));
    p[n++].color = mdMuted;

    point_t pos = layout.line1_pos;
#if CONFIG_SCREEN_HEIGHT > 127
    pos.y += 2;
#endif
    if (ui_headerShown)
        pos.y += 10; /* Under the header (_ui_mdHeaderStd) */
    _ui_mdPieces(pos, FONT_SIZE_6PT, p, n);
}

/**
 * FM main screen: the settings in effect, then the channel name (memory
 * mode) or the frequency (VFO) large, green while receiving and red while
 * transmitting, and below it the frequency or channel; the meter shows the
 * signal against the squelch level, and the microphone when transmitting.
 */
static void _ui_mdDuration(char *buf, size_t len, long long ms);
static void _ui_mdHeaderStd(bool memory, const char *filter, point_t *l1,
                            point_t *big, point_t *small);

void _ui_drawFmMain(ui_state_t *ui_state, bool memory)
{
    const channel_t *ch = &last_state.channel;
    rtxStatus_t rtx = rtx_getCurrentStatus();
    /* PTT, or VOX */
    bool tx = (rtx.opStatus == TX);
    bool rx = !tx && rtx_rxSquelchOpen();
    color_t color = tx ? mdTx : (rx ? mdVoice : color_white);
    point_t big, small;
    char text[40], freq[16];

#ifdef CONFIG_UI_STATUS_BAR
    /* Transmitting: the same card as DMR's, with how long */
    {
        static bool wasTx;
        static long long txSince;
        long long now = getTick();
        if (tx && !wasTx)
            txSince = now;
        wasTx = tx;
        if (tx) {
            char dst[24], place[40], d[16], tone[16] = "";
            _ui_mdFreq(dst, sizeof(dst), ch->tx_frequency);
            if (ch->fm.txToneEn) {
                char t[8];
                _ui_mdTone(t, sizeof(t), ch->fm.txTone);
                snprintf(tone, sizeof(tone), "  CTC %s", t);
            }
            if (memory)
                snprintf(place, sizeof(place), "%s%s", dst, tone);
            else
                snprintf(place, sizeof(place), "%s%s",
                         (ch->bandwidth == BW_12_5) ? "12.5k" : "25k", tone);
            _ui_mdDuration(d, sizeof(d), now - txSince);
            struct uiCallCard card = {
                .label = "TRANSMITTING",
                .labelColor = mdTx,
                .state = d,
                .stateColor = mdTx,
                .dst = dst,
                .dstColor = mdTx,
                .name = memory ? ch->name : NULL,
                .src = (last_state.settings.callsign[0] != '\0')
                           ? last_state.settings.callsign
                           : "this radio",
                .place = place,
            };
            _ui_drawCallCard(&card);
            _ui_mdMeter("PWR", ch->power / 100, 50, mdTx, 0, "MIC",
                        _ui_micBar(), 255, mdTx);
            return;
        }
    }
#endif

    _ui_mdLines(&big, &small);
    bool dwScreen = false;
#ifdef CONFIG_SCAN
    dwScreen = last_state.settings.dwEnabled
               && (last_state.settings.dwFreq != 0) && !ui_state->scan_on;
#endif
    if (!dwScreen) {
        _ui_mdHeaderStd(memory, NULL, NULL, &big, &small);
        _ui_drawFmInfo();
    }
    /* VOX on: top left, where line 1 has no room for it */
    point_t flag = { layout.horizontal_pad, layout.top_pos.y };
    (void)flag;
#ifdef CONFIG_VOX
    if (last_state.settings.voxLevel != 0) {
#ifdef CONFIG_UI_STATUS_BAR
        _ui_frameNote("VOX", true);
#else
        gfx_print(flag, layout.top_font, TEXT_ALIGN_LEFT, yellow_fab413,
                  "VOX ");
#endif
        flag.x += _ui_mdTextWidth(layout.top_font, "VOX ");
    }
#endif
#if defined(CONFIG_SCAN) && defined(CONFIG_UI_STATUS_BAR)
    /* Dual-Watch on */
    if (last_state.settings.dwEnabled && (last_state.settings.dwFreq != 0)) {
        bool vox = false;
#ifdef CONFIG_VOX
        vox = (last_state.settings.voxLevel != 0);
#endif
        _ui_frameNote(vox ? "VOX DW" : "DW", true);
    }
#endif

#ifdef CONFIG_SCAN
    /*
     * Dual-Watch on: A (the channel) on top, B (Watch freq) below, each a
     * medium line; the side tuned now green while receiving, red while
     * transmitting, the other grey; the main side (TX, picked with * and #)
     * has its letter in yellow
     */
    if (last_state.settings.dwEnabled && (last_state.settings.dwFreq != 0)
        && !ui_state->scan_on) {
        bool onB = (last_state.watchHz != 0);
        color_t live = tx ? mdTx : (rx ? mdVoice : color_white);
        color_t info = { 120, 150, 210, 255 };
        int16_t top = layout.top_pos.y + 6;
        int16_t bottom = big.y + (small.y - big.y) + 14;
        int16_t half = (bottom - top) / 2;
        for (int side = 0; side < 2; side++) {
            bool isB = (side == 1);
            bool main = (isB == last_state.dwOnB);
            bool tuned = (isB == onB);
            int16_t y0 = top + side * half;
            char f[24], line[32], tone[12];

            /* Info line: letter, width, tone, the channel's name */
            point_t at = { (uint16_t)(layout.horizontal_pad + 2),
                           (uint16_t)(y0 + 9) };
            gfx_print(at, FONT_SIZE_6PT, TEXT_ALIGN_LEFT,
                      main ? yellow_fab413 : info, isB ? "B" : "A");
            at.x += 12;
            tone[0] = '\0';
            if (!isB && ch->fm.txToneEn) {
                char t[8];
                _ui_mdTone(t, sizeof(t), ch->fm.txTone);
                snprintf(tone, sizeof(tone), "CTC %s", t);
            }
            /* A channel: its name is the big line, its frequency here */
            char hz[16] = "";
            if (!isB && memory)
                _ui_mdFreq(hz, sizeof(hz), ch->rx_frequency);
            snprintf(line, sizeof(line), "%s %s %s",
                     (ch->bandwidth == BW_12_5) ? "N" : "W", tone, hz);
            gfx_print(at, FONT_SIZE_6PT, TEXT_ALIGN_LEFT, info, "%s", line);

            /* MAIN: the side that transmits */
            if (main) {
                uint16_t w = _ui_mdTextWidth(FONT_SIZE_6PT, "MAIN") + 6;
                point_t box = { (uint16_t)(CONFIG_SCREEN_WIDTH
                                           - layout.horizontal_pad - w - 2),
                                (uint16_t)(y0 + 1) };
                gfx_drawRect(box, w, 10, yellow_fab413, true);
                point_t t = { (uint16_t)(box.x + 3), (uint16_t)(y0 + 9) };
                gfx_print(t, FONT_SIZE_6PT, TEXT_ALIGN_LEFT, color_black,
                          "MAIN");
            }

            /* The frequency, large, left */
            _ui_mdFreq(f, sizeof(f), isB ? last_state.settings.dwFreq
                                         : ch->rx_frequency);
            point_t fp = { (uint16_t)(layout.horizontal_pad + 7),
                           (uint16_t)(y0 + half - 8) };
            color_t fc = tuned ? live : color_white;
            if (!isB && memory) {
                /* As the main screen: the number small, then the name */
                char num[8];
                snprintf(num, sizeof(num), "%u", last_state.channel_number);
                fp.x += _ui_numChip(fp, FONT_SIZE_12PT, num);
                char name[24];
                snprintf(name, sizeof(name), "%s", ch->name);
                _ui_mdFit(name, FONT_SIZE_12PT,
                          CONFIG_SCREEN_WIDTH - layout.horizontal_pad - fp.x);
                gfx_print(fp, FONT_SIZE_12PT, TEXT_ALIGN_LEFT, fc, "%s", name);
            } else {
                gfx_print(fp, FONT_SIZE_12PT, TEXT_ALIGN_LEFT, fc, "%s", f);
            }
            /* Tuned here now: a mark left of the frequency */
            if (tuned && (rx || tx)) {
                point_t m = { (uint16_t)(layout.horizontal_pad + 1),
                              (uint16_t)(fp.y - 10) };
                gfx_drawRect(m, 4, 10, live, true);
            }
        }
        /* A line between the two */
        point_t l0 = { (uint16_t)layout.horizontal_pad,
                       (uint16_t)(top + half - 1) };
        point_t l1 = { (uint16_t)(CONFIG_SCREEN_WIDTH - layout.horizontal_pad),
                       (uint16_t)(top + half - 1) };
        gfx_drawLine(l0, l1, color_grey);
        goto meter;
    }
#endif
    _ui_mdFreq(freq, sizeof(freq), tx ? ch->tx_frequency : ch->rx_frequency);
    if (memory) {
        _ui_mdBigLine(big, FONT_SIZE_16PT, 0, NULL, color, ch->name, color);
        snprintf(text, sizeof(text), "%s", freq);
    } else {
        _ui_mdBigFreq(big, tx ? ch->tx_frequency : ch->rx_frequency, color);
        if (ch->tx_frequency != ch->rx_frequency) {
            char other[16];
            _ui_mdFreq(other, sizeof(other),
                       tx ? ch->rx_frequency : ch->tx_frequency);
            snprintf(text, sizeof(text), "%s %s", tx ? "RX" : "TX", other);
        } else {
            uint32_t step = freq_steps[last_state.step_index];
            if (step % 1000 == 0)
                snprintf(text, sizeof(text), "Step %luk",
                         (unsigned long)(step / 1000));
            else
                snprintf(text, sizeof(text), "Step %lu.%02luk",
                         (unsigned long)(step / 1000),
                         (unsigned long)(step % 1000 / 10));
        }
    }
    /* What the radio is doing, in place of the line below the station */
    if (tx && memory)
        snprintf(text, sizeof(text), "TX %s", freq);
    else if (tx)
        snprintf(text, sizeof(text), "Transmitting");
#ifdef CONFIG_DTMF
    /* DTMF keys sent in this transmission, the last ones that fit */
    if (tx && dtmf_sent()[0] != '\0') {
        const char *keys = dtmf_sent();
        size_t n = strlen(keys);
        snprintf(text, sizeof(text), "DTMF %s",
                 (n > 10) ? keys + n - 10 : keys);
    }
#endif
    else if (rx)
        snprintf(text, sizeof(text), "Receiving  S%u",
                 rssiToSlevel(last_state.rssi));
    color_t smallColor = tx ? mdTx : (rx ? mdVoice : mdMuted);
#ifdef CONFIG_SCAN
    if (!tx && !rx && ui_state->scan_on) {
        _ui_mdScanLine(ui_state, memory, text, sizeof(text));
        smallColor = yellow_fab413;
    }
    /* Dual-Watch stopped on its frequency: heard, or answered, there */
    if ((last_state.watchHz != 0) && (ui_state->dw.phase == DW_HOLD)) {
        char w[16];
        _ui_mdFreq(w, sizeof(w), last_state.watchHz);
        snprintf(text, sizeof(text), "Watch %s", w);
        smallColor = tx ? mdTx : mdVoice;
    }
#endif
    _ui_mdSmallLine(small, smallColor, text);
    if (!tx && !rx)
        _ui_mdDetail(small, memory);

#ifdef CONFIG_SCAN
meter:
#endif
    /* Signal, with the squelch level as a tick; the squelch opens at
     * -127 + level * 66 / 15 dBm (OpMode_FM) */
    uint8_t sql = last_state.settings.sqlLevel;
    unsigned slevel = rssiToSlevel(last_state.rssi);
    unsigned mark = (sql == 0) ? 0 :
                                 rssiToSlevel((rssi_t)(-127 + sql * 66 / 15));
    if (tx)
        _ui_mdMeter("SIG", slevel, 11, _ui_mdTraffic(slevel, 7, 4), mark, "MIC",
                    _ui_micBar(), 255, mdTx);
    else
        _ui_mdMeter("SIG", slevel, 11,
                    rx ? mdVoice : _ui_mdTraffic(slevel, 7, 4), mark, "SQL",
                    sql, 15, yellow_fab413);
}

#ifdef CONFIG_M17
/**
 * M17 main screen, laid out as the FM one: the settings in effect (CAN,
 * destination, power), then large the frequency or channel name, or while
 * receiving the caller's callsign in green, red while transmitting; below
 * it who the call is to, the relay or reflector and the text sent with it.
 * The meter shows the signal, and the microphone when transmitting.
 */
void _ui_drawM17Main(ui_state_t *ui_state, bool memory)
{
    const channel_t *ch = &last_state.channel;
    rtxStatus_t rtx = rtx_getCurrentStatus();
    bool tx = (rtx.opStatus == TX);
    bool call = !tx && rtx.lsfOk;
    point_t big, small;
    char text[64], freq[16];
    const char *dst = (strnlen(rtx.destination_address, 10) == 0) ?
                          currentLanguage->broadcast :
                          rtx.destination_address;

    _ui_mdLines(&big, &small);

    /* Line 1: the mode, CAN, destination, power */
    struct mdPiece p[4];
    size_t n = 0;
#ifndef CONFIG_UI_STATUS_BAR
    /* The mode: on the status bar when there is one */
    snprintf(p[n].text, sizeof(p[n].text), "M17");
    p[n++].color = color_white;
#endif
    snprintf(p[n].text, sizeof(p[n].text), "CAN %u",
             last_state.settings.m17_can);
    p[n++].color = mdMuted;
    snprintf(p[n].text, sizeof(p[n].text), "to %s", dst);
    p[n++].color = mdDetail;
    uint32_t mw = ch->power;
    if (ch->rx_only || ch->am)
        snprintf(p[n].text, sizeof(p[n].text), "RX only");
    else if (mw % 1000 == 0)
        snprintf(p[n].text, sizeof(p[n].text), "%luW",
                 (unsigned long)(mw / 1000));
    else
        snprintf(p[n].text, sizeof(p[n].text), "%lu.%luW",
                 (unsigned long)(mw / 1000), (unsigned long)(mw % 1000 / 100));
    p[n++].color = mdMuted;
    point_t l1 = layout.line1_pos;
#if CONFIG_SCREEN_HEIGHT > 127
    l1.y += 2;
#endif
    _ui_mdPieces(l1, FONT_SIZE_6PT, p, n);

    _ui_mdFreq(freq, sizeof(freq), tx ? ch->tx_frequency : ch->rx_frequency);
    color_t smallColor = mdMuted;

    if (ui_state->edit_mode) {
        /* # : the destination being typed */
        snprintf(text, sizeof(text), "%s_", ui_state->new_callsign);
        _ui_mdBigLine(big, FONT_SIZE_16PT, 0, "To ", mdMuted, text,
                      yellow_fab413);
        snprintf(text, sizeof(text), "green sets, red cancels");
    } else if (call) {
#ifdef CONFIG_UI_STATUS_BAR
        _ui_framePill(UI_PILL_CALL);
#endif
        _ui_mdBigLine(big, FONT_SIZE_16PT, 0, NULL, mdVoice, rtx.M17_src,
                      mdVoice);
        smallColor = mdVoice;
        if (rtx.M17_meta_text[0] != '\0') {
            /* The text sent with the call, scrolling */
            char msg[22];
            scrollTextPeek(rtx.M17_meta_text, msg, sizeof(msg),
                           ui_state->m17_meta_text_scroll_position);
            long long now = getTick();
            if (now - ui_state->m17_meta_text_last_scroll_tick >= 150) {
                scrollTextAdvance(rtx.M17_meta_text, sizeof(msg),
                                  &ui_state->m17_meta_text_scroll_position);
                ui_state->m17_meta_text_last_scroll_tick = now;
            }
            snprintf(text, sizeof(text), "%s", msg);
            smallColor = mdDetail;
        } else if (rtx.M17_link[0] != '\0') {
            snprintf(text, sizeof(text), "to %s via %s", rtx.M17_dst,
                     rtx.M17_link);
        } else if (rtx.M17_refl[0] != '\0') {
            snprintf(text, sizeof(text), "to %s  %s", rtx.M17_dst,
                     rtx.M17_refl);
        } else {
            snprintf(text, sizeof(text), "to %s  S%u", rtx.M17_dst,
                     rssiToSlevel(last_state.rssi));
        }
    } else {
        if (rtx.M17_meta_text[0] == '\0')
            ui_state->m17_meta_text_scroll_position = 0;
        color_t color = tx ? mdTx : color_white;
        if (memory) {
            _ui_mdBigLine(big, FONT_SIZE_16PT, 0, NULL, color, ch->name, color);
            snprintf(text, sizeof(text), "Ch %u  %s", last_state.channel_number,
                     freq);
        } else {
            _ui_mdBigFreq(big, tx ? ch->tx_frequency : ch->rx_frequency, color);
            uint32_t step = freq_steps[last_state.step_index];
            if (step % 1000 == 0)
                snprintf(text, sizeof(text), "VFO  step %luk",
                         (unsigned long)(step / 1000));
            else
                snprintf(text, sizeof(text), "VFO  step %lu.%02luk",
                         (unsigned long)(step / 1000),
                         (unsigned long)(step % 1000 / 10));
        }
        if (tx) {
            snprintf(text, sizeof(text), "TX to %s", dst);
            smallColor = mdTx;
        }
    }
    if (!tx && !call && _ui_mdScanText(ui_state, memory, text, sizeof(text)))
        smallColor = yellow_fab413;
    char fitted[64];
    snprintf(fitted, sizeof(fitted), "%s", text);
    _ui_mdFit(fitted, layout.line4_font,
              CONFIG_SCREEN_WIDTH - 2 * layout.horizontal_pad);
    _ui_mdSmallLine(small, smallColor, fitted);

    unsigned slevel = rssiToSlevel(last_state.rssi);
    _ui_mdMeter("SIG", slevel, 11, call ? mdVoice : _ui_mdTraffic(slevel, 7, 4),
                0, "MIC", tx ? _ui_micBar() : 0, 255, tx ? mdTx : mdMuted);
}
#endif

#ifdef CONFIG_FAST_COPY
/**
 * Fast copy: what it is doing, and what it found. A screen of its own, from
 * a long * in FM, DMR, NXDN or P25.
 */
/**
 * What a digital copy has read so far on hz, in mode (also for ui.c, on
 * green).
 */
void _ui_fastCopyReadIds(uint32_t hz, uint8_t mode, struct fastCopyIds *ids)
{
    memset(ids, 0, sizeof(*ids));
    switch (mode) {
#ifdef CONFIG_DMR_RX
        case OPMODE_DMR: {
            static struct dmrStatus st;
            dmr_getStatus(&st);
            fastCopyIds_dmr(&st, hz, ids);
            break;
        }
#endif
#ifdef CONFIG_NXDN_RX
        case OPMODE_NXDN: {
            static struct nxdnStatus st;
            nxdn_getStatus(&st);
            fastCopyIds_nxdn(&st, hz, ids);
            break;
        }
#endif
#ifdef CONFIG_P25_RX
        case OPMODE_P25: {
            static struct p25Status st;
            p25_getStatus(&st);
            fastCopyIds_p25(&st, hz, ids);
            break;
        }
#endif
        default:
            break;
    }
}

/**
 * A digital copy reading on the frequency found: the colour code, RAN or
 * NAC, the call and the talking radio, as they come.
 */
static void _ui_drawFastCopyReading(uint32_t hz, uint8_t mode, point_t l1,
                                    point_t big, point_t small)
{
    struct fastCopyIds ids;
    char code[32], from[32], freq[16];
    const char *name = (mode == OPMODE_NXDN) ? "NXDN" :
                       (mode == OPMODE_P25)  ? "P25" :
                                               "DMR";

    _ui_fastCopyReadIds(hz, mode, &ids);

    /* The first line: the code, then the call */
    int n;
    if (!ids.codeKnown)
        n = snprintf(code, sizeof(code), ids.dstKnown ? "%s" : "%s, reading",
                     name);
    else if (mode == OPMODE_P25)
        n = snprintf(code, sizeof(code), "NAC %03X", ids.code);
    else if (mode == OPMODE_NXDN)
        n = snprintf(code, sizeof(code), "RAN %u", ids.code);
    else
        n = snprintf(code, sizeof(code), "CC %u", ids.code);
    if (ids.dstKnown && (n > 0) && ((size_t)n < sizeof(code)))
        snprintf(code + n, sizeof(code) - n, "  %s %lu",
                 ids.group ? "TG" : "to", (unsigned long)ids.dst);
    gfx_print(l1, FONT_SIZE_8PT, TEXT_ALIGN_CENTER,
              ids.codeKnown ? mdGroup : mdMuted, "%s", code);

    _ui_mdFreq(freq, sizeof(freq), hz);
    _ui_mdBigLine(big, FONT_SIZE_16PT, 0, NULL, mdVoice, freq, mdVoice);

    if (ids.srcKnown)
        snprintf(from, sizeof(from), "ID %lu, green keeps",
                 (unsigned long)ids.src);
    else
        snprintf(from, sizeof(from), "wait for voice, green keeps");
    gfx_print(small, FONT_SIZE_6PT, TEXT_ALIGN_CENTER, mdMuted, "%s", from);

    /* The bottom line: the signal, and whether it decodes (or the other
     * channels being tried) */
    char diag[48];
    int d = snprintf(diag, sizeof(diag), "%d dBm", (int)last_state.rssi);
    uint8_t tryN, tryOf;
    bool trying = _ui_fastCopyTrying(&tryN, &tryOf);
#ifdef CONFIG_DMR_RX
    if (mode == OPMODE_DMR && d > 0 && (size_t)d < sizeof(diag)) {
        static struct dmrStatus ds;
        dmr_getStatus(&ds);
        if (ds.tunedHz != hz || !ds.locked)
            snprintf(diag + d, sizeof(diag) - d, ", no sync");
        else {
            const struct dmrStatusCall *c = dmr_shownCall(&ds, getTick());
            const char *who = (ds.sync == DMR_SYNC_BS)    ? "repeater" :
                              (ds.sync == DMR_SYNC_TDMA1) ? "direct TS1" :
                              (ds.sync == DMR_SYNC_TDMA2) ? "direct TS2" :
                                                            "radio";
            int e = snprintf(diag + d, sizeof(diag) - d, ", %s", who);
            if (ds.sync == DMR_SYNC_BS && c != NULL && c->call.slot != 0
                && e > 0)
                snprintf(diag + d + e, sizeof(diag) - d - e, " TS%u",
                         c->call.slot);
        }
    }
#endif
    if (trying) {
        size_t l = strlen(diag);
        snprintf(diag + l, sizeof(diag) - l, " (%u/%u)", tryN, tryOf);
    }
    gfx_print(layout.bottom_pos, FONT_SIZE_6PT, TEXT_ALIGN_CENTER,
              ids.codeKnown ? mdGroup : mdMuted, "%s", diag);
}

void _ui_drawFastCopy(ui_state_t *ui_state)
{
    (void)ui_state;
    struct fastCopyResult r;
    point_t big, small;
    char text[24], freq[16];
    uint32_t readHz;
    uint8_t readMode;

    fastCopy_get(&r);
    gfx_clearScreen();
    gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER, color_white,
              "Fast copy");
    _ui_mdLines(&big, &small);
    point_t l1 = layout.line1_pos;
#if CONFIG_SCREEN_HEIGHT > 127
    l1.y += 2;
#endif

    if (_ui_fastCopyReading(&readHz, &readMode)) {
        _ui_drawFastCopyReading(readHz, readMode, l1, big, small);
        return;
    }

    if (r.state == FAST_COPY_FREQ && r.sweepHz != 0) {
        /* DMR: searching the band for the other radio's signal */
        gfx_print(l1, FONT_SIZE_6PT, TEXT_ALIGN_CENTER, mdMuted,
                  "keep the other radio keyed");
        _ui_mdFreq(freq, sizeof(freq), r.sweepHz);
        _ui_mdBigLine(big, FONT_SIZE_16PT, 0, NULL, mdMuted, freq, mdMuted);
        gfx_print(small, layout.line4_font, TEXT_ALIGN_CENTER,
                  r.timedOut ? mdTx : mdMuted, "%s",
                  r.fine ? "narrowing down" :
                  r.known ? "your channels first" :
                  r.timedOut ? "nothing heard yet" : "searching, red to stop");
        /* The strongest heard so far, and how much of the band is done */
        char best[40];
        if (r.bestRssi > -200) {
            /* MHz to 1 kHz: the line has room for about 23 characters */
            snprintf(best, sizeof(best), "%u%%  %d dBm %lu.%03lu",
                     r.percent, (int)r.bestRssi,
                     (unsigned long)(r.bestHz / 1000000u),
                     (unsigned long)((r.bestHz / 1000u) % 1000u));
        } else {
            snprintf(best, sizeof(best), "%u%% of the band", r.percent);
        }
        gfx_print(layout.bottom_pos, FONT_SIZE_6PT, TEXT_ALIGN_CENTER,
                  (r.bestRssi >= -70) ? mdGroup : mdMuted, "%s", best);
        return;
    }

    if (r.state == FAST_COPY_FREQ || r.state == FAST_COPY_OFF) {
        gfx_print(l1, FONT_SIZE_6PT, TEXT_ALIGN_CENTER, mdMuted,
                  "key the other radio nearby");
        _ui_mdBigLine(big, FONT_SIZE_16PT, 0, NULL, mdMuted, "listening",
                      mdMuted);
        if (r.timedOut)
            gfx_print(small, layout.line4_font, TEXT_ALIGN_CENTER, mdTx,
                      "nothing heard yet");
        else
            gfx_print(small, layout.line4_font, TEXT_ALIGN_CENTER, mdMuted,
                      "red to stop");
        return;
    }

    _ui_mdFreq(freq, sizeof(freq), fastCopy_channel(r.hz));

    if (r.state == FAST_COPY_TONE) {
        gfx_print(l1, FONT_SIZE_6PT, TEXT_ALIGN_CENTER, mdMuted,
                  "frequency found");
        _ui_mdBigLine(big, FONT_SIZE_16PT, 0, NULL, color_white, freq,
                      color_white);
        gfx_print(small, layout.line4_font, TEXT_ALIGN_CENTER, mdMuted,
                  "reading the tone...");
        return;
    }

    /* A digital mode: the copy is for its VFO, no tone */
    const char *digital = (r.mode == OPMODE_DMR)  ? "DMR" :
                          (r.mode == OPMODE_NXDN) ? "NXDN" :
                          (r.mode == OPMODE_P25)  ? "P25" :
                                                    NULL;
    if (digital != NULL)
        snprintf(text, sizeof(text), "%s", digital);
    else if (!r.toneFound)
        snprintf(text, sizeof(text), "no tone");
    else if (r.tone & RTX_TONE_DCS)
        snprintf(text, sizeof(text), "DCS D%03o%c", r.tone & 0x1ff,
                 (r.tone & RTX_TONE_DCS_INV) ? 'I' : 'N');
    else
        snprintf(text, sizeof(text), "CTCSS %u.%u", r.tone / 10, r.tone % 10);
    gfx_print(l1, FONT_SIZE_8PT, TEXT_ALIGN_CENTER,
              (r.toneFound || digital != NULL) ? mdGroup : mdMuted, "%s", text);
    _ui_mdBigLine(big, FONT_SIZE_16PT, 0, NULL, mdVoice, freq, mdVoice);
    gfx_print(small, FONT_SIZE_6PT, TEXT_ALIGN_CENTER, mdMuted,
              "green copies, red cancels");
}

#endif

#ifdef CONFIG_SPECTRUM
/* Distance between the points of the spectrum view at each zoom, Hz: the
 * view is SPECTRUM_BINS of them wide */
static const uint32_t spectrumSteps[SPECTRUM_ZOOMS] = {
    2500, 5000, 6250, 12500, 25000, 50000, 100000, 250000,
};

uint32_t _ui_spectrumStep(uint8_t zoom)
{
    return spectrumSteps[(zoom < SPECTRUM_ZOOMS) ? zoom : SPECTRUM_ZOOM_START];
}

int _ui_spectrumPeak(const struct spectrumSweep *s)
{
    int best = -1;

    if (s->count == 0)
        return -1;
    for (int i = 0; i < SPECTRUM_BINS; i++) {
        if (s->rssi[i] == SPECTRUM_NONE)
            continue;
        if (best < 0 || s->rssi[i] > s->rssi[best])
            best = i;
    }
    return best;
}

/** A distance in Hz as text: 12.5k, 1M, 2.5M */
static void _ui_specHz(char *buf, size_t len, uint32_t hz)
{
    if (hz >= 1000000 && hz % 1000000 == 0)
        snprintf(buf, len, "%luM", (unsigned long)(hz / 1000000));
    else if (hz >= 1000000)
        snprintf(buf, len, "%lu.%luM", (unsigned long)(hz / 1000000),
                 (unsigned long)(hz % 1000000 / 100000));
    else if (hz % 1000 == 0)
        snprintf(buf, len, "%luk", (unsigned long)(hz / 1000));
    else if (hz % 100 == 0)
        snprintf(buf, len, "%lu.%luk", (unsigned long)(hz / 1000),
                 (unsigned long)(hz % 1000 / 100));
    else
        snprintf(buf, len, "%lu.%02luk", (unsigned long)(hz / 1000),
                 (unsigned long)(hz % 1000 / 10));
}

/*
 * The graph's scale follows the noise: its bottom a little above the
 * sweep's middle reading (most points are noise), its top SPEC_RANGE above.
 * Noise then draws nothing, and a signal stands out whatever the floor.
 */
#define SPEC_ABOVE 6   /* dB over the middle reading where the scale starts */
#define SPEC_RANGE 40  /* dB from the bottom of the scale to its top */
#define SPEC_LOWEST (-130)

/** @return the bottom of the scale for a sweep, dBm */
static int _ui_specFloor(const struct spectrumSweep *s)
{
    /* The middle reading: a count of each dBm value, -160 to -1 */
    static uint8_t hist[160];
    int n = 0;
    memset(hist, 0, sizeof(hist));
    for (int i = 0; i < SPECTRUM_BINS; i++) {
        int v = s->rssi[i];
        if (v == SPECTRUM_NONE)
            continue;
        if (v < -160)
            v = -160;
        if (v > -1)
            v = -1;
        hist[v + 160]++;
        n++;
    }
    if (n == 0)
        return SPEC_LOWEST;
    int seen = 0;
    for (int k = 0; k < 160; k++) {
        seen += hist[k];
        if (2 * seen >= n) {
            int f = k - 160 + SPEC_ABOVE;
            return (f < SPEC_LOWEST) ? SPEC_LOWEST : f;
        }
    }
    return SPEC_LOWEST;
}

/*
 * Waterfall under the bars: the last sweeps of the view, the newest on top,
 * two pixel rows each, the signal as a colour (0: nothing, 1 to 15 from the
 * bottom to the top of that sweep's scale). A new view starts it again.
 */
#define SPEC_WF_ROWS 14
#define SPEC_WF_ROW_PX 2
static uint8_t specWf[SPEC_WF_ROWS][SPECTRUM_BINS];
static uint8_t specWfRows; /* Rows filled */
static uint8_t specWfHead; /* The newest row */
static uint32_t specWfCount, specWfCenter, specWfStep;

/** A sweep not seen yet goes on top of the waterfall */
static void _ui_specWfAdd(const struct spectrumSweep *s)
{
    if (s->count == 0)
        return;
    if ((s->center != specWfCenter) || (s->step != specWfStep)) {
        specWfRows = 0;
        specWfCenter = s->center;
        specWfStep = s->step;
    } else if (s->count == specWfCount) {
        return;
    }
    specWfCount = s->count;
    specWfHead = (uint8_t)((specWfHead + 1) % SPEC_WF_ROWS);
    int floor = _ui_specFloor(s);
    for (int i = 0; i < SPECTRUM_BINS; i++) {
        int v = s->rssi[i];
        uint8_t l = 0;
        if (v != SPECTRUM_NONE && v > floor) {
            int x = (v - floor) * 15 / SPEC_RANGE + 1;
            l = (uint8_t)((x > 15) ? 15 : x);
        }
        specWf[specWfHead][i] = l;
    }
    if (specWfRows < SPEC_WF_ROWS)
        specWfRows++;
}

/** Colour of a waterfall level: blue, light blue, cyan, green, yellow, red.
 * Noise draws nothing (0), so even the lowest level is bright enough to see */
static color_t _ui_specWfColor(uint8_t l)
{
    static const color_t ramp[] = {
        { 20, 40, 150, 255 }, { 0, 90, 230, 255 }, { 0, 200, 220, 255 },
        { 40, 220, 60, 255 }, { 250, 220, 0, 255 }, { 255, 40, 20, 255 },
    };
    /* Level 1 to 15 along the ramp, 5 segments of 3 levels */
    unsigned pos = (unsigned)(l - 1) * 100 / 14 * 5; /* 0 to 500 */
    unsigned k = pos / 100, f = pos % 100;
    if (k >= 5)
        return ramp[5];
    color_t a = ramp[k], b = ramp[k + 1], c;
    c.r = (uint8_t)(a.r + ((int)b.r - a.r) * (int)f / 100);
    c.g = (uint8_t)(a.g + ((int)b.g - a.g) * (int)f / 100);
    c.b = (uint8_t)(a.b + ((int)b.b - a.b) * (int)f / 100);
    c.alpha = 255;
    return c;
}

/**
 * Spectrum view: the frequency in the middle and the width above, a bar
 * for each point, the edges below and the strongest signal at the bottom.
 * From side key + 0 in FM.
 */
void _ui_drawSpectrum(ui_state_t *ui_state)
{
    static struct spectrumSweep s;
    uint32_t step = _ui_spectrumStep(ui_state->spec_zoom);
    char text[32], freq[16], width[12];

    spectrum_get(&s);
    gfx_clearScreen();

#ifdef CONFIG_UI_STATUS_BAR
    /*
     * Under the status bar, above the footer: the same, a little shorter.
     * Rows: frequency, width, graph, edges, the strongest signal
     */
    const uint16_t yFreq = 28, yWidth = 36, top = 40, bottom = 66;
    const uint16_t yEdges = 103, yPeak = 113;
#else
    const uint16_t yFreq = 11, yWidth = 20, top = 24, bottom = 70;
    const uint16_t yEdges = 110, yPeak = 124;
#endif
    /* The waterfall, between the bars and the edges */
    const uint16_t wfTop = (uint16_t)(bottom + 2);

    /* The view asked for: the frequency in the middle, then its width; or
     * the frequency being typed */
    point_t pos = { 0, yFreq };
    const char *typed = ui_state->spec_digits;
    if (typed[0] != '\0') {
        char t[16];
        size_t n = strlen(typed), k = 0;
        for (size_t i = 0; i < n && k + 1 < sizeof(t); i++) {
            if (i == 3)
                t[k++] = '.';
            t[k++] = typed[i];
        }
        t[k] = '\0';
        gfx_print(pos, FONT_SIZE_8PT, TEXT_ALIGN_CENTER, yellow_fab413, "%s",
                  t);
    } else {
        _ui_mdFreq(freq, sizeof(freq), ui_state->spec_center);
#ifdef CONFIG_UI_STATUS_BAR
        _ui_freqTailLine(pos, FONT_SIZE_8PT, color_white, freq);
#else
        gfx_print(pos, FONT_SIZE_8PT, TEXT_ALIGN_CENTER, color_white, "%s",
                  freq);
#endif
    }
    _ui_specHz(text, sizeof(text), step);
    _ui_specHz(width, sizeof(width), step * SPECTRUM_BINS);
    pos.y = yWidth;
    if (typed[0] != '\0')
        gfx_print(pos, FONT_SIZE_5PT, TEXT_ALIGN_CENTER, mdMuted,
                  "MHz first, green goes there");
    else
        gfx_print(pos, FONT_SIZE_5PT, TEXT_ALIGN_CENTER, mdMuted,
                  "%s wide  step %s", width, text);

    /* The graph, two pixels a point */
    const uint16_t barW = CONFIG_SCREEN_WIDTH / SPECTRUM_BINS;
    const uint16_t left = (CONFIG_SCREEN_WIDTH - barW * SPECTRUM_BINS) / 2;
    int peak = _ui_spectrumPeak(&s);
    rssi_t sql = -127 + (last_state.settings.sqlLevel * 66) / 15;
    bool current = (s.count > 0) && (s.center == ui_state->spec_center)
                && (s.step == step);

    for (uint16_t y = top; y < bottom; y += 15) {
        point_t a = { left, y };
        point_t b = { (uint16_t)(CONFIG_SCREEN_WIDTH - left - 1), y };
        gfx_drawLine(a, b, mdTrack);
    }
    point_t ca = { (uint16_t)(left + barW * (SPECTRUM_BINS / 2)), top };
    for (uint16_t y = top; y < bottom; y += 4) {
        point_t a = { ca.x, y };
        point_t b = { ca.x, (uint16_t)(y + 1) };
        gfx_drawLine(a, b, yellow_fab413);
    }

    int floor = current ? _ui_specFloor(&s) : SPEC_LOWEST;
    for (int i = 0; current && i < SPECTRUM_BINS; i++) {
        int16_t v = s.rssi[i];
        if (v == SPECTRUM_NONE || v <= floor)
            continue;
        if (v > floor + SPEC_RANGE)
            v = (int16_t)(floor + SPEC_RANGE);
        uint16_t h = (uint16_t)((v - floor) * (bottom - top) / SPEC_RANGE);
        if (h == 0)
            continue;
        color_t c = (i == peak)       ? color_white :
                    (s.rssi[i] > sql) ? mdVoice :
                                        mdGroup;
        point_t bar = { (uint16_t)(left + barW * i), (uint16_t)(bottom - h) };
        gfx_drawRect(bar, barW, h, c, true);
    }
    point_t base = { left, bottom };
    gfx_drawRect(base, (uint16_t)(barW * SPECTRUM_BINS), 1, mdMuted, true);

    /* The waterfall: this view's sweeps, the newest on top */
    if (current)
        _ui_specWfAdd(&s);
    for (uint8_t r = 0; current && r < specWfRows; r++) {
        const uint8_t *row =
            specWf[(specWfHead + SPEC_WF_ROWS - r) % SPEC_WF_ROWS];
        point_t px = { left, (uint16_t)(wfTop + r * SPEC_WF_ROW_PX) };
        if (px.y + SPEC_WF_ROW_PX > yEdges - 7)
            break;
        for (int i = 0; i < SPECTRUM_BINS; i++, px.x += barW) {
            if (row[i] == 0)
                continue;
            gfx_drawRect(px, barW, SPEC_WF_ROW_PX, _ui_specWfColor(row[i]),
                         true);
        }
    }

    /* The edges */
    uint32_t half = step * (SPECTRUM_BINS / 2);
    uint32_t lo = ui_state->spec_center - half;
    uint32_t hi = ui_state->spec_center + half;
    pos.y = yEdges;
    pos.x = 1;
    gfx_print(pos, FONT_SIZE_5PT, TEXT_ALIGN_LEFT, mdMuted, "%lu.%03lu",
              (unsigned long)(lo / 1000000),
              (unsigned long)(lo % 1000000 / 1000));
    pos.x = 0;
    gfx_print(pos, FONT_SIZE_5PT, TEXT_ALIGN_RIGHT, mdMuted, "%lu.%03lu",
              (unsigned long)(hi / 1000000),
              (unsigned long)(hi % 1000000 / 1000));

    /* The strongest signal, which green tunes to */
    pos.x = 0;
    pos.y = yPeak;
#ifdef CONFIG_UI_STATUS_BAR
    bool sweeping = !current || peak < 0;
    _ui_framePill(sweeping ? UI_PILL_SCAN : UI_PILL_IDLE);
    _ui_frameMode("Spectrum");
    if (typed[0] != '\0')
        _ui_frameKeys("Go", "Clear");
    else
        _ui_frameKeys(sweeping ? NULL : "Tune to peak", "Back");
    _ui_frameDraw(ui_state);
#endif
    if (!current || peak < 0) {
        gfx_print(pos, FONT_SIZE_6PT, TEXT_ALIGN_CENTER, mdMuted,
                  "sweeping...");
        return;
    }
    _ui_mdFreq(freq, sizeof(freq), spectrum_binHz(s.center, s.step, peak));
    bool strong = s.rssi[peak] > sql;
    gfx_print(pos, FONT_SIZE_6PT, TEXT_ALIGN_CENTER, strong ? mdVoice : mdMuted,
              "%s  %d dBm", freq, (int)s.rssi[peak]);
}
#endif

#ifdef CONFIG_BCAST_FM
/**
 * Broadcast FM radio: the station large, what is happening below it, and
 * its signal. From Menu > FM radio.
 */
void _ui_drawBcast(ui_state_t *ui_state)
{
    struct bcastStatus st;
    point_t big, small;
    char text[32];

    bcast_get(&st);
    gfx_clearScreen();
#ifdef CONFIG_UI_STATUS_BAR
    /* Named on the status bar, drawn at the end */
    _ui_frameMode("FM radio");
    _ui_frameKeys((ui_state->bcast_digits[0] != '\0') ? "Go" : NULL,
                  (ui_state->bcast_digits[0] != '\0') ? "Clear" : "Back");
#else
    gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER, color_white,
              "FM radio");
#endif
    _ui_mdLines(&big, &small);
    point_t l1 = layout.line1_pos;
#if CONFIG_SCREEN_HEIGHT > 127
    l1.y += 2;
#endif

    if (last_state.channel.mode != OPMODE_FM) {
        _ui_mdBigLine(big, FONT_SIZE_12PT, 0, NULL, mdMuted, "FM mode only",
                      mdMuted);
        gfx_print(small, FONT_SIZE_6PT, TEXT_ALIGN_CENTER, mdMuted,
                  "side key + 5 changes mode");
#ifdef CONFIG_UI_STATUS_BAR
        _ui_frameDraw(ui_state);
#endif
        return;
    }

    uint32_t hz = (st.state != BCAST_OFF) ?
                      st.hz :
                      (uint32_t)last_state.settings.bcastFreq * 100000u;
    uint16_t unit = (uint16_t)(hz / 100000u);

    /* The saved station this is */
    int preset = -1;
    for (int i = 0; i < BCAST_PRESETS; i++) {
        if (last_state.settings.bcastPreset[i] == unit) {
            preset = i;
            break;
        }
    }
#ifndef CONFIG_UI_STATUS_BAR
    if (preset >= 0) {
        point_t p = { layout.horizontal_pad, layout.top_pos.y };
        gfx_print(p, layout.top_font, TEXT_ALIGN_LEFT, yellow_fab413, "%d",
                  preset + 1);
    }
#endif

    /*
     * From the left, as the other main screens: line 1 what is going on
     * (typing, a message, seeking, the preset), the frequency large with
     * MHz smaller after it, below it the channel heard or how to seek
     */
    const uint16_t pad = layout.horizontal_pad;
    point_t at = { pad, l1.y };
    long long now = getTick();
    if (ui_state->bcast_digits[0] != '\0') {
        gfx_print(at, FONT_SIZE_6PT, TEXT_ALIGN_LEFT, yellow_fab413,
                  "Go to %s_", ui_state->bcast_digits);
    } else if (ui_state->bcast_note != NULL
               && now - ui_state->bcast_note_tick < 1500) {
        gfx_print(at, FONT_SIZE_6PT, TEXT_ALIGN_LEFT, yellow_fab413, "%s",
                  ui_state->bcast_note);
    } else if (st.state == BCAST_SEEKING) {
        gfx_print(at, FONT_SIZE_6PT, TEXT_ALIGN_LEFT, yellow_fab413,
                  "Seeking...");
    } else if (preset >= 0) {
        gfx_print(at, FONT_SIZE_6PT, TEXT_ALIGN_LEFT, yellow_fab413,
                  "Preset %d", preset + 1);
    } else {
        gfx_print(at, FONT_SIZE_6PT, TEXT_ALIGN_LEFT, mdMuted,
                  "Broadcast FM");
    }

    color_t c = (st.state == BCAST_SEEKING || st.channelBusy) ? mdMuted :
                                                                color_white;
    snprintf(text, sizeof(text), "%u.%u", unit / 10, unit % 10);
    point_t b = { pad, big.y };
    gfx_print(b, FONT_SIZE_16PT, TEXT_ALIGN_LEFT, c, "%s", text);
    b.x += _ui_mdTextWidth(FONT_SIZE_16PT, text) + 3;
    gfx_print(b, FONT_SIZE_10PT, TEXT_ALIGN_LEFT, c, "MHz");

    point_t sm = { pad, small.y };
    if (st.channelBusy) {
        /* The channel heard over it: the radio is muted for it */
        bool tx = rtx_getCurrentStatus().opStatus == TX;
        char line[40];
        snprintf(line, sizeof(line), "%s %s", tx ? "TX" : "RX",
                 last_state.channel.name);
        _ui_mdFit(line, layout.line4_font, CONFIG_SCREEN_WIDTH - 2 * pad);
        gfx_print(sm, layout.line4_font, TEXT_ALIGN_LEFT, tx ? mdTx : mdVoice,
                  "%s", line);
    } else {
        gfx_print(sm, FONT_SIZE_6PT, TEXT_ALIGN_LEFT, mdMuted,
                  "Hold ^v seek   Hold 1-9 save");
    }

    unsigned rssi = st.rssi;
    _ui_mdMeter("SIG", rssi, 80, _ui_mdTraffic(rssi, 40, 20), 0, "SNR", st.snr,
                15, mdGroup);
#ifdef CONFIG_UI_STATUS_BAR
    if (st.state == BCAST_SEEKING)
        _ui_framePill(UI_PILL_SCAN);
    char snr[12];
    snprintf(snr, sizeof(snr), "SNR %u", st.snr);
    _ui_frameCentre(snr);
    _ui_frameDraw(ui_state);
#endif
}
#endif

#ifdef CONFIG_REPLAY
/**
 * Instant replay playing: an amber banner over the top bar, with which
 * transmission (1 the last) of how many, and how far into it.
 */
/* P2 with nothing kept: say so on the banner until then (ms) */
long long replayNothingUntil;
/* A programmable key's result, on the same banner until then (ms) */
const char *keyNoteText;
long long keyNoteUntil;
/* The banner's background: near white, black text on it */
static const color_t noteBanner = { 235, 235, 235, 255 };

void _ui_drawReplay(void)
{
    struct replayStatus r;

    replay_get(&r);
    if (!r.playing && keyNoteText != NULL && getTick() < keyNoteUntil) {
        uint16_t h = layout.top_h;
        point_t origin = { 0, 0 };
        gfx_drawRect(origin, CONFIG_SCREEN_WIDTH, h, noteBanner, true);
        point_t pos = { 0, (uint16_t)(layout.top_pos.y) };
        gfx_print(pos, layout.top_font, TEXT_ALIGN_CENTER, color_black, "%s",
                  keyNoteText);
        return;
    }
    if (!r.playing && getTick() < replayNothingUntil) {
        uint16_t h = layout.top_h;
        point_t origin = { 0, 0 };
        gfx_drawRect(origin, CONFIG_SCREEN_WIDTH, h, noteBanner, true);
        point_t pos = { 0, (uint16_t)(layout.top_pos.y) };
        gfx_print(pos, layout.top_font, TEXT_ALIGN_CENTER, color_black,
                  "Nothing to replay yet");
        return;
    }
    if (!r.playing)
        return;

    uint16_t h = layout.top_h;
    point_t origin = { 0, 0 };
    gfx_drawRect(origin, CONFIG_SCREEN_WIDTH, h, yellow_fab413, true);
    point_t pos = { 0, (uint16_t)(layout.top_pos.y) };
    gfx_print(pos, layout.top_font, TEXT_ALIGN_CENTER, color_black,
              "Replay %u/%u  %us/%us", r.index, r.count, r.played, r.length);
}
#endif

#endif /* CONFIG_UI_FM_SCREEN */

#ifdef CONFIG_DMR_RX

/** Length of a time as m:ss, or "now" */
static void _ui_mdDuration(char *buf, size_t len, long long ms)
{
    long long s = ms / 1000;
    snprintf(buf, len, "%lld:%02lld", s / 60, s % 60);
}

/** How long ago, short: 12s, 4m, 2h */
static void _ui_mdAge(char *buf, size_t len, long long ms)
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
 * A DMR ID or talkgroup as shown: its name from the channel list's DMR
 * contacts, else its number.
 */
static void _ui_mdId(char *buf, size_t len, uint32_t id)
{
    const char *name = NULL;
#ifdef CONFIG_CHLIST
    name = chlist_dmrName(id);
#endif
    if (name != NULL)
        snprintf(buf, len, "%s", name);
    else
        snprintf(buf, len, "%lu", (unsigned long)id);
}

/** The radio talking: its name from the list, else ID 3021234 */
static void _ui_mdSrc(char *buf, size_t len, uint32_t id)
{
    const char *name = NULL;
#ifdef CONFIG_CHLIST
    name = chlist_dmrName(id);
#endif
    if (name != NULL)
        snprintf(buf, len, "%s", name);
    else
        snprintf(buf, len, "ID %lu", (unsigned long)id);
}

/** Who a call is to: TG 3020, or the radio called */
static void _ui_mdCallDst(char *buf, size_t len, const struct dmrCall *c)
{
    char id[24];

    if (!c->ids) {
        snprintf(buf, len, "Voice");
        return;
    }
    _ui_mdId(id, sizeof(id), c->dst);
    snprintf(buf, len, "%s %s", c->group ? "TG" : "To", id);
}

/**
 * The talking radio's talker alias, if it sent one, in place of its ID or
 * list name; the list name is kept when it is the same text
 */
static void _ui_mdAlias(char *buf, size_t len, const struct dmrStatus *ds,
                        const struct dmrCall *c)
{
    const char *alias = ds->alias[(c->slot <= 2) ? c->slot : 0];

    if (alias[0] != '\0')
        snprintf(buf, len, "%s", alias);
}

/** The timeslot of a call as text */
static const char *_ui_mdSlotName(uint8_t slot)
{
    switch (slot) {
        case 1:
            return "TS1";
        case 2:
            return "TS2";
        default:
            return "Simplex";
    }
}

#ifdef CONFIG_UI_STATUS_BAR
/**
 * The state of a call on its card: the privacy in orange with a lock, else
 * how long it talks in amber with a speaker, else ended.
 */
static void _ui_mdCardState(struct uiCallCard *card, char *buf, size_t len,
                            const char *privacy, bool active, long long ms)
{
    if (privacy != NULL) {
        card->state = privacy;
        card->stateColor = mdWarn;
        card->lock = true;
    } else if (active) {
        _ui_mdDuration(buf, len, ms);
        card->state = buf;
        card->stateColor = mdTalk;
        card->speaker = true;
    } else {
        card->state = "Ended";
        card->stateColor = mdMuted;
    }
}

/** What a call is, on the first line of its card */
static const char *_ui_mdCardLabel(bool emergency, bool ids, bool group)
{
    if (emergency)
        return "EMERGENCY";
    if (!ids)
        return "VOICE";
    return group ? "GROUP CALL" : "PRIVATE CALL";
}
#endif

/**
 * The header under the status bar on a mode's main screen: the mode and
 * the filter in use (amber) on the left, the zone of memory mode on the
 * right (cyan; "No zone" in grey when the list has zones). The filter is
 * cut to the room the zone leaves.
 */
bool ui_keyedShown;
char ui_zonePlaceShown[12];

void _ui_mdHeader(const char *mode, const char *filter)
{
    ui_keyedShown = false;
    ui_zonePlaceShown[0] = '\0';
    static const color_t zoneCyan = { 90, 200, 255, 255 };
    static const color_t filterAmber = { 245, 181, 36, 255 };
    static const color_t heldPink = { 255, 80, 170, 255 };
    bool held = ui_headerHeld;
    ui_headerHeld = false;
    ui_headerShown = false;
    point_t pos = { layout.horizontal_pad, (uint16_t)(layout.top_h + 10) };
    const uint16_t gap = 6;

    /* From the left: the zone (in one) and place, then the filter or hold;
     * a padlock on the right for a keyed channel */
#ifdef CONFIG_CHLIST
    if (last_state.ui_screen == MAIN_MEM && last_state.bank_enabled) {
        const char *z = chlist_zoneName(last_state.bank);
        if (z != NULL) {
            char zone[20];
            snprintf(zone, sizeof(zone), "%s", z);
            gfx_print(pos, FONT_SIZE_6PT, TEXT_ALIGN_LEFT, zoneCyan, "%s",
                      zone);
            pos.x += _ui_mdTextWidth(FONT_SIZE_6PT, zone) + 4;
            char place[12];
            if (_ui_mdZonePlace(place, sizeof(place))) {
                snprintf(ui_zonePlaceShown, sizeof(ui_zonePlaceShown), "%s",
                         place);
                gfx_print(pos, FONT_SIZE_6PT, TEXT_ALIGN_LEFT, mdMuted, "%s",
                          place);
                pos.x += _ui_mdTextWidth(FONT_SIZE_6PT, place);
            }
            pos.x += gap - 4;
            ui_headerShown = true;
        }
    }
    uint16_t right = CONFIG_SCREEN_WIDTH - layout.horizontal_pad;
    if (last_state.ui_screen == MAIN_MEM) {
        int ch = chlist_find(last_state.channel.name,
                             sizeof(last_state.channel.name),
                             last_state.channel.mode);
        ui_keyedShown = _ui_mdKeyed(ch);
        if (ui_keyedShown)
            _ui_frameKeyed(); /* On the status bar, by the mode */
    }
#else
    const uint16_t right = CONFIG_SCREEN_WIDTH - layout.horizontal_pad;
#endif
    if (mode != NULL && mode[0] != '\0') {
        gfx_print(pos, FONT_SIZE_6PT, TEXT_ALIGN_LEFT, mdMuted, "%s", mode);
        pos.x += _ui_mdTextWidth(FONT_SIZE_6PT, mode) + gap;
        ui_headerShown = true;
    }
    if (filter == NULL || filter[0] == '\0' || pos.x >= right)
        return;
    char f[32];
    snprintf(f, sizeof(f), "%s", filter);
    _ui_mdFit(f, FONT_SIZE_6PT, right - pos.x);
    gfx_print(pos, FONT_SIZE_6PT, TEXT_ALIGN_LEFT,
              held ? heldPink : filterAmber, "%s", f);
    ui_headerShown = true;
}

/**
 * The header of a mode's idle main screen: the channel number in memory
 * mode, VFO otherwise, then the filter; and the body's lines moved down
 * under it.
 */
static void _ui_mdHeaderStd(bool memory, const char *filter, point_t *l1,
                            point_t *big, point_t *small)
{
    static char where[16];
    /* A held talkgroup takes the filter's place */
    char hold[24];
    if (_ui_heldText(hold, sizeof(hold))) {
        filter = hold;
        ui_headerHeld = true;
        _ui_frameDropHeld();
    }
    if (memory && ui_left) {
        /* The number in a chip by the name, not in the header */
        snprintf(where, sizeof(where), "%u", last_state.channel_number);
        ui_bigNum = where;
        _ui_mdHeader("", filter);
    } else {
        if (memory)
            snprintf(where, sizeof(where), "Ch %u",
                     last_state.channel_number);
        else
            where[0] = '\0'; /* The big frequency says it is the VFO */
        _ui_mdHeader(where, filter);
    }
    /* Nothing in the header: the body stays up, a little closer to line 1 */
    if (!ui_headerShown) {
        if (big != NULL)
            big->y -= 4;
        if (small != NULL)
            small->y -= 4;
        return;
    }
    if (l1 != NULL)
        l1->y += 10;
    if (big != NULL)
        big->y += 6;
    if (small != NULL)
        small->y += 6;
}

/** The DMR filters: TS1, CC3, or both; empty with none */
static void _ui_dmrFilterText(char *text, size_t len)
{
    uint8_t slots = last_state.settings.dmrSlotFilter;
    uint8_t cc = last_state.settings.dmrColourCode;

    text[0] = '\0';
    if (slots != 0)
        snprintf(text, len, "TS%u", slots);
    if (cc != 0) {
        size_t n = strlen(text);
        snprintf(text + n, len - n, "%sCC%u", (n > 0) ? " " : "", cc - 1);
    }
}

/** The DMR filters, in the top bar, yellow while they hide calls */
static void _ui_drawDmrTop(void)
{
    char text[24] = "";
    uint8_t slots = last_state.settings.dmrSlotFilter;
    uint8_t cc = last_state.settings.dmrColourCode;

    if (slots == 0 && cc == 0)
        return;
    if (slots != 0)
        snprintf(text, sizeof(text), "TS%u", slots);
    if (cc != 0) {
        size_t n = strlen(text);
        snprintf(text + n, sizeof(text) - n, "%sCC%u", (n > 0) ? " " : "",
                 cc - 1);
    }
    _ui_mdTopText("", text, yellow_fab413);
}

/** The DMR meter: volume, signal and decoding quality */
/*
 * The DMR signal level: the strongest of the last half second. A DMR mobile
 * sends one timeslot in two, 30 ms on and 30 off, and each reading of the
 * level falls on one or the other: the meter jumped between full and empty.
 */
#define DMR_RSSI_HOLD_MS 500
#define DMR_RSSI_SAMPLES 16

static float _ui_dmrRssi(void)
{
    static float level[DMR_RSSI_SAMPLES];
    static long long at[DMR_RSSI_SAMPLES];
    static unsigned pos;
    long long now = getTick();

    level[pos] = last_state.rssi;
    at[pos] = now;
    pos = (pos + 1) % DMR_RSSI_SAMPLES;

    float max = last_state.rssi;
    for (unsigned i = 0; i < DMR_RSSI_SAMPLES; i++) {
        if (at[i] != 0 && (now - at[i]) <= DMR_RSSI_HOLD_MS && level[i] > max)
            max = level[i];
    }
    return max;
}

static void _ui_drawDmrMeter(const struct dmrStatus *ds)
{
    unsigned slevel = rssiToSlevel(_ui_dmrRssi());
    unsigned quality = 0;

    /* Full at 12% symbol error or better, empty at 40% */
    if (ds->locked && ds->symbolError < 40)
        quality = (ds->symbolError <= 12) ? 255 :
                                            (40 - ds->symbolError) * 255 / 28;
    _ui_mdMeter("SIG", slevel, 11, _ui_mdTraffic(slevel, 7, 4), 0, "DEC",
                quality, 255, _ui_mdTraffic(quality, 170, 90));
}

/**
 * DMR main screen. During a call: the talkgroup or radio called large, the
 * talking radio, the timeslot and colour code, and how long it has been
 * talking. Else: what each timeslot is doing, the channel or frequency
 * large, and below it the frequency and the colour code.
 */
#ifdef CONFIG_DMR_TX
/**
 * While transmitting: who is called, as whom, on what, encrypted or not,
 * and for how long; the power and the microphone below.
 *
 * @param memory: memory mode (the channel's name and key), else VFO.
 * @param since: tick the transmission began.
 */
static void _ui_drawDmrTx(bool memory, long long since)
{
    const channel_t *ch = &last_state.channel;
    char text[40], freq[16];
    point_t l1 = layout.line1_pos, l2 = layout.line2_pos;
    point_t l3 = layout.line3_pos, l4 = layout.line4_pos;
#if CONFIG_SCREEN_HEIGHT > 127
    l1.y += 3;
    l2.y += 1;
    l3.y -= 1;
    l4.y -= 3;
#endif

    bool encrypted = false;
#ifdef CONFIG_CHLIST
    uint8_t key[5], keyId;
    encrypted = memory && chlist_dmrKey(last_state.channel_index, key, &keyId);
#endif

#ifdef CONFIG_UI_STATUS_BAR
    {
        /* As a call heard: who is called, as whom, on what, how long */
        uint32_t tg = dmrTx_talkgroup(last_state.settings.dmrTxTg);
        char dst[24], src[24], place[40], d[24];
        const char *name = NULL;
        snprintf(dst, sizeof(dst), "TG %lu", (unsigned long)tg);
#ifdef CONFIG_CHLIST
        name = chlist_dmrName(tg);
#endif
        _ui_mdId(src, sizeof(src), dmrTx_radioId(last_state.settings.dmrTxId));
        _ui_mdFreq(freq, sizeof(freq), ch->tx_frequency);
        snprintf(place, sizeof(place), "%.16s  CC %u", memory ? ch->name : freq,
                 dmrTx_colourCode(last_state.settings.dmrTxCc));
        _ui_mdDuration(d, sizeof(d), getTick() - since);
        struct uiCallCard card = {
            .label = encrypted ? "ENCRYPTED TX" : "TRANSMITTING",
            .labelColor = encrypted ? mdWarn : mdTx,
            .state = d,
            .stateColor = encrypted ? mdWarn : mdTx,
            .lock = encrypted,
            .dst = dst,
            .dstColor = mdTx,
            .name = name,
            .src = src,
            .place = place,
        };
        _ui_drawCallCard(&card);
        _ui_mdMeter("PWR", ch->power / 100, 50, mdTx, 0, "MIC", _ui_micBar(),
                    255, mdTx);
        (void)text;
        (void)l1;
        (void)l2;
        (void)l3;
        (void)l4;
        return;
    }
#endif

    /* Line 1: the talkgroup called, large */
    point_t sym = l1;
    sym.y -= (gfx_getFontHeight(FONT_SIZE_12PT)
              - gfx_getFontHeight(layout.line1_font))
           / 2;
    gfx_drawSymbol(sym, layout.line1_symbol_size, TEXT_ALIGN_LEFT, mdTx,
                   SYMBOL_CALL_MADE);
    char id[24];
    _ui_mdId(id, sizeof(id), dmrTx_talkgroup(last_state.settings.dmrTxTg));
    snprintf(text, sizeof(text), "TG %s", id);
    _ui_mdBigLine(l1, FONT_SIZE_12PT, gfx_getFontHeight(layout.line1_font) + 2,
                  NULL, mdTx, text, mdTx);

    /* Line 2: as whom */
    _ui_mdId(id, sizeof(id), dmrTx_radioId(last_state.settings.dmrTxId));
    gfx_print(l2, layout.line2_font, TEXT_ALIGN_CENTER, color_white, "from %s",
              id);

    /* Line 3: where: the channel, or the frequency, and the colour code */
    _ui_mdFreq(freq, sizeof(freq), ch->tx_frequency);
    char name[sizeof(ch->name) + 1];
    snprintf(name, sizeof(name), "%s", memory ? ch->name : freq);
    /* A long name is cut so that the colour code stays on the line */
    for (size_t len = strlen(name);; len--) {
        name[len] = '\0';
        snprintf(text, sizeof(text), "%s  CC %u", name,
                 dmrTx_colourCode(last_state.settings.dmrTxCc));
        if (len <= 1
            || _ui_mdTextWidth(layout.line3_font, text)
                   <= CONFIG_SCREEN_WIDTH - 2 * layout.horizontal_pad)
            break;
    }
    gfx_print(l3, layout.line3_font, TEXT_ALIGN_CENTER, mdPlace, "%s", text);

    /* Line 4: transmitting, for how long, and the privacy */
    char d[24];
    _ui_mdDuration(d, sizeof(d), getTick() - since);
    if (encrypted) {
        gfx_drawSymbol(l4, layout.line4_symbol_size, TEXT_ALIGN_LEFT, mdWarn,
                       SYMBOL_LOCK);
        gfx_print(l4, layout.line4_font, TEXT_ALIGN_CENTER, mdWarn,
                  "Encrypted TX %s", d);
    } else {
        gfx_print(l4, layout.line4_font, TEXT_ALIGN_CENTER, mdTx,
                  "Transmitting %s", d);
    }

    /* The power set, of 5 W, and the microphone */
    _ui_mdMeter("PWR", ch->power / 100, 50, mdTx, 0, "MIC", _ui_micBar(), 255,
                mdTx);
}
#endif

void _ui_drawDmrMain(ui_state_t *ui_state, bool memory)
{
    (void)ui_state;
    struct dmrStatus ds;
    long long now = getTick();
    char text[40], freq[16];

#ifdef CONFIG_DMR_TX
    /* Transmitting (PTT or VOX): what goes out, not what was heard */
    static bool wasTx;
    static long long txSince;
    bool tx = (rtx_getCurrentStatus().opStatus == TX);
    if (tx && !wasTx)
        txSince = now;
    wasTx = tx;
    if (tx) {
        _ui_drawDmrTx(memory, txSince);
        return;
    }
#endif

    dmr_getStatus(&ds);

    const struct dmrStatusCall *sc = dmr_shownCall(&ds, now);
    /* A call on screen: the filters on the status bar; else in the
     * header, with the zone */
    if (sc != NULL)
        _ui_drawDmrTop();
    if (sc != NULL) {
        const struct dmrCall *c = &sc->call;
#ifdef CONFIG_UI_STATUS_BAR
        {
            bool emergency = c->ids && (c->options & DMR_OPT_EMERGENCY);
            char dst[24], src[32], place[40], state[24];
            const char *name = NULL;
            _ui_framePill(UI_PILL_CALL);
            if (c->ids) {
                snprintf(dst, sizeof(dst), "%s %lu", c->group ? "TG" : "To",
                         (unsigned long)c->dst);
#ifdef CONFIG_CHLIST
                name = chlist_dmrName(c->dst);
#endif
                _ui_mdId(src, sizeof(src), c->src);
                _ui_mdAlias(src, sizeof(src), &ds, c);
            } else {
                snprintf(dst, sizeof(dst), "Voice");
            }
            snprintf(place, sizeof(place), "%s  CC %u%s",
                     _ui_mdSlotName(c->slot), c->colourCode,
                     c->lateEntry ? "  late" : "");
            struct uiCallCard card = {
                .label = _ui_mdCardLabel(emergency, c->ids, c->group),
                .labelColor = emergency ? mdTx :
                              c->group  ? mdGroup :
                                          mdPrivate,
                .dst = dst,
                .dstColor = emergency ? mdTx : mdCalled,
                .name = name,
                .src = c->ids ? src : NULL,
                .place = place,
            };
            _ui_mdCardState(&card, state, sizeof(state),
                            c->encrypted ? "Encrypted" : NULL, sc->active,
                            now - sc->start);
            _ui_drawCallCard(&card);
            _ui_drawDmrMeter(&ds);
            return;
        }
#endif
        point_t l1 = layout.line1_pos, l2 = layout.line2_pos;
        point_t l3 = layout.line3_pos, l4 = layout.line4_pos;
#if CONFIG_SCREEN_HEIGHT > 127
        l1.y += 3;
        l2.y += 1;
        l3.y -= 1;
        l4.y -= 3;
#endif
        bool emergency = c->ids && (c->options & DMR_OPT_EMERGENCY);
        color_t dstColor = emergency ? mdTx : mdGroup;

        point_t sym = l1;
        sym.y -= (gfx_getFontHeight(FONT_SIZE_12PT)
                  - gfx_getFontHeight(layout.line1_font))
               / 2;
        gfx_drawSymbol(sym, layout.line1_symbol_size, TEXT_ALIGN_LEFT, dstColor,
                       SYMBOL_CALL_RECEIVED);
        _ui_mdCallDst(text, sizeof(text), c);
        _ui_mdBigLine(l1, FONT_SIZE_12PT,
                      gfx_getFontHeight(layout.line1_font) + 2, NULL, dstColor,
                      text, dstColor);

        gfx_drawSymbol(l2, layout.line2_symbol_size, TEXT_ALIGN_LEFT,
                       color_white, SYMBOL_CALL_MADE);
        if (c->ids) {
            _ui_mdSrc(text, sizeof(text), c->src);
            _ui_mdAlias(text, sizeof(text), &ds, c);
            gfx_print(l2, layout.line2_font, TEXT_ALIGN_CENTER, color_white,
                      "%s", text);
        } else
            gfx_print(l2, layout.line2_font, TEXT_ALIGN_CENTER, mdMuted,
                      "unknown");

        snprintf(text, sizeof(text), "%s  CC %u%s", _ui_mdSlotName(c->slot),
                 c->colourCode, c->lateEntry ? "  late" : "");
        gfx_print(l3, layout.line3_font, TEXT_ALIGN_CENTER, mdPlace, "%s",
                  text);

        if (emergency) {
            gfx_print(l4, layout.line4_font, TEXT_ALIGN_CENTER, mdTx,
                      "Emergency");
        } else if (c->encrypted) {
            gfx_drawSymbol(l4, layout.line4_symbol_size, TEXT_ALIGN_LEFT,
                           mdWarn, SYMBOL_LOCK);
            gfx_print(l4, layout.line4_font, TEXT_ALIGN_CENTER, mdWarn,
                      "Encrypted");
        } else if (sc->active) {
            char d[24];
            _ui_mdDuration(d, sizeof(d), now - sc->start);
            gfx_print(l4, layout.line4_font, TEXT_ALIGN_CENTER, mdTalk,
                      "Voice %s", d);
        } else {
            gfx_print(l4, layout.line4_font, TEXT_ALIGN_CENTER, mdMuted,
                      "Ended");
        }
        _ui_drawDmrMeter(&ds);
        return;
    }

    /*
     * No call. Line 1: the last call heard, or the state of the signal, and
     * the colour code. Then the station large: the channel, or the
     * frequency in VFO mode; below it the channel's frequency, or what each
     * timeslot carries.
     */
    point_t big, small;
    point_t l1 = layout.line1_pos;
#if CONFIG_SCREEN_HEIGHT > 127
    l1.y += 2;
#endif
    _ui_mdLines(&big, &small);

    /* The mode first, as the "D" of the large line was */
    struct mdPiece p[4];
    size_t n = 0;
    {
        char filt[24], mode[16];
        _ui_dmrFilterText(filt, sizeof(filt));
        /* The mode is on the status bar */
        static char num[8];
        if (memory && ui_left) {
            /* The number in a chip by the name */
            snprintf(num, sizeof(num), "%u", last_state.channel_number);
            ui_bigNum = num;
            mode[0] = '\0';
        } else if (memory)
            snprintf(mode, sizeof(mode), "Ch %u", last_state.channel_number);
        else
            mode[0] = '\0'; /* The big frequency says it is the VFO */
        if (_ui_heldText(filt, sizeof(filt))) {
            ui_headerHeld = true;
            _ui_frameDropHeld();
        }
        _ui_mdHeader(mode, filt);
    }
    /* The body lower, under the header: less black at the bottom */
    if (ui_headerShown) {
        l1.y += 10;
        big.y += 6;
        small.y += 6;
    } else {
        big.y -= 4;
        small.y -= 4;
    }
    if (ds.nRecent > 0) {
        /* Who was heard last: the caller, by name if a contact */
        char age[16];
        if (ds.recent[0].call.ids)
            _ui_mdId(p[n].text, sizeof(p[n].text), ds.recent[0].call.src);
        else
            _ui_mdCallDst(p[n].text, sizeof(p[n].text), &ds.recent[0].call);
        p[n++].color = mdHeard;
        _ui_mdAge(age, sizeof(age), now - ds.recent[0].last);
        snprintf(p[n].text, sizeof(p[n].text), "%s ago", age);
        p[n++].color = mdMuted;
    } else if (ds.locked) {
        snprintf(p[n].text, sizeof(p[n].text), "%s",
                 (ds.sync == DMR_SYNC_BS) ? "Repeater idle" : "Simplex");
        p[n++].color = mdMuted;
    } else {
        snprintf(p[n].text, sizeof(p[n].text), "No calls yet");
        p[n++].color = mdMuted;
    }
    if (ds.locked && ds.ccKnown) {
        snprintf(p[n].text, sizeof(p[n].text), "CC %u", ds.colourCode);
        p[n++].color = mdPlace;
    }
    n = _ui_mdFitHeard(p, n, true);
    _ui_mdPieces(l1, FONT_SIZE_6PT, p, n);

    uint32_t hz = (ds.tunedHz != 0) ? ds.tunedHz :
                                      last_state.channel.rx_frequency;
    _ui_mdFreq(freq, sizeof(freq), hz);

    /*
     * As the FM screen: in memory mode the channel's name large and its
     * number and frequency below, with a lock when it has a privacy key; in
     * VFO mode the frequency large
     */
    if (memory)
        _ui_mdBigLine(big, FONT_SIZE_16PT, 0, NULL, color_white,
                      last_state.channel.name, color_white);
    else
        _ui_mdBigFreq(big, hz, color_white);

    if (_ui_mdScanText(ui_state, memory, text, sizeof(text))) {
        _ui_mdSmallLine(small, yellow_fab413, text);
    } else if (!ds.locked || ds.sync != DMR_SYNC_BS) {
        _ui_mdIdleSmall(small, memory, freq);
        _ui_mdDetail(small, memory);
    } else {
        /* Each timeslot: amber with a call, grey idle */
        n = 0;
        for (uint8_t t = 1; t <= 2; t++) {
            snprintf(p[n].text, sizeof(p[n].text), "TS%u %s", t,
                     ds.slot[t].active ? "call" : "idle");
            p[n++].color = ds.slot[t].active ? mdTalk : mdMuted;
        }
        _ui_mdPieces(small, layout.line4_font, p, n);
    }
#ifdef CONFIG_CHLIST
    /* A channel with a privacy key: a lock left of the line below (the
     * channel number is in the header, the name says which channel) */
    {
        uint8_t key[5], keyId;
        if (memory && chlist_dmrKey(last_state.channel_index, key, &keyId))
            gfx_drawSymbol(small, layout.line4_symbol_size, TEXT_ALIGN_LEFT,
                           mdWarn, SYMBOL_LOCK);
    }
#endif

    _ui_drawDmrMeter(&ds);
}

#if defined(CONFIG_NXDN_RX) || defined(CONFIG_P25_RX)
/**
 * The name of the memory channel a trunked follower roamed to, when it is
 * not the channel selected; the selected one's name otherwise. Looked up
 * once per frequency.
 */
static const char *_ui_trunkSiteName(uint32_t hz)
{
    static uint32_t cachedHz;
    static char cached[sizeof(last_state.channel.name)];
    channel_t ch;

    if (hz == 0 || hz == last_state.channel.rx_frequency)
        return last_state.channel.name;
    if (hz != cachedHz) {
        cachedHz = hz;
        cached[0] = '\0';
        for (uint16_t i = 0; cps_readChannel(&ch, i) == 0; i++) {
            if (ch.rx_frequency == hz) {
                snprintf(cached, sizeof(cached), "%s", ch.name);
                break;
            }
        }
    }
    return (cached[0] != '\0') ? cached : last_state.channel.name;
}
#endif

#ifdef CONFIG_NXDN_RX
/** Who an NXDN call is to: TG 100, or the unit called */
static void _ui_nxdnCallDst(char *buf, size_t len, const struct nxdnCall *c)
{
    const char *name = NULL;
#ifdef CONFIG_CHLIST
    if (c->ids)
        name = chlist_nxdnName(c->dst);
#endif
    if (!c->ids)
        snprintf(buf, len, "Voice");
    else if (name != NULL)
        snprintf(buf, len, "%s", name);
    else
        snprintf(buf, len, "%s %u", c->group ? "TG" : "To", c->dst);
}

/** An NXDN unit as shown: its name from the list (NXDN_ID), else ID n */
static void _ui_nxdnUnit(char *buf, size_t len, uint16_t id)
{
    const char *name = NULL;
#ifdef CONFIG_CHLIST
    name = chlist_nxdnName(id);
#endif
    if (name != NULL)
        snprintf(buf, len, "%s", name);
    else
        snprintf(buf, len, "ID %u", id);
}

static const char *_ui_nxdnCipher(uint8_t cipher)
{
    switch (cipher) {
        case NXDN_CIPHER_SCRAMBLER:
            return "Scrambled";
        case NXDN_CIPHER_DES:
            return "DES";
        case NXDN_CIPHER_AES:
            return "AES";
        default:
            return "Encrypted";
    }
}

/** The NXDN meter: volume, signal and decoding quality, as DMR's */
static void _ui_drawNxdnMeter(const struct nxdnStatus *ns)
{
    unsigned slevel = rssiToSlevel(last_state.rssi);
    unsigned quality = 0;

    if (ns->locked && ns->symbolError < 40)
        quality = (ns->symbolError <= 12) ? 255 :
                                            (40 - ns->symbolError) * 255 / 28;
    _ui_mdMeter("SIG", slevel, 11, _ui_mdTraffic(slevel, 7, 4), 0, "DEC",
                quality, 255, _ui_mdTraffic(quality, 170, 90));
}

/**
 * NXDN main screen, as DMR's. During a call: the group or unit called
 * large, the talking unit, the RAN (and the traffic channel of a call
 * followed from a control channel), and how long it has been talking.
 * Else: the last call heard ("NXDN CC" on a control channel), the channel
 * or frequency large, and below it the frequency.
 */
#ifdef CONFIG_NXDN_TX
/**
 * While transmitting: who is called, as whom, on what, for how long; the
 * power and the microphone below.
 *
 * @param memory: memory mode (the channel's name), else VFO.
 * @param since: tick the transmission began.
 */
static void _ui_drawNxdnTx(bool memory, long long since)
{
    const channel_t *ch = &last_state.channel;
    char text[40], freq[16], id[24];
    point_t l1 = layout.line1_pos, l2 = layout.line2_pos;
    point_t l3 = layout.line3_pos, l4 = layout.line4_pos;
#if CONFIG_SCREEN_HEIGHT > 127
    l1.y += 3;
    l2.y += 1;
    l3.y -= 1;
    l4.y -= 3;
#endif

#ifdef CONFIG_UI_STATUS_BAR
    {
        /* As a call heard: who is called, as whom, on what, how long */
        uint16_t tg = nxdnTx_talkgroup(last_state.settings.nxdnTxTg);
        char dst[24], place[40], d[24];
        const char *name = NULL;
        snprintf(dst, sizeof(dst), "TG %u", tg);
#ifdef CONFIG_CHLIST
        name = chlist_nxdnName(tg);
#endif
        _ui_nxdnUnit(id, sizeof(id),
                     nxdnTx_unitId(last_state.settings.nxdnTxId));
        _ui_mdFreq(freq, sizeof(freq), ch->tx_frequency);
        snprintf(place, sizeof(place), "%.16s  RAN %u",
                 memory ? ch->name : freq,
                 nxdnTx_ran(last_state.settings.nxdnTxRan));
        _ui_mdDuration(d, sizeof(d), getTick() - since);
        struct uiCallCard card = {
            .label = "TRANSMITTING",
            .labelColor = mdTx,
            .state = d,
            .stateColor = mdTx,
            .dst = dst,
            .dstColor = mdTx,
            .name = name,
            .src = id,
            .place = place,
        };
        _ui_drawCallCard(&card);
        _ui_mdMeter("PWR", ch->power / 100, 50, mdTx, 0, "MIC", _ui_micBar(),
                    255, mdTx);
        (void)text;
        (void)l1;
        (void)l2;
        (void)l3;
        (void)l4;
        return;
    }
#endif

    /* Line 1: the talkgroup called, large, by name if the list has it */
    point_t sym = l1;
    sym.y -= (gfx_getFontHeight(FONT_SIZE_12PT)
              - gfx_getFontHeight(layout.line1_font))
           / 2;
    gfx_drawSymbol(sym, layout.line1_symbol_size, TEXT_ALIGN_LEFT, mdTx,
                   SYMBOL_CALL_MADE);
    uint16_t tg = nxdnTx_talkgroup(last_state.settings.nxdnTxTg);
    const char *name = NULL;
#ifdef CONFIG_CHLIST
    name = chlist_nxdnName(tg);
#endif
    if (name != NULL)
        snprintf(text, sizeof(text), "%s", name);
    else
        snprintf(text, sizeof(text), "TG %u", tg);
    _ui_mdBigLine(l1, FONT_SIZE_12PT, gfx_getFontHeight(layout.line1_font) + 2,
                  NULL, mdTx, text, mdTx);

    /* Line 2: as whom */
    _ui_nxdnUnit(id, sizeof(id), nxdnTx_unitId(last_state.settings.nxdnTxId));
    gfx_print(l2, layout.line2_font, TEXT_ALIGN_CENTER, color_white, "from %s",
              id);

    /* Line 3: the channel, or the frequency, and the RAN; a long name cut */
    _ui_mdFreq(freq, sizeof(freq), ch->tx_frequency);
    char where[sizeof(ch->name) + 1];
    snprintf(where, sizeof(where), "%s", memory ? ch->name : freq);
    for (size_t len = strlen(where);; len--) {
        where[len] = '\0';
        snprintf(text, sizeof(text), "%s  RAN %u", where,
                 nxdnTx_ran(last_state.settings.nxdnTxRan));
        if (len <= 1
            || _ui_mdTextWidth(layout.line3_font, text)
                   <= CONFIG_SCREEN_WIDTH - 2 * layout.horizontal_pad)
            break;
    }
    gfx_print(l3, layout.line3_font, TEXT_ALIGN_CENTER, mdPlace, "%s", text);

    /* Line 4: transmitting, for how long */
    char d[24];
    _ui_mdDuration(d, sizeof(d), getTick() - since);
    gfx_print(l4, layout.line4_font, TEXT_ALIGN_CENTER, mdTx, "Transmitting %s",
              d);

    _ui_mdMeter("PWR", ch->power / 100, 50, mdTx, 0, "MIC", _ui_micBar(), 255,
                mdTx);
}
#endif

void _ui_drawNxdnMain(ui_state_t *ui_state, bool memory)
{
    (void)ui_state;
    struct nxdnStatus ns;
    long long now = getTick();
    char text[40], freq[16];

#ifdef CONFIG_NXDN_TX
    static bool wasTx;
    static long long txSince;
    bool tx = (rtx_getCurrentStatus().opStatus == TX);
    if (tx && !wasTx)
        txSince = now;
    wasTx = tx;
    if (tx) {
        _ui_drawNxdnTx(memory, txSince);
        return;
    }
#endif

    nxdn_getStatus(&ns);

    const struct nxdnStatusCall *sc = nxdn_shownCall(&ns, now);
    if (sc != NULL) {
        const struct nxdnCall *c = &sc->call;
#ifdef CONFIG_UI_STATUS_BAR
        {
            bool emergency = c->ids && c->emergency;
            char dst[24], src[32], place[40], state[24];
            const char *name = NULL;
            _ui_framePill(UI_PILL_CALL);
            if (c->ids) {
                snprintf(dst, sizeof(dst), "%s %u", c->group ? "TG" : "To",
                         c->dst);
#ifdef CONFIG_CHLIST
                name = chlist_nxdnName(c->dst);
#endif
                _ui_nxdnUnit(src, sizeof(src), c->src);
            } else {
                snprintf(dst, sizeof(dst), "Voice");
            }
            if (ns.followHz != 0) {
                _ui_mdFreq(freq, sizeof(freq), ns.followHz);
                snprintf(place, sizeof(place), "RAN %u  %s", c->ran, freq);
            } else if (c->ranKnown) {
                snprintf(place, sizeof(place), "RAN %u%s", c->ran,
                         c->lateEntry ? "  late" : "");
            } else {
                snprintf(place, sizeof(place), "NXDN%s",
                         c->lateEntry ? "  late" : "");
            }
            struct uiCallCard card = {
                .label = _ui_mdCardLabel(emergency, c->ids, c->group),
                .labelColor = emergency ? mdTx :
                              c->group  ? mdGroup :
                                          mdPrivate,
                .dst = dst,
                .dstColor = emergency ? mdTx : mdCalled,
                .name = name,
                .src = c->ids ? src : NULL,
                .place = place,
            };
            bool enc = c->ids && c->cipher != NXDN_CIPHER_NONE;
            _ui_mdCardState(&card, state, sizeof(state),
                            enc ? _ui_nxdnCipher(c->cipher) : NULL, sc->active,
                            now - sc->start);
            _ui_drawCallCard(&card);
            _ui_drawNxdnMeter(&ns);
            return;
        }
#endif
        point_t l1 = layout.line1_pos, l2 = layout.line2_pos;
        point_t l3 = layout.line3_pos, l4 = layout.line4_pos;
#if CONFIG_SCREEN_HEIGHT > 127
        l1.y += 3;
        l2.y += 1;
        l3.y -= 1;
        l4.y -= 3;
#endif
        bool emergency = c->ids && c->emergency;
        color_t dstColor = emergency ? mdTx : mdGroup;

        point_t sym = l1;
        sym.y -= (gfx_getFontHeight(FONT_SIZE_12PT)
                  - gfx_getFontHeight(layout.line1_font))
               / 2;
        gfx_drawSymbol(sym, layout.line1_symbol_size, TEXT_ALIGN_LEFT, dstColor,
                       SYMBOL_CALL_RECEIVED);
        _ui_nxdnCallDst(text, sizeof(text), c);
        _ui_mdBigLine(l1, FONT_SIZE_12PT,
                      gfx_getFontHeight(layout.line1_font) + 2, NULL, dstColor,
                      text, dstColor);

        gfx_drawSymbol(l2, layout.line2_symbol_size, TEXT_ALIGN_LEFT,
                       color_white, SYMBOL_CALL_MADE);
        if (c->ids) {
            _ui_nxdnUnit(text, sizeof(text), c->src);
            gfx_print(l2, layout.line2_font, TEXT_ALIGN_CENTER, color_white,
                      "%s", text);
        } else
            gfx_print(l2, layout.line2_font, TEXT_ALIGN_CENTER, mdMuted,
                      "unknown");

        if (ns.followHz != 0) {
            /* Followed from a control channel: the traffic channel */
            _ui_mdFreq(freq, sizeof(freq), ns.followHz);
            snprintf(text, sizeof(text), "RAN %u  %s", c->ran, freq);
        } else if (c->ranKnown)
            snprintf(text, sizeof(text), "NXDN  RAN %u%s", c->ran,
                     c->lateEntry ? "  late" : "");
        else
            snprintf(text, sizeof(text), "NXDN%s",
                     c->lateEntry ? "  late" : "");
        gfx_print(l3, layout.line3_font, TEXT_ALIGN_CENTER, mdPlace, "%s",
                  text);

        if (emergency) {
            gfx_print(l4, layout.line4_font, TEXT_ALIGN_CENTER, mdTx,
                      "Emergency");
        } else if (c->ids && c->cipher != NXDN_CIPHER_NONE) {
            gfx_drawSymbol(l4, layout.line4_symbol_size, TEXT_ALIGN_LEFT,
                           mdWarn, SYMBOL_LOCK);
            gfx_print(l4, layout.line4_font, TEXT_ALIGN_CENTER, mdWarn, "%s",
                      _ui_nxdnCipher(c->cipher));
        } else if (sc->active) {
            char d[24];
            _ui_mdDuration(d, sizeof(d), now - sc->start);
            gfx_print(l4, layout.line4_font, TEXT_ALIGN_CENTER, mdTalk,
                      "Voice %s", d);
        } else {
            gfx_print(l4, layout.line4_font, TEXT_ALIGN_CENTER, mdMuted,
                      "Ended");
        }
        _ui_drawNxdnMeter(&ns);
        return;
    }

    /* No call: line 1 the mode, the last call heard and the RAN */
    point_t big, small;
    point_t l1 = layout.line1_pos;
#if CONFIG_SCREEN_HEIGHT > 127
    l1.y += 2;
#endif
    _ui_mdLines(&big, &small);

    {
        char filt[32];
        _ui_tgFilterText(filt, sizeof(filt));
        _ui_mdHeaderStd(memory, filt, &l1, &big, &small);
    }
    struct mdPiece p[4];
    size_t n = 0;
    if (ns.control) {
        snprintf(p[n].text, sizeof(p[n].text), "Control");
        p[n++].color = mdMuted;
    }
    if (ns.nRecent > 0) {
        char age[16];
        if (ns.recent[0].call.ids)
            _ui_nxdnUnit(p[n].text, sizeof(p[n].text), ns.recent[0].call.src);
        else
            snprintf(p[n].text, sizeof(p[n].text), "Voice");
        p[n++].color = mdHeard;
        _ui_mdAge(age, sizeof(age), now - ns.recent[0].last);
        snprintf(p[n].text, sizeof(p[n].text), "%s ago", age);
        p[n++].color = mdMuted;
    } else if (ns.locked) {
        snprintf(p[n].text, sizeof(p[n].text), "Carrier");
        p[n++].color = mdMuted;
    } else {
        snprintf(p[n].text, sizeof(p[n].text), "No calls yet");
        p[n++].color = mdMuted;
    }
    if (ns.locked && ns.ranKnown) {
        snprintf(p[n].text, sizeof(p[n].text), "RAN %u", ns.ran);
        p[n++].color = mdPlace;
    }
    n = _ui_mdFitHeard(p, n, true);
    _ui_mdPieces(l1, FONT_SIZE_6PT, p, n);

    uint32_t hz = (ns.tunedHz != 0) ? ns.tunedHz :
                                      last_state.channel.rx_frequency;
    _ui_mdFreq(freq, sizeof(freq), hz);

    /* Roamed to another site of the list: its channel's name */
    if (memory)
        _ui_mdBigLine(big, FONT_SIZE_16PT, 0, NULL, color_white,
                      ns.control ? _ui_trunkSiteName(hz) :
                                   last_state.channel.name,
                      color_white);
    else
        _ui_mdBigFreq(big, hz, color_white);

#ifdef CONFIG_UI_STATUS_BAR
    if (ns.searching)
        _ui_framePill(UI_PILL_SCAN);
#endif
    if (_ui_mdScanText(ui_state, memory, text, sizeof(text))) {
        _ui_mdSmallLine(small, yellow_fab413, text);
    } else if (ns.searching) {
        _ui_mdSmallLine(small, yellow_fab413, "Searching sites");
    } else if (memory && ns.control && hz != last_state.channel.rx_frequency) {
        snprintf(text, sizeof(text), "Roamed  %s", freq);
        _ui_mdSmallLine(small, mdMuted, text);
    } else {
        _ui_mdIdleSmall(small, memory, freq);
        _ui_mdDetail(small, memory);
    }

    _ui_drawNxdnMeter(&ns);
}
#endif /* CONFIG_NXDN_RX */

#ifdef CONFIG_P25_RX
/** Who a P25 call is to: the talkgroup's name from the list (P25_TG),
 *  TG 100, or the unit called */
static void _ui_p25CallDst(char *buf, size_t len, const struct p25Call *c)
{
    const char *name = NULL;
#ifdef CONFIG_CHLIST
    if ((c->ids || c->dstKnown) && c->group)
        chlist_p25Talkgroup(c->dst, &name, NULL, NULL, NULL);
#endif
    if (!c->ids && !c->dstKnown)
        snprintf(buf, len, "Voice");
    else if (name != NULL)
        snprintf(buf, len, "%s", name);
    else
        snprintf(buf, len, "%s %lu", c->group ? "TG" : "To",
                 (unsigned long)c->dst);
}

/** A P25 encryption algorithm as shown */
static const char *_ui_p25Alg(uint8_t alg)
{
    switch (alg) {
        case 0x81:
            return "DES";
        case 0x83:
            return "3DES";
        case 0x84:
            return "AES";
        case 0xAA:
            return "ADP";
        default:
            return "Encrypted";
    }
}

/* The Phase 2 call closed with red: its talkgroup and channel, kept while
 * it is granted again and again, forgotten once it is not shown */
static uint32_t p25ClosedDst, p25ClosedHz;

static bool _ui_p25TdmaClosed(const struct p25TdmaCall *t)
{
    return (t->grant.dst == p25ClosedDst) && (t->hz == p25ClosedHz);
}

/**
 * Red on the main screen with no call: close the Phase 2 call shown (granted,
 * not followed).
 *
 * @return true if one was closed.
 */
bool _ui_p25ClosePopup(void)
{
    struct p25Status ps;
    p25_getStatus(&ps);
    const struct p25TdmaCall *tdma = p25_shownTdma(&ps, getTick());
    if (tdma == NULL || _ui_p25TdmaClosed(tdma))
        return false;
    p25ClosedDst = tdma->grant.dst;
    p25ClosedHz = tdma->hz;
    return true;
}

/** The P25 meter: signal and decoding quality, as DMR's */
static void _ui_drawP25Meter(const struct p25Status *ps)
{
    unsigned slevel = rssiToSlevel(last_state.rssi);
    unsigned quality = 0;

    if (ps->locked && ps->symbolError < 40)
        quality = (ps->symbolError <= 12) ? 255 :
                                            (40 - ps->symbolError) * 255 / 28;
    _ui_mdMeter("SIG", slevel, 11, _ui_mdTraffic(slevel, 7, 4), 0, "DEC",
                quality, 255, _ui_mdTraffic(quality, 170, 90));
}

/**
 * P25 main screen, as NXDN's. During a call: the group or unit called
 * large, the talking unit, the NAC (and the voice channel of a call
 * followed from a control channel), and how long it has been talking.
 * Else: the last call heard ("P25 CC" on a control channel), the channel
 * or frequency large, and below it the frequency, or the Phase 2 call
 * granted last (not followed: its frequency and slot).
 */
#if defined(CONFIG_P25_TX) && defined(CONFIG_UI_STATUS_BAR)
/**
 * While transmitting (C62_P25_TX): who is called, as whom, on what, for how
 * long; the power and the microphone below.
 *
 * @param memory: memory mode (the channel's name), else VFO.
 * @param since: tick the transmission began.
 */
static void _ui_drawP25Tx(bool memory, long long since)
{
    const channel_t *ch = &last_state.channel;
    char dst[24], id[24], freq[16], place[40], d[24];
    const char *name = NULL;

    uint16_t tg = p25Tx_talkgroup(last_state.settings.p25TxTg);
    uint32_t src = p25Tx_radioId(last_state.settings.p25TxId);
#ifdef CONFIG_CHLIST
    /* A list channel's own, as OpMode_P25 sends them */
    if (memory) {
        uint16_t chTg;
        uint32_t chId;
        if (chlist_p25ChannelTx(ch->name, ch->rx_frequency, &chTg, &chId)) {
            tg = chTg;
            src = chId;
        }
    }
#endif
    snprintf(dst, sizeof(dst), "TG %u", (unsigned)tg);
#ifdef CONFIG_CHLIST
    chlist_p25Talkgroup(tg, &name, NULL, NULL, NULL);
#endif
    snprintf(id, sizeof(id), "ID %lu", (unsigned long)src);
    _ui_mdFreq(freq, sizeof(freq), ch->tx_frequency);
    snprintf(place, sizeof(place), "%.16s", memory ? ch->name : freq);
    _ui_mdDuration(d, sizeof(d), getTick() - since);
    struct uiCallCard card = {
        .label = "TRANSMITTING",
        .labelColor = mdTx,
        .state = d,
        .stateColor = mdTx,
        .dst = dst,
        .dstColor = mdTx,
        .name = name,
        .src = id,
        .place = place,
    };
    _ui_drawCallCard(&card);
    _ui_mdMeter("PWR", ch->power / 100, 50, mdTx, 0, "MIC", _ui_micBar(), 255,
                mdTx);
}
#endif

void _ui_drawP25Main(ui_state_t *ui_state, bool memory)
{
    struct p25Status ps;
    long long now = getTick();
    char text[40], freq[16];

#if defined(CONFIG_P25_TX) && defined(CONFIG_UI_STATUS_BAR)
    static bool wasTx;
    static long long txSince;
    bool tx = (rtx_getCurrentStatus().opStatus == TX);
    if (tx && !wasTx)
        txSince = now;
    wasTx = tx;
    if (tx) {
        (void)ui_state;
        _ui_drawP25Tx(memory, txSince);
        return;
    }
#endif

    p25_getStatus(&ps);

    const struct p25StatusCall *sc = p25_shownCall(&ps, now);
    if (sc != NULL) {
        const struct p25Call *c = &sc->call;
#ifdef CONFIG_UI_STATUS_BAR
        {
            bool known = c->ids || c->dstKnown;
            char dst[24], src[24], place[40], state[24];
            const char *name = NULL;
            _ui_framePill(UI_PILL_CALL);
            if (known) {
                snprintf(dst, sizeof(dst), "%s %lu", c->group ? "TG" : "To",
                         (unsigned long)c->dst);
#ifdef CONFIG_CHLIST
                if (c->group)
                    chlist_p25Talkgroup(c->dst, &name, NULL, NULL, NULL);
#endif
            } else {
                snprintf(dst, sizeof(dst), "Voice");
            }
            bool srcKnown = c->ids && c->src != 0;
            snprintf(src, sizeof(src), "ID %lu", (unsigned long)c->src);
            if (ps.followHz != 0 && ps.followTdma) {
                _ui_mdFreq(freq, sizeof(freq), ps.followHz);
                snprintf(place, sizeof(place), "Ph2 TS%u  %s",
                         ps.followSlot + 1u, freq);
            } else if (ps.followHz != 0) {
                _ui_mdFreq(freq, sizeof(freq), ps.followHz);
                snprintf(place, sizeof(place), "NAC %03X  %s", c->nac, freq);
            } else {
                snprintf(place, sizeof(place), "NAC %03X%s", c->nac,
                         c->lateEntry ? "  late" : "");
            }
            struct uiCallCard card = {
                .label = _ui_mdCardLabel(c->emergency, known, c->group),
                .labelColor = c->emergency ? mdTx :
                              c->group     ? mdGroup :
                                             mdPrivate,
                .dst = dst,
                .dstColor = c->emergency ? mdTx : mdCalled,
                .name = name,
                .src = srcKnown ? src : NULL,
                .place = place,
            };
            bool enc = c->encKnown && c->encrypted;
            _ui_mdCardState(&card, state, sizeof(state),
                            enc ? _ui_p25Alg(c->algId) : NULL, sc->active,
                            now - sc->start);
            _ui_drawCallCard(&card);
            _ui_drawP25Meter(&ps);
            return;
        }
#endif
        point_t l1 = layout.line1_pos, l2 = layout.line2_pos;
        point_t l3 = layout.line3_pos, l4 = layout.line4_pos;
#if CONFIG_SCREEN_HEIGHT > 127
        l1.y += 3;
        l2.y += 1;
        l3.y -= 1;
        l4.y -= 3;
#endif
        bool emergency = c->emergency;
        color_t dstColor = emergency ? mdTx : mdGroup;

        point_t sym = l1;
        sym.y -= (gfx_getFontHeight(FONT_SIZE_12PT)
                  - gfx_getFontHeight(layout.line1_font))
               / 2;
        gfx_drawSymbol(sym, layout.line1_symbol_size, TEXT_ALIGN_LEFT, dstColor,
                       SYMBOL_CALL_RECEIVED);
        _ui_p25CallDst(text, sizeof(text), c);
        _ui_mdBigLine(l1, FONT_SIZE_12PT,
                      gfx_getFontHeight(layout.line1_font) + 2, NULL, dstColor,
                      text, dstColor);

        gfx_drawSymbol(l2, layout.line2_symbol_size, TEXT_ALIGN_LEFT,
                       color_white, SYMBOL_CALL_MADE);
        if (c->ids && c->src != 0)
            gfx_print(l2, layout.line2_font, TEXT_ALIGN_CENTER, color_white,
                      "ID %lu", (unsigned long)c->src);
        else
            gfx_print(l2, layout.line2_font, TEXT_ALIGN_CENTER, mdMuted,
                      "unknown");

        if (ps.followHz != 0 && ps.followTdma) {
            /* Followed to a Phase 2 channel: its slot */
            _ui_mdFreq(freq, sizeof(freq), ps.followHz);
            snprintf(text, sizeof(text), "Ph2 TS%u  %s", ps.followSlot + 1u,
                     freq);
        } else if (ps.followHz != 0) {
            /* Followed from a control channel: the voice channel */
            _ui_mdFreq(freq, sizeof(freq), ps.followHz);
            snprintf(text, sizeof(text), "NAC %03X  %s", c->nac, freq);
        } else
            snprintf(text, sizeof(text), "P25  NAC %03X%s", c->nac,
                     c->lateEntry ? "  late" : "");
        gfx_print(l3, layout.line3_font, TEXT_ALIGN_CENTER, mdPlace, "%s",
                  text);

        if (emergency) {
            gfx_print(l4, layout.line4_font, TEXT_ALIGN_CENTER, mdTx,
                      "Emergency");
        } else if (c->encKnown && c->encrypted) {
            gfx_drawSymbol(l4, layout.line4_symbol_size, TEXT_ALIGN_LEFT,
                           mdWarn, SYMBOL_LOCK);
            gfx_print(l4, layout.line4_font, TEXT_ALIGN_CENTER, mdWarn, "%s",
                      _ui_p25Alg(c->algId));
        } else if (sc->active) {
            char d[24];
            _ui_mdDuration(d, sizeof(d), now - sc->start);
            gfx_print(l4, layout.line4_font, TEXT_ALIGN_CENTER, mdTalk,
                      "Voice %s", d);
        } else {
            gfx_print(l4, layout.line4_font, TEXT_ALIGN_CENTER, mdMuted,
                      "Ended");
        }
        _ui_drawP25Meter(&ps);
        return;
    }

    /*
     * No call. Line 1: the last call heard and how long ago, else what the
     * radio hears (no signal, a signal that is not P25, a control channel
     * with no calls yet)
     */
    point_t big, small;
    point_t l1 = layout.line1_pos;
#if CONFIG_SCREEN_HEIGHT > 127
    l1.y += 2;
#endif
    _ui_mdLines(&big, &small);

    {
        char filt[32];
        _ui_tgFilterText(filt, sizeof(filt));
        _ui_mdHeaderStd(memory, filt, &l1, &big, &small);
    }
    struct mdPiece p[5];
    size_t n = 0;
    if (ps.nRecent > 0) {
        char age[16];
        _ui_p25CallDst(p[n].text, sizeof(p[n].text), &ps.recent[0].call);
        p[n++].color = mdHeard;
        _ui_mdAge(age, sizeof(age), now - ps.recent[0].last);
        snprintf(p[n].text, sizeof(p[n].text), "%s ago", age);
        p[n++].color = mdMuted;
    } else if (ps.locked) {
        snprintf(p[n].text, sizeof(p[n].text),
                 ps.control ? "Control channel" : "Carrier");
        p[n++].color = mdPlace;
        snprintf(p[n].text, sizeof(p[n].text), "no calls yet");
        p[n++].color = mdMuted;
    } else {
        snprintf(p[n].text, sizeof(p[n].text), "No calls yet");
        p[n++].color = mdMuted;
    }
    n = _ui_mdFitHeard(p, n, true);
    _ui_mdPieces(l1, FONT_SIZE_6PT, p, n);

    uint32_t hz = (ps.tunedHz != 0) ? ps.tunedHz :
                                      last_state.channel.rx_frequency;
    _ui_mdFreq(freq, sizeof(freq), hz);

    /* Roamed to another site of the list: its channel's name */
    if (memory)
        _ui_mdBigLine(big, FONT_SIZE_16PT, 0, NULL, color_white,
                      ps.control ? _ui_trunkSiteName(hz) :
                                   last_state.channel.name,
                      color_white);
    else
        _ui_mdBigFreq(big, hz, color_white);

    /*
     * Below it: a Phase 2 call not followed, the channel (memory mode), the
     * site of a control channel, or the NAC of a carrier
     */
    const struct p25TdmaCall *tdma = p25_shownTdma(&ps, now);
    if (tdma == NULL) {
        p25ClosedDst = 0;
        p25ClosedHz = 0;
    } else if (_ui_p25TdmaClosed(tdma)) {
        tdma = NULL;
    }
#ifdef CONFIG_UI_STATUS_BAR
    if (ps.searching)
        _ui_framePill(UI_PILL_SCAN);
#endif
    if (_ui_mdScanText(ui_state, memory, text, sizeof(text))) {
        _ui_mdSmallLine(small, yellow_fab413, text);
    } else if (ps.searching) {
        _ui_mdSmallLine(small, yellow_fab413, "Searching sites");
    } else if (tdma != NULL) {
        struct p25Call c = { 0 };
        c.ids = true;
        c.group = tdma->grant.group;
        c.dst = tdma->grant.dst;
        char dst[24];
        _ui_p25CallDst(dst, sizeof(dst), &c);
        snprintf(text, sizeof(text), "Ph2 %s  TS%u", dst, tdma->slot + 1u);
        _ui_mdFit(text, layout.line4_font,
                  CONFIG_SCREEN_WIDTH - 2 * layout.horizontal_pad);
        _ui_mdSmallLine(small, mdWarn, text);
    } else if (memory && ps.control && hz != last_state.channel.rx_frequency) {
        snprintf(text, sizeof(text), "Roamed  %s", freq);
        _ui_mdSmallLine(small, mdMuted, text);
    } else if (ps.control && ps.siteKnown) {
        snprintf(text, sizeof(text), "Trunked  site %u%s", ps.site,
                 ps.tdmaSite ? "  Ph2" : "");
        _ui_mdSmallLine(small, mdMuted, text);
    } else if (ps.locked && ps.nacKnown && !memory) {
        snprintf(text, sizeof(text), "NAC %03X", ps.nac);
        _ui_mdSmallLine(small, mdMuted, text);
    } else {
        _ui_mdIdleSmall(small, memory, freq);
        _ui_mdDetail(small, memory);
    }

    _ui_drawP25Meter(&ps);
}
#endif /* CONFIG_P25_RX */

/**
 * Recent DMR calls, newest first: who was called, the talking radio, the
 * timeslot and how long ago. Up and Down scroll.
 */
void _ui_drawDmrRecent(ui_state_t *ui_state)
{
    struct dmrStatus ds;
    long long now = getTick();

    dmr_getStatus(&ds);
    gfx_clearScreen();
#ifdef CONFIG_UI_STATUS_BAR
    /* The status bar names the list, the footer what red does */
    _ui_frameMode("DMR calls");
    _ui_frameKeys(NULL, "Back");
    const uint16_t bottom = UI_FOOTER_Y;
#else
    gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER, color_white,
              "DMR calls");
    const uint16_t bottom = CONFIG_SCREEN_HEIGHT;
#endif

    if (ds.nRecent == 0) {
        gfx_print(layout.line3_pos, layout.line3_font, TEXT_ALIGN_CENTER,
                  mdMuted, "None yet");
#ifdef CONFIG_UI_STATUS_BAR
        _ui_frameDraw(ui_state);
#endif
        return;
    }

    /* Two lines a call */
    uint16_t h = gfx_getFontHeight(FONT_SIZE_8PT);
    uint16_t hs = gfx_getFontHeight(FONT_SIZE_6PT);
    uint16_t row = h + hs + 6;
    uint16_t first = (ui_state->menu_selected < ds.nRecent) ?
                         ui_state->menu_selected :
                         ds.nRecent - 1;
    point_t pos = { layout.horizontal_pad, (uint16_t)(layout.top_h + h + 4) };

    for (uint8_t i = first; i < ds.nRecent; i++) {
        /* The row's second line must end above the bottom */
        if (pos.y + 2 * hs + 5 > bottom)
            break;
        const struct dmrStatusCall *r = &ds.recent[i];
        char dst[24], age[16], line[40];

        _ui_mdCallDst(dst, sizeof(dst), &r->call);
        _ui_mdAge(age, sizeof(age), now - r->last);
        gfx_print(pos, FONT_SIZE_8PT, TEXT_ALIGN_LEFT,
                  r->call.encrypted ? mdWarn : mdCalled, "%s", dst);
        gfx_print(pos, FONT_SIZE_6PT, TEXT_ALIGN_RIGHT, mdMuted, "%s", age);

        point_t sub = { pos.x, (uint16_t)(pos.y + hs + 3) };
        if (r->call.ids) {
            char src[24];
            _ui_mdId(src, sizeof(src), r->call.src);
            snprintf(line, sizeof(line), "from %s  %s", src,
                     _ui_mdSlotName(r->call.slot));
        } else
            snprintf(line, sizeof(line), "%s", _ui_mdSlotName(r->call.slot));
        gfx_print(sub, FONT_SIZE_6PT, TEXT_ALIGN_LEFT, mdMuted, "%s", line);
        pos.y += row;
    }
#ifdef CONFIG_UI_STATUS_BAR
    _ui_frameDraw(ui_state);
#endif
}

#endif /* CONFIG_DMR_RX */

#endif /* CONFIG_UI_FM_SCREEN || CONFIG_DMR_RX */

#ifdef UI_CALL_HISTORY
/** @return the number of calls saved of a mode (Menu > Saved calls) */
int _ui_historyCount(uint8_t mode)
{
    struct callStoreInfo ci;
    int n = 0;
    for (uint16_t i = 0; callStore_info(i, &ci); i++)
        if (callStore_mode(&ci) == mode)
            n++;
    return n;
}
#endif /* UI_CALL_HISTORY */

#if defined(CONFIG_DSTAR) || defined(CONFIG_YSF)
/**
 * D-STAR and YSF main screen. During a call: who it is for (CQCQCQ, ALL)
 * large, who talks, the repeater (D-STAR) or DG-ID (YSF), and how long it
 * has talked; the D-STAR message below. Else: the mode, the last caller,
 * the channel or frequency large, and below it the frequency.
 */
#if defined(CONFIG_DV_TX) && defined(CONFIG_UI_STATUS_BAR)
/** S and Y transmitting: to whom (CQCQCQ, ALL), from the M17 callsign */
static void _ui_drawDvTx(bool memory, bool dstar, long long since)
{
    const channel_t *ch = &last_state.channel;
    char src[16], freq[16], place[40], d[24];

    snprintf(src, sizeof(src), "%.10s",
             last_state.settings.callsign[0] ? last_state.settings.callsign :
                                               "N0CALL");
    _ui_mdFreq(freq, sizeof(freq), ch->tx_frequency);
    snprintf(place, sizeof(place), "%s  %.16s", dstar ? "D-STAR" : "YSF",
             memory ? ch->name : freq);
    _ui_mdDuration(d, sizeof(d), getTick() - since);
    struct uiCallCard card = {
        .label = "TRANSMITTING",
        .labelColor = mdTx,
        .state = d,
        .stateColor = mdTx,
        .dst = dstar ? "CQCQCQ" : "ALL",
        .dstColor = mdTx,
        .name = NULL,
        .src = src,
        .place = place,
    };
    _ui_drawCallCard(&card);
    _ui_mdMeter("PWR", ch->power / 100, 50, mdTx, 0, "MIC", _ui_micBar(), 255,
                mdTx);
}
#endif

void _ui_drawDvMain(ui_state_t *ui_state, bool memory)
{
    struct dvStatus dv;
    long long now = getTick();
    char text[40], freq[16];
    bool dstar = (last_state.channel.mode == OPMODE_DSTAR);
    const char *name = dstar ? "D-STAR" : "YSF";

#if defined(CONFIG_DV_TX) && defined(CONFIG_UI_STATUS_BAR)
    static bool wasTx;
    static long long txSince;
    bool tx = (rtx_getCurrentStatus().opStatus == TX);
    if (tx && !wasTx)
        txSince = now;
    wasTx = tx;
    if (tx) {
        (void)ui_state;
        _ui_drawDvTx(memory, dstar, txSince);
        return;
    }
#endif

    dv_getStatus(&dv);
    unsigned slevel = rssiToSlevel(last_state.rssi);

    const struct dvCall *c = dv_shownCall(&dv, now);
    if (c != NULL) {
        char place[40], state[24];
        if (dstar && c->rpt1[0] != '\0')
            snprintf(place, sizeof(place), "via %s%s", c->rpt1,
                     c->late ? "  late" : "");
        else if (!dstar)
            snprintf(place, sizeof(place), "YSF  DG-ID %u%s", c->dgid,
                     c->late ? "  late" : "");
        else
            snprintf(place, sizeof(place), "D-STAR%s",
                     c->late ? "  late" : "");
#ifdef CONFIG_UI_STATUS_BAR
        _ui_framePill(UI_PILL_CALL);
        struct uiCallCard card = {
            .label = (c->text[0] != '\0') ? c->text : "VOICE",
            .labelColor = mdGroup,
            .dst = (c->dst[0] != '\0') ? c->dst : "Voice",
            .dstColor = mdCalled,
            .name = NULL,
            .src = (c->src[0] != '\0') ? c->src : NULL,
            .place = place,
        };
        _ui_mdCardState(&card, state, sizeof(state), NULL, c->active,
                        now - c->start);
        _ui_drawCallCard(&card);
#else
        point_t l1 = layout.line1_pos, l2 = layout.line2_pos;
        point_t l3 = layout.line3_pos, l4 = layout.line4_pos;
        _ui_mdBigLine(l1, FONT_SIZE_12PT,
                      gfx_getFontHeight(layout.line1_font) + 2, NULL, mdGroup,
                      (c->dst[0] != '\0') ? c->dst : "Voice", mdGroup);
        gfx_print(l2, layout.line2_font, TEXT_ALIGN_CENTER, color_white, "%s",
                  (c->src[0] != '\0') ? c->src : "unknown");
        gfx_print(l3, layout.line3_font, TEXT_ALIGN_CENTER, mdPlace, "%s",
                  place);
        if (c->active) {
            char d[24];
            _ui_mdDuration(d, sizeof(d), now - c->start);
            gfx_print(l4, layout.line4_font, TEXT_ALIGN_CENTER, mdTalk,
                      "Voice %s", d);
        } else {
            gfx_print(l4, layout.line4_font, TEXT_ALIGN_CENTER, mdMuted,
                      "Ended");
        }
        (void)state;
#endif
        _ui_mdMeter("SIG", slevel, 11, mdVoice, 0, "DEC", dv.locked ? 255 : 0,
                    255, dv.locked ? mdVoice : mdMuted);
        return;
    }

    /* No call: line 1 the mode and the last caller */
    point_t big, small;
    point_t l1 = layout.line1_pos;
#if CONFIG_SCREEN_HEIGHT > 127
    l1.y += 2;
#endif
    _ui_mdLines(&big, &small);

    (void)name;
    _ui_mdHeaderStd(memory, NULL, &l1, &big, &small);
    struct mdPiece p[3];
    size_t n = 0;
    if (dv.call.src[0] != '\0' && dv.call.last != 0) {
        char age[16];
        snprintf(p[n].text, sizeof(p[n].text), "%s", dv.call.src);
        p[n++].color = mdHeard;
        _ui_mdAge(age, sizeof(age), now - dv.call.last);
        snprintf(p[n].text, sizeof(p[n].text), "%s ago", age);
        p[n++].color = mdMuted;
    } else if (dv.locked) {
        snprintf(p[n].text, sizeof(p[n].text), "Carrier");
        p[n++].color = mdMuted;
    }
    n = _ui_mdFitHeard(p, n, true);
    _ui_mdPieces(l1, FONT_SIZE_6PT, p, n);

    uint32_t hz = last_state.channel.rx_frequency;
    _ui_mdFreq(freq, sizeof(freq), hz);
    if (memory)
        _ui_mdBigLine(big, FONT_SIZE_16PT, 0, NULL, color_white,
                      last_state.channel.name, color_white);
    else
        _ui_mdBigFreq(big, hz, color_white);

    if (_ui_mdScanText(ui_state, memory, text, sizeof(text))) {
        _ui_mdSmallLine(small, yellow_fab413, text);
    } else {
        _ui_mdIdleSmall(small, memory, freq);
        _ui_mdDetail(small, memory);
    }

    _ui_mdMeter("SIG", slevel, 11, _ui_mdTraffic(slevel, 7, 4), 0, "DEC",
                dv.locked ? 255 : 0, 255, dv.locked ? mdVoice : mdMuted);
}
#endif
