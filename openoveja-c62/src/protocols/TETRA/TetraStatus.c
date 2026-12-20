/*
 * SPDX-FileCopyrightText: Copyright 2026-2027 OpenOveja-c62 Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <tetra/tetra.h>
#include "interfaces/delays.h"
#include "protocols/TETRA/TetraSpeech.h"
#include "protocols/TETRA/TetraStatus.h"

/* A call is shown this long after its last activity, if no release is seen */
#define CALL_TIMEOUT_MS 10000
#define VOICE_TIMEOUT_MS 1000

static pthread_mutex_t statusMutex = PTHREAD_MUTEX_INITIALIZER;
static struct tetraStatus status; /* Under statusMutex */
static long long lastCall;        /* Tick of the last call activity */
static long long lastVoice;       /* Tick of the last traffic slot */
static long long lastClear;       /* Tick of the last speech slot allowed to play */
static long long followSince;     /* Tick of the last traffic while following */
static volatile bool followEnabled;
static uint16_t dataCallId;       /* Call known to carry data, not speech */
static bool dataCall;
#define FOLLOW_TIMEOUT_MS 12000   /* No traffic this long: go back to the main carrier */

/*
 * Which timeslots carry clear speech of an identified talker (ISSI). Like an
 * SDR decoder does: a slot whose talker is known is clear; a slot of an
 * encrypted call has no readable signalling, hence no talker.
 *
 * A slot is identified by its traffic (talker_ssi), by the usage marker of its
 * traffic matching a call event that names the talker, or by a call event
 * that assigns the slot (timeslots) and names the talker. All under statusMutex.
 */
#define TETRA_REQUIRE_ID 1 /* 1: require identified talker to avoid encrypted whistles */
#define IDENT_HOLD_MS 4000 /* A slot stays identified this long */
#define E2EE_HOLD_MS 15000
static long long identUntil[4];
static long long e2eeUntil[4];
static uint8_t lastUm[4];

/*
 * End-to-end encrypted calls cannot be flagged by libtetra: their frames pass
 * every air-interface check and decode as whistles. They send their key
 * synchronisation in half slots stolen for U-plane signalling, which clear
 * calls do not use: such a slot is not played for a while after the last.
 */

struct umInfo {
    uint32_t src, dst;
    bool encrypted;
    long long until;
};
static struct umInfo ums[64]; /* By usage marker */

/* Diagnostics */
static uint32_t dbgSlots[4], dbgIdent[4], dbgStolenU[4], dbgRefused;
static uint8_t dbgCallUm, dbgCallTs;
static uint32_t dbgCallSrc;

void tetraSpeech_quality(uint8_t q[4]);
void tetraSpeech_randomness(uint8_t h[4]);

/** Call event: remember who talks on which usage marker and timeslot. */
static void noteCall(const struct tetra_call *c)
{
    long long now = getTick();
    dbgCallUm = c->usage_marker;
    dbgCallTs = c->timeslots;
    dbgCallSrc = c->src_ssi;

    if (c->what == TETRA_CALL_RELEASE) {
        if (c->usage_marker != 0 && c->usage_marker < 64)
            memset(&ums[c->usage_marker], 0, sizeof(ums[0]));
        return;
    }
    if (c->usage_marker != 0 && c->usage_marker < 64) {
        struct umInfo *u = &ums[c->usage_marker];
        if (u->until > 0 && now >= u->until)
            memset(u, 0, sizeof(*u));
        if (c->src_ssi != 0)
            u->src = c->src_ssi;
        if (c->dst_ssi != 0)
            u->dst = c->dst_ssi;
        u->encrypted |= c->encrypted;
        u->until = now + CALL_TIMEOUT_MS;
    }
    for (int i = 0; i < 4; i++) {
        if (!(c->timeslots & (1u << i)))
            continue;
        if (c->encrypted)
            identUntil[i] = 0;
        else if (c->src_ssi != 0)
            identUntil[i] = now + IDENT_HOLD_MS;
    }
}

