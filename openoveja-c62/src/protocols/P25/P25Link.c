/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenOveja-c62 Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <string.h>
#include "protocols/P25/P25Link.h"

/* An LDU, in data bits (status symbols skipped): sync 0, NID 48, then
 * voice frames and the link control or encryption sync between them, the
 * low speed data before the last voice frame (TIA-102.BAAA; the same as
 * OP25's tables) */
const uint16_t p25_lduVoiceAt[P25_LDU_VOICE] = { 112, 256,  440,  624, 808,
                                                 992, 1176, 1360, 1536 };
static const uint16_t lcAt[6] = { 400, 584, 768, 952, 1136, 1320 };

/* Bit i of a voice frame's codewords (c0 first, each MSB first) is sent as
 * the frame's bit p25_imbeInterleave[i]: the same for the nine (checked
 * against OP25's table of every bit's place) */
const uint8_t p25_imbeInterleave[P25_IMBE_BITS] = {
    0,   7,   12,  19,  24,  31,  36,  43,  48,  55,  60,  67,  72,  79,  84,
    91,  96,  103, 108, 115, 120, 127, 132, 139, 1,   6,   13,  18,  25,  30,
    37,  42,  49,  54,  61,  66,  73,  78,  85,  90,  97,  102, 109, 114, 121,
    126, 133, 138, 2,   9,   14,  21,  26,  33,  38,  45,  50,  57,  62,  69,
    74,  81,  86,  93,  98,  105, 110, 117, 122, 129, 134, 141, 3,   8,   15,
    20,  27,  32,  39,  44,  51,  56,  63,  68,  75,  80,  87,  92,  99,  104,
    111, 116, 123, 128, 135, 140, 4,   11,  16,  23,  28,  35,  40,  47,  52,
    59,  64,  71,  76,  83,  88,  95,  100, 107, 112, 119, 124, 131, 136, 143,
    5,   10,  17,  22,  29,  34,  41,  46,  53,  58,  65,  70,  77,  82,  89,
    94,  101, 106, 113, 118, 125, 130, 137, 142
};

#define DATA_START 56 /* Data symbols of sync and NID */
#define BLOCK_SYMS 98 /* A trellis coded block */
#define MAX_BLOCKS 3  /* TSBKs in a TSDU */
/* Bit reliability, as DMR's and NXDN's: 1/3 of the outer level gives 216 */
#define SOFT_PER_UNIT 6.75f

static unsigned voiceEnd[P25_LDU_VOICE];
static bool ready;

static void initTables(void)
{
    if (ready)
        return;
    for (int j = 0; j < P25_LDU_VOICE; j++)
        voiceEnd[j] = p25_dataPos((p25_lduVoiceAt[j] + 143u) / 2);
    ready = true;
}

/** The frame's length: whole status periods of 36 symbols to cover n data
 *  symbols */
static unsigned paddedLength(unsigned dataSymbols)
{
    unsigned last = p25_dataPos(dataSymbols - 1);
    return (last / 36 + 1) * 36;
}

/** The symbol of the frame's block i ends on */
static unsigned blockEnd(unsigned i)
{
    return p25_dataPos(DATA_START + BLOCK_SYMS * (i + 1) - 1);
}

/** Data bit i of the frame (status symbols skipped), hard */
static uint8_t dataBit(const struct p25Link *l, unsigned i)
{
    uint8_t b1, b0;
    p25_symBits(l->sym[p25_dataPos(i / 2)], &b1, &b0);
    return (i & 1) ? b0 : b1;
}

static uint8_t softOf(int dist)
{
    float r = (float)dist * SOFT_PER_UNIT;
    return (r >= 255.0f) ? 255 : (uint8_t)r;
}

