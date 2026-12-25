/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenOveja-c62 Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <math.h>
#include <string.h>
#include "protocols/P25/P25Coding.h"
#include "protocols/P25/P25Demod.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define SPS P25_DEMOD_SPS
#define TAPS P25_DEMOD_TAPS
#define MASK (P25_DEMOD_RING - 1)
#define SYNC P25_SYNC_SYMBOLS

/*
 * Sync search. 24 symbols: unlocked, a close match; where a sync is
 * expected (after a frame), a looser one
 */
#define SEARCH_SCORE 0.88f
#define SEARCH_RESIDUAL 0.30f /* RMS misfit / level */
#define TRACK_SCORE 0.6f
#define TRACK_RESIDUAL 0.5f
#define PEAK_SAMPLES SPS /* Keep looking for a better peak this long */
#define WINDOW 3         /* Samples either side of the expected sync */

/* Following the DC and the deviation from the symbols decided */
#define MU_DC 0.08f
#define MU_LEVEL 0.01f

/*
 * LSM (simulcast CQPSK) through the discriminator: each symbol is a phase
 * step, its integral over the symbol. Integrated over 4 samples (of 5) at
 * 24 kHz; the step is decided modulo a turn, 8/3 of the outer level (3/4 of
 * pi), which puts back the turns an FM click adds where the signal fades.
 */
#define LSM_BOX 4
#define LSM_FIRST \
    ((TAPS - 1) / 2 - LSM_BOX / 2 + 1) /* Centred half a sample
                                                       after the filter's */
#define LSM_OFFSET (-0.5) /* Its sample position against the filter's */
#define LSM_TURN (8.0f / 3)

/*
 * The matched filter, designed by its response, sampled every 5 Hz:
 * sin(x) / x with x = pi f / 4800 (one symbol's integration, the inverse
 * of the shaping filter) to 2880 Hz, the raised cosine's edge, so that the
 * pulses come out as raised cosines (no intersymbol interference); then a
 * cosine taper to 4 kHz. Windowed (Blackman) over +-8 symbols, scaled to a
 * sum of 1. Worked out on a computer (tests/unit/p25_rx.cpp has the
 * design and checks this table): designing it here, in double precision
 * the Cortex-M33 does in software, took 1.5 s at the first P25 start and
 * froze the UI meanwhile.
 */
static const float taps[TAPS] = {
    -2.703606915e-21f, 6.290941457e-08f,  -8.403625884e-08f, -7.902015113e-07f,
    -1.622954073e-06f, -1.674059945e-06f, -4.479178699e-07f, 2.222161356e-06f,
    6.969636615e-06f,  1.353797688e-05f,  1.621470074e-05f,  2.165005071e-06f,
    -3.746889706e-05f, -8.496620285e-05f, -8.586666809e-05f, 1.676758984e-05f,
    2.057877573e-04f,  3.372337087e-04f,  2.052360505e-04f,  -2.586142509e-04f,
    -7.941690856e-04f, -8.689078968e-04f, -8.925369184e-05f, 1.271869522e-03f,
    2.153878566e-03f,  1.371667255e-03f,  -1.207418158e-03f, -3.945575561e-03f,
    -4.172183573e-03f, -3.650387225e-04f, 5.713867489e-03f,  9.081643075e-03f,
    4.815038294e-03f,  -6.988239940e-03f, -1.823204197e-02f, -1.514980383e-02f,
    1.399729308e-02f,  7.000126690e-02f,  1.386798173e-01f,  1.955651790e-01f,
    2.176529169e-01f,  1.955651790e-01f,  1.386798173e-01f,  7.000126690e-02f,
    1.399729308e-02f,  -1.514980383e-02f, -1.823204197e-02f, -6.988239940e-03f,
    4.815038294e-03f,  9.081643075e-03f,  5.713867489e-03f,  -3.650387225e-04f,
    -4.172183573e-03f, -3.945575561e-03f, -1.207418158e-03f, 1.371667255e-03f,
    2.153878566e-03f,  1.271869522e-03f,  -8.925369184e-05f, -8.689078968e-04f,
    -7.941690856e-04f, -2.586142509e-04f, 2.052360505e-04f,  3.372337087e-04f,
    2.057877573e-04f,  1.676758984e-05f,  -8.586666809e-05f, -8.496620285e-05f,
    -3.746889706e-05f, 2.165005071e-06f,  1.621470074e-05f,  1.353797688e-05f,
    6.969636615e-06f,  2.222161356e-06f,  -4.479178699e-07f, -1.674059945e-06f,
    -1.622954073e-06f, -7.902015113e-07f, -8.403625884e-08f, 6.290941457e-08f,
    -2.703606915e-21f
};
static bool ready;