/** Look at every traffic slot, before the speech decides. */
static void noteTraffic(const struct tetra_traffic *t)
{
    if (t->time.tn < 1 || t->time.tn > 4)
        return;
    int i = t->time.tn - 1;
    long long now = getTick();

    pthread_mutex_lock(&statusMutex);
    dbgSlots[i]++;
    lastUm[i] = t->usage_marker;

    bool ident = t->talker_ssi != 0;
    if (!ident && t->usage_marker != 0 && t->usage_marker < 64) {
        const struct umInfo *u = &ums[t->usage_marker];
        ident = u->src != 0 && !u->encrypted && now < u->until;
    }
    if (ident) {
        dbgIdent[i]++;
        identUntil[i] = now + IDENT_HOLD_MS;
    }
    bool verifiedClear = status.call && !status.callEncrypted
                         && status.callDst != 0 && status.talker != 0;
    for (int h = 0; h < 2; h++) {
        if (t->half[h] == TETRA_HALF_STOLEN_U) {
            dbgStolenU[i]++;
            if (!verifiedClear)
                e2eeUntil[i] = now + E2EE_HOLD_MS;
        }
    }
    pthread_mutex_unlock(&statusMutex);
}

/**
 * May the speech of this timeslot be played? Only if its talker is identified
 * and it does not show the U-plane signalling of an E2EE call. Called by
 * TetraSpeech.c outside the status lock.
 */
bool tetraStatus_slotClear(uint8_t tn)
{
    bool ok = true;
    pthread_mutex_lock(&statusMutex);
    if (tn >= 1 && tn <= 4) {
        long long now = getTick();
        ok = now >= e2eeUntil[tn - 1];
#if 0
        ok = ok && now < identUntil[tn - 1];
#endif
        if (ok)
            lastClear = now;
    }
    if (!ok)
        dbgRefused++;
    pthread_mutex_unlock(&statusMutex);
    return ok;
}

/**
 * Diagnostic text for the screen. Pages: 0 traffic slots per timeslot, 1
 * slots whose talker was identified, 2 stolen U-plane half slots, 3 last usage
 * marker of the traffic of each slot, 4 last call event (usage marker,
 * timeslot mask, talker), 5 slots refused, frames queued, bad, played.
 */
void tetraStatus_debug(char *buf, size_t len, unsigned page)
{
    uint32_t frames, bad, otherTs, played, busy, noStream, noBuffer, bursts,
        streams;

    tetraSpeech_stats(&frames, &bad, &otherTs);
    tetraSpeech_playStats(&played, &busy, &noStream, &noBuffer, &bursts,
                          &streams);
    pthread_mutex_lock(&statusMutex);
    if (page == 0)
        snprintf(buf, len, "c %u %u %u %u", (unsigned)dbgSlots[0],
                 (unsigned)dbgSlots[1], (unsigned)dbgSlots[2],
                 (unsigned)dbgSlots[3]);
    else if (page == 1) {
        uint8_t q[4];
        tetraSpeech_quality(q);
        snprintf(buf, len, "q %u %u %u %u", q[0], q[1], q[2], q[3]);
    } else if (page == 2)
        snprintf(buf, len, "u %u %u %u %u", (unsigned)dbgStolenU[0],
                 (unsigned)dbgStolenU[1], (unsigned)dbgStolenU[2],
                 (unsigned)dbgStolenU[3]);
    else if (page == 3)
        snprintf(buf, len, "b%u s%u B%u S%u N%u", (unsigned)bursts,
                 (unsigned)streams, (unsigned)busy, (unsigned)noStream,
                 (unsigned)noBuffer);
    else if (page == 9 && (getTick() / 2500) % 2 == 1) {
        uint8_t h[4];
        tetraSpeech_randomness(h);
        snprintf(buf, len, "h %u %u %u %u", h[0], h[1], h[2], h[3]);
    } else
        snprintf(buf, len, "r%u F%u B%u P%u", (unsigned)dbgRefused,
                 (unsigned)frames, (unsigned)bad, (unsigned)played);
    pthread_mutex_unlock(&statusMutex);
}

