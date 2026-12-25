/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenOveja-c62 Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <math.h>
#include <string.h>
#include "protocols/DMR/DmrDemod.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define SPS DMR_DEMOD_SPS
#define TAPS DMR_DEMOD_RRC_TAPS
#define MASK (DMR_DEMOD_RING - 1)

/* Symbols of a burst, and where its sync field ends */
#define BURST_SYMBOLS 132
#define CACH_SYMBOLS 12
#define SYNC_SYMBOLS 24
#define SYNC_LAST 77 /* Symbol index of the last sync symbol */

/* Samples between bursts: one timeslot (30 ms), or a frame (60 ms) for a
 * single transmitter's bursts */
#define PERIOD_BS (144 * SPS)
#define PERIOD_SINGLE (288 * SPS)

/* Sync search */
#define SEARCH_SCORE 0.8f /* Correlation to start a candidate, unlocked */
#define TRACK_SCORE 0.6f  /* Correlation of a sync where one is expected */
#define SEARCH_ERRORS 0   /* Sync symbols of the wrong sign, unlocked */
#define TRACK_ERRORS 4
/* RMS spread of the sync symbols' magnitude, as a fraction of the level:
 * they are all outer symbols, where noise has any magnitude */
#define SEARCH_SPREAD 0.3f
#define TRACK_SPREAD 0.5f
#define PEAK_SAMPLES (8 * SPS) /* Keep looking for a better peak this long */
#define WINDOW (4 * SPS / 5)   /* Samples around the expected sync, locked */
/*
 * The discriminator's DC wanders within a burst on the C62 (its residual is
 * mostly below 200 Hz), so a DC measured once, on the sync in the middle,
 * fits the symbols far from it badly. It is tracked outward from the sync,
 * each symbol moving it by this much of its distance from the level decided.
 * On a recording of a strong DMR signal received by a C62 this took the
 * repeated (robotic) AMBE+2 frames from 6.2% to 0.5% and the symbol error
 * from 20% to 12%; on white noise alone it costs a little.
 */
#ifndef DC_TRACK
#define DC_TRACK 0.15f
#endif
#ifndef BURST_DC_SEARCH
#define BURST_DC_SEARCH 1
#endif
#ifndef DC_SEARCH_SPAN
#define DC_SEARCH_SPAN 0.6f /* Of the outer level, either way */
#endif
#ifndef DC_SEARCH_STEPS
#define DC_SEARCH_STEPS 24
#endif
#ifndef DC_SETTLE_PASSES
#define DC_SETTLE_PASSES 3
#endif

/*
 * Bursts without a sync before the lock is lost: a voice superframe has
 * one in 6 bursts of its timeslot. A single transmitter's must ride over
 * one sync missed (5 bursts, the sync's, then 5 more): at 7 one sync lost
 * to an error dropped the lock and gapped the speech until the next.
 */
#define MISSED_BS 13
#ifndef MISSED_SINGLE
#define MISSED_SINGLE 13
#endif

static float rrc[TAPS];
static bool rrcReady;

/*
 * Sync patterns, voice: the data ones are the same with every symbol
 * inverted. Base station, mobile station, direct mode timeslot 1 and 2.
 */
static const uint64_t syncPattern[4] = {
    0x755FD7DF75F7ull,
    0x7F7D5DD57DFDull,
    0x5D577F7757FFull,
    0x7DFFD5F55D5Full,
};
static const enum dmrSync syncFamily[4] = {
    DMR_SYNC_BS,
    DMR_SYNC_MS,
    DMR_SYNC_TDMA1,
    DMR_SYNC_TDMA2,
};
static int8_t syncSymbol[4][SYNC_SYMBOLS]; /* +1 or -1 (+3 or -3) */
static int syncSum[4];

