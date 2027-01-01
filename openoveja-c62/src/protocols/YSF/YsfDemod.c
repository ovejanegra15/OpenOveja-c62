/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <math.h>
#include <string.h>
#include "protocols/YSF/YsfDemod.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define SPS YSF_DEMOD_SPS
#define TAPS YSF_DEMOD_RRC_TAPS
#define MASK (YSF_DEMOD_RING - 1)
#define FSW YSF_FSW_SYMBOLS
#define PERIOD (YSF_FRAME_SYMBOLS * SPS)

/*
 * Sync search: 20 symbols, so a little looser than NXDN's 10
 */
#define SEARCH_SCORE 0.88f    /* Correlation to start a candidate, unlocked */
#define SEARCH_RESIDUAL 0.3f  /* RMS misfit / level, unlocked */
#define TRACK_SCORE 0.7f
#define TRACK_RESIDUAL 0.45f
#define PEAK_SAMPLES 10 /* Keep looking for a better peak this long */
#define WINDOW 6        /* Samples around the expected sync, locked */

/* Bit reliability scale, as DMR's: 1/3 of the outer level gives 216 */
#define SOFT_SCALE 648.0f

/*
 * DC tracking across a frame, after its FSW: each symbol's distance from
 * the level it was decided as moves the DC this much of the way. The C62's
 * discriminator DC wanders within 80 ms (DMR's demod tracks it the same
 * way). Kept within DC_TRACK_SPAN of the outer level from the FSW's DC, so
 * that wrong decisions in noise cannot walk it away.
 */
#ifndef DC_TRACK
#define DC_TRACK 0.15f
#endif
#define DC_TRACK_SPAN 0.5f

/* NXDN's receiver at YSF's rate, frame and sync (NxdnDemod.c) */
static float rrc[TAPS];
static bool ready;

/* The sync, -3 +3 +3 +1 +3 -3 +1 +3 -3 +1 -1 +3 +3 -1 +1 -3 +3 +1 -3 +3,
 * in units of the outer level */
#define P3 1.0f
#define P1 (1.0f / 3)
static const float fsw[FSW] = { -P3, P3, P3,  P1, P3,  -P3, P1, P3, -P3, P1,
                                -P1, P3, P3, -P1, P1, -P3, P3, P1, -P3, P3 };
static float fswMean, fswVar;

static void initTables(void)
{
    const double a = 0.2;

    if (ready)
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

    float m = 0;
    for (int j = 0; j < FSW; j++)
        m += fsw[j];
    fswMean = m / FSW;
    float v = 0;
    for (int j = 0; j < FSW; j++)
        v += (fsw[j] - fswMean) * (fsw[j] - fswMean);
    fswVar = v;

    ready = true;
}

static inline float at(const struct ysfDemod *d, uint32_t i)
{
    return d->ring[i & MASK];
}

static inline bool after(uint32_t a, uint32_t b)
{
    return (int32_t)(a - b) > 0;
}

struct fit {
    float score;    /* Correlation, signed: < 0 inverted */
    float level;    /* Outer level, signed like score */
    float dc;
    float residual; /* RMS misfit / |level| */
};

/** Least squares fit of the FSW ending at sample end: y = dc + level * u */
static struct fit fitFsw(const struct ysfDemod *d, uint32_t end)
{
    struct fit r = { 0, 0, 0, 1 };
    float y[FSW], sy = 0;

    for (int j = 0; j < FSW; j++) {
        y[j] = at(d, end - (uint32_t)((FSW - 1 - j) * SPS));
        sy += y[j];
    }
    float my = sy / FSW, syy = 0, suy = 0;
    for (int j = 0; j < FSW; j++) {
        float dy = y[j] - my;
        syy += dy * dy;
        suy += (fsw[j] - fswMean) * dy;
    }
    if (syy <= 0)
        return r;

    r.score = suy / sqrtf(syy * fswVar);
    r.level = suy / fswVar;
    r.dc = my - r.level * fswMean;
    float e = 0;
    for (int j = 0; j < FSW; j++) {
        float m = y[j] - (r.dc + r.level * fsw[j]);
        e += m * m;
    }
    r.residual = (r.level != 0) ? sqrtf(e / FSW) / fabsf(r.level) : 1;
    return r;
}

static uint8_t reliability(float distance)
{
    float r = distance * SOFT_SCALE;
    return (r >= 255.0f) ? 255 : (uint8_t)r;
}

