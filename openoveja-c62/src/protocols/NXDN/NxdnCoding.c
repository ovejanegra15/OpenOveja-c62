/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <string.h>
#include "protocols/NXDN/NxdnCoding.h"
#if defined(__has_include)
#if __has_include("hwconfig.h")
#include "hwconfig.h" /* CONFIG_DMR_SECTION */
#endif
#endif

/* The decoder's buffers: in the large slow memory where there is one */
#ifdef CONFIG_DMR_SECTION
#define BIG_BUFFER __attribute__((section(CONFIG_DMR_SECTION)))
#else
#define BIG_BUFFER
#endif

/*
 * The scrambling sequence, one bit for each frame bit, first bit in the high
 * bit of the first byte: only sign bits are set. The PN9 sequence of NXDN TS
 * 1-A, as MMDVMHost has it (NXDNControl.cpp).
 */
static const uint8_t scrambler[48] = {
    0x00, 0x00, 0x00, 0x82, 0xA0, 0x88, 0x8A, 0x00, 0xA2, 0xA8, 0x82, 0x8A,
    0x82, 0x02, 0x20, 0x08, 0x8A, 0x20, 0xAA, 0xA2, 0x82, 0x08, 0x22, 0x8A,
    0xAA, 0x08, 0x28, 0x88, 0x28, 0x28, 0x00, 0x0A, 0x02, 0x82, 0x20, 0x28,
    0x82, 0x2A, 0xAA, 0x20, 0x22, 0x80, 0xA8, 0x8A, 0x08, 0xA0, 0xAA, 0x02,
};

/* The FSW, 0xCDF59: -3 +1 -3 +3 -3 -3 +3 +3 -1 +3 */
#define FSW_WORD 0xCDF59u

#define SACCH_DATA 26
#define SACCH_IN 36 /* With the CRC and the tail */
#define FACCH1_DATA 80
#define FACCH1_IN 96
#define CAC_CHECKED 171 /* Data and CRC-16 */
#define CAC_IN 175
#define MAX_IN CAC_IN

/* Puncturing: which coded bits of each period were not sent */
#define SACCH_PERIOD 6
#define SACCH_DROP (1u << 5)
#define FACCH1_PERIOD 4
#define FACCH1_DROP (1u << 1)
#define CAC_PERIOD 14
#define CAC_DROP ((1u << 3) | (1u << 11))

static inline unsigned getBit(const uint8_t *p, unsigned i)
{
    return (p[i >> 3] >> (7 - (i & 7))) & 1;
}

static inline void putBit(uint8_t *p, unsigned i, unsigned b)
{
    if (b)
        p[i >> 3] |= (uint8_t)(0x80 >> (i & 7));
    else
        p[i >> 3] &= (uint8_t) ~(0x80 >> (i & 7));
}

void nxdn_scramble(uint8_t bits[384])
{
    for (unsigned i = 0; i < 384; i++)
        bits[i] ^= (uint8_t)getBit(scrambler, i);
}

void nxdn_putFsw(uint8_t bits[384])
{
    for (unsigned i = 0; i < 20; i++)
        bits[i] = (uint8_t)((FSW_WORD >> (19 - i)) & 1);
}

uint8_t nxdn_lich(const uint8_t bits[384])
{
    uint8_t lich = 0;
    for (unsigned i = 0; i < 8; i++)
        lich = (uint8_t)((lich << 1) | (bits[NXDN_LICH_AT + 2 * i] & 1));
    return lich;
}

/* The parity bit: even parity over the first four bits (NXDN TS 1-A; the
 * conventional codes MMDVMHost tabulates, and the trunked ones too) */
static bool lichParity(uint8_t lich)
{
    uint8_t top = lich >> 4;
    return ((top ^ (top >> 1) ^ (top >> 2) ^ (top >> 3)) & 1) != 0;
}

bool nxdn_lichValid(uint8_t lich)
{
    return ((lich & 1) != 0) == lichParity(lich);
}

void nxdn_putLich(uint8_t bits[384], uint8_t lich)
{
    lich = (uint8_t)((lich & 0xFE) | (lichParity(lich) ? 1 : 0));
    for (unsigned i = 0; i < 8; i++) {
        bits[NXDN_LICH_AT + 2 * i] = (uint8_t)((lich >> (7 - i)) & 1);
        bits[NXDN_LICH_AT + 2 * i + 1] = 1; /* +3 or -3 */
    }
}

/* CRC-6 (x^6 + x^5 + x^2 + x + 1, start 0x3F) and CRC-12 (x^12 + x^11 + x^3
 * + x^2 + x + 1, start 0xFFF) over packed bits */
static unsigned crc(const uint8_t *in, unsigned n, unsigned width,
                    unsigned poly)
{
    unsigned top = 1u << (width - 1), mask = (1u << width) - 1, c = mask;
    for (unsigned i = 0; i < n; i++) {
        unsigned b = getBit(in, i) ^ ((c & top) ? 1 : 0);
        c = (c << 1) & mask;
        if (b)
            c ^= poly;
    }
    return c & mask;
}