static void initTables(void)
{
    const double a = 0.2;

    if (rrcReady)
        return;

    double sum = 0;
    for (int i = 0; i < TAPS; i++) {
        double t = (double)(i - TAPS / 2) / SPS;
        double h;
        if (fabs(t) < 1e-9) {
            h = 1.0 - a + 4.0 * a / M_PI;
        } else if (fabs(fabs(t) - 1.0 / (4.0 * a)) < 1e-9) {
            h = a / sqrt(2.0)
              * ((1.0 + 2.0 / M_PI) * sin(M_PI / (4.0 * a))
                 + (1.0 - 2.0 / M_PI) * cos(M_PI / (4.0 * a)));
        } else {
            h = (sin(M_PI * t * (1.0 - a))
                 + 4.0 * a * t * cos(M_PI * t * (1.0 + a)))
              / (M_PI * t * (1.0 - (4.0 * a * t) * (4.0 * a * t)));
        }
        rrc[i] = (float)h;
        sum += h;
    }
    for (int i = 0; i < TAPS; i++)
        rrc[i] = (float)(rrc[i] / sum);

    for (int f = 0; f < 4; f++) {
        syncSum[f] = 0;
        for (int j = 0; j < SYNC_SYMBOLS; j++) {
            /* Dibit j, first sent first: the high bit is the sign */
            int msb = (int)((syncPattern[f] >> (47 - 2 * j)) & 1);
            syncSymbol[f][j] = msb ? -1 : 1;
            syncSum[f] += syncSymbol[f][j];
        }
    }

    rrcReady = true;
}

/** Filtered sample at absolute index i */
static inline float at(const struct dmrDemod *d, uint32_t i)
{
    return d->ring[i & MASK];
}

/** a is after b */
static inline bool after(uint32_t a, uint32_t b)
{
    return (int32_t)(a - b) > 0;
}

struct syncFit {
    float score;  /* Correlation, signed: > 0 the voice pattern */
    float level;  /* Outer symbol level, signed like score */
    float dc;
    int errors;   /* Symbols of the wrong sign */
    float spread; /* RMS spread of the magnitudes / level */
};

/**
 * Correlation of the 24 symbols ending at sample end with pattern f, and
 * the level and DC offset that fit them best.
 */
static struct syncFit fitSync(const struct dmrDemod *d, uint32_t end, int f)
{
    struct syncFit r = { 0, 0, 0, SYNC_SYMBOLS, 1 };
    float y[SYNC_SYMBOLS];
    float sy = 0, suy = 0;

    for (int j = 0; j < SYNC_SYMBOLS; j++) {
        y[j] = at(d, end - (uint32_t)((SYNC_SYMBOLS - 1 - j) * SPS));
        sy += y[j];
        suy += (float)syncSymbol[f][j] * y[j];
    }

    float mean = sy / SYNC_SYMBOLS;
    float dev = 0;
    for (int j = 0; j < SYNC_SYMBOLS; j++)
        dev += fabsf(y[j] - mean);
    if (dev <= 0)
        return r;

    float su = (float)syncSum[f];
    r.score = (suy - mean * su) / dev;

    /* Least squares fit y = dc + level * symbol */
    float den = SYNC_SYMBOLS - su * su / SYNC_SYMBOLS;
    r.level = (suy - su * sy / SYNC_SYMBOLS) / den;
    r.dc = (sy - r.level * su) / SYNC_SYMBOLS;

    r.errors = 0;
    float spread = 0, mag = fabsf(r.level);
    for (int j = 0; j < SYNC_SYMBOLS; j++) {
        float v = (y[j] - r.dc) * r.level * (float)syncSymbol[f][j];
        if (v <= 0)
            r.errors++;
        float e = fabsf(y[j] - r.dc) - mag;
        spread += e * e;
    }
    r.spread = (mag > 0) ? sqrtf(spread / SYNC_SYMBOLS) / mag : 1;

    return r;
}

static uint32_t periodOf(enum dmrSync s)
{
    return (s == DMR_SYNC_BS) ? PERIOD_BS : PERIOD_SINGLE;
}

static void takeSync(struct dmrDemod *d, uint32_t at, int f,
                     const struct syncFit *fit)
{
    d->syncAt = at;
    d->syncFound = true;
    d->family = syncFamily[f];
    d->pattern = (uint8_t)f;
    d->syncSign = (fit->score > 0) ? 1 : -1;
    d->syncScore = fabsf(fit->score);
    d->level = fabsf(fit->level);
    d->dc = fit->dc;
}

/** Slice the burst whose sync field ends at d->syncAt, and hand it over */
/*
 * Reliability of a bit from its distance to the decision threshold, as a
 * fraction of the outer level: an ideal symbol is at least 1/3 from each
 * threshold, given 216 of 255
 */
#define SOFT_SCALE 648.0f

static uint8_t reliability(float distance)
{
    float r = distance * SOFT_SCALE;
    return (r >= 255.0f) ? 255 : (uint8_t)r;
}

/** A filtered sample between i and its neighbour, frac of the way */
static inline float atFrac(const struct dmrDemod *d, uint32_t i, float frac)
{
    float a = at(d, i);
    if (frac >= 0)
        return a + frac * (at(d, i + 1) - a);
    return a - frac * (at(d, i - 1) - a);
}