/** Data bit i, with its reliability */
static uint8_t dataBitSoft(const struct p25Link *l, unsigned i, uint8_t *soft)
{
    int v = l->sym[p25_dataPos(i / 2)];
    int a = (v < 0) ? -v : v;
    if ((i & 1) == 0) {
        *soft = softOf(a);
        return (v < 0) ? 1 : 0;
    }
    int d = a - 2 * P25_SYM_UNIT;
    *soft = softOf((d < 0) ? -d : d);
    return (d > 0) ? 1 : 0;
}

static uint32_t dataBits(const struct p25Link *l, unsigned at, unsigned n)
{
    uint32_t v = 0;
    for (unsigned i = 0; i < n; i++)
        v = (v << 1) | dataBit(l, at + i);
    return v;
}

/** The block's 98 symbols, from the frame's data symbol at */
static void blockSymbols(const struct p25Link *l, unsigned at, int8_t *out)
{
    for (unsigned j = 0; j < BLOCK_SYMS; j++)
        out[j] = l->sym[p25_dataPos(at + j)];
}

/** n hexbits into bytes, MSB first */
static void hexbitsToBytes(const uint8_t *hb, unsigned n, uint8_t *out)
{
    memset(out, 0, (n * 6 + 7) / 8);
    for (unsigned i = 0; i < n * 6; i++) {
        if ((hb[i / 6] >> (5 - i % 6)) & 1)
            out[i / 8] |= (uint8_t)(0x80 >> (i % 8));
    }
}

static void emit(struct p25Link *l, struct p25Event *ev)
{
    ev->nac = l->nac;
    if (l->onEvent != NULL)
        l->onEvent(l->user, ev);
}

static void callEvent(struct p25Link *l, enum p25CallWhat what)
{
    struct p25Event ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = P25_EV_CALL;
    ev.u.call.what = what;
    ev.u.call.call = l->call;
    emit(l, &ev);
}

static void voiceEvent(struct p25Link *l, const uint8_t *bits,
                       const uint8_t *soft, uint8_t index)
{
    struct p25Event ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = P25_EV_VOICE;
    ev.u.voice.bits = bits;
    ev.u.voice.soft = soft;
    ev.u.voice.index = index;
    ev.u.voice.encrypted = l->call.encKnown && l->call.encrypted;
    ev.u.voice.encKnown = l->call.encKnown;
    emit(l, &ev);
}

/** The voice frames held, now that the call says whether it is encrypted
 *  (or it never did) */
static void releaseHeld(struct p25Link *l)
{
    for (uint8_t i = 0; i < l->nHeld; i++)
        voiceEvent(l, l->heldBits[i], l->heldSoft[i], l->heldIndex[i]);
    l->nHeld = 0;
}

static void endCall(struct p25Link *l)
{
    if (!l->active)
        return;
    /* Speech held for want of the LDU's end: not played */
    l->nHeld = 0;
    l->active = false;
    callEvent(l, P25_CALL_END);
}

/** A frame of a call (HDU, LDU): the call starts if none is on */
static void callFrame(struct p25Link *l, bool header)
{
    if (l->active && l->call.nac != l->nac)
        endCall(l);
    l->idleFrames = 0;
    if (l->active)
        return;
    memset(&l->call, 0, sizeof(l->call));
    l->call.nac = l->nac;
    l->call.algId = P25_ALG_CLEAR;
    l->call.lateEntry = !header;
    l->active = true;
    l->nHeld = 0;
    if (!header)
        callEvent(l, P25_CALL_START);
}

