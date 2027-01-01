/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <pthread.h>
#include <string.h>
#include "protocols/NXDN/NxdnStatus.h"

static pthread_mutex_t statusMutex = PTHREAD_MUTEX_INITIALIZER;
static struct nxdnStatus status;

void nxdn_getStatus(struct nxdnStatus *out)
{
    pthread_mutex_lock(&statusMutex);
    *out = status;
    pthread_mutex_unlock(&statusMutex);
}

const struct nxdnStatusCall *nxdn_shownCall(const struct nxdnStatus *s,
                                            long long now)
{
    if (s->current.active)
        return &s->current;
    if (s->nRecent > 0 && !s->recentStopped
        && now - s->recent[0].last < NXDN_STATUS_HANG_MS)
        return &s->recent[0];
    return NULL;
}

/* The call on was stopped on the keypad: hidden and silent until it ends */
static bool stopped;
static volatile uint32_t stops;
/* The settings: RAN + 1 (0 any), encrypted hidden, trunks followed */
static volatile uint8_t ranFilter;
static volatile bool hideEncrypted;
static volatile bool followCalls = true;
/* The call on is hidden by them: silent until it ends */
static bool filtered;

/* The strongest search: the request, then the answer */
static uint32_t strongReq[NXDN_STRONGEST_MAX];
static uint8_t strongReqN;
static uint32_t strongHz;
static int16_t strongDbm;
static bool strongNew;

void nxdnStatus_requestStrongest(const uint32_t *hz, uint8_t n)
{
    if (n > NXDN_STRONGEST_MAX)
        n = NXDN_STRONGEST_MAX;
    pthread_mutex_lock(&statusMutex);
    memcpy(strongReq, hz, n * sizeof(hz[0]));
    strongReqN = n;
    strongNew = false;
    pthread_mutex_unlock(&statusMutex);
}

uint8_t nxdnStatus_takeStrongestRequest(uint32_t *hz)
{
    pthread_mutex_lock(&statusMutex);
    uint8_t n = strongReqN;
    memcpy(hz, strongReq, n * sizeof(hz[0]));
    strongReqN = 0;
    pthread_mutex_unlock(&statusMutex);
    return n;
}

void nxdnStatus_setStrongest(uint32_t hz, int16_t dbm)
{
    pthread_mutex_lock(&statusMutex);
    strongHz = hz;
    strongDbm = dbm;
    strongNew = true;
    pthread_mutex_unlock(&statusMutex);
}

bool nxdnStatus_takeStrongest(uint32_t *hz, int16_t *dbm)
{
    pthread_mutex_lock(&statusMutex);
    bool fresh = strongNew;
    *hz = strongHz;
    *dbm = strongDbm;
    strongNew = false;
    pthread_mutex_unlock(&statusMutex);
    return fresh;
}

void nxdnStatus_setFilter(uint8_t ran, bool hideEnc, bool follow)
{
    ranFilter = (ran <= 64) ? ran : 0;
    hideEncrypted = hideEnc;
    followCalls = follow;
}

/* The talkgroup filter, NULL for all */
static bool (*volatile tgFilter)(uint32_t tg);
static volatile uint32_t holdTg; /* Talkgroup held, 0 for none */

void nxdnStatus_setHold(uint32_t tg)
{
    holdTg = tg;
}

uint32_t nxdnStatus_hold(void)
{
    return holdTg;
}

void nxdnStatus_setTgFilter(bool (*passes)(uint32_t tg))
{
    tgFilter = passes;
}

bool nxdnStatus_tgPasses(uint32_t tg)
{
    uint32_t hold = holdTg;
    if (hold != 0)
        return tg == hold;
    bool (*passes)(uint32_t) = tgFilter;
    return passes == NULL || passes(tg);
}

bool nxdnStatus_wanted(const struct nxdnCall *c)
{
    uint8_t ran = ranFilter;
    if (ran != 0 && c->ranKnown && c->ran != ran - 1)
        return false;
    if (hideEncrypted && c->ids && c->cipher != NXDN_CIPHER_NONE)
        return false;
    if (c->ids && c->group && !nxdnStatus_tgPasses(c->dst))
        return false;
    if (holdTg != 0 && c->ids && !c->group)
        return false;
    return true;
}

uint8_t nxdnStatus_ranFilter(void)
{
    return ranFilter;
}

bool nxdnStatus_follow(void)
{
    return followCalls;
}

uint32_t nxdnStatus_stops(void)
{
    return stops;
}

void nxdnStatus_setTrunk(bool control, uint32_t tunedHz, uint32_t followHz,
                         uint32_t location)
{
    pthread_mutex_lock(&statusMutex);
    status.control = control;
    status.tunedHz = tunedHz;
    status.followHz = followHz;
    status.location = location;
    pthread_mutex_unlock(&statusMutex);
}

void nxdnStatus_setSearching(bool searching)
{
    pthread_mutex_lock(&statusMutex);
    status.searching = searching;
    pthread_mutex_unlock(&statusMutex);
}

static volatile uint8_t searchRequests;

void nxdnStatus_requestSearch(void)
{
    searchRequests++;
}

uint8_t nxdnStatus_searchRequests(void)
{
    return searchRequests;
}