/**
 * Where the sync's symbols peak between samples: a parabola through the
 * level fitted to them, one sample either side (their correlation score is
 * normalised, flat near the peak). At 5 samples a symbol the nearest sample
 * can be a tenth of a symbol off, which costs clean signals a little.
 */
static float syncFraction(const struct dmrDemod *d)
{
    float cm = fabsf(fitSync(d, d->syncAt - 1, d->pattern).level);
    float c0 = fabsf(fitSync(d, d->syncAt, d->pattern).level);
    float cp = fabsf(fitSync(d, d->syncAt + 1, d->pattern).level);
    float den = cm - 2.0f * c0 + cp;
    if (den >= 0)
        return 0;
    float frac = 0.5f * (cm - cp) / den;
    return (frac > 0.5f) ? 0.5f : (frac < -0.5f) ? -0.5f : frac;
}

/** The level a normalised symbol is decided as: +-1 or +-1/3 */
static inline float decided(float v)
{
    return (v > 2.0f / 3.0f)  ? 1.0f :
           (v > 0.0f)         ? 1.0f / 3.0f :
           (v > -2.0f / 3.0f) ? -1.0f / 3.0f :
                                -1.0f;
}

/**
 * Track the DC of a burst's symbols (CACH first) outward from the sync: it
 * is settled on the sync's symbols, then follows each symbol away from it,
 * after the sync forward and before it backward.
 */
static void trackDc(float *sym)
{
    for (int dir = 0; dir < 2; dir++) {
        float dc = 0.0f;
        for (int pass = 0; pass < DC_SETTLE_PASSES; pass++) {
            for (int j = 0; j < SYNC_SYMBOLS; j++) {
                int k = dir ? SYNC_LAST - j : SYNC_LAST - SYNC_SYMBOLS + 1 + j;
                float y = sym[k + CACH_SYMBOLS] - dc;
                dc += DC_TRACK * (y - decided(y));
            }
        }
        int step = dir ? -1 : 1;
        int from = dir ? SYNC_LAST - SYNC_SYMBOLS : SYNC_LAST + 1;
        int to = dir ? -CACH_SYMBOLS - 1 : BURST_SYMBOLS;
        for (int k = from; k != to; k += step) {
            float y = sym[k + CACH_SYMBOLS] - dc;
            sym[k + CACH_SYMBOLS] = y;
            dc += DC_TRACK * (y - decided(y));
        }
    }
}

/**
 * A burst without a sync: its DC differs from the last sync's (a mobile keys
 * its carrier for its own bursts only, and each one comes after a gap), by
 * up to half the outer level seen on air. The offset, within that, that
 * puts its symbols nearest the four levels is taken out. Silence frames
 * are not balanced, so their average would not do.
 */
static void searchDc(float *sym)
{
    float best = 0, bestCost = -1;
    for (int step = -DC_SEARCH_STEPS; step <= DC_SEARCH_STEPS; step++) {
        float c = DC_SEARCH_SPAN * (float)step / (float)DC_SEARCH_STEPS;
        float cost = 0;
        for (int k = 0; k < BURST_SYMBOLS; k++) {
            float y = sym[k + CACH_SYMBOLS] - c;
            float e = y - decided(y);
            cost += e * e;
        }
        /* Ties go to the smallest offset */
        if (bestCost < 0 || cost < bestCost - 1e-3f
            || (cost <= bestCost + 1e-3f && fabsf(c) < fabsf(best))) {
            bestCost = cost;
            best = c;
        }
    }
    for (int k = -CACH_SYMBOLS; k < BURST_SYMBOLS; k++)
        sym[k + CACH_SYMBOLS] -= best;
}

