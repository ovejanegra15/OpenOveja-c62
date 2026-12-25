/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <math.h>
#include <string.h>
#include "protocols/conv.h"
#include "protocols/DSTAR/DstarRx.h"

/*
 * Written from the D-STAR specification (JARL), checked against the
 * MMDVM firmware and MMDVMHost (G4KLX, GPL-2.0-or-later): the header's
 * scrambler sequence, interleaving and CRC, and the slow data's layout.
 */

#define SPB 5 /* Samples a bit, at 24 kHz */

/* Sync matches: bits allowed wrong */
#define FRAME_SYNC_ERRS 3 /* Of 40 */
#define DSTAR_FRAME_SYNC_LONG (0x5555ull << 24 | DSTAR_FRAME_SYNC)
#define DATA_SYNC_ERRS 2
#define END_SYNC_ERRS 1
/* Data syncs missed in a row before the transmission is taken as lost */
#define MISSED_SYNCS 3

/* Bit timing: how far a zero crossing pulls the timing toward it */
#define TIMING_GAIN_SEARCH 0.25f
#define TIMING_GAIN_LOCKED 0.06f
/* The discriminator's DC: followed this fast */
#define DC_ALPHA (1.0f / 4096.0f)

static const struct convCode headerCode = { 3, 0x7, 0x5 };

/* The header's scrambler: the PN sequence x^7 + x^4 + 1, byte by byte */
static const uint8_t scrambleTable[83] = {
    0x70, 0x4F, 0x93, 0x40, 0x64, 0x74, 0x6D, 0x30, 0x2B, 0xE7, 0x2D, 0x54,
    0x5F, 0x8A, 0x1D, 0x7F, 0xB8, 0xA7, 0x49, 0x20, 0x32, 0xBA, 0x36, 0x98,
    0x95, 0xF3, 0x16, 0xAA, 0x2F, 0xC5, 0x8E, 0x3F, 0xDC, 0xD3, 0x24, 0x10,
    0x19, 0x5D, 0x1B, 0xCC, 0xCA, 0x79, 0x0B, 0xD5, 0x97, 0x62, 0xC7, 0x1F,
    0xEE, 0x69, 0x12, 0x88, 0x8C, 0xAE, 0x0D, 0x66, 0xE5, 0xBC, 0x85, 0xEA,
    0x4B, 0xB1, 0xE3, 0x0F, 0xF7, 0x34, 0x09, 0x44, 0x46, 0xD7, 0x06, 0xB3,
    0x72, 0xDE, 0x42, 0xF5, 0xA5, 0xD8, 0xF1, 0x87, 0x7B, 0x9A, 0x04,
};

const uint8_t dstar_scrambler[3] = { 0x70, 0x4F, 0x93 };

uint16_t dstar_crc(const uint8_t *data, unsigned n)
{
    uint16_t crc = 0xffff;

    for (unsigned i = 0; i < n; i++) {
        crc ^= data[i];
        for (unsigned b = 0; b < 8; b++)
            crc = (crc & 1) ? (uint16_t)((crc >> 1) ^ 0x8408) : (crc >> 1);
    }
    return (uint16_t)~crc;
}

/*
 * Interleaving: the code's 660 bits are written by rows of 8 bits (bit
 * 8 * row + col) and sent by column groups: row 0, 3, 6... at column 0,
 * then at column 1..., then rows 1, 4, 7..., then rows 2, 5, 8...
 */
static void interleaveOrder(uint16_t order[DSTAR_HEADER_BITS])
{
    unsigned i = 0;

    for (unsigned g = 0; g < 3; g++)
        for (unsigned col = 0; col < 8; col++)
            for (unsigned row = g; row * 8 + col < DSTAR_HEADER_BITS; row += 3)
                order[i++] = (uint16_t)(row * 8 + col);
}

static uint8_t scrambleBit(unsigned i)
{
    return (scrambleTable[i / 8] >> (i % 8)) & 1;
}

/* Scratch, for one header at a time */
static uint16_t order[DSTAR_HEADER_BITS];
static uint8_t coded[DSTAR_HEADER_BITS];
static uint8_t plain[DSTAR_HEADER_BITS / 2];

