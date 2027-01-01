/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenOveja-c62 Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <string.h>
#include "protocols/P25/P25Coding.h"

/* GF(64), x^6 + x + 1: alpha^i for i = 0 to 125 (twice round, no modulo
 * after an addition of two logarithms), and the logarithms */
static uint8_t gfExp[126];
static uint8_t gfLog[64];
static bool gfReady;

static void gfInit(void)
{
    if (gfReady)
        return;
    unsigned x = 1;
    for (unsigned i = 0; i < 63; i++) {
        gfExp[i] = (uint8_t)x;
        gfLog[x] = (uint8_t)i;
        x <<= 1;
        if (x & 0x40)
            x ^= 0x43;
    }
    for (unsigned i = 63; i < 126; i++)
        gfExp[i] = gfExp[i - 63];
    gfLog[0] = 0; /* Never used: 0 has none */
    gfReady = true;
}

static inline uint8_t gfMul(uint8_t a, uint8_t b)
{
    if (a == 0 || b == 0)
        return 0;
    return gfExp[gfLog[a] + gfLog[b]];
}

static inline uint8_t gfDiv(uint8_t a, uint8_t b)
{
    if (a == 0)
        return 0;
    return gfExp[gfLog[a] + 63 - gfLog[b]];
}

/** alpha^e, any e >= 0 */
static inline uint8_t gfPow(unsigned e)
{
    return gfExp[e % 63];
}

/*
 * Berlekamp-Massey: the error locator of 2t syndromes S[0] = S_1 ... into
 * lambda[0..t'] (lambda[0] = 1).
 *
 * @return its degree.
 */
static unsigned berlekampMassey(const uint8_t *S, unsigned twoT,
                                uint8_t *lambda, unsigned maxDeg)
{
    uint8_t B[32], T[32];
    unsigned L = 0, m = 1;
    uint8_t b = 1;

    memset(lambda, 0, maxDeg + 1);
    memset(B, 0, sizeof(B));
    lambda[0] = 1;
    B[0] = 1;

    for (unsigned n = 0; n < twoT; n++) {
        uint8_t d = S[n];
        for (unsigned i = 1; i <= L && i <= n && i <= maxDeg; i++)
            d ^= gfMul(lambda[i], S[n - i]);
        if (d == 0) {
            m++;
            continue;
        }
        uint8_t coef = gfDiv(d, b);
        if (2 * L <= n) {
            memcpy(T, lambda, maxDeg + 1);
            for (unsigned i = 0; i + m <= maxDeg; i++)
                lambda[i + m] ^= gfMul(coef, B[i]);
            L = n + 1 - L;
            /* More errors than the locator holds: not correctable */
            if (L > maxDeg)
                return L;
            memcpy(B, T, maxDeg + 1);
            b = d;
            m = 1;
        } else {
            for (unsigned i = 0; i + m <= maxDeg; i++)
                lambda[i + m] ^= gfMul(coef, B[i]);
            m++;
        }
    }
    return L;
}

/* ------------------------------------------------------------------------
 * Network identifier: BCH(63,16,23), generator found as the product of the
 * minimal polynomials of alpha^1 to alpha^22 (the same as OP25's), and
 * the parity bit. The word's first bit sent is the coefficient of x^62.
 */

#define BCH_GEN 0xCD930BDD3B2BULL /* Degree 47 */

static uint64_t bchEncode(uint16_t data)
{
    uint64_t r = (uint64_t)data << 47;
    for (int i = 62; i >= 47; i--) {
        if (r & (1ULL << i))
            r ^= BCH_GEN << (i - 47);
    }
    return ((uint64_t)data << 47) | r;
}

static int popcount64(uint64_t v)
{
    int n = 0;
    while (v) {
        v &= v - 1;
        n++;
    }
    return n;
}

