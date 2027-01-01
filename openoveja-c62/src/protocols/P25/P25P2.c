/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenOveja-c62 Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <math.h>
#include <string.h>
#include "protocols/P25/P25Coding.h"
#include "protocols/P25/P25P2.h"

#define SPS P25P2_SPS
#define SLOT P25P2_SLOT_SYMBOLS
#define SYNC P25P2_SYNC_SYMBOLS
#define HMASK (P25P2_HISTORY - 1)
#define SLOT_SAMPLES (SLOT * SPS)
#define SYNC_SPAN ((SYNC - 1) * SPS) /* First to last sync symbol */

/* Sync search: correlation and RMS misfit / level */
#define SYNC_SCORE 0.88f
#define SYNC_RESIDUAL 0.35f
#define PEAK_SAMPLES 3 /* Keep looking for a better peak this long */
/* A symbol is read this long after its sample, so that a sync starting
 * there has been found first */
#define READ_LAG (SYNC_SPAN + PEAK_SAMPLES + 4)
/* A sync this close to a timeslot's start realigns it */
#define REALIGN 3

#define TURN (8.0f / 3) /* A turn of phase, in outer levels */
#define MU_DC 0.05f
#define MU_LEVEL 0.01f

/* Each timeslot's logical channel (OP25's table) */
static const uint8_t channelOf[P25P2_SUPERFRAME_SLOTS] = {
    0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 1, 0,
};
/* Timeslots that start with the sync */
static const bool syncSlot[P25P2_SUPERFRAME_SLOTS] = {
    false, false, true,  true,  false, false,
    true,  true,  false, false, true,  true,
};

const uint8_t p25p2_voiceAt[4] = { 21, 58, 106, 143 };
/* The DUID's 4 dibits */
static const uint8_t duidAt[4] = { 20, 57, 142, 179 };

/* I-ISCH: an affine (40,9,16) code over the value's 7 bits */
static const uint64_t ischOffset = 0x184229D461ULL;
static const uint64_t ischBasis[7] = {
    0x00343D8597ULL, 0x0058CBAA4EULL, 0x009DA3A171ULL, 0x09048D9B72ULL,
    0x020807F7FFULL, 0x0C00DED18EULL, 0x100F4B1758ULL,
};

/* DUID: the value in the high nibble, 4 parity bits after */
static const uint8_t duidCode[16] = {
    0x00, 0x17, 0x2E, 0x39, 0x4B, 0x5C, 0x65, 0x72,
    0x8D, 0x9A, 0xA3, 0xB4, 0xC6, 0xD1, 0xE8, 0xFF,
};

/* The sync's symbols, +1 for +3 */
static float syncSym[SYNC];
static float syncMean, syncVar;
static bool ready;

static inline unsigned popcount64(uint64_t v)
{
    return (unsigned)__builtin_popcountll(v);
}

uint64_t p25p2_ischEncode(unsigned value)
{
    uint64_t cw = ischOffset;
    for (unsigned b = 0; b < 7; b++)
        if (value & (1u << b))
            cw ^= ischBasis[b];
    return cw;
}

int p25p2_ischDecode(uint64_t cw, int *errors)
{
    cw &= 0xFFFFFFFFFFULL;
    unsigned best = 99;
    int value = -1;
    unsigned d = popcount64(cw ^ P25P2_SYNC);
    if (d <= 7) {
        best = d;
        value = -2;
    }
    for (unsigned v = 0; v < 128 && best > 0; v++) {
        d = popcount64(cw ^ p25p2_ischEncode(v));
        if (d <= 7 && d < best) {
            best = d;
            value = (int)v;
        }
    }
    if (errors != NULL)
        *errors = (value == -1) ? -1 : (int)best;
    return value;
}

uint8_t p25p2_duidEncode(unsigned duid)
{
    return duidCode[duid & 15];
}

int p25p2_duidDecode(uint8_t cw)
{
    int value = -1;
    unsigned best = 99;
    bool tie = false;
    for (unsigned v = 0; v < 16; v++) {
        unsigned d = (unsigned)__builtin_popcount(cw ^ duidCode[v]);
        if (d < best) {
            best = d;
            value = (int)v;
            tie = false;
        } else if (d == best) {
            tie = true;
        }
    }
    /* Minimum distance 4: one error corrected, two detected */
    return (best <= 1 && !tie) ? value : -1;
}

