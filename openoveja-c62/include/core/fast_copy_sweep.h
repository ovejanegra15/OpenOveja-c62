/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef FAST_COPY_SWEEP_H
#define FAST_COPY_SWEEP_H

#include <stdbool.h>
#include <stdint.h>
#include "core/datatypes.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Fast copy of a DMR radio (core/fast_copy.h). The frequency counter reads
 * a TDMA signal wrong: it transmits in bursts of 27.5 ms every 60 ms, and
 * the counter's 0.2 s reading falls with the gaps. So DMR looks for the
 * radio by its signal strength instead: a coarse sweep of the band
 * outwards from where the radio is tuned, then a fine one around the
 * strongest step.
 *
 * A step read once can fall in a gap. Steps are read in groups: the
 * caller reads every step of the group over and over, a round a few ms,
 * for at least one whole DMR frame (FCSWEEP_GROUP_MS), so each step is
 * read inside a burst. The strongest reading of a step is its strength.
 */

/** Coarse step, with the receiver's 25 kHz filter, Hz */
#define FCSWEEP_STEP_HZ 25000u
/** Steps read together: a round of the group (about 1.6 ms a step) is
 * shorter than a burst (27.5 ms), so every burst holds a reading of each */
#define FCSWEEP_GROUP 10
/** A group is read for at least this long: a DMR frame and a bit, ms */
#define FCSWEEP_GROUP_MS 70
/** A radio next to this one is at least this strong, dBm */
#define FCSWEEP_MIN_RSSI (-70)
/** Coarse steps after the strongest before it is taken (both sides) */
#define FCSWEEP_PAST 16
/** Fine step, with the 12.5 kHz filter, Hz */
#define FCSWEEP_FINE_STEP_HZ 2500u
/** The fine sweep goes this far either side of the coarse one, Hz */
#define FCSWEEP_FINE_SPAN_HZ 25000u
/** Fine steps */
#define FCSWEEP_FINE_N ((2 * FCSWEEP_FINE_SPAN_HZ) / FCSWEEP_FINE_STEP_HZ + 1)
/** Fine steps this close to the strongest count as the channel, dB */
#define FCSWEEP_FINE_DB 3
/** Known frequencies (the channel list's, the last one found) read before
 * the band */
#define FCSWEEP_LIST_MAX 128
/** One of them is taken only this strong: a radio right next to this one,
 * not a base station further off on a channel of the list, dBm */
#define FCSWEEP_LIST_MIN_RSSI (-55)

enum fcSweepPhase {
    FCSWEEP_COARSE,
    FCSWEEP_FINE,
    FCSWEEP_DONE,
    FCSWEEP_LIST, /**< The known frequencies first */
};

struct fcSweep {
    enum fcSweepPhase phase;
    uint32_t start;  /**< Where the coarse sweep starts, Hz */
    uint32_t lo, hi; /**< The band, Hz */
    uint32_t i;      /**< Next coarse step number (0, +1, -1, +2, ...) */
    bool bandDone;   /**< The coarse steps have left the band both ways */

    /* The group being read */
    uint8_t n;                  /**< Steps in it */
    uint32_t hz[FCSWEEP_GROUP]; /**< Their frequencies */
    rssi_t max[FCSWEEP_GROUP];  /**< Their strongest reading */
    long long since;            /**< When it started */
    bool wide;                  /**< Read with the 25 kHz filter */

    rssi_t best;                /**< Strongest coarse step */
    uint32_t bestHz;
    uint16_t past;              /**< Coarse steps since the strongest */
    uint16_t passes;            /**< Whole coarse passes with nothing found */
    uint32_t fineLo;            /**< First fine step, Hz */
    uint8_t fineNext;           /**< Next fine step to put in a group */
    rssi_t fine[FCSWEEP_FINE_N];
    uint32_t found;             /**< The frequency found, FCSWEEP_DONE */

    uint32_t list[FCSWEEP_LIST_MAX]; /**< Known frequencies, FCSWEEP_LIST */
    uint16_t nList;
    uint16_t listNext;               /**< Next one to put in a group */
};

/**
 * Coarse step i's offset from the start, in steps: 0, +1, -1, +2, -2...
 */
static inline int32_t fcSweep_offset(uint32_t i)
{
    return (i & 1u) ? (int32_t)((i + 1u) / 2u) : -(int32_t)(i / 2u);
}