static bool knownDuid(uint8_t duid)
{
    switch (duid) {
        case P25_DUID_HDU:
        case P25_DUID_TDU:
        case P25_DUID_LDU1:
        case P25_DUID_TSDU:
        case P25_DUID_LDU2:
        case P25_DUID_PDU:
        case P25_DUID_TDULC:
            return true;
        default:
            return false;
    }
}

int p25_decodeNid(const uint8_t bits[64], uint16_t *nac, uint8_t *duid)
{
    gfInit();

    uint64_t w = 0;
    for (int i = 0; i < 63; i++)
        w = (w << 1) | (bits[i] & 1);

    /* Syndromes S_1 .. S_22 */
    enum { T = 11 };
    uint8_t S[2 * T];
    bool any = false;
    for (unsigned j = 1; j <= 2 * T; j++) {
        uint8_t s = 0;
        for (unsigned i = 0; i < 63; i++) {
            if (w & (1ULL << i))
                s ^= gfPow(i * j);
        }
        S[j - 1] = s;
        any |= (s != 0);
    }

    uint64_t fixed = w;
    if (any) {
        uint8_t lambda[T + 2];
        unsigned L = berlekampMassey(S, 2 * T, lambda, T + 1);
        if (L > T)
            return -1;
        /* Chien search: an error at x^i where lambda(alpha^-i) = 0 */
        unsigned roots = 0;
        for (unsigned i = 0; i < 63; i++) {
            uint8_t v = 0;
            for (unsigned k = 0; k <= L; k++)
                v ^= gfMul(lambda[k], gfPow((63 - i) * k));
            if (v == 0) {
                fixed ^= 1ULL << i;
                roots++;
            }
        }
        if (roots != L)
            return -1;
    }

    uint16_t data = (uint16_t)(fixed >> 47);
    if (bchEncode(data) != fixed)
        return -1;
    int errors = popcount64(w ^ fixed);
    if (errors > P25_NID_MAX_ERRORS)
        return -1;

    uint8_t d = data & 0xF;
    if (!knownDuid(d))
        return -1;
    /*
     * The last bit is 1 for LDUs only: not checked, a bit error there
     * would cost a voice frame's LDU for nothing (the BCH code says
     * enough)
     */
    *nac = data >> 4;
    *duid = d;
    return errors;
}

void p25_encodeNid(uint16_t nac, uint8_t duid, uint8_t bits[64])
{
    uint16_t data = (uint16_t)(((nac & 0xFFF) << 4) | (duid & 0xF));
    uint64_t w = bchEncode(data);
    for (int i = 0; i < 63; i++)
        bits[i] = (uint8_t)((w >> (62 - i)) & 1);
    bits[63] = (duid == P25_DUID_LDU1 || duid == P25_DUID_LDU2) ? 1 : 0;
}

/* ------------------------------------------------------------------------
 * Golay(23,12) with g(x) = 0xC75, extended with an even parity bit
 */

#define GOLAY_GEN 0xC75

static uint32_t golayRem(uint32_t v)
{
    for (int i = 22; i >= 11; i--) {
        if (v & (1u << i))
            v ^= (uint32_t)GOLAY_GEN << (i - 11);
    }
    return v & 0x7FF;
}

static int parity32(uint32_t v)
{
    v ^= v >> 16;
    v ^= v >> 8;
    v ^= v >> 4;
    v ^= v >> 2;
    v ^= v >> 1;
    return (int)(v & 1);
}

uint32_t p25_golay24Encode(uint16_t data)
{
    uint32_t c = ((uint32_t)(data & 0xFFF) << 11);
    c |= golayRem(c);
    return (c << 1) | (uint32_t)parity32(c);
}