uint8_t p25p2_channelOf(unsigned slot)
{
    return channelOf[slot % P25P2_SUPERFRAME_SLOTS];
}

/*
 * The scrambling sequence (OP25 apps/tdma/lfsr.py): the 44-bit seed
 * wacn:sysid:nac, mixed by a matrix whose row i has ones at columns i, i+4,
 * i+9, i+15, i+20 and i+34; then a register of six parts (4, 5, 6, 5, 14
 * and 10 bits) whose top bit feeds each part's bottom, 4320 bits.
 */
void p25p2_mask(uint32_t wacn, uint16_t sysid, uint16_t nac,
                uint8_t mask[P25P2_SUPERFRAME_SLOTS * P25P2_SLOT_SYMBOLS])
{
    static const uint8_t mix[6] = { 0, 4, 9, 15, 20, 34 };
    uint64_t seed = ((uint64_t)(wacn & 0xFFFFF) << 24)
                  | ((uint64_t)(sysid & 0xFFF) << 12) | (nac & 0xFFF);
    /* Bit i of the seed counts from the top (i = 0 is bit 43) */
    uint64_t reg = 0;
    for (unsigned j = 0; j < 44; j++) {
        unsigned b = 0;
        for (unsigned m = 0; m < 6; m++) {
            int i = (int)j - mix[m];
            if (i >= 0)
                b ^= (unsigned)(seed >> (43 - i)) & 1;
        }
        reg = (reg << 1) | b;
    }

    for (unsigned k = 0; k < P25P2_SUPERFRAME_SLOTS * P25P2_SLOT_SYMBOLS; k++) {
        uint8_t dibit = 0;
        for (unsigned h = 0; h < 2; h++) {
            dibit = (uint8_t)((dibit << 1) | ((reg >> 43) & 1));
            uint32_t s1 = (uint32_t)(reg >> 40) & 0xF;
            uint32_t s2 = (uint32_t)(reg >> 35) & 0x1F;
            uint32_t s3 = (uint32_t)(reg >> 29) & 0x3F;
            uint32_t s4 = (uint32_t)(reg >> 24) & 0x1F;
            uint32_t s5 = (uint32_t)(reg >> 10) & 0x3FFF;
            uint32_t s6 = (uint32_t)reg & 0x3FF;
            uint32_t c1 = (s1 >> 3) & 1;
            s1 = ((s1 << 1) & 0xF) | (c1 ^ ((s2 >> 4) & 1));
            s2 = ((s2 << 1) & 0x1F) | (c1 ^ ((s3 >> 5) & 1));
            s3 = ((s3 << 1) & 0x3F) | (c1 ^ ((s4 >> 4) & 1));
            s4 = ((s4 << 1) & 0x1F) | (c1 ^ ((s5 >> 13) & 1));
            s5 = ((s5 << 1) & 0x3FFF) | (c1 ^ ((s6 >> 9) & 1));
            s6 = ((s6 << 1) & 0x3FF) | c1;
            reg = ((uint64_t)s1 << 40) | ((uint64_t)s2 << 35)
                | ((uint64_t)s3 << 29) | ((uint64_t)s4 << 24)
                | ((uint64_t)s5 << 10) | s6;
        }
        mask[k] = dibit;
    }
}

static void initTables(void)
{
    if (ready)
        return;
    float m = 0;
    for (int j = 0; j < SYNC; j++) {
        unsigned d = (unsigned)(P25P2_SYNC >> (2 * (SYNC - 1 - j))) & 3;
        syncSym[j] = (d == 1) ? 1.0f : -1.0f;
        m += syncSym[j];
    }
    syncMean = m / SYNC;
    float v = 0;
    for (int j = 0; j < SYNC; j++)
        v += (syncSym[j] - syncMean) * (syncSym[j] - syncMean);
    syncVar = v;
    ready = true;
}

static inline float at(const struct p25p2Rx *r, uint32_t i)
{
    return r->hist[i & HMASK];
}

static void emit(struct p25p2Rx *r, const struct p25p2Event *ev)
{
    if (r->onEvent != NULL)
        r->onEvent(r->user, ev);
}