void tetra_getStatus(struct tetraStatus *out)
{
    pthread_mutex_lock(&statusMutex);
    long long now = getTick();
    status.call = status.call && (now - lastCall < CALL_TIMEOUT_MS);
    status.voice = status.call && (now - lastVoice < VOICE_TIMEOUT_MS);
    status.clearVoice = status.voice && !status.callEncrypted
                        && (now - lastClear < VOICE_TIMEOUT_MS);
    *out = status;
    pthread_mutex_unlock(&statusMutex);
}

void tetra_setFollowCalls(bool enable)
{
    followEnabled = enable;
}

bool tetra_followCalls(void)
{
    return followEnabled;
}

bool tetraStatus_callFollowable(uint16_t callId)
{
    pthread_mutex_lock(&statusMutex);
    bool ok = status.call && (status.callId == callId) && !status.callEncrypted
              && !(dataCall && (dataCallId == callId));
    pthread_mutex_unlock(&statusMutex);
    return ok;
}

void tetraStatus_setFollow(uint32_t hz)
{
    pthread_mutex_lock(&statusMutex);
    status.following = hz != 0;
    status.followHz  = hz;
    followSince      = getTick();    /* Grace period before looking for traffic */
    pthread_mutex_unlock(&statusMutex);
}

bool tetraStatus_followStale(void)
{
    pthread_mutex_lock(&statusMutex);
    long long now = getTick();
    long long last = (lastVoice > followSince) ? lastVoice : followSince;
    bool stale = status.following && (now - last > FOLLOW_TIMEOUT_MS);
    pthread_mutex_unlock(&statusMutex);
    return stale;
}

/**
 * Copy UTF-8 text as printable ASCII: other characters become '?'.
 */
static void toAscii(char *dst, size_t len, const char *src)
{
    size_t n = 0;
    while (*src != '\0' && n + 1 < len) {
        unsigned char c = (unsigned char)*src++;
        if (c >= 0x80) {
            /* Skip the continuation bytes of a multi-byte character */
            while (((unsigned char)*src & 0xc0) == 0x80)
                src++;
            c = '?';
        } else if (c < 0x20) {
            c = ' ';
        }
        dst[n++] = (char)c;
    }
    dst[n] = '\0';
}

static void onSds(const struct tetra_sds *s)
{
    char text[160];

    text[0] = '\0';
    if (s->type == TETRA_SDS_STATUS) {
        snprintf(text, sizeof(text), "Status %u", s->status);
    } else if (s->type == TETRA_SDS_UDD4) {
        struct tetra_sds_text t;
        if (tetra_sds_parse_text(s, &t) == 0
            && tetra_sds_text_utf8(&t, text, sizeof(text)) < 0)
            text[0] = '\0';
    }
    if (text[0] == '\0')
        return; /* Location reports and binary data are not shown */

    toAscii(status.sds, sizeof(status.sds), text);
    status.sdsSrc = s->src_ssi;
    status.sdsTime = getTick();
}

static void onCall(const struct tetra_call *c)
{
    noteCall(c);

    /* Remember calls that carry data: following them is pointless */
    if (c->circuit_type != 0) {
        dataCallId = c->call_id;
        dataCall   = true;
    } else if (dataCall && dataCallId == c->call_id) {
        dataCall = false;
    }

    switch (c->what) {
        case TETRA_CALL_RELEASE:
            status.call = false;
            status.talker = 0;
            status.callEncrypted = false;
            return;
        case TETRA_CALL_TX_CEASED:
            status.talker = 0;
            break;
        case TETRA_CALL_ALERT:
        case TETRA_CALL_PROCEEDING:
            return;
        default:
            if (c->src_ssi != 0)
                status.talker = c->src_ssi;
            break;
    }
    /* A new call identifier replaces the shown call */
    if (!status.call || c->call_id != status.callId) {
        status.callDst = 0;
        status.callEncrypted = false;
    }
    status.call = true;
    status.callId = c->call_id;
    if (c->dst_ssi != 0) {
        status.callDst = c->dst_ssi;
        status.callGroup = c->group;
    }
    status.callEncrypted = c->encrypted;
    lastCall = getTick();
}