static void emitBurst(struct dmrDemod *d)
{
    struct dmrBurst *b = &d->burst;
    float inv = d->inverted ? -1.0f : 1.0f;
    float err = 0;

    if (d->level <= 0)
        return;
    memset(b, 0, sizeof(*b));

    /* The symbols, normalised to the outer level, then their DC tracked
     * outward from the sync, both ways */
    if (d->syncFound)
        d->frac = syncFraction(d); /* A flywheel burst keeps the last one */
    float sym[CACH_SYMBOLS + BURST_SYMBOLS];
    for (int k = -CACH_SYMBOLS; k < BURST_SYMBOLS; k++) {
        uint32_t i = d->syncAt + (uint32_t)((k - SYNC_LAST) * SPS);
        sym[k + CACH_SYMBOLS] = inv * (atFrac(d, i, d->frac) - d->dc)
                              / d->level;
    }
    if (!d->syncFound && BURST_DC_SEARCH)
        searchDc(sym);
    trackDc(sym);

    for (int k = -CACH_SYMBOLS; k < BURST_SYMBOLS; k++) {
        float v = sym[k + CACH_SYMBOLS];
        uint8_t sign = (v < 0) ? 1 : 0;
        uint8_t outer = (fabsf(v) > 2.0f / 3.0f) ? 1 : 0;
        float ideal = (outer ? 1.0f : 1.0f / 3.0f) * (sign ? -1.0f : 1.0f);

        if (k < 0) {
            b->cach[2 * (k + CACH_SYMBOLS)] = sign;
            b->cach[2 * (k + CACH_SYMBOLS) + 1] = outer;
        } else {
            b->bits[2 * k] = sign;
            b->bits[2 * k + 1] = outer;
            b->soft[2 * k] = reliability(fabsf(v));
            b->soft[2 * k + 1] = reliability(fabsf(fabsf(v) - 2.0f / 3.0f));
            err += (v - ideal) * (v - ideal);
        }
    }

    b->sync = d->syncFound ? d->family : DMR_SYNC_NONE;
    b->voice = d->syncFound && ((d->syncSign > 0) != d->inverted);
    b->cachValid = (d->family == DMR_SYNC_BS);
    b->syncScore = d->syncFound ? d->syncScore : 0;
    b->level = d->level;
    b->dc = d->dc;
    b->error = sqrtf(err / BURST_SYMBOLS);
    b->index = d->bursts++;

    if (d->onBurst != NULL)
        d->onBurst(d->user, b);
}

void dmrDemod_init(struct dmrDemod *d, dmrDemodBurstFn onBurst, void *user)
{
    initTables();
    memset(d, 0, sizeof(*d));
    d->onBurst = onBurst;
    d->user = user;
}

void dmrDemod_reset(struct dmrDemod *d)
{
    dmrDemodBurstFn fn = d->onBurst;
    void *user = d->user;
    bool inverted = d->inverted;
    uint8_t slotOnly = d->slotOnly;

    dmrDemod_init(d, fn, user);
    d->inverted = inverted;
    d->slotOnly = slotOnly;
}

void dmrDemod_setSlotOnly(struct dmrDemod *d, uint8_t slot)
{
    d->slotOnly = slot;
}

void dmrDemod_setInverted(struct dmrDemod *d, bool inverted)
{
    d->inverted = inverted;
}

bool dmrDemod_locked(const struct dmrDemod *d)
{
    return d->locked;
}

/** Unlocked: look for any sync at the newest sample */
static void search(struct dmrDemod *d, uint32_t cur)
{
    /* Enough samples for a burst before this sync */
    if (cur < (uint32_t)((CACH_SYMBOLS + SYNC_LAST) * SPS + TAPS))
        return;

    /*
     * Run at every sample while unlocked: the 24 symbols, their mean and
     * spread once, then only the correlation with each pattern. The full fit
     * (fitSync(), the same score) is for the rare one that passes: on noise
     * it was most of the processor's time, and the UI stopped responding
     */
    float y[SYNC_SYMBOLS];
    float sy = 0;
    for (int j = 0; j < SYNC_SYMBOLS; j++) {
        y[j] = at(d, cur - (uint32_t)((SYNC_SYMBOLS - 1 - j) * SPS));
        sy += y[j];
    }
    float mean = sy / SYNC_SYMBOLS;
    float dev = 0;
    for (int j = 0; j < SYNC_SYMBOLS; j++)
        dev += fabsf(y[j] - mean);

    for (int f = 0; f < 4; f++) {
        if (dev <= 0)
            break;
        /* Direct mode: a call sent in both slots locks to the wanted one */
        if ((f == 2 && d->slotOnly == 2) || (f == 3 && d->slotOnly == 1))
            continue;
        float suy = 0;
        for (int j = 0; j < SYNC_SYMBOLS; j++)
            suy += (float)syncSymbol[f][j] * y[j];
        if (fabsf((suy - mean * (float)syncSum[f]) / dev) < SEARCH_SCORE)
            continue;

        struct syncFit fit = fitSync(d, cur, f);
        float s = fabsf(fit.score);
        if (s < SEARCH_SCORE || fit.errors > SEARCH_ERRORS
            || fit.spread > SEARCH_SPREAD)
            continue;
        if (!d->candidate) {
            d->candidate = true;
            d->candidateEnd = cur + PEAK_SAMPLES;
            d->peakLevel = 0;
        }
        /* The correlation is normalised, nearly flat across a symbol: the
         * eye's centre is where the fitted level is highest */
        if (fabsf(fit.level) > d->peakLevel) {
            d->peakLevel = fabsf(fit.level);
            takeSync(d, cur, f, &fit);
        }
    }

    if (d->candidate && !after(d->candidateEnd, cur)) {
        d->candidate = false;
        d->locked = true;
        d->period = periodOf(d->family);
        d->missed = 0;
        d->bursts = 0;
        d->peakLevel = 0;
        d->decided = true;
    }
}