static void setLock(struct p25p2Rx *r, bool locked)
{
    if (r->locked == locked)
        return;
    r->locked = locked;
    struct p25p2Event ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = P25P2_EV_LOCK;
    ev.u.lock.locked = locked;
    emit(r, &ev);
}

void p25p2_init(struct p25p2Rx *r, p25p2EventFn onEvent, void *user)
{
    initTables();
    memset(r, 0, sizeof(*r));
    r->onEvent = onEvent;
    r->user = user;
    r->slotId = -1;
}

void p25p2_reset(struct p25p2Rx *r)
{
    bool wasLocked = r->locked;
    r->havePending = false;
    memset(r->box, 0, sizeof(r->box));
    r->boxPos = 0;
    memset(r->hist, 0, sizeof(r->hist));
    r->n = 0;
    r->candidate = false;
    r->slotId = -1;
    r->next = 0;
    r->missed = 0;
    r->pendingValid = false;
    r->locked = false;
    if (wasLocked) {
        r->locked = true;
        setLock(r, false);
    }
}

void p25p2_setSystem(struct p25p2Rx *r, uint32_t wacn, uint16_t sysid,
                     uint16_t nac)
{
    p25p2_mask(wacn, sysid, nac, r->mask);
    r->maskValid = true;
}

/** Least squares fit of the sync whose first symbol is at sample first */
static float fitSync(const struct p25p2Rx *r, uint32_t first, float *level,
                     float *dc, float *residual)
{
    float y[SYNC], sy = 0;
    for (int j = 0; j < SYNC; j++) {
        y[j] = at(r, first + (uint32_t)(j * SPS));
        sy += y[j];
    }
    float my = sy / SYNC, syy = 0, suy = 0;
    for (int j = 0; j < SYNC; j++) {
        float d = y[j] - my;
        syy += d * d;
        suy += (syncSym[j] - syncMean) * d;
    }
    if (syy <= 0)
        return 0;
    float score = suy / sqrtf(syy * syncVar);
    float lv = suy / syncVar;
    *level = lv;
    *dc = my - lv * syncMean;
    *residual = 1;
    if (fabsf(score) >= SYNC_SCORE && lv != 0) {
        float e = 0;
        for (int j = 0; j < SYNC; j++) {
            float m = y[j] - (*dc + lv * syncSym[j]);
            e += m * m;
        }
        *residual = sqrtf(e / SYNC) / fabsf(lv);
    }
    return score;
}

/** A sync found, its first symbol at sample first */
static void syncFound(struct p25p2Rx *r, uint32_t first, float level, float dc,
                      bool inverted)
{
    r->syncs++;
    if (!r->locked) {
        r->slotStart = first;
        r->next = 0;
        r->slotId = -1;
        r->level = level;
        r->dc = dc;
        r->inverted = inverted;
        r->missed = 0;
        setLock(r, true);
        return;
    }
    if (inverted != r->inverted)
        return;
    /* The timeslot not started yet starts here, or the next one (taken
     * once the one being read is done) */
    int32_t d = (int32_t)(first - r->slotStart);
    if (r->next == 0 && d >= -REALIGN && d <= REALIGN) {
        r->slotStart = first;
    } else if (d >= SLOT_SAMPLES - REALIGN && d <= SLOT_SAMPLES + REALIGN) {
        r->pendingStart = first;
        r->pendingValid = true;
    } else {
        return;
    }
    r->missed = 0;
    r->level += 0.5f * (level - r->level);
    r->dc += 0.5f * (dc - r->dc);
}

/** Look for a sync whose last symbol is the newest sample */
static void search(struct p25p2Rx *r, uint32_t cur)
{
    if (cur < (uint32_t)(SYNC_SPAN + 8))
        return;
    uint32_t first = cur - SYNC_SPAN;

    if (r->candidate && cur > r->candidateEnd) {
        r->candidate = false;
        syncFound(r, r->peakAt, r->peakLevel, r->peakDc, r->peakInverted);
    }

    float level = 0, dc = 0, residual = 1;
    float score = fitSync(r, first, &level, &dc, &residual);
    if (fabsf(score) < SYNC_SCORE || residual > SYNC_RESIDUAL)
        return;
    if (!r->candidate) {
        r->candidate = true;
        r->candidateEnd = cur + PEAK_SAMPLES;
        r->peakScore = 0;
    }
    if (fabsf(score) > r->peakScore) {
        r->peakScore = fabsf(score);
        r->peakAt = first;
        r->peakLevel = fabsf(level);
        r->peakDc = dc;
        r->peakInverted = (score < 0);
    }
}