static bool crcOk(const uint8_t *in, unsigned n, unsigned width, unsigned poly)
{
    unsigned want = crc(in, n, width, poly), got = 0;
    for (unsigned i = 0; i < width; i++)
        got = (got << 1) | getBit(in, n + i);
    return want == got;
}

static void putCrc(uint8_t *in, unsigned n, unsigned width, unsigned poly)
{
    unsigned c = crc(in, n, width, poly);
    for (unsigned i = 0; i < width; i++)
        putBit(in, n + i, (c >> (width - 1 - i)) & 1);
}

/*
 * Convolutional code, K = 5: G1 = 1 + D^3 + D^4, G2 = 1 + D + D^2 + D^4.
 * State: the last 4 input bits, the newest in bit 0.
 */
static inline unsigned outputs(unsigned state, unsigned d)
{
    unsigned d1 = state & 1, d2 = (state >> 1) & 1, d3 = (state >> 2) & 1,
             d4 = (state >> 3) & 1;
    unsigned g1 = d ^ d3 ^ d4;
    unsigned g2 = d ^ d1 ^ d2 ^ d4;
    return (g1 << 1) | g2;
}

static void convEncode(const uint8_t *in, unsigned n, uint8_t *coded)
{
    unsigned state = 0;
    for (unsigned i = 0; i < n; i++) {
        unsigned d = getBit(in, i);
        unsigned g = outputs(state, d);
        coded[2 * i] = (uint8_t)(g >> 1);
        coded[2 * i + 1] = (uint8_t)(g & 1);
        state = ((state << 1) | d) & 0xF;
    }
}

/**
 * Viterbi decoder, soft: each coded bit costs its reliability when the
 * path's bit differs from it (0 for a punctured one). Ends in state 0 (the
 * tail).
 *
 * @param coded: 2n coded bits, 0 or 1.
 * @param rel: their reliabilities.
 * @param n: input bits.
 * @param out: n bits, packed.
 */
static void viterbi(const uint8_t *coded, const uint8_t *rel, unsigned n,
                    uint8_t *out)
{
    uint32_t metric[16], next[16];
    /* For each step and new state: the dropped bit. Static: the CAC's is
     * too large for the stack, and only the receive thread decodes */
    static uint16_t from[MAX_IN] BIG_BUFFER;

    for (unsigned s = 0; s < 16; s++)
        metric[s] = (s == 0) ? 0 : 0x0FFFFFFF;

    for (unsigned i = 0; i < n; i++) {
        uint16_t choice = 0;
        for (unsigned ns = 0; ns < 16; ns++) {
            unsigned d = ns & 1;
            uint32_t best = 0xFFFFFFFF;
            unsigned bestX = 0;
            for (unsigned x = 0; x < 2; x++) {
                unsigned os = (ns >> 1) | (x << 3);
                unsigned g = outputs(os, d);
                uint32_t m = metric[os];
                if (((g >> 1) & 1) != coded[2 * i])
                    m += rel[2 * i];
                if ((g & 1) != coded[2 * i + 1])
                    m += rel[2 * i + 1];
                if (m < best) {
                    best = m;
                    bestX = x;
                }
            }
            next[ns] = best;
            choice |= (uint16_t)(bestX << ns);
        }
        from[i] = choice;
        memcpy(metric, next, sizeof(metric));
    }

    unsigned state = 0;
    memset(out, 0, (n + 7) / 8);
    for (unsigned i = n; i-- > 0;) {
        putBit(out, i, state & 1);
        unsigned x = (from[i] >> state) & 1;
        state = (state >> 1) | (x << 3);
    }
}

/**
 * Take a coded field off the frame: deinterleave, put back the punctured
 * bits as erasures, decode.
 *
 * @param rows, cols: interleaver (coded bit i is sent at (i % cols) * rows
 * + i / cols).
 * @param period, drop: of each period of coded bits, those set in drop
 * were not sent.
 */
static void decodeField(const uint8_t *bits, const uint8_t *soft, unsigned at,
                        unsigned sent, unsigned rows, unsigned cols,
                        unsigned period, unsigned drop, unsigned nIn,
                        uint8_t *out)
{
    static uint8_t coded[2 * MAX_IN] BIG_BUFFER, rel[2 * MAX_IN] BIG_BUFFER;
    unsigned k = 0;

    for (unsigned c = 0; c < 2 * nIn; c++) {
        if (((drop >> (c % period)) & 1) || k >= sent) {
            coded[c] = 0;
            rel[c] = 0;
            continue;
        }
        unsigned p = at + (k % cols) * rows + k / cols;
        coded[c] = bits[p] & 1;
        rel[c] = (soft != NULL) ? soft[p] : 255;
        k++;
    }
    viterbi(coded, rel, nIn, out);
}

