/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenOveja-c62 Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <string.h>
#include "protocols/P25/P25Tx.h"

#define DATA_START 56

/** A frame of n symbols: sync, NID, status symbols, the rest null */
static void frameStart(uint16_t nac, uint8_t duid, unsigned n, uint8_t *out)
{
    memset(out, 0, n);
    for (unsigned j = 0; j < P25_SYNC_SYMBOLS; j++)
        out[j] = (uint8_t)((P25_SYNC >> (2 * (23 - j))) & 3);
    for (unsigned k = 35; k < n; k += 36)
        out[k] = P25_TX_STATUS;
    uint8_t nid[64];
    p25_encodeNid(nac, duid, nid);
    for (unsigned i = 0; i < 32; i++)
        out[p25_dataPos(24 + i)] = (uint8_t)((nid[2 * i] << 1)
                                             | nid[2 * i + 1]);
}

/** Data bit i of the frame (status symbols skipped) */
static void putBit(uint8_t *out, unsigned i, uint8_t b)
{
    unsigned p = p25_dataPos(i / 2);
    uint8_t mask = (i & 1) ? 1 : 2;
    out[p] = (uint8_t)(b ? (out[p] | mask) : (out[p] & ~mask));
}

static void putBits(uint8_t *out, unsigned at, uint32_t v, unsigned n)
{
    for (unsigned i = 0; i < n; i++)
        putBit(out, at + i, (uint8_t)((v >> (n - 1 - i)) & 1));
}

static void bytesToHexbits(const uint8_t *in, unsigned n, uint8_t *hb)
{
    for (unsigned h = 0; h < n; h++) {
        uint8_t v = 0;
        for (unsigned b = 0; b < 6; b++) {
            unsigned i = 6 * h + b;
            v = (uint8_t)((v << 1) | ((in[i / 8] >> (7 - i % 8)) & 1));
        }
        hb[h] = v;
    }
}

static void putSymbols(uint8_t *out, unsigned at, const int8_t *sym, unsigned n)
{
    for (unsigned j = 0; j < n; j++) {
        int8_t v = sym[j];
        uint8_t d = (v > 2 * P25_SYM_UNIT)  ? 1 :
                    (v > 0)                 ? 0 :
                    (v > -2 * P25_SYM_UNIT) ? 2 :
                                              3;
        out[p25_dataPos(at + j)] = d;
    }
}

void p25Tx_lcGroup(uint16_t tg, uint32_t src, uint8_t opts, uint8_t lc[9])
{
    memset(lc, 0, 9);
    lc[0] = 0x00;
    lc[1] = 0x00;
    lc[2] = opts;
    lc[4] = (uint8_t)(tg >> 8);
    lc[5] = (uint8_t)tg;
    lc[6] = (uint8_t)(src >> 16);
    lc[7] = (uint8_t)(src >> 8);
    lc[8] = (uint8_t)src;
}

void p25Tx_lcUnit(uint32_t dst, uint32_t src, uint8_t opts, uint8_t lc[9])
{
    memset(lc, 0, 9);
    lc[0] = 0x03;
    lc[2] = opts;
    lc[3] = (uint8_t)(dst >> 16);
    lc[4] = (uint8_t)(dst >> 8);
    lc[5] = (uint8_t)dst;
    lc[6] = (uint8_t)(src >> 16);
    lc[7] = (uint8_t)(src >> 8);
    lc[8] = (uint8_t)src;
}

unsigned p25Tx_hdu(uint16_t nac, uint16_t tg, uint8_t mfid,
                   const struct p25TxCrypt *crypt, uint8_t *out)
{
    frameStart(nac, P25_DUID_HDU, P25_HDU_SYMBOLS, out);
    uint8_t h[15];
    memset(h, 0, sizeof(h));
    if (crypt != NULL) {
        memcpy(h, crypt->mi, 9);
        h[10] = crypt->algId;
        h[11] = (uint8_t)(crypt->keyId >> 8);
        h[12] = (uint8_t)crypt->keyId;
    } else {
        h[10] = P25_ALG_CLEAR;
    }
    h[9] = mfid;
    h[13] = (uint8_t)(tg >> 8);
    h[14] = (uint8_t)tg;
    uint8_t hb[36];
    bytesToHexbits(h, 20, hb);
    p25_rsEncode(hb, 36, 20);
    for (unsigned i = 0; i < 36; i++)
        putBits(out, 2 * DATA_START + 18 * i, p25_golay18Encode(hb[i]), 18);
    return P25_HDU_SYMBOLS;
}

