/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <stddef.h>
#include <string.h>
#include "protocols/NXDN/NxdnCoding.h"
#include "protocols/NXDN/NxdnTrunk.h"

/* A frequency matches another within this, Hz */
#define SAME_HZ 1000

static bool same(uint32_t a, uint32_t b)
{
    return (a > b ? a - b : b - a) <= SAME_HZ;
}

static uint32_t field(const uint8_t *msg, unsigned at, unsigned n)
{
    uint32_t v = 0;
    for (unsigned i = at; i < at + n; i++)
        v = (v << 1) | ((msg[i >> 3] >> (7 - (i & 7))) & 1);
    return v;
}

bool nxdnTrunk_parse(const uint8_t *msg, bool dfa, struct nxdnCcMsg *out)
{
    memset(out, 0, sizeof(*out));
    out->type = msg[0] & 0x3F;

    switch (out->type) {
        case NXDN_MSG_VCALL_ASSGN:
        case NXDN_MSG_VCALL_ASSGN_DUP:
        case NXDN_MSG_DCALL_ASSGN:
        case NXDN_MSG_DCALL_ASSGN_DUP:
            /* CC option (8), call type (3), call option (5), source (16),
             * destination (16), call timer (6), channel (10); with DFA the
             * bandwidth (2) and the OFN (16) instead of the channel */
            out->emergency = (field(msg, 8, 8) & 0x80) != 0;
            out->callType = (uint8_t)field(msg, 16, 3);
            out->group = out->callType < 4;
            out->src = (uint16_t)field(msg, 24, 16);
            out->dst = (uint16_t)field(msg, 40, 16);
            out->channel = (uint16_t)(dfa ? field(msg, 64, 16) :
                                            field(msg, 62, 10));
            return true;

        case NXDN_MSG_CCH_INFO:
            /* Location (24), ch 1 status (6), ch 1 (10), ch 2 status (6),
             * ch 2 (10). Not read with DFA (its layout differs) */
            out->location = field(msg, 8, 24);
            if (dfa)
                return true;
            out->cc1Current = (field(msg, 32, 6) & 0x20) != 0;
            out->cc1 = (uint16_t)field(msg, 38, 10);
            out->cc2 = (uint16_t)field(msg, 54, 10);
            return true;

        case NXDN_MSG_SITE_INFO: {
            /* Location (24), channel structure (16), service (16),
             * restriction (24), channel access (24), version (8),
             * adjacent sites (4), control channels 1 and 2 (10 each) */
            out->location = field(msg, 8, 24);
            uint32_t ca = field(msg, 88, 24);
            out->dfa = (ca >> 23) & 1;
            out->dfaStep = (uint8_t)((ca >> 21) & 3);
            out->dfaBase = (uint8_t)((ca >> 18) & 7);
            out->cc1 = (uint16_t)field(msg, 124, 10);
            out->cc2 = (uint16_t)field(msg, 134, 10);
            return true;
        }

        default:
            return false;
    }
}

/* Everything but the known frequencies and what was learnt */
static void restart(struct nxdnTrunk *t, uint32_t hz)
{
    memset(t, 0, offsetof(struct nxdnTrunk, known));
    t->ccHz = hz;
    t->homeHz = hz;
    if (t->nKnown > NXDN_TRUNK_KNOWN)
        t->nKnown = 0;
    if (t->nMap > NXDN_TRUNK_MAP)
        t->nMap = 0;
}

void nxdnTrunk_init(struct nxdnTrunk *t, uint32_t hz)
{
    /* What was learnt stays, each entry its site's */
    restart(t, hz);
    t->nKnown = 0;
    memset(t->control, 0, sizeof(t->control));
    memset(t->misses, 0, sizeof(t->misses));
    memset(t->site, 0, sizeof(t->site));
    t->addingSite = 0;
}

void nxdnTrunk_moveCc(struct nxdnTrunk *t, uint32_t hz)
{
    restart(t, hz);
}

void nxdnTrunk_addKnown(struct nxdnTrunk *t, uint32_t hz)
{
    for (uint8_t i = 0; i < t->nKnown; i++)
        if (t->known[i] == hz)
            return;
    if (t->nKnown < NXDN_TRUNK_KNOWN) {
        t->site[t->nKnown] = t->addingSite;
        t->known[t->nKnown++] = hz;
    }
}

void nxdnTrunk_setSite(struct nxdnTrunk *t, uint8_t site)
{
    t->addingSite = site;
}

void nxdnTrunk_addControl(struct nxdnTrunk *t, uint32_t hz)
{
    nxdnTrunk_addKnown(t, hz);
    for (uint8_t i = 0; i < t->nKnown; i++)
        if (t->known[i] == hz)
            t->control[i] = true;
}