int p25_golay24Decode(uint32_t code, uint16_t *data)
{
    static uint16_t single[23];
    static bool ready;
    if (!ready) {
        for (int i = 0; i < 23; i++)
            single[i] = (uint16_t)golayRem(1u << i);
        ready = true;
    }

    uint32_t c = (code >> 1) & 0x7FFFFF;
    uint32_t s = golayRem(c);
    uint32_t e = 0;
    int w = 0;

    if (s != 0) {
        bool found = false;
        for (int i = 0; i < 23 && !found; i++) {
            if (s == single[i]) {
                e = 1u << i;
                w = 1;
                found = true;
            }
        }
        for (int i = 0; i < 23 && !found; i++) {
            for (int j = i + 1; j < 23 && !found; j++) {
                uint32_t sij = single[i] ^ single[j];
                if (s == sij) {
                    e = (1u << i) | (1u << j);
                    w = 2;
                    found = true;
                    break;
                }
                for (int k = j + 1; k < 23; k++) {
                    if (s == (sij ^ single[k])) {
                        e = (1u << i) | (1u << j) | (1u << k);
                        w = 3;
                        found = true;
                        break;
                    }
                }
            }
        }
        if (!found)
            return -1;
    }

    c ^= e;
    /* The parity bit: wrong after 3 errors corrected means 4 */
    if (parity32(c) != (int)(code & 1)) {
        if (w == 3)
            return -1;
        w++;
    }
    *data = (uint16_t)(c >> 11);
    return w;
}

uint32_t p25_golay18Encode(uint8_t data)
{
    return p25_golay24Encode(data & 0x3F) & 0x3FFFF;
}

int p25_golay18Decode(uint32_t code, uint8_t *data)
{
    uint16_t d;
    int e = p25_golay24Decode(code & 0x3FFFF, &d);
    if (e < 0 || (d & 0xFC0) != 0)
        return -1;
    *data = (uint8_t)d;
    return e;
}

/* ------------------------------------------------------------------------
 * Hamming(10,6,3): d0..d5 data (d0 first sent), p0..p3
 */

static uint8_t hamming10Parity(uint8_t data)
{
    uint8_t d[6];
    for (int i = 0; i < 6; i++)
        d[i] = (data >> (5 - i)) & 1;
    uint8_t p0 = d[0] ^ d[1] ^ d[2] ^ d[5];
    uint8_t p1 = d[0] ^ d[1] ^ d[3] ^ d[5];
    uint8_t p2 = d[0] ^ d[2] ^ d[3] ^ d[4];
    uint8_t p3 = d[1] ^ d[2] ^ d[3] ^ d[4];
    return (uint8_t)((p0 << 3) | (p1 << 2) | (p2 << 1) | p3);
}

uint16_t p25_hamming10Encode(uint8_t data)
{
    data &= 0x3F;
    return (uint16_t)((data << 4) | hamming10Parity(data));
}

int p25_hamming10Decode(uint16_t code, uint8_t *data)
{
    uint8_t d = (code >> 4) & 0x3F;
    uint8_t s = hamming10Parity(d) ^ (code & 0xF);
    if (s == 0) {
        *data = d;
        return 0;
    }
    /* Syndrome (p0 p1 p2 p3) of an error in each data bit */
    static const uint8_t dataSyn[6] = { 0xE, 0xD, 0xB, 0x7, 0x3, 0xC };
    for (int i = 0; i < 6; i++) {
        if (s == dataSyn[i]) {
            *data = d ^ (uint8_t)(1 << (5 - i));
            return 1;
        }
    }
    /* A single parity bit: the data is right */
    if (s == 8 || s == 4 || s == 2 || s == 1) {
        *data = d;
        return 1;
    }
    *data = d;
    return -1;
}

/* ------------------------------------------------------------------------
 * Reed-Solomon over GF(64)
 */

