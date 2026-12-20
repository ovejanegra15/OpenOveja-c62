/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenOveja-c62 Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "core/tetra_scan.h"
#include <string.h>

/* All times in milliseconds. */
#define SETTLE_MS        75     /* PLL and RSSI filter settling after a retune */
#define MEASURE_MS       25     /* Level measurement window                    */
#define LINGER_MS        1300   /* A multiframe lasts 1.02 s: wait for sync    */
#define INFO_WAIT_MS     1500   /* After sync, wait for MCC/MNC/CC             */
#define SYNC_HOLD_MS     120    /* Sync must last this long to count           */

#define CANDIDATE_MARGIN 8      /* dB above the noise floor                    */

/* Voice hunt */
#define WATCH_NOSYNC_MS  4000   /* A cell that does not sync in this time is gone */
#define WATCH_MS         6000   /* Quiet cell: time to wait for a call            */
#define WATCH_ACTIVE_MS  20000  /* Cell with calls, none clear: longest watch     */
#define ENC_GRACE_MS     1500   /* Encrypted call: leave after this               */
#define HANG_MS          6000   /* Clear voice gone: stay this long, then move on */
#define RESURVEY_MS      600000 /* Survey again every ten minutes                 */

static void rangeLimits(uint8_t range, uint32_t *start, uint32_t *stop)
{
    if (range == 2) {
        *start = TETRA_SCAN_P2_START_HZ;
        *stop  = TETRA_SCAN_P2_STOP_HZ;
    } else {
        *start = TETRA_SCAN_P1_START_HZ;
        *stop  = TETRA_SCAN_P1_STOP_HZ;
    }
}

static void goTo(struct tetraScan *s, uint32_t freq, long long now)
{
    s->freq   = freq;
    s->tState = now;
    s->tSync  = 0;
    s->state  = TETRA_SCAN_SETTLE;
}

static int8_t clampLevel(int32_t v)
{
    if (v > 127)
        return 127;
    if (v < -128)
        return -128;
    return (int8_t)v;
}

static void setRange(struct tetraScan *s, uint8_t range)
{
    uint32_t start, stop;
    rangeLimits(range, &start, &stop);
    s->range    = (range == 2) ? 2 : 1;
    s->start    = start;
    s->stop     = stop;
    s->numSteps = (uint16_t)((stop - start) / TETRA_SCAN_STEP_HZ) + 1;
    if (s->numSteps > TETRA_SCAN_MAX_STEPS)
        s->numSteps = TETRA_SCAN_MAX_STEPS;
}

/** Start a new survey of the range from its first step. */
static void startSurvey(struct tetraScan *s, long long now, uint32_t *tune)
{
    s->verifying = false;
    s->idx       = 0;
    s->numCand   = 0;
    s->candPos   = 0;
    goTo(s, s->start, now);
    *tune = s->freq;
}

/** Noise floor: the 25th percentile of the levels, which signals cannot raise. */
static int32_t surveyFloor(const struct tetraScan *s)
{
    uint16_t hist[256];
    memset(hist, 0, sizeof(hist));
    for (uint16_t i = 0; i < s->numSteps; i++)
        hist[(int)s->level[i] + 128]++;

    uint16_t target = s->numSteps / 4;
    uint16_t acc    = 0;
    for (int v = 0; v < 256; v++) {
        acc += hist[v];
        if (acc > target)
            return v - 128;
    }
    return s->level[0];
}

/** Pick the local maxima well above the floor, strongest first. */
static void pickCandidates(struct tetraScan *s)
{
    s->floorDbm   = surveyFloor(s);
    s->floorValid = true;
    s->numCand    = 0;
    s->candPos    = 0;

    int32_t threshold = s->floorDbm + CANDIDATE_MARGIN;

    for (uint16_t i = 0; i < s->numSteps; i++) {
        int32_t v    = s->level[i];
        int32_t prev = (i > 0) ? s->level[i - 1] : -128;
        int32_t next = (i + 1 < s->numSteps) ? s->level[i + 1] : -128;

        if ((v < threshold) || (v < prev) || (v <= next))
            continue;

        // Insert sorted by level, strongest first, keeping the best few
        uint8_t pos = s->numCand;
        while ((pos > 0) && (s->level[s->cand[pos - 1]] < v))
            pos--;

        if (pos >= TETRA_SCAN_MAX_CAND)
            continue;

        uint8_t last = (s->numCand < TETRA_SCAN_MAX_CAND) ? s->numCand
                                                          : TETRA_SCAN_MAX_CAND - 1;
        for (uint8_t k = last; k > pos; k--)
            s->cand[k] = s->cand[k - 1];

        s->cand[pos] = i;
        if (s->numCand < TETRA_SCAN_MAX_CAND)
            s->numCand++;
    }
}