uint32_t nxdnTrunk_channelHz(const struct nxdnTrunk *t, uint16_t channel)
{
    if (t->dfa)
        return (t->dfaBaseHz && t->dfaStepHz) ?
                   t->dfaBaseHz + channel * t->dfaStepHz :
                   0;
    for (uint8_t i = 0; i < t->nMap; i++)
        if (t->map[i].site == t->homeHz && t->map[i].channel == channel)
            return t->map[i].hz;
    return 0;
}

static void learn(struct nxdnTrunk *t, uint16_t channel, uint32_t hz)
{
    /* At the site: one number to a frequency, one frequency to a number */
    for (uint8_t i = 0; i < t->nMap;) {
        if (t->map[i].site == t->homeHz
            && (t->map[i].channel == channel || same(t->map[i].hz, hz))) {
            t->map[i] = t->map[--t->nMap];
            continue;
        }
        i++;
    }
    /* Full: in place of another site's */
    uint8_t at = t->nMap;
    if (at >= NXDN_TRUNK_MAP) {
        for (at = 0; at < t->nMap && t->map[at].site == t->homeHz; at++)
            ;
    }
    if (at < NXDN_TRUNK_MAP) {
        t->map[at].channel = channel;
        t->map[at].hz = hz;
        t->map[at].site = t->homeHz;
        if (at == t->nMap)
            t->nMap++;
    }
    t->learnt = true;
    t->mapChanges++;
}

void nxdnTrunk_restore(struct nxdnTrunk *t, uint16_t channel, uint32_t hz)
{
    if (nxdnTrunk_channelHz(t, channel) != 0 || hz == 0)
        return; /* Learnt on air already: that one counts */
    learn(t, channel, hz);
    t->learnt = false;
}

static void forget(struct nxdnTrunk *t, uint16_t channel)
{
    for (uint8_t i = 0; i < t->nMap; i++) {
        if (t->map[i].site == t->homeHz && t->map[i].channel == channel) {
            t->map[i] = t->map[--t->nMap];
            t->mapChanges++;
            return;
        }
    }
}

/** The site's DFA settings (NXDN TS 1-A 6.5.36) */
static void setDfa(struct nxdnTrunk *t, const struct nxdnCcMsg *m)
{
    static const uint32_t bases[8] = { 0,         100000000, 330000000,
                                       400000000, 750000000, 0,
                                       0,         0 };
    t->dfa = true;
    t->dfaBaseHz = bases[m->dfaBase & 7];
    t->dfaStepHz = (m->dfaStep == 2) ? 1250 : (m->dfaStep == 3) ? 3125 : 0;
}

static bool skipped(struct nxdnTrunk *t, uint16_t dst, long long now)
{
    if (!t->skipOn)
        return false;
    if (now - t->skipLast > NXDN_TRUNK_SKIP_MS) {
        t->skipOn = false;
        return false;
    }
    if (dst != t->skipDst)
        return false;
    t->skipLast = now; /* Still assigned: still skipped */
    return true;
}

/** Tune to a frequency for the call */
static enum nxdnTrunkAction tuneTo(struct nxdnTrunk *t, uint32_t hz,
                                   long long now)
{
    t->away = true;
    t->trafficHz = hz;
    t->tunedAt = now;
    t->lastLock = now;
    t->lastVoice = now;
    t->firstVoice = 0;
    t->locked = false;
    t->everLocked = false;
    t->confirmed = false;
    return NXDN_TRUNK_FOLLOW;
}

/**
 * The frequencies the call may be on: the known ones near the control
 * channel, but not a control channel, nor one learnt for another number
 */
static void candidates(struct nxdnTrunk *t)
{
    /* The control channel's site in the list: only its frequencies */
    uint8_t site = 0;
    for (uint8_t i = 0; i < t->nKnown; i++)
        if (t->control[i] && same(t->known[i], t->ccHz))
            site = t->site[i];

    t->nCand = 0;
    for (uint8_t i = 0; i < t->nKnown && t->nCand < NXDN_TRUNK_HUNT; i++) {
        uint32_t hz = t->known[i];
        uint32_t off = hz > t->ccHz ? hz - t->ccHz : t->ccHz - hz;
        if (off > NXDN_TRUNK_NEAR_HZ || same(hz, t->ccHz) || t->control[i])
            continue;
        if (site != 0 && t->site[i] != 0 && t->site[i] != site)
            continue;
        bool taken = false;
        for (uint8_t j = 0; j < t->nMap; j++)
            taken |= t->map[j].site == t->homeHz && same(t->map[j].hz, hz);
        if (!taken)
            t->cand[t->nCand++] = hz;
    }
}