bool p25Link_parseLc(const uint8_t lc[9], struct p25Call *c)
{
    uint8_t lco = lc[0] & 0x3F;
    bool protectedLc = (lc[0] & 0x80) != 0;
    uint8_t mfid = lc[1];

    /* An encrypted link control says nothing readable, but that the call
     * is encrypted: its speech is too */
    if (protectedLc) {
        if (!c->encKnown || c->algId == P25_ALG_CLEAR) {
            c->encKnown = true;
            c->encrypted = true;
        }
        return false;
    }
    /* Standard formats, and Motorola's group call of a patch (the same
     * layout) */
    if (mfid != 0x00 && mfid != 0x01 && mfid != 0x90)
        return false;

    uint8_t opts = lc[2];
    uint32_t src = ((uint32_t)lc[6] << 16) | ((uint32_t)lc[7] << 8) | lc[8];
    switch (lco) {
        case 0x00: /* Group voice channel user */
            c->group = true;
            c->dst = ((uint32_t)lc[4] << 8) | lc[5];
            break;
        case 0x03: /* Unit to unit voice channel user */
            if (mfid == 0x90)
                return false;
            c->group = false;
            c->dst = ((uint32_t)lc[3] << 16) | ((uint32_t)lc[4] << 8) | lc[5];
            break;
        default:
            return false;
    }
    c->src = src;
    c->mfid = mfid;
    c->emergency = (opts & 0x80) != 0;
    /* The service options' P bit: the speech is encrypted */
    if (!c->encKnown || c->algId == P25_ALG_CLEAR) {
        c->encKnown = true;
        c->encrypted = (opts & 0x40) != 0;
    }
    c->ids = true;
    c->dstKnown = true;
    return true;
}

/** LDU1's link control, or LDU2's encryption sync: 24 hexbits, Hamming
 *  coded, then Reed-Solomon */
static bool lduHexbits(const struct p25Link *l, uint8_t hb[24])
{
    for (unsigned c = 0; c < 6; c++) {
        for (unsigned w = 0; w < 4; w++) {
            uint16_t code = (uint16_t)dataBits(l, lcAt[c] + 10 * w, 10);
            uint8_t d;
            p25_hamming10Decode(code, &d);
            hb[4 * c + w] = d;
        }
    }
    return true;
}

static void lduEnd(struct p25Link *l)
{
    uint8_t hb[24];
    lduHexbits(l, hb);
    bool changed = false;
    struct p25Call before = l->call;

    if (l->duid == P25_DUID_LDU1) {
        if (p25_rsDecode(hb, 24, 12) >= 0) {
            uint8_t lc[9];
            hexbitsToBytes(hb, 12, lc);
            p25Link_parseLc(lc, &l->call);
        }
    } else if (p25_rsDecode(hb, 24, 16) >= 0) {
        uint8_t es[12];
        hexbitsToBytes(hb, 16, es);
        l->call.algId = es[9];
        l->call.keyId = (uint16_t)((es[10] << 8) | es[11]);
        l->call.encKnown = true;
        l->call.encrypted = (es[9] != P25_ALG_CLEAR);
    }
    changed = memcmp(&before, &l->call, sizeof(before)) != 0;
    if (changed)
        callEvent(l, P25_CALL_UPDATE);
    /* The speech held: now known whether it is encrypted, or never to be
     * from this LDU (played) */
    releaseHeld(l);
}

static void voiceFrame(struct p25Link *l, unsigned j)
{
    uint16_t at = p25_lduVoiceAt[j];
    uint8_t index = (uint8_t)((l->duid == P25_DUID_LDU2 ? 9 : 0) + j);
    uint8_t *bits = l->vBits, *soft = l->vSoft;

    if (!l->call.encKnown && l->nHeld < P25_LDU_VOICE) {
        bits = l->heldBits[l->nHeld];
        soft = l->heldSoft[l->nHeld];
        l->heldIndex[l->nHeld] = index;
    }
    for (unsigned i = 0; i < P25_IMBE_BITS; i++)
        bits[i] = dataBitSoft(l, at + p25_imbeInterleave[i], &soft[i]);

    if (bits == l->vBits)
        voiceEvent(l, bits, soft, index);
    else
        l->nHeld++;
}

