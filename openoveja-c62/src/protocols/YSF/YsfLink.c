/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <string.h>
#include "protocols/conv.h"
#include "protocols/P25/P25Coding.h"
#include "protocols/YSF/YsfLink.h"

#define FICH_AT 40
#define PAYLOAD_AT 240
#define BLOCK_BITS 144

static const struct convCode code = { 5, 0x13, 0x1D };

static const uint8_t whitening[20] = { 0x93, 0xD7, 0x51, 0x21, 0x9C,
                                       0x2F, 0x6C, 0xD0, 0xEF, 0x0F,
                                       0xF8, 0x3D, 0xF1, 0x73, 0x20,
                                       0x94, 0xED, 0x1E, 0x7C, 0xD8 };

/* Sync 0xD471C9634D, MSB first */
static const uint8_t sync[5] = { 0xD4, 0x71, 0xC9, 0x63, 0x4D };

/* Scratch, one decode at a time */
static uint8_t in[2 * CONV_MAX_STEPS], out[CONV_MAX_STEPS];

static uint16_t crc162(const uint8_t *d, unsigned n)
{
    uint16_t crc = 0;
    for (unsigned i = 0; i < n; i++) {
        crc ^= (uint16_t)d[i] << 8;
        for (int b = 0; b < 8; b++)
            crc = (crc & 0x8000) ? (uint16_t)((crc << 1) ^ 0x1021)
                                 : (uint16_t)(crc << 1);
    }
    return (uint16_t)~crc;
}

/** CRC over len bytes, the last two the CRC, high byte first */
static bool crcOk(const uint8_t *d, unsigned len)
{
    uint16_t c = crc162(d, len - 2);
    return d[len - 2] == (c >> 8) && d[len - 1] == (c & 0xFF);
}

static void crcAdd(uint8_t *d, unsigned len)
{
    uint16_t c = crc162(d, len - 2);
    d[len - 2] = (uint8_t)(c >> 8);
    d[len - 1] = (uint8_t)c;
}

static void bytesToBits(const uint8_t *b, unsigned nbits, uint8_t *bits)
{
    for (unsigned i = 0; i < nbits; i++)
        bits[i] = (b[i / 8] >> (7 - i % 8)) & 1;
}

static void bitsToBytes(const uint8_t *bits, unsigned nbits, uint8_t *b)
{
    memset(b, 0, (nbits + 7) / 8);
    for (unsigned i = 0; i < nbits; i++)
        if (bits[i])
            b[i / 8] |= (uint8_t)(0x80 >> (i % 8));
}

/*
 * The convolutional channels: pairs of coded bits spread with stride 40
 * over rows of `rows` pairs (rows 5 for the FICH and the mode 2 data
 * channel, 9 for the 72 bit data channel). pos(i) gives where pair i is
 * in the channel's own bits.
 */
static unsigned pairAt(unsigned i, unsigned rows)
{
    return 40 * (i % rows) + 2 * (i / rows);
}

/** Channel bit k (of the data channel's bits) in the frame */
typedef unsigned (*chanPos)(unsigned k);

static unsigned fichPos(unsigned k)
{
    return FICH_AT + k;
}

static unsigned dch40Pos(unsigned k)
{
    return PAYLOAD_AT + (k / 40) * BLOCK_BITS + k % 40;
}

static unsigned dch72Pos(unsigned k)
{
    return PAYLOAD_AT + (k / 72) * BLOCK_BITS + k % 72;
}

/** Viterbi over `steps` pairs; nbits bytes' worth of bits out */
static bool convRead(const uint8_t *bits, chanPos pos, unsigned rows,
                     unsigned steps, uint8_t *bytes, unsigned nbytes)
{
    for (unsigned i = 0; i < steps; i++) {
        unsigned n = pairAt(i, rows);
        in[2 * i] = bits[pos(n)] & 1;
        in[2 * i + 1] = bits[pos(n + 1)] & 1;
    }
    if (conv_decode(&code, in, steps, out) < 0)
        return false;
    bitsToBytes(out, nbytes * 8, bytes);
    return true;
}

static void convWrite(const uint8_t *bytes, unsigned nbytes, uint8_t *bits,
                      chanPos pos, unsigned rows, unsigned steps)
{
    memset(out, 0, steps);
    bytesToBits(bytes, nbytes * 8, out);
    conv_encode(&code, out, steps, in);
    for (unsigned i = 0; i < steps; i++) {
        unsigned n = pairAt(i, rows);
        bits[pos(n)] = in[2 * i];
        bits[pos(n + 1)] = in[2 * i + 1];
    }
}