bool dstar_decodeHeader(const uint8_t bits[DSTAR_HEADER_BITS],
                        uint8_t out[DSTAR_HEADER_BYTES])
{
    interleaveOrder(order);
    for (unsigned i = 0; i < DSTAR_HEADER_BITS; i++)
        coded[order[i]] = (bits[i] ^ scrambleBit(i)) & 1;
    if (conv_decode(&headerCode, coded, DSTAR_HEADER_BITS / 2, plain) < 0)
        return false;

    memset(out, 0, DSTAR_HEADER_BYTES);
    for (unsigned j = 0; j < 8 * DSTAR_HEADER_BYTES; j++)
        out[j / 8] |= (uint8_t)(plain[j] << (j % 8));

    uint16_t crc = dstar_crc(out, DSTAR_HEADER_BYTES - 2);
    return out[39] == (crc & 0xff) && out[40] == (crc >> 8);
}

void dstar_encodeHeader(uint8_t hdr[DSTAR_HEADER_BYTES],
                        uint8_t bits[DSTAR_HEADER_BITS])
{
    uint16_t crc = dstar_crc(hdr, DSTAR_HEADER_BYTES - 2);
    hdr[39] = crc & 0xff;
    hdr[40] = crc >> 8;

    for (unsigned j = 0; j < DSTAR_HEADER_BITS / 2; j++)
        plain[j] = (j < 8 * DSTAR_HEADER_BYTES) ? (hdr[j / 8] >> (j % 8)) & 1 :
                                                  0;
    conv_encode(&headerCode, plain, DSTAR_HEADER_BITS / 2, coded);
    interleaveOrder(order);
    for (unsigned i = 0; i < DSTAR_HEADER_BITS; i++)
        bits[i] = coded[order[i]] ^ scrambleBit(i);
}

static void callsign(char *out, const uint8_t *in, unsigned n)
{
    unsigned k = n;

    for (unsigned i = 0; i < n; i++) {
        uint8_t c = in[i] & 0x7f;
        out[i] = (c >= 0x20 && c < 0x7f) ? (char)c : ' ';
    }
    while (k > 0 && out[k - 1] == ' ')
        k--;
    out[k] = '\0';
}

void dstar_headerFields(const uint8_t in[DSTAR_HEADER_BYTES],
                        struct dstarHeader *h)
{
    memcpy(h->flags, in, 3);
    callsign(h->rpt2, &in[3], 8);
    callsign(h->rpt1, &in[11], 8);
    callsign(h->ur, &in[19], 8);
    callsign(h->my, &in[27], 8);
    callsign(h->sfx, &in[35], 4);
}

static void emit(struct dstarRx *r, struct dstarEvent *ev)
{
    if (r->onEvent != NULL)
        r->onEvent(r->user, ev);
}

static void setLock(struct dstarRx *r, bool locked)
{
    struct dstarEvent ev;

    if (r->locked == locked)
        return;
    r->locked = locked;
    memset(&ev, 0, sizeof(ev));
    ev.type = DSTAR_EV_LOCK;
    ev.u.locked = locked;
    emit(r, &ev);
}

/** A new transmission: what the last one left is forgotten */
static void newTransmission(struct dstarRx *r)
{
    r->secondHalf = false;
    r->textHave = 0;
    r->sdHeaderLen = 0;
    r->headerKnown = false;
    memset(r->text, 0, sizeof(r->text));
}

static void endTransmission(struct dstarRx *r)
{
    struct dstarEvent ev;

    if (!r->locked)
        return;
    /* A lock never confirmed: noise taken for a data sync, nothing told */
    if (r->probing) {
        r->probing = false;
        r->locked = false;
        r->inHeader = false;
        return;
    }
    memset(&ev, 0, sizeof(ev));
    ev.type = DSTAR_EV_END;
    emit(r, &ev);
    r->inHeader = false;
    setLock(r, false);
}

static void headerEvent(struct dstarRx *r, const uint8_t hdr[41], bool late)
{
    struct dstarEvent ev;

    memset(&ev, 0, sizeof(ev));
    ev.type = DSTAR_EV_HEADER;
    dstar_headerFields(hdr, &ev.u.header.h);
    ev.u.header.late = late;
    r->headerKnown = true;
    emit(r, &ev);
}

