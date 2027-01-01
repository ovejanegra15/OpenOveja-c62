/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenOveja-c62 Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <pthread.h>
#include <string.h>
#include "protocols/DMR/DmrStatus.h"

static pthread_mutex_t statusMutex = PTHREAD_MUTEX_INITIALIZER;
static struct dmrStatus status;
static volatile uint8_t slotFilter;
static volatile uint8_t ccFilter;
static volatile uint32_t holdTg; /* Talkgroup held, 0 for none */

void dmrStatus_setHold(uint32_t tg)
{
    holdTg = tg;
}

uint32_t dmrStatus_hold(void)
{
    return holdTg;
}

void dmr_getStatus(struct dmrStatus *out)
{
    pthread_mutex_lock(&statusMutex);
    *out = status;
    pthread_mutex_unlock(&statusMutex);
}

const struct dmrStatusCall *dmr_shownCall(const struct dmrStatus *s,
                                          long long now)
{
    const struct dmrStatusCall *best = NULL;

    for (int i = 0; i < 3; i++) {
        const struct dmrStatusCall *c = &s->slot[i];
        if (c->active && (best == NULL || c->start > best->start))
            best = c;
    }
    if (best != NULL)
        return best;

    if (s->nRecent > 0 && !s->recentStopped
        && now - s->recent[0].last < DMR_STATUS_HANG_MS)
        return &s->recent[0];
    return NULL;
}

/* A call stopped on the keypad, by timeslot (0 for a single transmitter):
 * hidden and silent until it ends */
static bool stopped[3];

/* The call on each timeslot is not the talkgroup held: its voice bursts,
 * which carry no talkgroup, are silent too */
static struct {
    bool known;
    bool group;
    uint32_t dst;
} onSlot[3];

void dmrStatus_reset(uint32_t freq)
{
    pthread_mutex_lock(&statusMutex);
    struct dmrStatusCall recent[DMR_STATUS_RECENT];
    uint8_t nRecent = status.nRecent;
    memcpy(recent, status.recent, sizeof(recent));
    memset(&status, 0, sizeof(status));
    /* The recent calls stay: they are history */
    memcpy(status.recent, recent, sizeof(recent));
    status.nRecent = nRecent;
    status.tunedHz = freq;
    memset(stopped, 0, sizeof(stopped));
    memset(onSlot, 0, sizeof(onSlot));
    pthread_mutex_unlock(&statusMutex);
}

void dmrStatus_setFilter(uint8_t slots, uint8_t colourCode)
{
    slotFilter = (slots <= DMR_SLOTS_2) ? slots : DMR_SLOTS_BOTH;
    ccFilter = (colourCode <= 16) ? colourCode : 0;
}

bool dmrStatus_wanted(const struct dmrCall *c)
{
    uint8_t slots = slotFilter;
    uint8_t cc = ccFilter;

    /* A single transmitter has no timeslot to filter on */
    if (slots != DMR_SLOTS_BOTH && c->slot != 0 && c->slot != slots)
        return false;
    if (cc != 0 && c->colourCode != cc - 1)
        return false;
    uint32_t hold = holdTg;
    if (hold != 0 && c->ids && (!c->group || c->dst != hold))
        return false;
    return true;
}

/** Add a call that ended to the recent ones, newest first */
static void addRecent(const struct dmrStatusCall *c)
{
    struct dmrStatusCall e = *c;

    e.active = false;
    /* The same call again (talk and pause) replaces its entry */
    for (uint8_t i = 0; i < status.nRecent; i++) {
        const struct dmrCall *o = &status.recent[i].call;
        if (o->ids && e.call.ids && o->dst == e.call.dst && o->src == e.call.src
            && o->group == e.call.group) {
            memmove(&status.recent[i], &status.recent[i + 1],
                    (status.nRecent - i - 1) * sizeof(status.recent[0]));
            status.nRecent--;
            break;
        }
    }
    if (status.nRecent == DMR_STATUS_RECENT)
        status.nRecent--;
    memmove(&status.recent[1], &status.recent[0],
            status.nRecent * sizeof(status.recent[0]));
    status.recent[0] = e;
    status.nRecent++;
    status.recentStopped = false;
}

bool dmrStatus_stopCall(long long now)
{
    pthread_mutex_lock(&statusMutex);
    int best = -1;
    for (int i = 0; i < 3; i++) {
        const struct dmrStatusCall *c = &status.slot[i];
        if (c->active && (best < 0 || c->start > status.slot[best].start))
            best = i;
    }
    if (best >= 0) {
        struct dmrStatusCall *s = &status.slot[best];
        stopped[best] = true;
        s->last = now;
        s->active = false;
        addRecent(s);
        status.recentStopped = true;
    } else if (status.nRecent > 0 && !status.recentStopped
               && now - status.recent[0].last < DMR_STATUS_HANG_MS) {
        /* Ended, still shown (and its speech playing out): hidden */
        status.recentStopped = true;
        best = 0;
    }
    pthread_mutex_unlock(&statusMutex);
    return best >= 0;
}