/* The sync's symbols, +1 for +3 */
static float syncSym[SYNC];
static float syncMean, syncVar;

static void initTables(void)
{
    if (ready)
        return;

    float m = 0;
    for (int j = 0; j < SYNC; j++) {
        syncSym[j] = ((P25_SYNC >> (2 * (SYNC - 1 - j))) & 3) == 1 ? 1.0f :
                                                                     -1.0f;
        m += syncSym[j];
    }
    syncMean = m / SYNC;
    float v = 0;
    for (int j = 0; j < SYNC; j++)
        v += (syncSym[j] - syncMean) * (syncSym[j] - syncMean);
    syncVar = v;

    ready = true;
}

const float *p25Demod_filterTaps(void)
{
    return taps;
}

static inline float at(const float *ring, uint32_t i)
{
    return ring[i & MASK];
}

/** A filtered signal at a fractional sample position */
static inline float interp(const float *ring, double pos)
{
    double fl = floor(pos);
    uint32_t i = (uint32_t)(int64_t)fl;
    float fr = (float)(pos - fl);
    float a = at(ring, i);
    return a + fr * (at(ring, i + 1) - a);
}

struct fit {
    float score;    /* Correlation, signed: < 0 inverted */
    float level;    /* Outer level, signed like score */
    float dc;
    float residual; /* RMS misfit / |level| */
};

/**
 * Least squares fit of the sync to its 24 symbol values y. The residual is
 * worked out only for a correlation of at least minScore (else left at 1).
 */
static struct fit fitValues(const float *y, float minScore)
{
    struct fit r = { 0, 0, 0, 1 };
    float sy = 0;

    for (int j = 0; j < SYNC; j++)
        sy += y[j];
    float my = sy / SYNC, syy = 0, suy = 0;
    for (int j = 0; j < SYNC; j++) {
        float dy = y[j] - my;
        syy += dy * dy;
        suy += (syncSym[j] - syncMean) * dy;
    }
    if (syy <= 0)
        return r;

    r.score = suy / sqrtf(syy * syncVar);
    r.level = suy / syncVar;
    r.dc = my - r.level * syncMean;
    if (fabsf(r.score) < minScore || r.level == 0)
        return r;
    float e = 0;
    for (int j = 0; j < SYNC; j++) {
        float m = y[j] - (r.dc + r.level * syncSym[j]);
        e += m * m;
    }
    r.residual = sqrtf(e / SYNC) / fabsf(r.level);
    return r;
}

/** Fit of the sync whose last symbol is at pos, a fraction of a sample */
static struct fit fitSync(const float *ring, double pos)
{
    float y[SYNC];

    for (int j = 0; j < SYNC; j++)
        y[j] = interp(ring, pos - (double)((SYNC - 1 - j) * SPS));
    return fitValues(y, 0);
}

/**
 * Fit of the sync whose last symbol is at sample end: no interpolation and
 * no double arithmetic (the Cortex-M33's FPU is single precision only), as
 * it runs at every sample while searching
 */
static struct fit fitSyncAt(const struct p25Demod *d, uint32_t end,
                            float minScore)
{
    float y[SYNC];

    for (int j = 0; j < SYNC; j++)
        y[j] = at(d->ring, end - (uint32_t)((SYNC - 1 - j) * SPS));
    return fitValues(y, minScore);
}

void p25Demod_init(struct p25Demod *d, p25DemodSyncFn onSync,
                   p25DemodSymbolFn onSymbol, void *user)
{
    initTables();
    memset(d, 0, sizeof(*d));
    d->onSync = onSync;
    d->onSymbol = onSymbol;
    d->user = user;
    d->state = P25_DEMOD_SEARCH;
}

void p25Demod_reset(struct p25Demod *d)
{
    p25DemodSyncFn s = d->onSync;
    p25DemodSymbolFn y = d->onSymbol;
    void *user = d->user;
    bool inverted = d->inverted;
    bool lsm = d->lsm;
    bool polarityKnown = d->polarityKnown;

    p25Demod_init(d, s, y, user);
    d->inverted = inverted;
    d->lsm = lsm;
    d->polarityKnown = polarityKnown;
}

bool p25Demod_locked(const struct p25Demod *d)
{
    return d->state != P25_DEMOD_SEARCH;
}

float p25Demod_frameError(const struct p25Demod *d)
{
    return (d->errN != 0) ? sqrtf(d->errSum / (float)d->errN) : 0.0f;
}

/**
 * A frame starts, its last sync symbol at sample peak (found), or where
 * expected (d->t0 set, not found)
 */