enum nxdnTrunkAction nxdnTrunk_control(struct nxdnTrunk *t,
                                       const struct nxdnCcMsg *m, uint8_t ran,
                                       long long now)
{
    if (t->away || t->hunting)
        return NXDN_TRUNK_STAY; /* The control channel is not heard there */
    t->ccSeen = true;
    t->lastCac = now;
    t->ran = ran;

    switch (m->type) {
        case NXDN_MSG_SITE_INFO:
            t->location = m->location;
            if (m->dfa)
                setDfa(t, m);
            t->cc1 = m->cc1;
            t->cc2 = m->cc2;
            return NXDN_TRUNK_STAY;

        case NXDN_MSG_CCH_INFO:
            t->location = m->location;
            return NXDN_TRUNK_STAY;

        case NXDN_MSG_VCALL_ASSGN:
        case NXDN_MSG_VCALL_ASSGN_DUP: {
            if (skipped(t, m->dst, now))
                return NXDN_TRUNK_STAY;
            t->call = *m;
            t->learnt = false;
            uint32_t hz = nxdnTrunk_channelHz(t, m->channel);
            if (hz != 0 && !same(hz, t->ccHz)) {
                t->hunting = false;
                return tuneTo(t, hz, now);
            }
            /* Not found a moment ago: not again yet (each look leaves
             * the control channel for a while) */
            if (t->lostAt != 0 && m->channel == t->lostCh
                && now - t->lostAt < NXDN_TRUNK_RETRY_MS)
                return NXDN_TRUNK_STAY;
            candidates(t);
            if (t->nCand == 0)
                return NXDN_TRUNK_STAY;
            t->hunting = true;
            return NXDN_TRUNK_MEASURE;
        }

        default:
            return NXDN_TRUNK_STAY;
    }
}

enum nxdnTrunkAction nxdnTrunk_measured(struct nxdnTrunk *t, const int16_t *dbm,
                                        long long now)
{
    /* Strongest first, those found empty before lower; the weak ones
     * dropped */
    uint32_t hz[NXDN_TRUNK_HUNT];
    int16_t level[NXDN_TRUNK_HUNT], rank[NXDN_TRUNK_HUNT];
    memcpy(hz, t->cand, sizeof(hz));
    memcpy(level, dbm, t->nCand * sizeof(level[0]));
    int16_t strongest = NXDN_TRUNK_FLOOR_DBM;
    for (uint8_t i = 0; i < t->nCand; i++)
        if (level[i] > strongest)
            strongest = level[i];
    uint8_t n = 0;
    for (uint8_t i = 0; i < t->nCand; i++) {
        if (level[i] < NXDN_TRUNK_FLOOR_DBM
            || level[i] < strongest - NXDN_TRUNK_SPAN_DB)
            continue;
        int16_t r = level[i];
        for (uint8_t k = 0; k < t->nKnown; k++)
            if (same(t->known[k], hz[i]))
                r -= NXDN_TRUNK_MISS_DB * t->misses[k];
        uint8_t j = n++;
        while (j > 0 && rank[j - 1] < r) {
            t->cand[j] = t->cand[j - 1];
            t->candDbm[j] = t->candDbm[j - 1];
            rank[j] = rank[j - 1];
            j--;
        }
        t->cand[j] = hz[i];
        t->candDbm[j] = level[i];
        rank[j] = r;
    }
    t->nCand = n;
    t->candAt = 0;
    if (n == 0) {
        t->hunting = false;
        t->why = "no list channel strong enough";
        t->lostCh = t->call.channel;
        t->lostAt = now;
        return NXDN_TRUNK_STAY;
    }
    return tuneTo(t, t->cand[0], now);
}

static enum nxdnTrunkAction goBack(struct nxdnTrunk *t, long long now,
                                   const char *why)
{
    t->why = why;
    t->away = false;
    t->hunting = false;
    t->trafficHz = 0;
    t->lastCac = now; /* Give the control channel its time again */
    return NXDN_TRUNK_RETURN;
}

/** This frequency is not the call's: the next one */
/** The frequency on now was found empty: lower next time */
static void missed(struct nxdnTrunk *t)
{
    for (uint8_t k = 0; k < t->nKnown; k++)
        if (same(t->known[k], t->trafficHz) && t->misses[k] < 8)
            t->misses[k]++;
}

static enum nxdnTrunkAction nextCandidate(struct nxdnTrunk *t, long long now,
                                          const char *why)
{
    t->why = why;
    if (++t->candAt >= t->nCand) {
        t->lostCh = t->call.channel;
        t->lostAt = now;
        return goBack(t, now, "not found on the list channels");
    }
    return tuneTo(t, t->cand[t->candAt], now);
}