bool dmrStatus_onEvent(const struct dmrEvent *ev, long long now)
{
    bool wanted = true;

    pthread_mutex_lock(&statusMutex);
    switch (ev->type) {
        case DMR_EV_LOCK:
            status.locked = ev->u.lock.locked;
            status.sync = ev->u.lock.sync;
            if (!status.locked) {
                status.ccKnown = false;
                memset(onSlot, 0, sizeof(onSlot));
            }
            if (status.sync != DMR_SYNC_BS)
                status.tier3 = false;
            break;

        case DMR_EV_CALL: {
            const struct dmrCall *c = &ev->u.call.call;
            struct dmrStatusCall *s = &status.slot[c->slot <= 2 ? c->slot : 0];
            status.ccKnown = true;
            status.colourCode = c->colourCode;
            if (c->ids) {
                status.heard = *c;
                status.heardKnown = true;
            }
            wanted = dmrStatus_wanted(c);
            /* Stopped on the keypad: until it ends, or another starts */
            uint8_t si = (c->slot <= 2) ? c->slot : 0;
            if (ev->u.call.what == DMR_CALL_END) {
                onSlot[si].known = false;
            } else if (c->ids || ev->u.call.what == DMR_CALL_START) {
                onSlot[si].known = c->ids;
                onSlot[si].group = c->group;
                onSlot[si].dst = c->dst;
            }
            if (ev->u.call.what == DMR_CALL_START)
                status.alias[si][0] = '\0';
            if (stopped[si]) {
                if (ev->u.call.what == DMR_CALL_START) {
                    stopped[si] = false;
                } else {
                    if (ev->u.call.what == DMR_CALL_END)
                        stopped[si] = false;
                    wanted = false;
                    break;
                }
            }
            if (!wanted) {
                /* Hidden: forget it if it was shown before the filter */
                s->active = false;
                break;
            }
            switch (ev->u.call.what) {
                case DMR_CALL_START:
                    s->call = *c;
                    s->start = now;
                    s->last = now;
                    s->active = true;
                    break;
                case DMR_CALL_UPDATE:
                    if (!s->active)
                        s->start = now;
                    s->call = *c;
                    s->last = now;
                    s->active = true;
                    break;
                case DMR_CALL_END:
                    if (!s->active)
                        break;
                    s->call = *c;
                    s->last = now;
                    s->active = false;
                    addRecent(s);
                    break;
            }
            break;
        }

        case DMR_EV_VOICE: {
            /* Played if its call would be shown: an unknown colour code
             * is the one heard last */
            uint8_t slots = slotFilter;
            uint8_t cc = ccFilter;
            uint8_t slot = ev->u.voice.slot;
            uint8_t vcc = ev->u.voice.colourCode;
            if (vcc == 0xff && status.ccKnown)
                vcc = status.colourCode;
            if (slots != DMR_SLOTS_BOTH && slot != 0 && slot != slots)
                wanted = false;
            if (cc != 0 && vcc != 0xff && vcc != cc - 1)
                wanted = false;
            uint8_t si = (slot <= 2) ? slot : 0;
            if (stopped[si])
                wanted = false;
            uint32_t hold = holdTg;
            if (hold != 0 && onSlot[si].known
                && (!onSlot[si].group || onSlot[si].dst != hold))
                wanted = false;
            break;
        }

        case DMR_EV_ALIAS: {
            uint8_t si = (ev->u.alias.slot <= 2) ? ev->u.alias.slot : 0;
            strncpy(status.alias[si], ev->u.alias.text, DMR_ALIAS_LEN - 1);
            status.alias[si][DMR_ALIAS_LEN - 1] = '\0';
            break;
        }

        case DMR_EV_DATA:
            status.ccKnown = true;
            status.colourCode = ev->u.data.colourCode;
            status.lastData = now;
            status.lastDataType = ev->u.data.dataType;
            status.lastDataSlot = ev->u.data.slot;
            /* The Tier III control channel's own broadcasts (ETSI TS 102
             * 361-4: C_ALOHA 0x19, C_BCAST 0x28), not a manufacturer's */
            if (ev->u.data.dataType == DMR_DT_CSBK && ev->u.data.crcOk
                && ev->u.data.fid == 0
                && (ev->u.data.csbko == 0x19 || ev->u.data.csbko == 0x28))
                status.tier3 = true;
            break;
    }
    pthread_mutex_unlock(&statusMutex);

    return wanted;
}

void dmrStatus_setDemod(float symbolError, bool inverted, uint32_t good,
                        uint32_t bad)
{
    pthread_mutex_lock(&statusMutex);
    float pct = symbolError * 100.0f;
    status.symbolError = (uint16_t)((pct > 999.0f) ? 999.0f : pct);
    status.inverted = inverted;
    status.goodBursts = good;
    status.badBursts = bad;
    pthread_mutex_unlock(&statusMutex);
}