static const uint16_t lcAt[6] = { 400, 584, 768, 952, 1136, 1320 };

static unsigned ldu(uint16_t nac, uint8_t duid, const uint8_t hb[24],
                    const uint8_t voice[P25_LDU_VOICE][P25_IMBE_BITS],
                    uint8_t *out)
{
    frameStart(nac, duid, P25_LDU_SYMBOLS, out);
    for (unsigned j = 0; j < P25_LDU_VOICE; j++) {
        for (unsigned i = 0; i < P25_IMBE_BITS; i++)
            putBit(out, p25_lduVoiceAt[j] + p25_imbeInterleave[i], voice[j][i]);
    }
    for (unsigned c = 0; c < 6; c++) {
        for (unsigned w = 0; w < 4; w++)
            putBits(out, lcAt[c] + 10 * w, p25_hamming10Encode(hb[4 * c + w]),
                    10);
    }
    return P25_LDU_SYMBOLS;
}

unsigned p25Tx_ldu1(uint16_t nac, const uint8_t lc[9],
                    const uint8_t voice[P25_LDU_VOICE][P25_IMBE_BITS],
                    uint8_t *out)
{
    uint8_t hb[24];
    bytesToHexbits(lc, 12, hb);
    p25_rsEncode(hb, 24, 12);
    return ldu(nac, P25_DUID_LDU1, hb, voice, out);
}

unsigned p25Tx_ldu2(uint16_t nac, const struct p25TxCrypt *crypt,
                    const uint8_t voice[P25_LDU_VOICE][P25_IMBE_BITS],
                    uint8_t *out)
{
    uint8_t es[12];
    memset(es, 0, sizeof(es));
    if (crypt != NULL) {
        memcpy(es, crypt->mi, 9);
        es[9] = crypt->algId;
        es[10] = (uint8_t)(crypt->keyId >> 8);
        es[11] = (uint8_t)crypt->keyId;
    } else {
        es[9] = P25_ALG_CLEAR;
    }
    uint8_t hb[24];
    bytesToHexbits(es, 16, hb);
    p25_rsEncode(hb, 24, 16);
    return ldu(nac, P25_DUID_LDU2, hb, voice, out);
}

void p25Tx_silence(uint8_t voice[P25_IMBE_BITS])
{
    /*
     * Silence (zero samples) through mbelib-neo's IMBE encoder and its FEC
     * (mbe_encodeImbe4400Parms(), mbe_encodeImbe7200x4400Frame()), the
     * codewords c0 to c7 one after the other, each from its first bit
     */
    static const uint8_t bytes[P25_IMBE_BITS / 8] = {
        0x7c, 0x52, 0xd8, 0xfd, 0x71, 0x2e, 0x68, 0xa9, 0x33,
        0x99, 0xcc, 0x2b, 0x15, 0xbb, 0x82, 0x31, 0x15, 0x66,
    };
    for (unsigned i = 0; i < P25_IMBE_BITS; i++)
        voice[i] = (uint8_t)((bytes[i / 8] >> (7 - i % 8)) & 1);
}

void p25TxSpeech_reset(struct p25TxSpeech *s)
{
    s->head = 0;
    s->count = 0;
    s->filling = true;
    s->shortLdus = 0;
}

bool p25TxSpeech_full(const struct p25TxSpeech *s)
{
    return s->count >= P25_TX_SPEECH_MAX;
}

void p25TxSpeech_push(struct p25TxSpeech *s, const uint8_t bits[P25_IMBE_BITS])
{
    if (p25TxSpeech_full(s))
        return;
    uint8_t *f = s->frame[(s->head + s->count) % P25_TX_SPEECH_MAX];
    memset(f, 0, P25_IMBE_BITS / 8);
    for (unsigned i = 0; i < P25_IMBE_BITS; i++)
        if (bits[i] & 1)
            f[i / 8] |= (uint8_t)(0x80 >> (i % 8));
    s->count++;
}