bool ysf_decodeFich(const uint8_t *bits, struct ysfFich *f)
{
    uint8_t g[12];
    if (!convRead(bits, fichPos, 5, 100, g, 12))
        return false;

    uint16_t w[4];
    for (int i = 0; i < 4; i++) {
        const uint8_t *p = &g[3 * i];
        uint32_t c = ((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 8) | p[2];
        if (p25_golay24Decode(c, &w[i]) < 0)
            return false;
    }

    uint8_t b[6];
    b[0] = (uint8_t)(w[0] >> 4);
    b[1] = (uint8_t)(((w[0] << 4) & 0xF0) | ((w[1] >> 8) & 0x0F));
    b[2] = (uint8_t)w[1];
    b[3] = (uint8_t)(w[2] >> 4);
    b[4] = (uint8_t)(((w[2] << 4) & 0xF0) | ((w[3] >> 8) & 0x0F));
    b[5] = (uint8_t)w[3];
    if (!crcOk(b, 6))
        return false;

    f->fi = (b[0] >> 6) & 3;
    f->cs = (b[0] >> 4) & 3;
    f->cm = (b[0] >> 2) & 3;
    f->bn = b[0] & 3;
    f->bt = (b[1] >> 6) & 3;
    f->fn = (b[1] >> 3) & 7;
    f->ft = b[1] & 7;
    f->dev = (b[2] & 0x40) != 0;
    f->mr = (b[2] >> 3) & 7;
    f->dt = b[2] & 3;
    f->dgid = b[3] & 0x7F;
    return true;
}

void ysf_encodeFich(const struct ysfFich *f, uint8_t *bits)
{
    uint8_t b[6] = { 0 };
    b[0] = (uint8_t)((f->fi & 3) << 6 | (f->cs & 3) << 4 | (f->cm & 3) << 2
                     | (f->bn & 3));
    b[1] = (uint8_t)((f->bt & 3) << 6 | (f->fn & 7) << 3 | (f->ft & 7));
    b[2] = (uint8_t)((f->dev ? 0x40 : 0) | (f->mr & 7) << 3 | (f->dt & 3));
    b[3] = f->dgid & 0x7F;
    crcAdd(b, 6);

    uint16_t w[4];
    w[0] = (uint16_t)(b[0] << 4 | b[1] >> 4);
    w[1] = (uint16_t)((b[1] & 0x0F) << 8 | b[2]);
    w[2] = (uint16_t)(b[3] << 4 | b[4] >> 4);
    w[3] = (uint16_t)((b[4] & 0x0F) << 8 | b[5]);

    uint8_t g[12];
    for (int i = 0; i < 4; i++) {
        uint32_t c = p25_golay24Encode(w[i]);
        g[3 * i] = (uint8_t)(c >> 16);
        g[3 * i + 1] = (uint8_t)(c >> 8);
        g[3 * i + 2] = (uint8_t)c;
    }
    convWrite(g, 12, bits, fichPos, 5, 100);
}

bool ysf_decodeVd2Data(const uint8_t *bits, uint8_t data[10])
{
    uint8_t b[12];
    if (!convRead(bits, dch40Pos, 5, 100, b, 12) || !crcOk(b, 12))
        return false;
    for (int i = 0; i < 10; i++)
        data[i] = b[i] ^ whitening[i];
    return true;
}

void ysf_encodeVd2Data(const uint8_t data[10], uint8_t *bits)
{
    uint8_t b[12];
    for (int i = 0; i < 10; i++)
        b[i] = data[i] ^ whitening[i];
    crcAdd(b, 12);
    convWrite(b, 12, bits, dch40Pos, 5, 100);
}

bool ysf_decodeData20(const uint8_t *bits, uint8_t data[20])
{
    uint8_t b[22];
    if (!convRead(bits, dch72Pos, 9, 180, b, 22) || !crcOk(b, 22))
        return false;
    for (int i = 0; i < 20; i++)
        data[i] = b[i] ^ whitening[i];
    return true;
}

void ysf_encodeData20(const uint8_t data[20], uint8_t *bits)
{
    uint8_t b[22];
    for (int i = 0; i < 20; i++)
        b[i] = data[i] ^ whitening[i];
    crcAdd(b, 22);
    convWrite(b, 22, bits, dch72Pos, 9, 180);
}

/* Voice channel bit i (of 104) is block bit 40 + vchPos(i) */
static unsigned vchPos(unsigned i)
{
    return 4 * (i % 26) + i / 26;
}

static uint8_t whiteBit(unsigned i)
{
    return (whitening[i / 8] >> (7 - i % 8)) & 1;
}

unsigned ysf_vd2Voice(const uint8_t *bits, unsigned block, uint8_t ambe[49])
{
    const uint8_t *b = bits + PAYLOAD_AT + block * BLOCK_BITS + 40;
    uint8_t v[104];
    for (unsigned i = 0; i < 104; i++)
        v[i] = (b[vchPos(i)] & 1) ^ whiteBit(i);

    unsigned bad = 0;
    for (unsigned i = 0; i < 27; i++) {
        unsigned s = v[3 * i] + v[3 * i + 1] + v[3 * i + 2];
        ambe[i] = s >= 2;
        if (s == 1 || s == 2)
            bad++;
    }
    for (unsigned i = 0; i < 22; i++)
        ambe[27 + i] = v[81 + i];
    return bad;
}

void ysf_encodeVd2Voice(const uint8_t ambe[49], unsigned block, uint8_t *bits)
{
    uint8_t *b = bits + PAYLOAD_AT + block * BLOCK_BITS + 40;
    uint8_t v[104] = { 0 };
    for (unsigned i = 0; i < 27; i++)
        v[3 * i] = v[3 * i + 1] = v[3 * i + 2] = ambe[i] & 1;
    for (unsigned i = 0; i < 22; i++)
        v[81 + i] = ambe[27 + i] & 1;
    for (unsigned i = 0; i < 104; i++)
        b[vchPos(i)] = v[i] ^ whiteBit(i);
}

void ysf_encodeSync(uint8_t *bits)
{
    bytesToBits(sync, 40, bits);
}

void ysf_callsign(const uint8_t *in, char out[YSF_CALLSIGN_LEN + 1])
{
    int n = 0;
    for (int i = 0; i < YSF_CALLSIGN_LEN; i++)
        out[n++] = (in[i] >= 0x20 && in[i] < 0x7F) ? (char)in[i] : ' ';
    while (n > 0 && (out[n - 1] == ' ' || out[n - 1] == '*'))
        n--;
    out[n] = '\0';
}