static void hduEnd(struct p25Link *l)
{
    uint8_t hb[36];
    for (unsigned i = 0; i < 36; i++) {
        uint32_t code = dataBits(l, 2 * DATA_START + 18 * i, 18);
        uint8_t d = 0;
        p25_golay18Decode(code, &d);
        hb[i] = d;
    }
    if (p25_rsDecode(hb, 36, 20) < 0) {
        /* A call anyway: the LDUs will name it */
        callEvent(l, P25_CALL_START);
        return;
    }
    uint8_t h[15];
    hexbitsToBytes(hb, 20, h);
    l->call.mfid = h[9];
    l->call.algId = h[10];
    l->call.keyId = (uint16_t)((h[11] << 8) | h[12]);
    l->call.encKnown = true;
    l->call.encrypted = (h[10] != P25_ALG_CLEAR);
    uint16_t tg = (uint16_t)((h[13] << 8) | h[14]);
    if (tg != 0) {
        l->call.group = true;
        l->call.dst = tg;
        l->call.dstKnown = true;
    }
    callEvent(l, P25_CALL_START);
}

static void tdulcEnd(struct p25Link *l)
{
    uint8_t hb[24];
    for (unsigned i = 0; i < 12; i++) {
        uint32_t code = dataBits(l, 2 * DATA_START + 24 * i, 24);
        uint16_t d = 0;
        p25_golay24Decode(code, &d);
        hb[2 * i] = (uint8_t)(d >> 6);
        hb[2 * i + 1] = (uint8_t)(d & 0x3F);
    }
    if (p25_rsDecode(hb, 24, 12) >= 0 && l->active) {
        uint8_t lc[9];
        hexbitsToBytes(hb, 12, lc);
        struct p25Call before = l->call;
        if (p25Link_parseLc(lc, &l->call)
            && memcmp(&before, &l->call, sizeof(before)) != 0)
            callEvent(l, P25_CALL_UPDATE);
    }
    endCall(l);
}

/** A trellis block of a TSDU or PDU; @return its CRC is right */
static bool tsduBlock(struct p25Link *l, unsigned i)
{
    int8_t s[BLOCK_SYMS];
    uint8_t b[P25_TSBK_BYTES];
    blockSymbols(l, DATA_START + BLOCK_SYMS * i, s);
    p25_trellis12Decode(s, b);
    if (!p25_crc16Check(b, P25_TSBK_BYTES)) {
        l->tsbkBad++;
        l->blockBad = true;
        return false;
    }
    l->tsbkGood++;
    if (b[0] & 0x80)
        l->lastBlock = true;
    struct p25Event ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = P25_EV_TSBK;
    ev.u.tsbk.block = b;
    emit(l, &ev);
    return true;
}

static void pduBlock(struct p25Link *l, unsigned i)
{
    int8_t s[BLOCK_SYMS];
    blockSymbols(l, DATA_START + BLOCK_SYMS * i, s);

    if (i == 0) {
        p25_trellis12Decode(s, l->pduHeader);
        if (!p25_crc16Check(l->pduHeader, 12))
            return;
        uint8_t format = l->pduHeader[0] & 0x1F;
        l->pduWanted = l->pduHeader[6] & 0x7F;
        l->pduMbt = (format == 0x17);
        l->length = paddedLength(DATA_START + BLOCK_SYMS * (1u + l->pduWanted));
        return;
    }
    /* MBT data blocks: rate 1/2, like the header */
    if (l->pduMbt && i <= P25_MBT_BLOCKS) {
        p25_trellis12Decode(s, &l->pduBlocks[12 * (i - 1)]);
        if (i == l->pduWanted || i == P25_MBT_BLOCKS) {
            struct p25Event ev;
            memset(&ev, 0, sizeof(ev));
            ev.type = P25_EV_MBT;
            ev.u.mbt.header = l->pduHeader;
            ev.u.mbt.blocks = l->pduBlocks;
            ev.u.mbt.nBlocks = (uint8_t)i;
            emit(l, &ev);
        }
    }
}

