/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenOveja-c62 Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <pthread.h>
#include <string.h>
#include "protocols/P25/P25Status.h"

static pthread_mutex_t statusMutex = PTHREAD_MUTEX_INITIALIZER;
static struct p25Status status;

void p25_getStatus(struct p25Status *out)
{
    pthread_mutex_lock(&statusMutex);
    *out = status;
    pthread_mutex_unlock(&statusMutex);
}

const struct p25StatusCall *p25_shownCall(const struct p25Status *s,
                                          long long now)
{
    if (s->current.active)
        return &s->current;
    if (s->nRecent > 0 && !s->recentStopped
        && now - s->recent[0].last < P25_STATUS_HANG_MS)
        return &s->recent[0];
    return NULL;
}

const struct p25TdmaCall *p25_shownTdma(const struct p25Status *s,
                                        long long now)
{
    if (s->tdma.at == 0 || now - s->tdma.at > P25_STATUS_TDMA_MS)
        return NULL;
    return &s->tdma;
}

/* The call on was stopped on the keypad: hidden and silent until it ends */
static bool stopped;
static volatile uint32_t stops;
static volatile bool hideEncrypted;
static volatile bool followCalls = true;
static volatile bool listedOnly;
/* The call on is hidden by the settings: silent until it ends */
static bool filtered;

void p25Status_setFilter(bool hideEnc, bool follow)
{
    hideEncrypted = hideEnc;
    followCalls = follow;
}

/* The talkgroup filter, NULL for all */
static bool (*volatile tgFilter)(uint32_t tg);
static volatile uint32_t holdTg; /* Talkgroup held, 0 for none */

void p25Status_setHold(uint32_t tg)
{
    holdTg = tg;
}

uint32_t p25Status_hold(void)
{
    return holdTg;
}

void p25Status_setTgFilter(bool (*passes)(uint32_t tg))
{
    tgFilter = passes;
}

bool p25Status_tgPasses(uint32_t tg)
{
    uint32_t hold = holdTg;
    if (hold != 0)
        return tg == hold;
    bool (*passes)(uint32_t) = tgFilter;
    return passes == NULL || passes(tg);
}

bool p25Status_wanted(const struct p25Call *c)
{
    if (hideEncrypted && c->encKnown && c->encrypted)
        return false;
    if (c->ids && c->group && c->dstKnown && !p25Status_tgPasses(c->dst))
        return false;
    if (holdTg != 0 && c->ids && !c->group)
        return false;
    return true;
}

bool p25Status_follow(void)
{
    return followCalls;
}

void p25Status_setListedOnly(bool listed)
{
    listedOnly = listed;
}

bool p25Status_listedOnly(void)
{
    return listedOnly;
}

bool p25Status_hideEncrypted(void)
{
    return hideEncrypted;
}

uint32_t p25Status_stops(void)
{
    return stops;
}

void p25Status_setTrunk(const struct p25Trunk *t, uint32_t tunedHz)
{
    pthread_mutex_lock(&statusMutex);
    status.control = t->ccSeen && !t->away;
    status.tunedHz = tunedHz;
    status.followHz = t->away ? t->trafficHz : 0;
    status.siteKnown = t->siteKnown;
    status.netKnown = t->netKnown;
    status.wacn = t->wacn;
    status.sysid = t->sysid;
    status.rfss = t->rfss;
    status.site = t->site;
    status.tdmaSite = t->tdmaSite;
    status.tdma = t->tdma;
    status.followTdma = t->away && t->trafficTdma;
    status.followSlot = t->trafficSlot;
    pthread_mutex_unlock(&statusMutex);
}

void p25Status_setSearching(bool searching)
{
    pthread_mutex_lock(&statusMutex);
    status.searching = searching;
    pthread_mutex_unlock(&statusMutex);
}

static volatile uint8_t searchRequests;

void p25Status_requestSearch(void)
{
    searchRequests++;
}

uint8_t p25Status_searchRequests(void)
{
    return searchRequests;
}