/** Locked: refine the timing at the expected sync */
static void track(struct dmrDemod *d, uint32_t cur)
{
    if (d->decided || after(d->syncAt - WINDOW, cur))
        return;

    int f = 0;
    while (f < 3 && syncFamily[f] != d->family)
        f++;

    struct syncFit fit = fitSync(d, cur, f);
    float s = fabsf(fit.score);
    if (s >= TRACK_SCORE && fit.errors <= TRACK_ERRORS
        && fit.spread <= TRACK_SPREAD && fabsf(fit.level) > d->peakLevel) {
        d->peakScore = s;
        d->peakAt = cur;
        d->peakSign = (fit.score > 0) ? 1 : -1;
        d->peakLevel = fabsf(fit.level);
        d->peakDc = fit.dc;
    }

    if (cur != d->syncAt + WINDOW)
        return;

    d->decided = true;
    if (d->peakLevel > 0) {
        d->syncAt = d->peakAt;
        d->syncFound = true;
        d->syncSign = d->peakSign;
        d->syncScore = d->peakScore;
        d->level = d->peakLevel;
        d->dc = d->peakDc;
        d->missed = 0;
    } else {
        d->syncFound = false;
        d->missed++;
        if (d->missed % 6 == 0) {
            /* A sync was due here (a voice superframe has one in six
             * bursts): how far it was from passing */
            struct syncFit m = fitSync(d, d->syncAt, f);
            d->syncMisses++;
            d->missScore = fabsf(m.score);
            d->missErrors = (uint8_t)m.errors;
            d->missSpread = m.spread;
            d->missLevel = (d->level > 0) ? fabsf(m.level) / d->level : 0;
        }
    }
    d->peakScore = 0;
    d->peakLevel = 0;
}

void dmrDemod_process(struct dmrDemod *d, const int16_t *samples, unsigned n)
{
    for (unsigned s = 0; s < n; s++) {
#if DMR_DEMOD_DECIM > 1
        /* DMR_DEMOD_DECIM input samples averaged into one */
        d->decimSum += (float)samples[s];
        if (++d->decimPhase < DMR_DEMOD_DECIM)
            continue;
        float v = d->decimSum / (float)DMR_DEMOD_DECIM;
        d->decimSum = 0;
        d->decimPhase = 0;
#else
        float v = (float)samples[s];
#endif
        /* Filter: the input twice over, for a contiguous window */
        d->in[d->inPos] = v;
        d->in[d->inPos + TAPS] = v;
        d->inPos = (d->inPos + 1) % TAPS;
        const float *x = &d->in[d->inPos];
        float y = 0;
        for (int i = 0; i < TAPS; i++)
            y += rrc[i] * x[i];

        uint32_t cur = d->n++;
        d->ring[cur & MASK] = y;

        if (!d->locked) {
            search(d, cur);
            if (!d->locked)
                continue;
        } else {
            track(d, cur);
        }

        /* The burst is complete when its last symbol, and the sample after
         * it (for the interpolation), are in */
        uint32_t end = d->syncAt
                     + (uint32_t)((BURST_SYMBOLS - 1 - SYNC_LAST) * SPS) + 1;
        if (cur == end) {
            emitBurst(d);
            unsigned maxMissed = (d->family == DMR_SYNC_BS) ? MISSED_BS :
                                                              MISSED_SINGLE;
            if (d->missed >= maxMissed) {
                d->locked = false;
                d->candidate = false;
                d->peakScore = 0;
            } else {
                d->syncAt += d->period;
                d->syncFound = false;
                d->decided = false;
            }
        }
    }
}