static void setLock(struct p25Link *l, bool locked)
{
    if (l->locked == locked)
        return;
    l->locked = locked;
    if (!locked)
        endCall(l);
    struct p25Event ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = P25_EV_LOCK;
    ev.u.lock.locked = locked;
    emit(l, &ev);
}

void p25Link_sync(void *link, const struct p25SyncInfo *s)
{
    struct p25Link *l = (struct p25Link *)link;
    (void)s;
    for (unsigned j = 0; j < P25_SYNC_SYMBOLS; j++)
        l->sym[j] = p25_dibitSym((P25_SYNC >> (2 * (23 - j))) & 3);
    l->inFrame = false;
    l->length = 0;
    l->blocks = 0;
    l->lastBlock = false;
    l->blockBad = false;
    l->pduWanted = 0;
    l->pduMbt = false;
    l->voiceDone = 0;
}

/** The NID is in: what the frame is */
static enum p25SymAnswer nidDone(struct p25Link *l)
{
    uint8_t bits[64];
    for (unsigned i = 0; i < 64; i++)
        bits[i] = dataBit(l, 48 + i);
    uint16_t nac;
    uint8_t duid;
    int errors = p25_decodeNid(bits, &nac, &duid);

    /*
     * The NID read the other way (C4FM or LSM, P25Demod.h): if it decodes
     * with fewer errors, the rest of the frame is read that way too
     */
    struct p25Demod *d = &l->demod;
    for (unsigned i = 0; i < 64; i++) {
        uint8_t b1, b0;
        unsigned at = (48 + i) / 2;
        p25_symBits(d->alt[p25_dataPos(at)], &b1, &b0);
        bits[i] = ((48 + i) & 1) ? b0 : b1;
    }
    uint16_t altNac;
    uint8_t altDuid;
    int altErrors = p25_decodeNid(bits, &altNac, &altDuid);
    if (altErrors >= 0 && (errors < 0 || altErrors < errors)) {
        d->lsm = !d->lsm;
        errors = altErrors;
        nac = altNac;
        duid = altDuid;
        for (unsigned k = P25_SYNC_SYMBOLS; k <= P25_NID_END; k++)
            l->sym[k] = d->alt[k];
    }
    if (d->lsm)
        l->lsmFrames++;

    if (errors < 0) {
        l->badFramesTotal++;
        if (++l->badFrames >= P25_LINK_BAD_FRAMES)
            setLock(l, false);
        return P25_SYM_LOST;
    }
    l->badFrames = 0;
    l->goodFrames++;
    d->polarityKnown = true;
    l->nac = nac;
    l->nacKnown = true;
    l->duid = duid;
    l->inFrame = true;
    setLock(l, true);
    float e = p25Demod_frameError(&l->demod);
    l->error = (l->goodFrames == 1) ? e : 0.9f * l->error + 0.1f * e;

    l->control = (duid == P25_DUID_TSDU);
    if (duid != P25_DUID_LDU1 && duid != P25_DUID_LDU2 && duid != P25_DUID_HDU
        && duid != P25_DUID_TDU && duid != P25_DUID_TDULC && l->active
        && ++l->idleFrames >= P25_LINK_CALL_TIMEOUT)
        endCall(l);

    switch (duid) {
        case P25_DUID_HDU:
            /* A new call's header: one on before has ended */
            endCall(l);
            callFrame(l, true);
            l->length = P25_HDU_SYMBOLS;
            break;
        case P25_DUID_LDU1:
        case P25_DUID_LDU2:
            callFrame(l, false);
            l->length = P25_LDU_SYMBOLS;
            break;
        case P25_DUID_TDU:
            l->length = P25_TDU_SYMBOLS;
            break;
        case P25_DUID_TDULC:
            l->length = P25_TDULC_SYMBOLS;
            break;
        default:
            l->length = 0;
            break;
    }
    return P25_SYM_MORE;
}