void p25Status_reset(uint32_t freq)
{
    pthread_mutex_lock(&statusMutex);
    struct p25StatusCall recent[P25_STATUS_RECENT];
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

static bool sameCall(const struct p25Call *a, const struct p25Call *b)
{
    return a->ids && b->ids && a->dst == b->dst && a->src == b->src
        && a->group == b->group;
}

/** Add a call that ended to the recent ones, newest first */
static void addRecent(const struct p25StatusCall *c)
{
    struct p25StatusCall e = *c;

    e.active = false;
    /* The same call again (talk and pause) replaces its entry */
    for (uint8_t i = 0; i < status.nRecent; i++) {
        if (sameCall(&status.recent[i].call, &e.call)) {
            memmove(&status.recent[i], &status.recent[i + 1],
                    (status.nRecent - i - 1) * sizeof(status.recent[0]));
            status.nRecent--;
            break;
        }
    }
    if (status.nRecent == P25_STATUS_RECENT)
        status.nRecent--;
    memmove(&status.recent[1], &status.recent[0],
            status.nRecent * sizeof(status.recent[0]));
    status.recent[0] = e;
    status.nRecent++;
    status.recentStopped = false;
}

bool p25Status_stopCall(long long now)
{
    pthread_mutex_lock(&statusMutex);
    struct p25StatusCall *s = &status.current;
    bool on = s->active;
    if (on) {
        stopped = true;
        stops++;
        s->last = now;
        s->active = false;
        addRecent(s);
        status.recentStopped = true;
    } else if (status.nRecent > 0 && !status.recentStopped
               && now - status.recent[0].last < P25_STATUS_HANG_MS) {
        /* Ended, still shown (and its speech playing out): hidden */
        status.recentStopped = true;
        on = true;
    }
    pthread_mutex_unlock(&statusMutex);
    return on;
}

bool p25Status_onEvent(const struct p25Event *ev, long long now)
{
    pthread_mutex_lock(&statusMutex);
    struct p25StatusCall *s = &status.current;
    bool isCall = (ev->type == P25_EV_CALL);
    if (isCall && (ev->u.call.call.ids || ev->u.call.call.dstKnown)) {
        status.heard = ev->u.call.call;
        status.heardKnown = true;
    }

    /* Stopped on the keypad: until it ends, or another starts */
    if (stopped && isCall) {
        if (ev->u.call.what == P25_CALL_START) {
            stopped = false;
        } else {
            if (ev->u.call.what == P25_CALL_END)
                stopped = false;
            pthread_mutex_unlock(&statusMutex);
            return false;
        }
    }
    if (stopped && ev->type == P25_EV_VOICE) {
        pthread_mutex_unlock(&statusMutex);
        return false;
    }
    /* Hidden by the settings: until it ends; a call shown before it was
     * known to be encrypted is taken off */
    if (isCall) {
        if (ev->u.call.what == P25_CALL_END && filtered) {
            filtered = false;
            pthread_mutex_unlock(&statusMutex);
            return false;
        }
        filtered = !p25Status_wanted(&ev->u.call.call);
        if (filtered)
            s->active = false;
    }
    if (filtered && (isCall || ev->type == P25_EV_VOICE)) {
        pthread_mutex_unlock(&statusMutex);
        return false;
    }

    switch (ev->type) {
        case P25_EV_LOCK:
            status.locked = ev->u.lock.locked;
            break;

        case P25_EV_CALL:
            switch (ev->u.call.what) {
                case P25_CALL_START:
                    s->call = ev->u.call.call;
                    s->start = now;
                    s->last = now;
                    s->active = true;
                    break;
                case P25_CALL_UPDATE:
                    if (!s->active)
                        s->start = now;
                    s->call = ev->u.call.call;
                    s->last = now;
                    s->active = true;
                    break;
                case P25_CALL_END:
                    if (!s->active)
                        break;
                    s->call = ev->u.call.call;
                    s->last = now;
                    s->active = false;
                    addRecent(s);
                    break;
            }
            break;

        case P25_EV_VOICE:
            if (s->active)
                s->last = now;
            break;

        default:
            break;
    }
    pthread_mutex_unlock(&statusMutex);
    return true;
}

void p25Status_setLink(const struct p25Link *l)
{
    pthread_mutex_lock(&statusMutex);
    float pct = l->error * 100.0f;
    status.symbolError = (uint16_t)((pct > 999.0f) ? 999.0f : pct);
    status.inverted = l->demod.inverted;
    status.goodFrames = l->goodFrames;
    status.badFrames = l->badFramesTotal;
    status.nacKnown = l->nacKnown;
    status.nac = l->nac;
    pthread_mutex_unlock(&statusMutex);
}