void p25_rsEncode(uint8_t *hexbits, unsigned n, unsigned k)
{
    gfInit();
    unsigned np = n - k;
    uint8_t g[40];

    /* g(x) = (x + alpha^1) ... (x + alpha^np), g[0] the highest degree */
    memset(g, 0, sizeof(g));
    g[0] = 1;
    for (unsigned j = 1; j <= np; j++) {
        uint8_t a = gfPow(j);
        for (unsigned i = j; i > 0; i--)
            g[i] ^= gfMul(g[i - 1], a);
    }

    uint8_t r[40];
    memset(r, 0, sizeof(r));
    for (unsigned i = 0; i < k; i++) {
        uint8_t f = (hexbits[i] & 0x3F) ^ r[0];
        memmove(r, r + 1, np - 1);
        r[np - 1] = 0;
        if (f != 0) {
            for (unsigned j = 0; j < np; j++)
                r[j] ^= gfMul(f, g[j + 1]);
        }
    }
    memcpy(&hexbits[k], r, np);
}

int p25_rsDecode(uint8_t *hexbits, unsigned n, unsigned k)
{
    gfInit();
    unsigned np = n - k;
    unsigned t = np / 2;
    uint8_t S[40];
    bool any = false;

    /* S_j = c(alpha^j), hexbit i the coefficient of x^(n-1-i) */
    for (unsigned j = 1; j <= np; j++) {
        uint8_t s = 0;
        for (unsigned i = 0; i < n; i++) {
            uint8_t c = hexbits[i] & 0x3F;
            if (c != 0)
                s ^= gfMul(c, gfPow(j * (n - 1 - i)));
        }
        S[j - 1] = s;
        any |= (s != 0);
    }
    if (!any)
        return 0;

    uint8_t lambda[24];
    unsigned L = berlekampMassey(S, np, lambda, t + 1);
    if (L > t)
        return -1;

    /* Omega(x) = S(x) lambda(x) mod x^np */
    uint8_t omega[40];
    for (unsigned i = 0; i < np; i++) {
        uint8_t v = 0;
        for (unsigned j = 0; j <= i && j <= L; j++)
            v ^= gfMul(lambda[j], S[i - j]);
        omega[i] = v;
    }

    /* Chien search over the positions sent, and Forney (first root
     * alpha^1: the magnitude is omega(X^-1) / lambda'(X^-1)) */
    unsigned found = 0;
    for (unsigned i = 0; i < n; i++) {
        unsigned e = n - 1 - i;
        unsigned inv = (63 - (e % 63)) % 63; /* log of X^-1 */
        uint8_t v = 0;
        for (unsigned j = 0; j <= L; j++)
            v ^= gfMul(lambda[j], gfPow(inv * j));
        if (v != 0)
            continue;
        uint8_t num = 0;
        for (unsigned j = 0; j < np; j++)
            num ^= gfMul(omega[j], gfPow(inv * j));
        uint8_t den = 0;
        for (unsigned j = 1; j <= L; j += 2)
            den ^= gfMul(lambda[j], gfPow(inv * (j - 1)));
        if (den == 0)
            return -1;
        hexbits[i] ^= gfDiv(num, den);
        found++;
    }
    if (found != L)
        return -1;
    return (int)found;
}

/** The syndrome S_j (root alpha^j) of a whole codeword */
static uint8_t syndrome63(const uint8_t hexbits[63], unsigned j)
{
    uint8_t s = 0;
    uint8_t r = gfPow(j);
    for (unsigned i = 0; i < 63; i++)
        s = gfMul(s, r) ^ (hexbits[i] & 0x3F);
    return s;
}

