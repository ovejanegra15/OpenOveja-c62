/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <tetra/tetra.h>
#include "interfaces/delays.h"
#include "protocols/TETRA/TetraSpeech.h"

uint32_t tetraSpeech_stolenU(void);
#include "protocols/TETRA/TetraStatus.h"

/* A call is shown this long after its last activity, if no release is seen */
#define CALL_TIMEOUT_MS 10000
#define VOICE_TIMEOUT_MS 350

static pthread_mutex_t statusMutex = PTHREAD_MUTEX_INITIALIZER;
static struct tetraStatus status; /* Under statusMutex */
static long long lastCall;        /* Tick of the last call activity */
static long long lastVoice;       /* Tick of the last traffic slot */

/*
 * What the signalling says about each timeslot of a TMO cell: the call
 * assigned to it (tetra_call.timeslots) and whether that call is encrypted.
 */
struct slotInfo {
    bool known;
    bool encrypted;
    uint16_t callId;
    uint32_t dst, src;
    long long last;
};
static struct slotInfo slots[4]; /* Timeslots 1..4, under statusMutex */

/* Diagnostics: traffic slots seen per timeslot, by libtetra's encrypted flag,
 * and slots refused by tetraStatus_clearSlot(). Under statusMutex. */
static uint32_t dbgClear[4], dbgEnc[4], dbgRefused;

/**
 * Diagnostic text for the screen. page 0: clear traffic per timeslot, 1:
 * traffic flagged encrypted per timeslot, 2: refused slots, speech frames
 * queued / bad, frames played.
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
        snprintf(buf, len, "c %u %u %u %u", (unsigned)dbgClear[0],
                 (unsigned)dbgClear[1], (unsigned)dbgClear[2],
                 (unsigned)dbgClear[3]);
    else if (page == 1)
        snprintf(buf, len, "e %u %u %u %u", (unsigned)dbgEnc[0],
                 (unsigned)dbgEnc[1], (unsigned)dbgEnc[2],
                 (unsigned)dbgEnc[3]);
    else
        snprintf(buf, len, "r%u S%u F%u B%u P%u", (unsigned)dbgRefused,
                 (unsigned)tetraSpeech_stolenU(), (unsigned)frames,
                 (unsigned)bad, (unsigned)played);
    pthread_mutex_unlock(&statusMutex);
}

static void updateSlots(const struct tetra_call *c)
{
    long long now = getTick();

    if (c->what == TETRA_CALL_RELEASE) {
        for (int i = 0; i < 4; i++)
            if (slots[i].known && slots[i].callId == c->call_id)
                memset(&slots[i], 0, sizeof(slots[i]));
        return;
    }
    for (int i = 0; i < 4; i++) {
        struct slotInfo *sl = &slots[i];
        if (c->timeslots & (1u << i)) {
            /* A new call on this slot replaces what was known of it */
            if (!sl->known || sl->callId != c->call_id) {
                memset(sl, 0, sizeof(*sl));
                sl->known = true;
                sl->callId = c->call_id;
            }
        } else if (!sl->known || sl->callId != c->call_id) {
            continue;
        }
        sl->encrypted |= c->encrypted; /* Sticky */
        if (c->dst_ssi != 0)
            sl->dst = c->dst_ssi;
        if (c->src_ssi != 0)
            sl->src = c->src_ssi;
        sl->last = now;
    }
}

/**
 * May the speech of this timeslot be played? DMO: as before. TMO: not if the
 * signalling or the traffic flagged the slot as encrypted, and only if the
 * slot's call is identified: by the signalling (timeslots of a call event), or
 * by the traffic itself (libtetra gives it a talker or a call identifier).
 * Slots of calls whose signalling cannot be read come without either.
 * Called by TetraSpeech.c, outside the status lock.
 */
bool tetraStatus_clearSlot(uint8_t tn, uint32_t talker, uint16_t callId)
{
    bool ok = false;

    pthread_mutex_lock(&statusMutex);
    long long now = getTick();
    if (status.dmo) {
        ok = status.call && !status.callEncrypted && status.callDst != 0
          && status.talker != 0;
    } else if (tn >= 1 && tn <= 4) {
        struct slotInfo *sl = &slots[tn - 1];
        if (sl->known && now - sl->last > CALL_TIMEOUT_MS)
            memset(sl, 0, sizeof(*sl));
        bool identified = sl->known || talker != 0 || callId != 0
                       || (status.call && (status.talker != 0 || status.callDst != 0));
        ok = identified && !sl->encrypted;
        if (ok)
            sl->last = now;
    }
    if (ok)
        lastVoice = now; /* Clear speech is being played */
    else
        dbgRefused++;
    pthread_mutex_unlock(&statusMutex);
    return ok;
}

void tetra_getStatus(struct tetraStatus *out)
{
    pthread_mutex_lock(&statusMutex);
    long long now = getTick();
    status.call = status.call && (now - lastCall < CALL_TIMEOUT_MS);
    status.voice = status.call && (now - lastVoice < VOICE_TIMEOUT_MS);
    *out = status;
    pthread_mutex_unlock(&statusMutex);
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
    updateSlots(c);

    switch (c->what) {
        case TETRA_CALL_RELEASE:
            status.call = false;
            status.talker = 0;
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
    status.callEncrypted |= c->encrypted;
    lastCall = getTick();
}

void tetraStatus_onEvent(void *user, const struct tetra_event *ev)
{
    (void)user;

    /* Speech first, outside the status lock: it decides by timeslot */
    if (ev->type == TETRA_EV_TRAFFIC && !ev->u.traffic.encrypted
        && ev->u.traffic.circuit_type == 0) {
        struct tetra_traffic copy = ev->u.traffic;
        tetraSpeech_traffic(&copy);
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
            if (t->time.tn >= 1 && t->time.tn <= 4) {
                if (t->encrypted)
                    dbgEnc[t->time.tn - 1]++;
                else
                    dbgClear[t->time.tn - 1]++;
            }
            if (t->encrypted && !dmo && t->time.tn >= 1 && t->time.tn <= 4
                && slots[t->time.tn - 1].known)
                slots[t->time.tn - 1].encrypted = true;
            if (t->encrypted || t->circuit_type != 0) {
                break;
            }
            uint32_t prevTalker = status.talker;
            uint32_t activeTalker = (t->talker_ssi != 0) ? t->talker_ssi : status.talker;
            if (t->talker_ssi != 0 && (!status.call || prevTalker == 0 || t->talker_ssi == prevTalker)) {
                status.talker = t->talker_ssi;
                activeTalker = t->talker_ssi;
            }
            if (!status.call && status.callDst != 0 && activeTalker != 0) {
                status.callId = t->call_id;
                status.call = true;
            }
            if (status.call) {
                lastCall = getTick();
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
    memset(slots, 0, sizeof(slots));
    memset(dbgClear, 0, sizeof(dbgClear));
    memset(dbgEnc, 0, sizeof(dbgEnc));
    dbgRefused = 0;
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