/** Decide a symbol: its dibit and the reliability of its two bits */
static uint8_t decide(struct p25p2Rx *r, float y, uint8_t *rel)
{
    float s = r->inverted ? -1.0f : 1.0f;
    if (r->level <= 0) {
        *rel = 0;
        return 0;
    }
    float v = s * (y - r->dc) / r->level;
    if (v > TURN / 2)
        v -= TURN;
    else if (v < -TURN / 2)
        v += TURN;

    float a = fabsf(v);
    float u = (a > 2.0f / 3) ? 1.0f : 1.0f / 3;
    if (v < 0)
        u = -u;
    float e = s * r->level * (v - u);
    r->dc += MU_DC * e;
    float lv = r->level + MU_LEVEL * e * s * u;
    if (lv > 0.5f * r->level && lv < 2.0f * r->level)
        r->level = lv;

    /* +3 is 01, +1 00, -1 10, -3 11 */
    uint8_t b1 = (v < 0) ? 1 : 0;
    uint8_t b0 = (a > 2.0f / 3) ? 1 : 0;
    float r1 = a * 765.0f;
    float r0 = fabsf(a - 2.0f / 3) * 765.0f;
    unsigned q1 = (r1 >= 255.0f) ? 15 : (unsigned)(r1 / 17.0f);
    unsigned q0 = (r0 >= 255.0f) ? 15 : (unsigned)(r0 / 17.0f);
    *rel = (uint8_t)((q1 << 4) | q0);
    return (uint8_t)((b1 << 1) | b0);
}

/* ------------------------------------------------------------------------
 * MAC messages
 */

/* Runs of ACCH symbols in a timeslot: first symbol, count */
static const uint8_t facchRuns[4][2] = { { 21, 36 },
                                         { 58, 31 },
                                         { 110, 32 },
                                         { 143, 36 } };
static const uint8_t sacchRuns[3][2] = { { 21, 36 }, { 58, 84 }, { 143, 36 } };

#define RS_ROOTS 28   /* RS(63,35) */
#define FACCH_FIRST 9 /* Hexbits 0-8 shortened (zero) */
#define FACCH_HEXBITS 45
#define SACCH_FIRST 5
#define SACCH_HEXBITS 52
#define MAC_CRC_BITS 12

/** CRC-12 of MAC messages (x^12 + x^11 + x^7 + x^4 + x^2 + x + 1),
 *  inverted, over n bits one a byte */
static uint16_t crc12(const uint8_t *bits, unsigned n)
{
    uint16_t crc = 0;
    for (unsigned i = 0; i < n; i++) {
        unsigned top = ((crc >> 11) & 1) ^ (bits[i] & 1);
        crc = (uint16_t)((crc << 1) & 0xFFF);
        if (top)
            crc ^= 0x897; /* x^11 + x^7 + x^4 + x^2 + x + 1 */
    }
    return crc ^ 0xFFF;
}

/** The ACCH symbols of a timeslot into bits, one a byte */
static unsigned acchBits(const uint8_t *dibits, bool fast, uint8_t *bits)
{
    unsigned n = 0, runs = fast ? 4 : 3;
    for (unsigned r = 0; r < runs; r++) {
        unsigned first = fast ? facchRuns[r][0] : sacchRuns[r][0];
        unsigned count = fast ? facchRuns[r][1] : sacchRuns[r][1];
        for (unsigned k = first; k < first + count; k++) {
            bits[n++] = (dibits[k] >> 1) & 1;
            bits[n++] = dibits[k] & 1;
        }
    }
    return n;
}

/**
 * Decode the MAC message of a timeslot's (descrambled) symbols.
 *
 * @return its length in bytes, 0 if it does not decode.
 */