int p25_rs63Decode(uint8_t hexbits[63], unsigned nroots,
                   const uint8_t *erasures, unsigned nErasures)
{
    gfInit();
    if (nroots > 40 || nErasures > nroots)
        return -1;
    uint8_t S[40];
    bool any = false;
    for (unsigned j = 0; j < nroots; j++) {
        S[j] = syndrome63(hexbits, j + 1);
        any |= (S[j] != 0);
    }
    if (!any)
        return 0;

    /* Berlekamp-Massey started from the erasure locator (as in Phil Karn's
     * decoder): lambda(x) = prod (1 - X_i x) of the erasures first */
    uint8_t lambda[41], b[41], t[41];
    memset(lambda, 0, sizeof(lambda));
    lambda[0] = 1;
    for (unsigned e = 0; e < nErasures; e++) {
        uint8_t X = gfPow(62 - erasures[e]);
        for (unsigned k = e + 1; k > 0; k--)
            lambda[k] ^= gfMul(X, lambda[k - 1]);
    }
    memcpy(b, lambda, sizeof(b));
    unsigned el = nErasures;
    for (unsigned r = nErasures + 1; r <= nroots; r++) {
        uint8_t d = 0;
        for (unsigned i = 0; i < r; i++)
            d ^= gfMul(lambda[i], S[r - i - 1]);
        if (d == 0) {
            memmove(&b[1], &b[0], 40);
            b[0] = 0;
            continue;
        }
        t[0] = lambda[0];
        for (unsigned i = 1; i <= nroots; i++)
            t[i] = lambda[i] ^ gfMul(d, b[i - 1]);
        if (2 * el <= r + nErasures - 1) {
            el = r + nErasures - el;
            for (unsigned i = 0; i <= nroots; i++)
                b[i] = gfDiv(lambda[i], d);
        } else {
            memmove(&b[1], &b[0], 40);
            b[0] = 0;
        }
        memcpy(lambda, t, sizeof(lambda));
    }
    unsigned deg = 0;
    for (unsigned i = 0; i <= nroots; i++)
        if (lambda[i] != 0)
            deg = i;
    if (deg > nroots)
        return -1;

    /* Omega(x) = S(x) lambda(x) mod x^nroots */
    uint8_t omega[40];
    for (unsigned i = 0; i < nroots; i++) {
        uint8_t v = 0;
        for (unsigned j = 0; j <= i && j <= deg; j++)
            v ^= gfMul(lambda[j], S[i - j]);
        omega[i] = v;
    }

    /* Chien search and Forney (first root alpha^1) */
    uint8_t fixed[63];
    memcpy(fixed, hexbits, 63);
    unsigned found = 0;
    for (unsigned i = 0; i < 63; i++) {
        unsigned inv = (63 - ((62 - i) % 63)) % 63; /* log of X^-1 */
        uint8_t v = 0;
        for (unsigned j = 0; j <= deg; j++)
            v ^= gfMul(lambda[j], gfPow(inv * j));
        if (v != 0)
            continue;
        uint8_t num = 0;
        for (unsigned j = 0; j < nroots; j++)
            num ^= gfMul(omega[j], gfPow(inv * j));
        uint8_t den = 0;
        for (unsigned j = 1; j <= deg; j += 2)
            den ^= gfMul(lambda[j], gfPow(inv * (j - 1)));
        if (den == 0)
            return -1;
        fixed[i] ^= gfDiv(num, den);
        found++;
    }
    if (found != deg)
        return -1;
    /* A word too far from any codeword can give a locator whose roots are
     * all found and still not a codeword: check */
    for (unsigned j = 1; j <= nroots; j++)
        if (syndrome63(fixed, j) != 0)
            return -1;
    memcpy(hexbits, fixed, 63);
    return (int)found;
}

/* ------------------------------------------------------------------------
 * Trellis codes. A block is 49 constellation points (48 data, one to
 * flush), each two symbols, interleaved as 98 symbols
 */

/* Where each symbol sent goes in the block */
static const uint8_t interleave[98] = {
    0,  1,  8,  9,  16, 17, 24, 25, 32, 33, 40, 41, 48, 49, 56, 57, 64,
    65, 72, 73, 80, 81, 88, 89, 96, 97, 2,  3,  10, 11, 18, 19, 26, 27,
    34, 35, 42, 43, 50, 51, 58, 59, 66, 67, 74, 75, 82, 83, 90, 91, 4,
    5,  12, 13, 20, 21, 28, 29, 36, 37, 44, 45, 52, 53, 60, 61, 68, 69,
    76, 77, 84, 85, 92, 93, 6,  7,  14, 15, 22, 23, 30, 31, 38, 39, 46,
    47, 54, 55, 62, 63, 70, 71, 78, 79, 86, 87, 94, 95
};