static void encodeField(uint8_t *bits, unsigned at, unsigned sent,
                        unsigned rows, unsigned cols, unsigned period,
                        unsigned drop, unsigned nIn, const uint8_t *in)
{
    static uint8_t coded[2 * MAX_IN] BIG_BUFFER;
    unsigned k = 0;

    convEncode(in, nIn, coded);
    for (unsigned c = 0; c < 2 * nIn && k < sent; c++) {
        if ((drop >> (c % period)) & 1)
            continue;
        bits[at + (k % cols) * rows + k / cols] = coded[c];
        k++;
    }
}

bool nxdn_sacch(const uint8_t bits[384], const uint8_t *soft, uint8_t out[4])
{
    uint8_t dec[(SACCH_IN + 7) / 8];
    decodeField(bits, soft, NXDN_SACCH_AT, NXDN_SACCH_BITS, 5, 12, SACCH_PERIOD,
                SACCH_DROP, SACCH_IN, dec);
    memset(out, 0, 4);
    for (unsigned i = 0; i < SACCH_DATA; i++)
        putBit(out, i, getBit(dec, i));
    return crcOk(dec, SACCH_DATA, 6, 0x27);
}

void nxdn_putSacch(uint8_t bits[384], const uint8_t in[4])
{
    uint8_t buf[(SACCH_IN + 7) / 8];
    memset(buf, 0, sizeof(buf));
    for (unsigned i = 0; i < SACCH_DATA; i++)
        putBit(buf, i, getBit(in, i));
    putCrc(buf, SACCH_DATA, 6, 0x27);
    encodeField(bits, NXDN_SACCH_AT, NXDN_SACCH_BITS, 5, 12, SACCH_PERIOD,
                SACCH_DROP, SACCH_IN, buf);
}

bool nxdn_facch1(const uint8_t bits[384], const uint8_t *soft, unsigned at,
                 uint8_t out[10])
{
    uint8_t dec[FACCH1_IN / 8];
    decodeField(bits, soft, at, NXDN_FACCH1_BITS, 9, 16, FACCH1_PERIOD,
                FACCH1_DROP, FACCH1_IN, dec);
    memcpy(out, dec, 10);
    return crcOk(dec, FACCH1_DATA, 12, 0x80F);
}

void nxdn_putFacch1(uint8_t bits[384], unsigned at, const uint8_t in[10])
{
    uint8_t buf[FACCH1_IN / 8];
    memset(buf, 0, sizeof(buf));
    memcpy(buf, in, 10);
    putCrc(buf, FACCH1_DATA, 12, 0x80F);
    encodeField(bits, at, NXDN_FACCH1_BITS, 9, 16, FACCH1_PERIOD, FACCH1_DROP,
                FACCH1_IN, buf);
}

/*
 * The CAC's CRC-16 (x^16 + x^12 + x^5 + 1), as DSD-FME checks it
 * (nxdn_deperm.c, crc16cac(), ISC licence): the bits shifted in from the
 * bottom of the register, which starts at 0xC3EE; over the data and the
 * CRC, the register ends at 0xFFFF.
 */
static unsigned cacCrcRun(unsigned crc, const uint8_t *in, unsigned from,
                          unsigned n)
{
    for (unsigned i = from; i < from + n; i++) {
        unsigned b = (in != NULL) ? getBit(in, i) : 0;
        crc = ((crc << 1) | b) & 0x1FFFF;
        if (crc & 0x10000)
            crc = (crc & 0xFFFF) ^ 0x1021;
    }
    return crc;
}

bool nxdn_cac(const uint8_t bits[384], const uint8_t *soft,
              uint8_t out[NXDN_CAC_BYTES])
{
    uint8_t dec[(CAC_IN + 7) / 8];
    decodeField(bits, soft, NXDN_CAC_AT, NXDN_CAC_BITS, 25, 12, CAC_PERIOD,
                CAC_DROP, CAC_IN, dec);
    memset(out, 0, NXDN_CAC_BYTES);
    for (unsigned i = 0; i < NXDN_CAC_DATA; i++)
        putBit(out, i, getBit(dec, i));
    return cacCrcRun(0xC3EE, dec, 0, CAC_CHECKED) == 0xFFFF;
}

void nxdn_putCac(uint8_t bits[384], const uint8_t in[NXDN_CAC_BYTES])
{
    uint8_t buf[(CAC_IN + 7) / 8];
    memset(buf, 0, sizeof(buf));
    for (unsigned i = 0; i < NXDN_CAC_DATA; i++)
        putBit(buf, i, getBit(in, i));
    /* The 16 bits that bring the register to 0xFFFF: the data's register
     * shifted on by 16 zeros, inverted */
    unsigned r = cacCrcRun(cacCrcRun(0xC3EE, buf, 0, NXDN_CAC_DATA), NULL, 0,
                           16);
    r ^= 0xFFFF;
    for (unsigned i = 0; i < 16; i++)
        putBit(buf, NXDN_CAC_DATA + i, (r >> (15 - i)) & 1);
    encodeField(bits, NXDN_CAC_AT, NXDN_CAC_BITS, 25, 12, CAC_PERIOD, CAC_DROP,
                CAC_IN, buf);
}