/** A 6 byte slow data block, descrambled */
static void slowBlock(struct dstarRx *r)
{
    const uint8_t *b = r->block;
    uint8_t type = b[0] & 0xf0;

    /* The header's blocks come in a run: any other block ends it, so a
     * receiver that joined in the middle of one starts on the next */
    if (type != 0x50)
        r->sdHeaderLen = 0;

    if (type == 0x40 && (b[0] & 0x0f) < 4) {
        unsigned part = b[0] & 0x0f;
        for (unsigned i = 0; i < 5; i++) {
            uint8_t c = b[1 + i] & 0x7f;
            r->text[5 * part + i] = (c >= 0x20 && c < 0x7f) ? (char)c : ' ';
        }
        r->textHave |= (uint8_t)(1u << part);
        if (r->textHave == 0x0f) {
            char t[DSTAR_TEXT_LEN + 1];
            unsigned n = DSTAR_TEXT_LEN;
            memcpy(t, r->text, DSTAR_TEXT_LEN);
            while (n > 0 && t[n - 1] == ' ')
                n--;
            t[n] = '\0';
            r->textHave = 0x10; /* Given once */
            if (n > 0) {
                struct dstarEvent ev;
                memset(&ev, 0, sizeof(ev));
                ev.type = DSTAR_EV_TEXT;
                ev.u.text = t;
                emit(r, &ev);
            }
        }
    } else if (type == 0x50 && !r->headerKnown) {
        /* The header again, 5 bytes a block */
        if (r->sdHeaderLen + 5 <= sizeof(r->sdHeader)) {
            memcpy(&r->sdHeader[r->sdHeaderLen], &b[1], 5);
            r->sdHeaderLen += 5;
        }
        if (r->sdHeaderLen >= DSTAR_HEADER_BYTES) {
            uint16_t crc = dstar_crc(r->sdHeader, DSTAR_HEADER_BYTES - 2);
            if (r->sdHeader[39] == (crc & 0xff)
                && r->sdHeader[40] == (crc >> 8))
                headerEvent(r, r->sdHeader, true);
            r->sdHeaderLen = 0;
        }
    }
}

/** A frame of 96 bits complete: its voice and its slow data */
static void frameDone(struct dstarRx *r, bool sync)
{
    struct dstarEvent ev;

    r->frames++;
    /* Not yet sure it is D-STAR at all: not played */
    if (!r->probing) {
        memset(&ev, 0, sizeof(ev));
        ev.type = DSTAR_EV_VOICE;
        ev.u.voice = r->frame;
        emit(r, &ev);
    }

    if (sync) {
        /* The superframe starts again: blocks pair from the next frame */
        r->secondHalf = false;
        return;
    }
    uint8_t *dst = r->secondHalf ? &r->block[3] : r->block;
    for (unsigned k = 0; k < 3; k++) {
        uint8_t v = 0;
        for (unsigned i = 0; i < 8; i++)
            v |= (uint8_t)(r->frame[DSTAR_VOICE_BITS + 8 * k + i] << i);
        dst[k] = v ^ dstar_scrambler[k];
    }
    if (r->secondHalf)
        slowBlock(r);
    r->secondHalf = !r->secondHalf;
}

static unsigned bitErrors(uint64_t v)
{
    unsigned n = 0;

    while (v) {
        v &= v - 1;
        n++;
    }
    return n;
}

/** Errors against a pattern, either polarity; *inv set if inverted */
static unsigned match(uint64_t reg, uint64_t pattern, unsigned bits,
                      bool *inv)
{
    uint64_t mask = (bits == 64) ? ~0ull : ((1ull << bits) - 1);
    unsigned e = bitErrors((reg ^ pattern) & mask);
    unsigned ei = bitErrors((reg ^ ~pattern) & mask);

    *inv = ei < e;
    return (ei < e) ? ei : e;
}

/** Errors against a pattern, in the polarity locked to */
static unsigned errsLocked(const struct dstarRx *r, uint64_t pattern,
                           unsigned bits)
{
    uint64_t mask = (bits == 64) ? ~0ull : ((1ull << bits) - 1);
    uint64_t p = r->inverted ? ~pattern : pattern;

    return bitErrors((r->reg ^ p) & mask);
}