static unsigned macDecode(const uint8_t *dibits, bool fast, uint8_t *out)
{
    uint8_t bits[2 * 156];
    unsigned nBits = acchBits(dibits, fast, bits);
    unsigned first = fast ? FACCH_FIRST : SACCH_FIRST;
    uint8_t hb[63];
    memset(hb, 0, sizeof(hb));
    for (unsigned i = 0; i < nBits / 6; i++) {
        uint8_t v = 0;
        for (unsigned b = 0; b < 6; b++)
            v = (uint8_t)((v << 1) | bits[6 * i + b]);
        hb[first + i] = v;
    }
    /* The parity not sent */
    uint8_t eras[9];
    unsigned nEras = 0;
    for (unsigned i = first + nBits / 6; i < 63; i++)
        eras[nEras++] = (uint8_t)i;
    if (p25_rs63Decode(hb, RS_ROOTS, eras, nEras) < 0)
        return 0;

    /* The data hexbits: the message, then its CRC */
    unsigned len = fast ? P25P2_MAC_FAST : P25P2_MAC_SLOW;
    unsigned dataBits = len * 8;
    for (unsigned i = 0; i < (dataBits + MAC_CRC_BITS) / 6; i++)
        for (unsigned b = 0; b < 6; b++)
            bits[6 * i + b] = (hb[first + i] >> (5 - b)) & 1;
    uint16_t crc = 0;
    for (unsigned i = 0; i < MAC_CRC_BITS; i++)
        crc = (uint16_t)((crc << 1) | bits[dataBits + i]);
    if (crc12(bits, dataBits) != crc)
        return 0;
    for (unsigned i = 0; i < len; i++) {
        uint8_t v = 0;
        for (unsigned b = 0; b < 8; b++)
            v = (uint8_t)((v << 1) | bits[8 * i + b]);
        out[i] = v;
    }
    return len;
}

void p25p2_macEncode(const uint8_t *bytes, bool fast,
                     uint8_t dibits[P25P2_SLOT_SYMBOLS])
{
    unsigned len = fast ? P25P2_MAC_FAST : P25P2_MAC_SLOW;
    unsigned first = fast ? FACCH_FIRST : SACCH_FIRST;
    unsigned sent = fast ? FACCH_HEXBITS : SACCH_HEXBITS;
    uint8_t bits[2 * 156];
    unsigned dataBits = len * 8;
    for (unsigned i = 0; i < dataBits; i++)
        bits[i] = (bytes[i / 8] >> (7 - i % 8)) & 1;
    uint16_t crc = crc12(bits, dataBits);
    for (unsigned i = 0; i < MAC_CRC_BITS; i++)
        bits[dataBits + i] = (crc >> (MAC_CRC_BITS - 1 - i)) & 1;
    uint8_t hb[63];
    memset(hb, 0, sizeof(hb));
    for (unsigned i = 0; i < (dataBits + MAC_CRC_BITS) / 6; i++) {
        uint8_t v = 0;
        for (unsigned b = 0; b < 6; b++)
            v = (uint8_t)((v << 1) | bits[6 * i + b]);
        hb[first + i] = v;
    }
    p25_rsEncode(hb, 63, 63 - RS_ROOTS);
    for (unsigned i = 0; i < sent; i++)
        for (unsigned b = 0; b < 6; b++)
            bits[6 * i + b] = (hb[first + i] >> (5 - b)) & 1;
    unsigned n = 0, runs = fast ? 4 : 3;
    for (unsigned r = 0; r < runs; r++) {
        unsigned at = fast ? facchRuns[r][0] : sacchRuns[r][0];
        unsigned count = fast ? facchRuns[r][1] : sacchRuns[r][1];
        for (unsigned k = at; k < at + count; k++, n += 2)
            dibits[k] = (uint8_t)((bits[n] << 1) | bits[n + 1]);
    }
}

/*
 * Lengths of the MAC messages read, by opcode (0: not read, which ends the
 * reading). The first two bits of the opcode say which kind: 01 are
 * trunking messages laid out as the control channel's blocks without their
 * MFID; 10 carry their length in their third byte.
 */
static uint8_t macMsgLength(const uint8_t *m, unsigned left)
{
    uint8_t op = m[0];
    switch (op) {
        case 0x01: /* GRP_V_CH_USR, abbreviated */
            return 7;
        case 0x02: /* UU_V_CH_USR, abbreviated */
            return 8;
        case 0x05: /* GRP_V_CH_GRANT_UPDT, multiple, implicit */
            return 16;
        case 0x21: /* GRP_V_CH_USR, extended */
            return 14;
        case 0x40: /* GRP_V_CH_GRANT */
        case 0x42: /* GRP_V_CH_GRANT_UPDT */
        case 0x73: /* IDEN_UP_TDMA */
        case 0x74: /* IDEN_UP_VU */
        case 0x7A: /* RFSS_STS_BCST */
        case 0x7C: /* ADJ_STS_BCST */
        case 0x7D: /* IDEN_UP */
            return 9;
        case 0x7B: /* NET_STS_BCST, with a receive channel */
            return 11;
        default:
            break;
    }
    if ((op >> 6) == 2 && left >= 3) /* Manufacturer's */
        return m[2] & 0x3F;
    return 0;
}