/* The two symbols of each constellation point, in units of +-1 */
static const int8_t points[16][2] = {
    { 1, -1 },  { -1, -1 }, { 3, -3 }, { -3, -3 }, { -3, -1 }, { 3, -1 },
    { -1, -3 }, { 1, -3 },  { -3, 3 }, { 3, 3 },   { -1, 1 },  { 1, 1 },
    { 1, 3 },   { -1, 3 },  { 3, 1 },  { -3, 1 }
};

/* Point sent, by state (the previous input) and input */
static const uint8_t enc12[4][4] = { { 0, 15, 12, 3 },
                                     { 4, 11, 8, 7 },
                                     { 13, 2, 1, 14 },
                                     { 9, 6, 5, 10 } };

static const uint8_t enc34[8][8] = {
    { 0, 8, 4, 12, 2, 10, 6, 14 }, { 4, 12, 2, 10, 6, 14, 0, 8 },
    { 1, 9, 5, 13, 3, 11, 7, 15 }, { 5, 13, 3, 11, 7, 15, 1, 9 },
    { 3, 11, 7, 15, 1, 9, 5, 13 }, { 7, 15, 1, 9, 5, 13, 3, 11 },
    { 2, 10, 6, 14, 0, 8, 4, 12 }, { 6, 14, 0, 8, 4, 12, 2, 10 }
};

static void pointsToSymbols(const uint8_t pts[49], int8_t sym[98])
{
    int8_t block[98];
    for (int i = 0; i < 49; i++) {
        block[2 * i] = (int8_t)(points[pts[i]][0] * P25_SYM_UNIT);
        block[2 * i + 1] = (int8_t)(points[pts[i]][1] * P25_SYM_UNIT);
    }
    for (int i = 0; i < 98; i++)
        sym[i] = block[interleave[i]];
}

static void deinterleave(const int8_t sym[98], int8_t block[98])
{
    for (int i = 0; i < 98; i++)
        block[interleave[i]] = sym[i];
}

/*
 * Distance of a received pair from each point: squared, each symbol's
 * capped at a level's spacing, so that one symbol wrong outright (a fade,
 * a click) costs no more than one read a level off
 */
#define METRIC_CAP (2 * P25_SYM_UNIT)

static inline uint32_t symMetric(int d)
{
    if (d < 0)
        d = -d;
    if (d > METRIC_CAP)
        d = METRIC_CAP;
    return (uint32_t)(d * d);
}

static void pointMetrics(const int8_t *pair, uint32_t metric[16])
{
    for (int p = 0; p < 16; p++)
        metric[p] = symMetric(pair[0] - points[p][0] * P25_SYM_UNIT)
                  + symMetric(pair[1] - points[p][1] * P25_SYM_UNIT);
}

/**
 * Viterbi over 49 steps for a code of S states (= inputs), the state being
 * the previous input; the block starts and ends in state 0.
 *
 * @param inputs: the 48 inputs decoded.
 * @return the points that differ from the ones received.
 */