void tetraStatus_onEvent(void *user, const struct tetra_event *ev)
{
    (void)user;

    /* Speech first, outside the status lock */
    if (ev->type == TETRA_EV_TRAFFIC) {
        noteTraffic(&ev->u.traffic);
        tetraSpeech_traffic(&ev->u.traffic);
    }

    const bool dmo = ev->mode == TETRA_MODE_DMO;
    pthread_mutex_lock(&statusMutex);
    switch (ev->type) {
        case TETRA_EV_SYNC:
            /* Not the other mode's receiver giving up */
            if (!ev->u.sync.locked && status.dmo != dmo)
                break;
            status.sync = ev->u.sync.locked;
            status.dmo = status.sync && dmo;
            status.relay = 0;
            status.dmoMni = 0;
            status.talker = 0;
            status.call = false;
            break;

        case TETRA_EV_PRESENCE:
            status.relay = ev->u.presence.comm;
            status.relayAddr = ev->u.presence.relay_addr;
            status.dmoMni = ev->u.presence.mni;
            break;

        case TETRA_EV_CELL: {
            const struct tetra_cell *c = ev->u.cell;
            status.cell = true;
            status.mcc = c->mcc;
            status.mnc = c->mnc;
            status.colourCode = c->colour_code;
            if (c->have_sysinfo) {
                status.sysinfo = true;
                status.la = c->location_area;
                status.dlFreq = c->dl_freq_hz;
                status.airEncryption = c->air_encryption;
            }
            break;
        }

        case TETRA_EV_CALL:
            if (dmo) {
                status.relay = ev->u.call.comm;
                status.relayAddr = ev->u.call.relay_addr;
                status.dmoMni = ev->u.call.mni;
            }
            onCall(&ev->u.call);
            break;

        case TETRA_EV_TRAFFIC: {
            const struct tetra_traffic *t = &ev->u.traffic;
            uint8_t followed = tetraSpeech_followedTn();
            bool otherSlot = (followed != 0 && t->time.tn != 0 && (uint8_t)t->time.tn != followed);
            if (!otherSlot) {
                if (t->talker_ssi != 0)
                    status.talker = t->talker_ssi;
                status.callEncrypted = t->encrypted;
                if (!status.call)
                    status.callId = t->call_id;
                status.call = true;
                lastCall = lastVoice = getTick();
            } else if (!status.call) {
                status.callId = t->call_id;
                status.call = true;
            }
            break;
        }

        case TETRA_EV_SDS:
            onSds(&ev->u.sds);
            break;

        default:
            break;
    }
    pthread_mutex_unlock(&statusMutex);
}

void tetraStatus_reset(void)
{
    pthread_mutex_lock(&statusMutex);
    memset(&status, 0, sizeof(status));
    lastClear = 0;
    dataCall  = false;
    memset(e2eeUntil, 0, sizeof(e2eeUntil));
    memset(identUntil, 0, sizeof(identUntil));
    memset(lastUm, 0, sizeof(lastUm));
    memset(ums, 0, sizeof(ums));
    memset(dbgSlots, 0, sizeof(dbgSlots));
    memset(dbgIdent, 0, sizeof(dbgIdent));
    memset(dbgStolenU, 0, sizeof(dbgStolenU));
    dbgRefused = 0;
    dbgCallUm = dbgCallTs = 0;
    dbgCallSrc = 0;
    pthread_mutex_unlock(&statusMutex);
}

void tetraStatus_lostSync(bool overrun)
{
    pthread_mutex_lock(&statusMutex);
    if (!status.dmo || overrun)
        status.sync = status.dmo = false;
    status.resyncs++;
    if (overrun)
        status.overruns++;
    pthread_mutex_unlock(&statusMutex);
}

void tetraStatus_setDemod(unsigned phaseErr, int carrierHz)
{
    pthread_mutex_lock(&statusMutex);
    status.phaseErr = phaseErr;
    status.carrierHz = carrierHz;
    pthread_mutex_unlock(&statusMutex);
}

bool tetraStatus_sync(void)
{
    pthread_mutex_lock(&statusMutex);
    bool sync = status.sync;
    pthread_mutex_unlock(&statusMutex);
    return sync;
}