static void watchCell(struct tetraScan *s, long long now, uint32_t *tune);

/** Verify the next candidate, or begin a new survey when none is left. */
static void nextCandidate(struct tetraScan *s, long long now, uint32_t *tune)
{
    if (s->verifying && (s->candPos < s->numCand)) {
        uint16_t i = s->cand[s->candPos++];
        s->rssi = s->level[i];
        goTo(s, s->start + (uint32_t)i * TETRA_SCAN_STEP_HZ, now);
        *tune = s->freq;
    } else if (s->hunt) {
        // Hunt: with both ranges, P1 done -> survey P2. Then watch the cells
        if ((s->huntRange == 0) && (s->range == 1)) {
            setRange(s, 2);
            startSurvey(s, now, tune);
        } else if (s->numHits > 0) {
            s->watching    = true;
            s->verifying   = false;
            s->tSurveyDone = now;
            s->cur         = 0;
            watchCell(s, now, tune);
        } else {
            // Nothing found anywhere: start over
            s->sweeps++;
            setRange(s, (s->huntRange == 2) ? 2 : 1);
            startSurvey(s, now, tune);
        }
    } else {
        s->sweeps++;
        startSurvey(s, now, tune);
    }
}

/** Tune to the cell s->cur and start watching it. */
static void watchCell(struct tetraScan *s, long long now, uint32_t *tune)
{
    uint32_t f = s->hits[s->cur].freq;

    s->activity = false;
    s->followHz = 0;
    goTo(s, f, now);
    s->tWatch = 0;      // set when the receiver has settled
    *tune = f;
}

/** Move to the next cell, or survey again when it is time. Returns true to retune. */
static bool nextCell(struct tetraScan *s, long long now, uint32_t *tune)
{
    if ((now - s->tSurveyDone) >= RESURVEY_MS) {
        s->sweeps++;
        s->watching = false;
        s->numHits  = 0;
        setRange(s, (s->huntRange == 2) ? 2 : 1);
        startSurvey(s, now, tune);
        return true;
    }

    if (s->numHits <= 1) {
        // The only cell, and the receiver is already on it: watch it again
        // without retuning, which would reset the receiver.
        s->activity = false;
        s->followHz = 0;
        s->tWatch   = now;
        s->state    = TETRA_SCAN_HUNT;
        return false;
    }

    s->cur = (uint8_t)((s->cur + 1) % s->numHits);
    watchCell(s, now, tune);
    return true;
}

void tetraScan_start(struct tetraScan *s, uint8_t range, long long now,
                     uint32_t *tune)
{
    uint32_t start, stop;
    rangeLimits(range, &start, &stop);

    memset(s, 0, sizeof(*s));
    s->range    = (range == 2) ? 2 : 1;
    s->start    = start;
    s->stop     = stop;
    s->numSteps = (uint16_t)((stop - start) / TETRA_SCAN_STEP_HZ) + 1;
    if (s->numSteps > TETRA_SCAN_MAX_STEPS)
        s->numSteps = TETRA_SCAN_MAX_STEPS;

    startSurvey(s, now, tune);
}

void tetraScan_startHunt(struct tetraScan *s, uint8_t range, long long now,
                         uint32_t *tune)
{
    memset(s, 0, sizeof(*s));
    s->hunt      = true;
    s->huntRange = (range > 2) ? 0 : range;
    setRange(s, (range == 2) ? 2 : 1);
    startSurvey(s, now, tune);
}

void tetraScan_stop(struct tetraScan *s)
{
    s->state = TETRA_SCAN_IDLE;
}

void tetraScan_resume(struct tetraScan *s, long long now, uint32_t *tune)
{
    nextCandidate(s, now, tune);
}

static void recordHit(struct tetraScan *s, const struct tetraScanObs *o)
{
    struct tetraScanHit hit;
    hit.freq = s->freq;
    hit.rssi = o->rssi;
    hit.dmo  = o->dmo;
    hit.info = o->info;
    hit.mcc  = o->mcc;
    hit.mnc  = o->mnc;
    hit.cc   = o->cc;

    // Same frequency seen again: update it instead of adding a duplicate
    for (uint8_t i = 0; i < s->numHits; i++) {
        if (s->hits[i].freq == hit.freq) {
            s->hits[i] = hit;
            return;
        }
    }

    if (s->numHits < TETRA_SCAN_MAX_HITS) {
        s->hits[s->numHits++] = hit;
    } else {
        memmove(&s->hits[0], &s->hits[1],
                (TETRA_SCAN_MAX_HITS - 1) * sizeof(s->hits[0]));
        s->hits[TETRA_SCAN_MAX_HITS - 1] = hit;
    }
}