enum p25SymAnswer p25Link_symbol(void *link, unsigned k, int8_t value)
{
    struct p25Link *l = (struct p25Link *)link;

    if (k < P25_FRAME_MAX)
        l->sym[k] = value;
    if (k < P25_NID_END)
        return P25_SYM_MORE;
    if (k == P25_NID_END)
        return nidDone(l);
    if (!l->inFrame)
        return P25_SYM_LOST;

    switch (l->duid) {
        case P25_DUID_HDU:
            if (k == P25_HDU_SYMBOLS - 1) {
                hduEnd(l);
                return P25_SYM_END;
            }
            return P25_SYM_MORE;

        case P25_DUID_LDU1:
        case P25_DUID_LDU2:
            if (l->voiceDone < P25_LDU_VOICE && k == voiceEnd[l->voiceDone])
                voiceFrame(l, l->voiceDone++);
            if (k == P25_LDU_SYMBOLS - 1) {
                lduEnd(l);
                return P25_SYM_END;
            }
            return P25_SYM_MORE;

        case P25_DUID_TDU:
            if (k == P25_TDU_SYMBOLS - 1) {
                endCall(l);
                return P25_SYM_END;
            }
            return P25_SYM_MORE;

        case P25_DUID_TDULC:
            if (k == P25_TDULC_SYMBOLS - 1) {
                tdulcEnd(l);
                return P25_SYM_END;
            }
            return P25_SYM_MORE;

        case P25_DUID_TSDU:
            if (!l->lastBlock && l->blocks < MAX_BLOCKS
                && k == blockEnd(l->blocks)) {
                tsduBlock(l, l->blocks);
                l->blocks++;
                if (l->lastBlock || l->blocks == MAX_BLOCKS)
                    l->length =
                        paddedLength(DATA_START + BLOCK_SYMS * l->blocks);
            }
            if (l->length != 0 && k >= l->length - 1)
                return P25_SYM_END;
            /* A block's CRC wrong: whether it was the last is not known */
            return (l->blockBad && !l->lastBlock) ? P25_SYM_OPEN : P25_SYM_MORE;

        case P25_DUID_PDU:
            if (l->blocks <= P25_MBT_BLOCKS && k == blockEnd(l->blocks)
                && (l->blocks == 0 || l->blocks <= l->pduWanted)) {
                pduBlock(l, l->blocks);
                l->blocks++;
            }
            if (l->length != 0 && k >= l->length - 1)
                return P25_SYM_END;
            return (l->length != 0) ? P25_SYM_MORE : P25_SYM_OPEN;

        default:
            return P25_SYM_LOST;
    }
}

/** No sync for this long and the lock goes (a fade), samples at 48 kHz */
#define LOCK_HOLD_SAMPLES (P25_DEMOD_IN_RATE * 2 / 5)

void p25Link_init(struct p25Link *l, p25LinkEventFn onEvent, void *user)
{
    initTables();
    memset(l, 0, sizeof(*l));
    l->onEvent = onEvent;
    l->user = user;
    p25Demod_init(&l->demod, p25Link_sync, p25Link_symbol, l);
}

void p25Link_reset(struct p25Link *l)
{
    setLock(l, false);
    endCall(l);
    p25Demod_reset(&l->demod);
    l->inFrame = false;
    l->badFrames = 0;
    l->idleFrames = 0;
    l->nHeld = 0;
    l->control = false;
    l->nacKnown = false;
    l->unlocked = 0;
}

void p25Link_process(struct p25Link *l, const int16_t *samples, unsigned n)
{
    p25Demod_process(&l->demod, samples, n);

    /* The lock holds through a short fade: the demodulator looks for the
     * sync again meanwhile */
    if (p25Demod_locked(&l->demod)) {
        l->unlocked = 0;
    } else if (l->locked) {
        l->unlocked += n;
        if (l->unlocked >= LOCK_HOLD_SAMPLES)
            setLock(l, false);
    }
}