static unsigned viterbi(const int8_t sym[98], unsigned S, const uint8_t *enc,
                        uint8_t inputs[48])
{
    int8_t block[98];
    uint32_t cost[8], next[8];
    uint8_t from[49][8];

    deinterleave(sym, block);
    for (unsigned s = 0; s < S; s++)
        cost[s] = (s == 0) ? 0 : 0x3FFFFFFF;

    for (unsigned t = 0; t < 49; t++) {
        uint32_t m[16];
        pointMetrics(&block[2 * t], m);
        /* Into state x (input x) from any state s */
        for (unsigned x = 0; x < S; x++) {
            uint32_t best = 0xFFFFFFFF;
            uint8_t arg = 0;
            for (unsigned s = 0; s < S; s++) {
                uint32_t c = cost[s] + m[enc[s * S + x]];
                if (c < best) {
                    best = c;
                    arg = (uint8_t)s;
                }
            }
            next[x] = best;
            from[t][x] = arg;
        }
        memcpy(cost, next, S * sizeof(cost[0]));
    }

    /* The flush input is 0: end in state 0 */
    uint8_t s = 0;
    uint8_t path[49];
    for (int t = 48; t >= 0; t--) {
        path[t] = s;
        s = from[t][s];
    }
    memcpy(inputs, path, 48);

    /* Errors: points received off the path's */
    unsigned diff = 0;
    uint8_t prev = 0;
    for (unsigned t = 0; t < 49; t++) {
        uint8_t p = enc[prev * S + path[t]];
        uint32_t m[16];
        pointMetrics(&block[2 * t], m);
        for (unsigned q = 0; q < 16; q++) {
            if (m[q] < m[p]) {
                diff++;
                break;
            }
        }
        prev = path[t];
    }
    return diff;
}

void p25_trellis12Encode(const uint8_t in[12], int8_t sym[98])
{
    uint8_t pts[49];
    uint8_t state = 0;
    for (int i = 0; i < 49; i++) {
        uint8_t x = (i < 48) ? (uint8_t)((in[i / 4] >> (6 - 2 * (i % 4))) & 3) :
                               0;
        pts[i] = enc12[state][x];
        state = x;
    }
    pointsToSymbols(pts, sym);
}

unsigned p25_trellis12Decode(const int8_t sym[98], uint8_t out[12])
{
    uint8_t x[48];
    unsigned diff = viterbi(sym, 4, &enc12[0][0], x);
    memset(out, 0, 12);
    for (int i = 0; i < 48; i++)
        out[i / 4] |= (uint8_t)(x[i] << (6 - 2 * (i % 4)));
    return diff;
}

static uint8_t getBit(const uint8_t *b, unsigned i)
{
    return (b[i / 8] >> (7 - i % 8)) & 1;
}

void p25_trellis34Encode(const uint8_t in[18], int8_t sym[98])
{
    uint8_t pts[49];
    uint8_t state = 0;
    for (unsigned i = 0; i < 49; i++) {
        uint8_t x = 0;
        if (i < 48)
            x = (uint8_t)((getBit(in, 3 * i) << 2)
                          | (getBit(in, 3 * i + 1) << 1)
                          | getBit(in, 3 * i + 2));
        pts[i] = enc34[state][x];
        state = x;
    }
    pointsToSymbols(pts, sym);
}

unsigned p25_trellis34Decode(const int8_t sym[98], uint8_t out[18])
{
    uint8_t x[48];
    unsigned diff = viterbi(sym, 8, &enc34[0][0], x);
    memset(out, 0, 18);
    for (unsigned i = 0; i < 48; i++) {
        for (unsigned b = 0; b < 3; b++) {
            unsigned o = 3 * i + b;
            if ((x[i] >> (2 - b)) & 1)
                out[o / 8] |= (uint8_t)(0x80 >> (o % 8));
        }
    }
    return diff;
}

/* ------------------------------------------------------------------------
 * CRC-CCITT
 */

uint16_t p25_crc16(const uint8_t *data, unsigned n)
{
    uint16_t crc = 0;
    for (unsigned i = 0; i < n; i++) {
        crc ^= (uint16_t)(data[i] << 8);
        for (int b = 0; b < 8; b++)
            crc = (crc & 0x8000) ? (uint16_t)((crc << 1) ^ 0x1021) :
                                   (uint16_t)(crc << 1);
    }
    return (uint16_t)~crc;
}

bool p25_crc16Check(const uint8_t *data, unsigned n)
{
    if (n < 3)
        return false;
    uint16_t c = p25_crc16(data, n - 2);
    return data[n - 2] == (c >> 8) && data[n - 1] == (c & 0xFF);
}