/**
 * The next coarse step in the band.
 *
 * @return false once both sides have left the band.
 */
static inline bool fcSweep_nextCoarse(struct fcSweep *s, uint32_t *hz)
{
    for (;;) {
        int32_t off = fcSweep_offset(s->i);
        int64_t f = (int64_t)s->start + (int64_t)off * FCSWEEP_STEP_HZ;
        int64_t reach = (int64_t)((off < 0) ? -off : off) * FCSWEEP_STEP_HZ;
        if (reach > (int64_t)(s->start - s->lo)
            && reach > (int64_t)(s->hi - s->start))
            return false;
        s->i++;
        if (f >= (int64_t)s->lo && f <= (int64_t)s->hi) {
            *hz = (uint32_t)f;
            return true;
        }
    }
}

/**
 * @return how much of the band this coarse pass has covered, 0 to 100 (100
 * once narrowing down).
 */
static inline uint8_t fcSweep_percent(const struct fcSweep *s)
{
    if (s->phase == FCSWEEP_LIST)
        return 0;
    if (s->phase != FCSWEEP_COARSE || s->bandDone)
        return 100;
    uint32_t far = s->start - s->lo;
    if (s->hi - s->start > far)
        far = s->hi - s->start;
    if (far == 0)
        return 100;
    int32_t off = fcSweep_offset(s->i);
    uint32_t reach = (uint32_t)((off < 0) ? -off : off) * FCSWEEP_STEP_HZ;
    uint32_t p = (uint32_t)(((uint64_t)reach * 100u) / far);
    return (uint8_t)((p > 100u) ? 100u : p);
}

/**
 * The fine steps' centre: the middle of those within FCSWEEP_FINE_DB of the
 * strongest.
 */
static inline uint32_t fcSweep_fineCentre(const struct fcSweep *s)
{
    rssi_t m = s->fine[0];
    for (int k = 1; k < (int)FCSWEEP_FINE_N; k++)
        if (s->fine[k] > m)
            m = s->fine[k];
    int a = -1, b = -1;
    for (int k = 0; k < (int)FCSWEEP_FINE_N; k++) {
        if (s->fine[k] >= m - FCSWEEP_FINE_DB) {
            if (a < 0)
                a = k;
            b = k;
        }
    }
    return s->fineLo + (uint32_t)(a + b) * FCSWEEP_FINE_STEP_HZ / 2u;
}

static inline void fcSweep_newGroup(struct fcSweep *s, long long now)
{
    for (int k = 0; k < FCSWEEP_GROUP; k++)
        s->max[k] = -200;
    s->since = now;
}

/** The next coarse group; when the band is done, bandDone. */
static inline void fcSweep_coarseGroup(struct fcSweep *s, long long now)
{
    s->wide = true;
    s->n = 0;
    while (s->n < FCSWEEP_GROUP && !s->bandDone) {
        if (fcSweep_nextCoarse(s, &s->hz[s->n]))
            s->n++;
        else
            s->bandDone = true;
    }
    fcSweep_newGroup(s, now);
}

static inline void fcSweep_listGroup(struct fcSweep *s, long long now)
{
    s->wide = true;
    s->n = 0;
    while (s->n < FCSWEEP_GROUP && s->listNext < s->nList)
        s->hz[s->n++] = s->list[s->listNext++];
    fcSweep_newGroup(s, now);
}

static inline void fcSweep_fineGroup(struct fcSweep *s, long long now)
{
    s->wide = false;
    s->n = 0;
    while (s->n < FCSWEEP_GROUP && s->fineNext < FCSWEEP_FINE_N) {
        s->hz[s->n++] = s->fineLo + s->fineNext * FCSWEEP_FINE_STEP_HZ;
        s->fineNext++;
    }
    fcSweep_newGroup(s, now);
}

static inline void fcSweep_startFine(struct fcSweep *s, long long now)
{
    s->phase = FCSWEEP_FINE;
    s->fineLo = (s->bestHz > s->lo + FCSWEEP_FINE_SPAN_HZ) ?
                    s->bestHz - FCSWEEP_FINE_SPAN_HZ :
                    s->lo;
    s->fineNext = 0;
    fcSweep_fineGroup(s, now);
}