void nxdnTrunk_traffic(struct nxdnTrunk *t, bool locked, bool control,
                       bool ranOk, bool voice, long long now)
{
    if (!t->away)
        return;
    t->locked = locked;
    if (locked) {
        t->lastLock = now;
        t->everLocked = true;
    }
    /* A control channel there (another of the site's): never a candidate */
    if (locked && control && t->hunting) {
        for (uint8_t i = 0; i < t->nKnown; i++)
            if (same(t->known[i], t->trafficHz))
                t->control[i] = true;
        t->why = "a control channel";
        t->firstVoice = -1; /* Moved on at the next tick */
    }
    if (voice) {
        t->lastVoice = now;
        if (ranOk && t->firstVoice == 0)
            t->firstVoice = now;
    }
}

enum nxdnTrunkAction nxdnTrunk_named(struct nxdnTrunk *t, uint16_t dst,
                                     bool ranOk, long long now)
{
    if (!t->away)
        return NXDN_TRUNK_STAY;
    bool ours = ranOk && dst == t->call.dst;
    if (t->hunting) {
        if (!ours)
            return nextCandidate(
                t, now, ranOk ? "another call there" : "another site's RAN");
        t->hunting = false;
        t->confirmed = true;
        if (!t->dfa)
            learn(t, t->call.channel, t->trafficHz);
        for (uint8_t k = 0; k < t->nKnown; k++)
            if (same(t->known[k], t->trafficHz))
                t->misses[k] = 0;
        return NXDN_TRUNK_STAY;
    }
    if (ours) {
        t->confirmed = true;
        return NXDN_TRUNK_STAY;
    }
    /* A learnt channel with another call on it, just after tuning, ours
     * never named there: learnt wrong. Otherwise the channel went to
     * another call (2026-12-03: TG 20040 straight after TG 100 on 50) */
    if (!t->confirmed && now - t->tunedAt < NXDN_TRUNK_ACQUIRE_MS && !t->dfa) {
        forget(t, t->call.channel);
        return goBack(t, now, "another call there: forgotten");
    }
    return goBack(t, now, "the channel went to another call");
}

enum nxdnTrunkAction nxdnTrunk_tick(struct nxdnTrunk *t, long long now)
{
    if (t->away && t->hunting) {
        if (t->firstVoice < 0)
            return nextCandidate(t, now, "a control channel");
        if (!t->everLocked && now - t->tunedAt > NXDN_TRUNK_TRY_LOCK_MS) {
            missed(t);
            return nextCandidate(t, now, "nothing there");
        }
        /* A carrier there, but no voice: the call ended as it came
         * (2026-12-03: unit 2765's transmissions under a second, then 9 s
         * of trying every other channel). Back, not on to the next */
        if (t->everLocked && t->firstVoice == 0
            && now - t->tunedAt > NXDN_TRUNK_TRY_VOICE_MS)
            return goBack(t, now, "a carrier but no voice: the call ended");
        /* Voice on the site's RAN, the call not named yet: taken, not
         * learnt (the assignment names the call shown) */
        if (t->firstVoice > 0 && now - t->firstVoice > NXDN_TRUNK_TRY_NAME_MS)
            t->hunting = false;
        return NXDN_TRUNK_STAY;
    }
    if (t->away) {
        if (!t->everLocked) {
            if (now - t->tunedAt < NXDN_TRUNK_ACQUIRE_MS)
                return NXDN_TRUNK_STAY;
            return goBack(t, now, "nothing on the traffic channel");
        }
        if (!t->locked && now - t->lastLock > NXDN_TRUNK_LOST_MS)
            return goBack(t, now, "signal lost");
        if (now - t->lastVoice > NXDN_TRUNK_HANG_MS)
            return goBack(t, now, "call over");
        if (now - t->tunedAt > NXDN_TRUNK_MAX_MS)
            return goBack(t, now, "longest call");
        return NXDN_TRUNK_STAY;
    }

    /* A control channel away from home went quiet: back home */
    if (t->ccSeen && t->ccHz != t->homeHz
        && now - t->lastCac > NXDN_TRUNK_CC_LOST_MS) {
        t->ccHz = t->homeHz;
        t->lastCac = now;
        t->why = "control channel quiet";
        return NXDN_TRUNK_RETURN;
    }
    return NXDN_TRUNK_STAY;
}

enum nxdnTrunkAction nxdnTrunk_leave(struct nxdnTrunk *t, long long now)
{
    if (!t->away)
        return NXDN_TRUNK_STAY;
    t->skipOn = true;
    t->skipDst = t->call.dst;
    t->skipLast = now;
    return goBack(t, now, "call left");
}

uint32_t nxdnTrunk_target(const struct nxdnTrunk *t)
{
    return t->away ? t->trafficHz : t->ccHz;
}