static void startFrame(struct p25Demod *d, bool found, uint32_t peak,
                       float score, bool inverted)
{
    if (found) {
        /* The eye's centre between samples: a parabola through the fitted
         * level around the peak */
        struct fit fm = fitSync(d->ring, (double)peak - 1);
        struct fit f0 = fitSync(d->ring, (double)peak);
        struct fit fp = fitSync(d->ring, (double)peak + 1);
        float lm = fabsf(fm.level), l0 = fabsf(f0.level), lp = fabsf(fp.level);
        float den = lm - 2 * l0 + lp;
        double delta = 0;
        if (den < 0) {
            delta = 0.5 * (lm - lp) / den;
            if (delta > 0.5)
                delta = 0.5;
            if (delta < -0.5)
                delta = -0.5;
        }
        double end = (double)peak + delta;
        struct fit f = fitSync(d->ring, end);
        struct fit fl = fitSync(d->ringLsm, end + LSM_OFFSET);
        bool wasSearching = (d->state == P25_DEMOD_SEARCH);
        d->t0 = end - (double)((SYNC - 1) * SPS);
        d->level = fabsf(f.level);
        d->dc = f.dc;
        d->levelLsm = fabsf(fl.level);
        d->dcLsm = fl.dc;
        d->inverted = inverted;
        d->syncScore = score;
        d->missed = 0;
        if (wasSearching)
            d->frames = 0;
    } else {
        d->missed++;
    }

    d->syncFound = found;
    d->state = P25_DEMOD_FRAME;
    d->emitAt = 0;
    d->next = SYNC;
    d->open = false;
    d->errSum = 0;
    d->errN = 0;
    d->candidate = false;

    struct p25SyncInfo info;
    info.found = found;
    info.score = found ? d->syncScore : 0;
    info.level = d->level;
    info.dc = d->dc;
    info.inverted = d->inverted;
    info.index = d->frames;
    if (d->onSync != NULL)
        d->onSync(d->user, &info);
}

/** Look for a sync, either sign, ending at the newest sample */
static void search(struct p25Demod *d, uint32_t cur)
{
    if (cur < (uint32_t)(SYNC * SPS + TAPS))
        return;

    /* Decided a sample after the window: the peak's neighbours are in */
    if (d->candidate && cur > d->candidateEnd) {
        startFrame(d, true, d->peakAt, d->peakScore, d->peakInverted);
        return;
    }

    struct fit f = fitSyncAt(d, cur, SEARCH_SCORE);
    /* The discriminator's polarity, once a frame was read, is that one */
    bool rightSign = !d->polarityKnown || ((f.score < 0) == d->inverted);
    if (rightSign && fabsf(f.score) >= SEARCH_SCORE
        && f.residual <= SEARCH_RESIDUAL) {
        if (!d->candidate) {
            d->candidate = true;
            d->candidateEnd = cur + PEAK_SAMPLES;
            d->peakLevel = 0;
        }
        if (fabsf(f.level) > d->peakLevel) {
            d->peakLevel = fabsf(f.level);
            d->peakAt = cur;
            d->peakScore = fabsf(f.score);
            d->peakInverted = (f.score < 0);
        }
    }
}

/** A frame ended: the next one's sync expected around its end */
static void expect(struct p25Demod *d, uint32_t cur)
{
    if (d->expectHi == 0) {
        /* The window in whole samples, worked out once (double) */
        double end = d->t0 + (double)((SYNC - 1) * SPS);
        d->expectLo = (uint32_t)ceil(end - WINDOW);
        d->expectHi = (uint32_t)floor(end + WINDOW);
    }
    if (cur < d->expectLo)
        return;

    if (cur <= d->expectHi) {
        struct fit f = fitSyncAt(d, cur, TRACK_SCORE);
        bool rightSign = (f.score < 0) == d->inverted;
        if (rightSign && fabsf(f.score) >= TRACK_SCORE
            && f.residual <= TRACK_RESIDUAL && fabsf(f.level) > d->peakLevel) {
            d->peakLevel = fabsf(f.level);
            d->peakAt = cur;
            d->peakScore = fabsf(f.score);
        }
        return;
    }
    /* Decided a sample after the window: the peak's neighbours are in */

    if (d->peakLevel > 0) {
        startFrame(d, true, d->peakAt, d->peakScore, d->inverted);
    } else if (d->missed + 1 >= P25_DEMOD_MISSED) {
        d->state = P25_DEMOD_SEARCH;
        d->candidate = false;
    } else {
        startFrame(d, false, 0, 0, d->inverted);
    }
    d->peakLevel = 0;
    d->expectHi = 0;
}