/**
 * Start a sweep: then read the group (fcSweep_read()) and end the call
 * (fcSweep_endCall()) on each call.
 *
 * @param start: where to start, Hz (the radio's frequency).
 * @param lo, hi: the band, Hz.
 */
static inline void fcSweep_init(struct fcSweep *s, uint32_t start, uint32_t lo,
                                uint32_t hi, long long now)
{
    if (start < lo)
        start = lo;
    if (start > hi)
        start = hi;
    s->phase = FCSWEEP_COARSE;
    s->start = start;
    s->lo = lo;
    s->hi = hi;
    s->i = 0;
    s->bandDone = false;
    s->best = -200;
    s->bestHz = start;
    s->past = 0;
    s->passes = 0;
    s->found = 0;
    s->nList = 0;
    s->listNext = 0;
    fcSweep_coarseGroup(s, now);
}

/**
 * After fcSweep_init(): a known frequency to read before the band (in the
 * band, once each, up to FCSWEEP_LIST_MAX).
 */
static inline void fcSweep_addKnown(struct fcSweep *s, uint32_t hz)
{
    if (hz < s->lo || hz > s->hi || s->nList >= FCSWEEP_LIST_MAX)
        return;
    for (uint16_t i = 0; i < s->nList; i++)
        if (s->list[i] == hz)
            return;
    s->list[s->nList++] = hz;
}

/**
 * After the known frequencies are added: read them first, then the band.
 */
static inline void fcSweep_startList(struct fcSweep *s, long long now)
{
    if (s->nList == 0)
        return;
    s->phase = FCSWEEP_LIST;
    s->listNext = 0;
    fcSweep_listGroup(s, now);
}

/**
 * The strength read on step k of the group (s->hz[k], with s->wide).
 */
static inline void fcSweep_read(struct fcSweep *s, int k, rssi_t rssi)
{
    if (rssi > s->max[k])
        s->max[k] = rssi;
}

/**
 * After reading the group once: once it has been read long enough, the
 * next group.
 *
 * @return true when the sweep is done (s->found).
 */
static inline bool fcSweep_endCall(struct fcSweep *s, long long now)
{
    if (s->phase == FCSWEEP_DONE)
        return true;
    if (now - s->since < FCSWEEP_GROUP_MS)
        return false;

    if (s->phase == FCSWEEP_LIST) {
        for (int k = 0; k < s->n; k++) {
            if (s->max[k] > s->best) {
                s->best = s->max[k];
                s->bestHz = s->hz[k];
            }
        }
        if (s->listNext < s->nList) {
            fcSweep_listGroup(s, now);
            return false;
        }
        if (s->best >= FCSWEEP_LIST_MIN_RSSI) {
            fcSweep_startFine(s, now);
            return false;
        }
        /* Not on a known frequency: the band */
        s->phase = FCSWEEP_COARSE;
        s->best = -200;
        s->bestHz = s->start;
        s->past = 0;
        fcSweep_coarseGroup(s, now);
        return false;
    }

    if (s->phase == FCSWEEP_FINE) {
        for (int k = 0; k < s->n; k++)
            s->fine[(s->hz[k] - s->fineLo) / FCSWEEP_FINE_STEP_HZ] = s->max[k];
        if (s->fineNext < FCSWEEP_FINE_N) {
            fcSweep_fineGroup(s, now);
            return false;
        }
        s->phase = FCSWEEP_DONE;
        s->found = fcSweep_fineCentre(s);
        return true;
    }

    /* Coarse, in the order the steps were taken */
    for (int k = 0; k < s->n; k++) {
        if (s->max[k] > s->best) {
            s->best = s->max[k];
            s->bestHz = s->hz[k];
            s->past = 0;
        } else if (s->best >= FCSWEEP_MIN_RSSI) {
            s->past++;
        }
    }
    if (s->best >= FCSWEEP_MIN_RSSI
        && (s->past >= FCSWEEP_PAST || s->bandDone)) {
        fcSweep_startFine(s, now);
        return false;
    }
    if (s->bandDone) {
        /* Nothing on the whole band: again */
        s->passes++;
        s->i = 0;
        s->bandDone = false;
        s->best = -200;
        s->past = 0;
    }
    fcSweep_coarseGroup(s, now);
    return false;
}

#ifdef __cplusplus
}
#endif

#endif /* FAST_COPY_SWEEP_H */