bool tetraScan_update(struct tetraScan *s, const struct tetraScanObs *o,
                      uint32_t *tune)
{
    long long elapsed = o->now - s->tState;

    switch (s->state) {
    case TETRA_SCAN_SETTLE:
        if (elapsed >= SETTLE_MS) {
            s->state  = s->watching ? TETRA_SCAN_HUNT
                      : (s->verifying ? TETRA_SCAN_LINGER : TETRA_SCAN_MEASURE);
            s->tState = o->now;
            s->tSync  = 0;
            s->rssi   = o->rssi;
            if (s->watching)
                s->tWatch = o->now;
        }
        break;

    case TETRA_SCAN_MEASURE:
        // Survey: keep the strongest reading of the window
        if (o->rssi > s->rssi)
            s->rssi = o->rssi;

        if (elapsed >= MEASURE_MS) {
            s->level[s->idx] = clampLevel(s->rssi);
            s->idx++;

            if (s->idx < s->numSteps) {
                goTo(s, s->start + (uint32_t)s->idx * TETRA_SCAN_STEP_HZ, o->now);
                *tune = s->freq;
                return true;
            }

            // Survey complete: verify the peaks
            pickCandidates(s);
            s->verifying = true;
            nextCandidate(s, o->now, tune);
            return true;
        }
        break;

    case TETRA_SCAN_LINGER:
        s->rssi = o->rssi;

        if (o->sync) {
            if (s->tSync == 0)
                s->tSync = o->now;

            bool held   = (o->now - s->tSync) >= SYNC_HOLD_MS;
            bool waited = (o->now - s->tSync) >= INFO_WAIT_MS;

            if (held && (o->info || waited)) {
                recordHit(s, o);
                if (s->hunt) {
                    // Hunt: keep going, every cell is watched afterwards
                    nextCandidate(s, o->now, tune);
                    return true;
                }
                s->state = TETRA_SCAN_FOUND;
                break;
            }
        } else {
            s->tSync = 0;   // lost it: the hold time starts again
        }

        if ((elapsed >= (LINGER_MS + INFO_WAIT_MS))
            || ((s->tSync == 0) && (elapsed >= LINGER_MS))) {
            // Strong signal that is not TETRA (or too weak to lock to)
            nextCandidate(s, o->now, tune);
            return true;
        }
        break;

    case TETRA_SCAN_HUNT: {
        long long watched = o->now - s->tWatch;
        s->rssi = o->rssi;

        if (o->clearVoice) {
            // Clear voice: stay and listen (a followed call changes carrier by itself)
            s->state      = TETRA_SCAN_LISTEN;
            s->tVoice     = o->now;
            s->lastTalker = o->talker;
            s->lastDst    = o->callDst;
            s->followHz   = o->following ? o->followHz : 0;
            s->voiceCalls++;
            break;
        }

        if (o->call)
            s->activity = true;

        bool leave = false;
        if (!o->sync && (watched >= WATCH_NOSYNC_MS))
            leave = true;                               // cell gone
        else if (o->call && o->callEnc && (watched >= ENC_GRACE_MS))
            leave = true;                               // encrypted: not for us
        else if (!o->call && (watched >= WATCH_MS))
            leave = true;                               // quiet
        else if (watched >= WATCH_ACTIVE_MS)
            leave = true;                               // calls, but none clear

        if (leave && nextCell(s, o->now, tune))
            return true;
        break;
    }

    case TETRA_SCAN_LISTEN:
        s->rssi = o->rssi;
        if (o->clearVoice) {
            s->tVoice = o->now;
            if (o->talker != 0)
                s->lastTalker = o->talker;
            if (o->callDst != 0)
                s->lastDst = o->callDst;
            s->followHz = o->following ? o->followHz : 0;
        } else if ((o->now - s->tVoice) >= HANG_MS) {
            // The call is over: carry on with the hunt
            s->followHz = 0;
            s->state    = TETRA_SCAN_HUNT;
            if (nextCell(s, o->now, tune))
                return true;
        }
        break;

    case TETRA_SCAN_FOUND:
    case TETRA_SCAN_IDLE:
    default:
        break;
    }

    return false;
}