/** The symbol level nearest v, in outer levels */
static inline float nearest(float v)
{
    return (v >= 0) ? ((v > 2.0f / 3) ? 1.0f : 1.0f / 3) :
                      ((v < -2.0f / 3) ? -1.0f : -1.0f / 3);
}

static inline int8_t symValue(float v)
{
    float q = v * (3.0f * P25_SYM_UNIT);
    return (q >= 127.0f) ? 127 : (q <= -127.0f) ? -127 : (int8_t)lrintf(q);
}

/**
 * A symbol read from one of the two filters: its value in outer levels,
 * polarity applied (folded into a turn for LSM); the level decided, and
 * the DC and deviation followed from it.
 */
static float decide(float *level, float *dc, float s, float y, bool lsm)
{
    if (*level <= 0)
        return 0;
    float v = s * (y - *dc) / *level;
    if (lsm) {
        if (v > LSM_TURN / 2)
            v -= LSM_TURN;
        else if (v < -LSM_TURN / 2)
            v += LSM_TURN;
    }
    float u = nearest(v);
    float e = s * *level * (v - u);
    *dc += MU_DC * e;
    float lv = *level + MU_LEVEL * e * s * u;
    if (lv > 0.5f * *level && lv < 2.0f * *level)
        *level = lv;
    return v;
}

/** Hand over the frame's symbols up to the newest sample */
static void emit(struct p25Demod *d, uint32_t cur)
{
    while (d->state == P25_DEMOD_FRAME) {
        if (cur < d->emitAt)
            return;
        double pos = d->t0 + (double)d->next * SPS;
        if (pos > (double)cur - 1) {
            /* The first sample at which it can be read */
            d->emitAt = (uint32_t)ceil(pos + 1);
            return;
        }

        float s = d->inverted ? -1.0f : 1.0f;
        float vc = decide(&d->level, &d->dc, s, interp(d->ring, pos), false);
        float vl = decide(&d->levelLsm, &d->dcLsm, s,
                          interp(d->ringLsm, pos + LSM_OFFSET), true);
        float v = d->lsm ? vl : vc;
        float u = nearest(v);
        d->errSum += (v - u) * (v - u);
        d->errN++;

        int8_t val = symValue(v);
        if (d->next < P25_DEMOD_ALT)
            d->alt[d->next] = symValue(d->lsm ? vc : vl);

        unsigned k = d->next++;
        enum p25SymAnswer a = P25_SYM_LOST;
        if (d->onSymbol != NULL)
            a = d->onSymbol(d->user, k, val);

        switch (a) {
            case P25_SYM_MORE:
                d->open = false;
                break;
            case P25_SYM_OPEN:
                d->open = true;
                if (d->next > P25_DEMOD_MAX_OPEN) {
                    d->state = P25_DEMOD_SEARCH;
                    d->candidate = false;
                }
                break;
            case P25_SYM_END:
                d->t0 += (double)(k + 1) * SPS;
                d->state = P25_DEMOD_EXPECT;
                d->peakLevel = 0;
                d->expectHi = 0;
                d->frames++;
                break;
            case P25_SYM_LOST:
                d->state = P25_DEMOD_SEARCH;
                d->candidate = false;
                break;
        }
    }
}

void p25Demod_process(struct p25Demod *d, const int16_t *samples, unsigned n)
{
    for (unsigned s = 0; s < n; s++) {
        if (!d->havePending) {
            d->pending = (float)samples[s];
            d->havePending = true;
            continue;
        }
        d->havePending = false;
        float x0 = 0.5f * (d->pending + (float)samples[s]);

        d->in[d->inPos] = x0;
        d->in[d->inPos + TAPS] = x0;
        d->inPos = (d->inPos + 1) % TAPS;
        const float *x = &d->in[d->inPos];
        float y = 0;
        for (int i = 0; i < TAPS; i++)
            y += taps[i] * x[i];

        float yl = 0;
        for (int i = 0; i < LSM_BOX; i++)
            yl += x[LSM_FIRST + i];

        uint32_t cur = d->n++;
        d->ring[cur & MASK] = y;
        d->ringLsm[cur & MASK] = yl * (1.0f / LSM_BOX);

        switch (d->state) {
            case P25_DEMOD_SEARCH:
                search(d, cur);
                break;
            case P25_DEMOD_FRAME:
                /* A frame of unknown length ends where a sync comes */
                if (d->open)
                    search(d, cur);
                break;
            case P25_DEMOD_EXPECT:
                expect(d, cur);
                break;
        }
        emit(d, cur);
    }
}