/** A trunking message as a trunking block for P25Trunk */
static void macTsbk(struct p25p2Mac *m, const uint8_t *msg)
{
    if (m->nTsbk >= P25P2_MAC_TSBKS)
        return;
    uint8_t *b = m->tsbk[m->nTsbk++];
    memset(b, 0, 12);
    b[0] = msg[0] & 0x3F;
    b[1] = 0;
    memcpy(&b[2], &msg[1], 8);
}

static uint32_t be24(const uint8_t *b)
{
    return ((uint32_t)b[0] << 16) | ((uint32_t)b[1] << 8) | b[2];
}

bool p25p2_parseMac(const uint8_t *bytes, unsigned len, struct p25p2Mac *m)
{
    memset(m, 0, sizeof(*m));
    if (len < P25P2_MAC_FAST)
        return false;
    m->pdu = bytes[0] >> 5;
    switch (m->pdu) {
        case P25P2_MAC_PTT:
        case P25P2_MAC_END_PTT:
            m->algId = bytes[10];
            m->keyId = (uint16_t)((bytes[11] << 8) | bytes[12]);
            m->src = be24(&bytes[13]);
            m->group = (uint16_t)((bytes[16] << 8) | bytes[17]);
            return true;
        case P25P2_MAC_IDLE:
        case P25P2_MAC_ACTIVE:
        case P25P2_MAC_HANGTIME:
            break;
        default:
            return false;
    }

    for (unsigned at = 1; at < len && bytes[at] != 0;) {
        unsigned n = macMsgLength(&bytes[at], len - at);
        if (n == 0 || at + n > len)
            break;
        const uint8_t *msg = &bytes[at];
        switch (msg[0]) {
            case 0x01:
            case 0x21:
                m->user = true;
                m->userGroup = true;
                m->userOpts = msg[1];
                m->userDst = (uint32_t)((msg[2] << 8) | msg[3]);
                m->userSrc = be24(&msg[4]);
                break;
            case 0x02:
                m->user = true;
                m->userGroup = false;
                m->userOpts = msg[1];
                m->userDst = be24(&msg[2]);
                m->userSrc = be24(&msg[5]);
                break;
            default:
                if ((msg[0] >> 6) == 1 && n >= 9)
                    macTsbk(m, msg);
                break;
        }
        at += n;
    }
    return true;
}