/** One bit, as received (before the polarity) */
static void bit(struct dstarRx *r, uint8_t raw)
{
    bool inv;

    r->reg = (r->reg << 1) | raw;
    uint8_t b = raw ^ (r->inverted ? 1 : 0);

    if (r->inHeader) {
        r->hdr[r->hdrCount++] = b;
        if (r->hdrCount < DSTAR_HEADER_BITS)
            return;
        r->inHeader = false;
        uint8_t out[DSTAR_HEADER_BYTES];
        if (dstar_decodeHeader(r->hdr, out)) {
            r->headers++;
            newTransmission(r);
            if (r->probing) {
                r->probing = false;
                r->locked = false;
            }
            setLock(r, true);
            headerEvent(r, out, false);
        } else {
            /* Noise taken for the frame sync, or a header too damaged:
             * the data sync locks instead */
            r->headersBad++;
            if (!r->locked)
                return;
        }
        /* The first voice frame follows, ending with the data sync */
        r->frameBits = 0;
        r->seq = DSTAR_SUPERFRAME - 1;
        r->missed = 0;
        return;
    }

    /* A new header: the frame sync, with the end of the preamble before
     * it (40 bits: voice bits do not pass for it) */
    unsigned fe = match(r->reg, DSTAR_FRAME_SYNC_LONG, 40, &inv);
    if (fe <= (unsigned)FRAME_SYNC_ERRS
        && (!r->locked || inv == r->inverted)) {
        r->inverted = inv;
        r->inHeader = true;
        r->hdrCount = 0;
        return;
    }

    if (!r->locked) {
        /* Joined late: a data sync ends a voice frame */
        unsigned de = match(r->reg, DSTAR_DATA_SYNC, 24, &inv);
        if (de <= DATA_SYNC_ERRS) {
            /* Noise passes for one data sync now and then: locked quietly
             * until the next one, a superframe on, confirms it */
            r->inverted = inv;
            newTransmission(r);
            r->locked = true;
            r->probing = true;
            r->frameBits = 0;
            r->seq = 0;
            r->missed = 0;
        }
        return;
    }

    /* The end pattern */
    if (errsLocked(r, DSTAR_END_SYNC, 48) <= END_SYNC_ERRS) {
        endTransmission(r);
        return;
    }

    r->frame[r->frameBits++] = b;
    if (r->frameBits < DSTAR_FRAME_BITS)
        return;
    r->frameBits = 0;

    if (r->seq == DSTAR_SUPERFRAME - 1) {
        /* The data sync is due in this frame's slow data */
        bool syncHere = errsLocked(r, DSTAR_DATA_SYNC, 24) <= 4;
        if (syncHere) {
            r->missed = 0;
            if (r->probing) {
                r->probing = false;
                r->locked = false;
                setLock(r, true);
            }
        } else if (r->probing) {
            endTransmission(r);
            return;
        } else if (++r->missed >= MISSED_SYNCS) {
            endTransmission(r);
            return;
        }
        r->seq = 0;
        frameDone(r, true);
    } else {
        r->seq++;
        frameDone(r, false);
    }
}

void dstarRx_init(struct dstarRx *r, dstarEventFn onEvent, void *user)
{
    memset(r, 0, sizeof(*r));
    r->onEvent = onEvent;
    r->user = user;
}

void dstarRx_reset(struct dstarRx *r)
{
    dstarEventFn fn = r->onEvent;
    void *user = r->user;
    bool inverted = r->inverted;
    bool locked = r->locked;

    if (locked)
        endTransmission(r);
    dstarRx_init(r, fn, user);
    r->inverted = inverted;
}

void dstarRx_process(struct dstarRx *r, const int16_t *samples, unsigned n)
{
    for (unsigned s = 0; s < n; s++) {
        if (!r->havePending) {
            r->pending = (float)samples[s];
            r->havePending = true;
            continue;
        }
        r->havePending = false;
        float x = 0.5f * (r->pending + (float)samples[s]);

        /* A bit long moving sum: highest in the middle of a bit */
        r->sum += x - r->box[r->boxPos];
        r->box[r->boxPos] = x;
        r->boxPos = (r->boxPos + 1) % SPB;
        float y = r->sum / SPB;
        r->dc += DC_ALPHA * (y - r->dc);
        y -= r->dc;

        /* A zero crossing is halfway between two bits' middles */
        if ((y < 0) != (r->prev < 0)) {
            float frac = (r->prev != y) ? r->prev / (r->prev - y) : 0.5f;
            float at = r->pos + frac; /* Where it crossed, in the bit */
            float e = at - SPB / 2.0f;
            if (e > SPB / 2.0f)
                e -= SPB;
            else if (e < -SPB / 2.0f)
                e += SPB;
            r->pos -= (r->locked ? TIMING_GAIN_LOCKED : TIMING_GAIN_SEARCH)
                    * e;
        }
        r->prev = y;

        r->pos += 1.0f;
        if (r->pos >= SPB) {
            r->pos -= SPB;
            bit(r, (y < 0) ? 1 : 0);
        }
    }
}