void nxdnStatus_reset(uint32_t freq)
{
    pthread_mutex_lock(&statusMutex);
    struct nxdnStatusCall recent[NXDN_STATUS_RECENT];
    uint8_t nRecent = status.nRecent;
    memcpy(recent, status.recent, sizeof(recent));
    memset(&status, 0, sizeof(status));
    memcpy(status.recent, recent, sizeof(recent));
    status.nRecent = nRecent;
    status.tunedHz = freq;
    stopped = false;
    filtered = false;
    pthread_mutex_unlock(&statusMutex);
}

/** Add a call that ended to the recent ones, newest first */
static void addRecent(const struct nxdnStatusCall *c)
{
    struct nxdnStatusCall e = *c;

    e.active = false;
    /* The same call again (talk and pause) replaces its entry */
    for (uint8_t i = 0; i < status.nRecent; i++) {
        const struct nxdnCall *o = &status.recent[i].call;
        if (o->ids && e.call.ids && o->dst == e.call.dst && o->src == e.call.src
            && o->group == e.call.group) {
            memmove(&status.recent[i], &status.recent[i + 1],
                    (status.nRecent - i - 1) * sizeof(status.recent[0]));
            status.nRecent--;
            break;
        }
    }
    if (status.nRecent == NXDN_STATUS_RECENT)
        status.nRecent--;
    memmove(&status.recent[1], &status.recent[0],
            status.nRecent * sizeof(status.recent[0]));
    status.recent[0] = e;
    status.nRecent++;
    status.recentStopped = false;
}

bool nxdnStatus_stopCall(long long now)
{
    pthread_mutex_lock(&statusMutex);
    struct nxdnStatusCall *s = &status.current;
    bool on = s->active;
    if (on) {
        stopped = true;
        stops++;
        s->last = now;
        s->active = false;
        addRecent(s);
        status.recentStopped = true;
    } else if (status.nRecent > 0 && !status.recentStopped
               && now - status.recent[0].last < NXDN_STATUS_HANG_MS) {
        /* Ended, still shown (and its speech playing out): hidden */
        status.recentStopped = true;
        on = true;
    }
    pthread_mutex_unlock(&statusMutex);
    return on;
}

bool nxdnStatus_onEvent(const struct nxdnEvent *ev, long long now)
{
    bool wanted = true;
    pthread_mutex_lock(&statusMutex);
    struct nxdnStatusCall *s = &status.current;
    if (ev->type == NXDN_EV_CALL && ev->u.call.call.ids) {
        status.heard = ev->u.call.call;
        status.heardKnown = true;
    }
    /* Stopped on the keypad: until it ends, or another starts */
    if (stopped && ev->type == NXDN_EV_CALL) {
        if (ev->u.call.what == NXDN_CALL_START) {
            stopped = false;
        } else {
            if (ev->u.call.what == NXDN_CALL_END)
                stopped = false;
            pthread_mutex_unlock(&statusMutex);
            return false;
        }
    }
    if (stopped && ev->type == NXDN_EV_VOICE) {
        pthread_mutex_unlock(&statusMutex);
        return false;
    }
    /* Hidden by the settings: until it ends; a call shown before it was
     * named is taken off */
    if (ev->type == NXDN_EV_CALL) {
        if (ev->u.call.what == NXDN_CALL_END && filtered) {
            filtered = false;
            pthread_mutex_unlock(&statusMutex);
            return false;
        }
        filtered = !nxdnStatus_wanted(&ev->u.call.call);
        if (filtered)
            s->active = false;
    }
    if (filtered && ev->type == NXDN_EV_VOICE) {
        pthread_mutex_unlock(&statusMutex);
        return false;
    }
    if (filtered && ev->type == NXDN_EV_CALL) {
        pthread_mutex_unlock(&statusMutex);
        return false;
    }
    switch (ev->type) {
        case NXDN_EV_LOCK:
            status.locked = ev->u.lock.locked;
            break;

        case NXDN_EV_CALL:
            switch (ev->u.call.what) {
                case NXDN_CALL_START:
                    s->call = ev->u.call.call;
                    s->start = now;
                    s->last = now;
                    s->active = true;
                    break;
                case NXDN_CALL_UPDATE:
                    if (!s->active)
                        s->start = now;
                    s->call = ev->u.call.call;
                    s->last = now;
                    s->active = true;
                    break;
                case NXDN_CALL_END:
                    if (!s->active)
                        break;
                    s->call = ev->u.call.call;
                    s->last = now;
                    s->active = false;
                    addRecent(s);
                    break;
            }
            break;

        case NXDN_EV_VOICE:
            if (s->active)
                s->last = now;
            break;

        case NXDN_EV_CONTROL:
            break;
    }
    pthread_mutex_unlock(&statusMutex);
    return wanted;
}

void nxdnStatus_setLink(const struct nxdnLink *l)
{
    pthread_mutex_lock(&statusMutex);
    float pct = l->error * 100.0f;
    status.symbolError = (uint16_t)((pct > 999.0f) ? 999.0f : pct);
    status.inverted = l->demod.inverted;
    status.goodFrames = l->goodFrames;
    status.badFrames = l->badFramesTotal;
    status.ranKnown = l->ranKnown;
    status.ran = l->ran;
    pthread_mutex_unlock(&statusMutex);
}