unsigned p25TxSpeech_ldu(struct p25TxSpeech *s, bool last,
                         uint8_t voice[P25_LDU_VOICE][P25_IMBE_BITS])
{
    unsigned n;
    unsigned first = 0; /* The first voice frame with speech */
    unsigned want = P25_LDU_VOICE + (s->filling ? P25_TX_SPEECH_MARGIN : 0);
    if (s->count >= want) {
        n = P25_LDU_VOICE;
        s->filling = false;
    } else if (last) {
        n = (s->count < P25_LDU_VOICE) ? s->count : P25_LDU_VOICE;
    } else {
        /* Short: silence first, the speech at the end, some kept back */
        n = (s->count > P25_TX_SPEECH_MARGIN) ?
                s->count - P25_TX_SPEECH_MARGIN :
                0;
        if (n > P25_LDU_VOICE)
            n = P25_LDU_VOICE;
        first = P25_LDU_VOICE - n;
        /* Speech sent: from here on it must not stop, nine are enough */
        s->filling = (n == 0);
        if (n < P25_LDU_VOICE)
            s->shortLdus++;
    }
    for (unsigned j = 0; j < P25_LDU_VOICE; j++) {
        if (j < first || j >= first + n) {
            p25Tx_silence(voice[j]);
            continue;
        }
        const uint8_t *f = s->frame[s->head];
        for (unsigned i = 0; i < P25_IMBE_BITS; i++)
            voice[j][i] = (uint8_t)((f[i / 8] >> (7 - i % 8)) & 1);
        s->head = (uint8_t)((s->head + 1) % P25_TX_SPEECH_MAX);
        s->count--;
    }
    return n;
}

unsigned p25Tx_preamble(unsigned n, uint8_t *out)
{
    /* Dibit 01 is +3, 11 is -3 */
    for (unsigned k = 0; k < n; k++)
        out[k] = (k & 1) ? 3 : 1;
    return n;
}

unsigned p25Tx_tdu(uint16_t nac, uint8_t *out)
{
    frameStart(nac, P25_DUID_TDU, P25_TDU_SYMBOLS, out);
    return P25_TDU_SYMBOLS;
}

unsigned p25Tx_tdulc(uint16_t nac, const uint8_t lc[9], uint8_t *out)
{
    frameStart(nac, P25_DUID_TDULC, P25_TDULC_SYMBOLS, out);
    uint8_t hb[24];
    bytesToHexbits(lc, 12, hb);
    p25_rsEncode(hb, 24, 12);
    for (unsigned i = 0; i < 12; i++) {
        uint16_t d = (uint16_t)((hb[2 * i] << 6) | hb[2 * i + 1]);
        putBits(out, 2 * DATA_START + 24 * i, p25_golay24Encode(d), 24);
    }
    return P25_TDULC_SYMBOLS;
}

unsigned p25Tx_tsdu(uint16_t nac, const uint8_t (*tsbk)[P25_TSBK_BYTES],
                    unsigned n, uint8_t *out)
{
    if (n < 1)
        n = 1;
    if (n > 3)
        n = 3;
    unsigned last = p25_dataPos(DATA_START + 98 * n - 1);
    unsigned len = (last / 36 + 1) * 36;
    frameStart(nac, P25_DUID_TSDU, len, out);
    for (unsigned b = 0; b < n; b++) {
        uint8_t blk[P25_TSBK_BYTES];
        memcpy(blk, tsbk[b], 10);
        blk[0] = (uint8_t)((blk[0] & 0x7F) | ((b == n - 1) ? 0x80 : 0));
        uint16_t crc = p25_crc16(blk, 10);
        blk[10] = (uint8_t)(crc >> 8);
        blk[11] = (uint8_t)crc;
        int8_t sym[98];
        p25_trellis12Encode(blk, sym);
        putSymbols(out, DATA_START + 98 * b, sym, 98);
    }
    return len;
}