/** A whole timeslot read */
static void slotDone(struct p25p2Rx *r)
{
    r->slots++;
    uint64_t cw = 0;
    for (int k = 0; k < SYNC; k++)
        cw = (cw << 2) | r->dibits[k];
    int value = p25p2_ischDecode(cw, NULL);
    if (value >= 0) {
        int chn = (value >> 5) & 3, loc = (value >> 3) & 3;
        int id = loc * 4 + chn;
        r->slotId = (id < P25P2_SUPERFRAME_SLOTS) ? (int8_t)id : -1;
    } else if (r->slotId >= 0) {
        r->slotId = (int8_t)((r->slotId + 1) % P25P2_SUPERFRAME_SLOTS);
        if (value == -2 && !syncSlot[r->slotId])
            r->slotId = -1;
    }
    if (value == -1)
        r->ischBad++;
    if (r->slotId < 0)
        return;

    /* A timeslot whose ISCH does not decode is not read: noise after the
     * carrier went, until the lock goes */
    int duid = -1;
    if (value != -1) {
        uint8_t cwd = 0;
        for (int i = 0; i < 4; i++)
            cwd = (uint8_t)((cwd << 2) | r->dibits[duidAt[i]]);
        duid = p25p2_duidDecode(cwd);
    }
    uint8_t channel = channelOf[r->slotId];

    struct p25p2Event ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = P25P2_EV_BURST;
    ev.u.burst.slot = (uint8_t)r->slotId;
    ev.u.burst.channel = channel;
    ev.u.burst.duid = (int8_t)duid;
    emit(r, &ev);

    bool facch = (duid == P25P2_DUID_FACCH_S || duid == P25P2_DUID_FACCH);
    bool sacch = (duid == P25P2_DUID_SACCH_S || duid == P25P2_DUID_SACCH);
    bool scrambled = (duid == P25P2_DUID_FACCH_S || duid == P25P2_DUID_SACCH_S);
    if ((facch || sacch) && (r->maskValid || !scrambled)) {
        uint8_t clear[SLOT];
        memcpy(clear, r->dibits, SLOT);
        if (scrambled) {
            const uint8_t *mask = &r->mask[r->slotId * SLOT - 10];
            for (unsigned k = 10; k < SLOT; k++)
                clear[k] ^= mask[k];
        }
        uint8_t bytes[P25P2_MAC_SLOW];
        unsigned len = macDecode(clear, facch, bytes);
        if (len == 0) {
            r->macBad++;
            return;
        }
        r->macGood++;
        memset(&ev, 0, sizeof(ev));
        ev.type = P25P2_EV_MAC;
        ev.u.mac.bytes = bytes;
        ev.u.mac.len = (uint8_t)len;
        ev.u.mac.channel = channel;
        emit(r, &ev);
        return;
    }

    if ((duid != P25P2_DUID_4V && duid != P25P2_DUID_2V) || !r->maskValid)
        return;
    const uint8_t *mask = &r->mask[r->slotId * SLOT - 10];
    unsigned frames = (duid == P25P2_DUID_4V) ? 4 : 2;
    for (unsigned f = 0; f < frames; f++) {
        uint8_t bits[P25P2_FRAME_BITS], soft[P25P2_FRAME_BITS];
        for (unsigned i = 0; i < P25P2_FRAME_BITS / 2; i++) {
            unsigned k = p25p2_voiceAt[f] + i;
            uint8_t d = r->dibits[k] ^ mask[k];
            bits[2 * i] = (d >> 1) & 1;
            bits[2 * i + 1] = d & 1;
            soft[2 * i] = (uint8_t)((r->rel[k] >> 4) * 17);
            soft[2 * i + 1] = (uint8_t)((r->rel[k] & 15) * 17);
        }
        r->voiceFrames++;
        memset(&ev, 0, sizeof(ev));
        ev.type = P25P2_EV_VOICE;
        ev.u.voice.bits = bits;
        ev.u.voice.soft = soft;
        ev.u.voice.channel = channel;
        emit(r, &ev);
    }
}

/** Read the timeslot's symbols up to what is safe to read */
static void readSymbols(struct p25p2Rx *r, uint32_t cur)
{
    while (r->locked) {
        uint32_t pos = r->slotStart + (uint32_t)(r->next * SPS);
        if ((int32_t)(cur - pos) < READ_LAG)
            return;
        r->dibits[r->next] = decide(r, at(r, pos), &r->rel[r->next]);
        if (++r->next < SLOT)
            continue;
        slotDone(r);
        r->next = 0;
        r->slotStart += SLOT_SAMPLES;
        if (r->pendingValid) {
            int32_t d = (int32_t)(r->pendingStart - r->slotStart);
            if (d >= -REALIGN && d <= REALIGN)
                r->slotStart = r->pendingStart;
            r->pendingValid = false;
        }
        if (++r->missed > P25P2_MISSED_SLOTS) {
            r->slotId = -1;
            setLock(r, false);
        }
    }
}

void p25p2_process(struct p25p2Rx *r, const int16_t *samples, unsigned n)
{
    for (unsigned s = 0; s < n; s++) {
        if (!r->havePending) {
            r->pending = (float)samples[s];
            r->havePending = true;
            continue;
        }
        r->havePending = false;
        float x0 = 0.5f * (r->pending + (float)samples[s]);
        r->box[r->boxPos] = x0;
        r->boxPos = (r->boxPos + 1) % SPS;
        float y = 0;
        for (int i = 0; i < SPS; i++)
            y += r->box[i];

        uint32_t cur = r->n++;
        r->hist[cur & HMASK] = y * (1.0f / SPS);
        search(r, cur);
        readSymbols(r, cur);
    }
}