/** Slice the frame whose FSW ends at d->syncAt, and hand it over */
static void emitFrame(struct ysfDemod *d)
{
    struct ysfFrame *f = &d->frame;
    float inv = d->inverted ? -1.0f : 1.0f;
    float err = 0;

    if (d->level <= 0)
        return;

    const float fswDc = d->dc, span = DC_TRACK_SPAN * d->level;
    float dc = fswDc;
    for (int k = 0; k < YSF_FRAME_SYMBOLS; k++) {
        uint32_t i = d->syncAt + (uint32_t)((k - (FSW - 1)) * SPS);
        float x = at(d, i);
        float v = inv * (x - dc) / d->level;
        uint8_t sign = (v < 0) ? 1 : 0;
        uint8_t outer = (fabsf(v) > 2.0f / 3.0f) ? 1 : 0;
        float ideal = (outer ? 1.0f : 1.0f / 3.0f) * (sign ? -1.0f : 1.0f);

        /* 01 is +3, 00 +1, 10 -1, 11 -3: the sign, then outer or not */
        f->bits[2 * k] = sign;
        f->bits[2 * k + 1] = outer;
        f->soft[2 * k] = reliability(fabsf(v));
        f->soft[2 * k + 1] = reliability(fabsf(fabsf(v) - 2.0f / 3.0f));
        err += (v - ideal) * (v - ideal);

        /* After the FSW, whose DC is fitted: follow the DC */
        if (k >= FSW) {
            dc += DC_TRACK * ((x - dc) - inv * ideal * d->level);
            if (dc > fswDc + span)
                dc = fswDc + span;
            else if (dc < fswDc - span)
                dc = fswDc - span;
        }
    }
    /* The next frame starts from where it ended (its FSW refines it) */
    d->dc = dc;

    f->syncFound = d->syncFound;
    f->syncScore = d->syncFound ? d->syncScore : 0;
    f->level = d->level;
    f->dc = fswDc;
    f->error = sqrtf(err / YSF_FRAME_SYMBOLS);
    f->index = d->frames++;

    if (d->onFrame != NULL)
        d->onFrame(d->user, f);
}

void ysfDemod_init(struct ysfDemod *d, ysfDemodFrameFn onFrame, void *user)
{
    initTables();
    memset(d, 0, sizeof(*d));
    d->onFrame = onFrame;
    d->user = user;
}

void ysfDemod_reset(struct ysfDemod *d)
{
    ysfDemodFrameFn fn = d->onFrame;
    void *user = d->user;
    bool inverted = d->inverted;
    bool polarityKnown = d->polarityKnown;

    ysfDemod_init(d, fn, user);
    d->inverted = inverted;
    d->polarityKnown = polarityKnown;
}

bool ysfDemod_locked(const struct ysfDemod *d)
{
    return d->locked;
}

/** Unlocked: look for the FSW, either sign, at the newest sample */
static void search(struct ysfDemod *d, uint32_t cur)
{
    if (cur < (uint32_t)(FSW * SPS + TAPS))
        return;

    struct fit f = fitFsw(d, cur);
    /* Once a frame decoded, the polarity is the receiver's: noise matching
     * the FSW the other way round is not looked at */
    bool rightSign = !d->polarityKnown || ((f.score < 0) == d->inverted);
    if (rightSign && fabsf(f.score) >= SEARCH_SCORE
        && f.residual <= SEARCH_RESIDUAL) {
        if (!d->candidate) {
            d->candidate = true;
            d->candidateEnd = cur + PEAK_SAMPLES;
            d->peakLevel = 0;
        }
        /* The eye's centre: where the fitted level is highest */
        if (fabsf(f.level) > d->peakLevel) {
            d->peakLevel = fabsf(f.level);
            d->syncAt = cur;
            d->syncScore = fabsf(f.score);
            d->level = fabsf(f.level);
            d->dc = f.dc;
            d->inverted = (f.score < 0);
        }
    }

    if (d->candidate && !after(d->candidateEnd, cur)) {
        d->candidate = false;
        d->locked = true;
        d->syncFound = true;
        d->decided = true;
        d->missed = 0;
        d->frames = 0;
        d->peakLevel = 0;
    }
}

/** Locked: refine the timing at the expected FSW, where it fits best (the
 *  fitted level peaks a sample off now and then: 20 symbols of data around
 *  it pull it) */
static void track(struct ysfDemod *d, uint32_t cur)
{
    if (d->decided || after(d->syncAt - WINDOW, cur))
        return;

    struct fit f = fitFsw(d, cur);
    bool rightSign = (f.score < 0) == d->inverted;
    if (rightSign && fabsf(f.score) >= TRACK_SCORE
        && f.residual <= TRACK_RESIDUAL && fabsf(f.score) > d->peakScore) {
        d->peakLevel = fabsf(f.level);
        d->peakScore = fabsf(f.score);
        d->peakDc = f.dc;
        d->peakAt = cur;
    }

    if (cur != d->syncAt + WINDOW)
        return;

    d->decided = true;
    if (d->peakScore > 0) {
        /* The peak of one sync wanders a sample or two with the data around
         * it: the timing moves one sample a frame at most (200 ppm) */
        if (after(d->peakAt, d->syncAt))
            d->syncAt++;
        else if (after(d->syncAt, d->peakAt))
            d->syncAt--;
        d->syncFound = true;
        d->syncScore = d->peakScore;
        /* The level and DC smoothed a little */
        d->level = 0.7f * d->peakLevel + 0.3f * d->level;
        d->dc = 0.7f * d->peakDc + 0.3f * d->dc;
        d->missed = 0;
    } else {
        d->syncFound = false;
        d->missed++;
    }
    d->peakLevel = 0;
    d->peakScore = 0;
}

void ysfDemod_process(struct ysfDemod *d, const int16_t *samples, unsigned n)
{
    for (unsigned s = 0; s < n; s++) {
        float x0 = (float)samples[s];

        d->in[d->inPos] = x0;
        d->in[d->inPos + TAPS] = x0;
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

        uint32_t end = d->syncAt + (uint32_t)((YSF_FRAME_SYMBOLS - FSW) * SPS);
        if (cur == end) {
            emitFrame(d);
            if (d->missed >= YSF_DEMOD_MISSED) {
                d->locked = false;
                d->candidate = false;
            } else {
                d->syncAt += PERIOD;
                d->syncFound = false;
                d->decided = false;
            }
        }
    }
}
