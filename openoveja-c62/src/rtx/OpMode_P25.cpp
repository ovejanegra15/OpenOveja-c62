/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenOveja-c62 Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "rtx/rtx.h"
#include <stdio.h>
#include <string.h>
#ifdef __ZEPHYR__
#include <zephyr/kernel.h>
#endif
#include "interfaces/audio.h"
#include "interfaces/delays.h"
#include "interfaces/platform.h"
#include "interfaces/radio.h"
#include "protocols/DMR/DmrSpeech.h"
#include "protocols/P25/P25Link.h"
#include "protocols/P25/P25P2.h"
#include "protocols/P25/P25Status.h"
#include "protocols/P25/P25Trunk.h"
#include "core/state.h"
#include "core/replay.h"
#ifdef CONFIG_CHLIST
#include "core/chlist.h"
#endif
#if defined(CONFIG_CHLIST) && defined(CONFIG_TETRA)
#include "protocols/TETRA/TetraIds.h"
#endif
#ifdef CONFIG_P25_ROAM
#include "interfaces/cps_io.h"
#include "protocols/TETRA/TetraRoam.h"
#endif
#include "rtx/OpMode_P25.hpp"
#ifdef CONFIG_TETRA_LOG
#include "protocols/TETRA/TetraLog.h"
#endif
#ifdef C62_P25_CAPTURE
#include "drivers/audio/baseband_dump_c62.h"
#endif
#ifdef CONFIG_P25_TX
#include "core/audio_path.h"
#include "core/audio_stream.h"
#include "protocols/DMR/DmrMod.h"
#include "protocols/DMR/DmrTxVoice.h"
#include "protocols/M17/DSP.hpp"
#include "protocols/P25/P25Mod.h"
#include "protocols/DMR/DmrTx.h"
#include "protocols/P25/P25Tx.h"
#include "protocols/P25/P25Crypt.h"
#include "core/aes.h"
#include "core/keyring.h"
#include "rtx/OpMode_DMR.hpp"
#ifdef CONFIG_ROGER_BEEP
#include "core/roger_beep.h"
#endif
#endif

/* 30 ms per half buffer */
#define HALF_SAMPLES 1440

/* Samples dropped after starting: the receiver and audio path settle */
#define SETTLE_SAMPLES (P25_DEMOD_IN_RATE / 10)
/* After a retune of the follower: the synthesiser only */
#define RETUNE_SETTLE_SAMPLES (P25_DEMOD_IN_RATE / 25)

/* Signal summary in the log this often, ms */
#define LOG_SIGNAL_MS 10000

/* The receive log is the TETRA one: P25 lines start with "p25" */
#ifdef CONFIG_TETRA_LOG
#define PLOG(...) tetraLog_printf(getTick(), __VA_ARGS__)
#else
#define PLOG(...) \
    do {          \
    } while (0)
#endif

/*
 * Large state: static, there is only one P25 mode. The sample buffer is
 * DMR's (OpMode_DMR.cpp, the same size): one mode runs at a time
 */
extern int16_t dmrBaseband[2 * HALF_SAMPLES];
#define baseband dmrBaseband
/*
 * One receiver at a time: Phase 1 (control channel, FDMA voice channels)
 * or Phase 2 (a TDMA voice channel followed), in the same memory
 */
union p25Receivers {
    struct p25Link p1;
    struct p25p2Rx p2;
};
#ifdef CONFIG_DMR_SECTION
static union p25Receivers rx __attribute__((section(CONFIG_DMR_SECTION)));
static struct p25Trunk trunk __attribute__((section(CONFIG_DMR_SECTION)));
#else
static union p25Receivers rx;
static struct p25Trunk trunk;
#endif
static bool phase2;         /* rx holds the Phase 2 receiver */
static bool p2Encrypted;    /* The Phase 2 call followed is encrypted */
/* Phase 2 speech frames held back, encryption not yet known */
static uint8_t p2Unknown;
#define P2_ENC_WAIT 25 /* About half a second */
static bool p2EncKnown;     /* ... as its voice channel said (MAC) */
static uint8_t p2AlgId;     /* Its algorithm, P25_ALG_CLEAR if clear */
static uint32_t p2Talker;   /* Who talks there now, 0 if not known */
static bool p2HadVoice;     /* Voice came on our slot since tuning */
static bool p2Logged;       /* Its first voice frame logged */
static uint32_t rxHz;
static rtxStatus_t *rtxCfg; /* The receiver's configuration, for retunes */
/* Set by the event callback, acted on in update() (not while the receiver
 * is in the middle of a frame) */
static bool followRequest;
static bool leaveRequest; /* The followed call is encrypted */
static bool trafficVoice; /* Voice on the voice channel since the last look */
static bool trafficEnded; /* Its call ended (a terminator) */
static uint32_t stopsSeen;
static bool trunkCleared; /* The PSRAM state cleared once */
#ifdef CONFIG_P25_ROAM
/*
 * Roaming between the sites of a trunked system and the control channels
 * of a site, as TETRA moves between cells (TetraRoam.h, radio-independent):
 * the neighbours are the control channels the system announces
 * (p25Trunk_sites()), the other carriers the P25 channels of the list.
 */
#define ROAM_SETTLE_MS 8 /* Then the strongest of a few readings */
#define ROAM_READINGS 3
#define ROAM_READING_MS 3
#define ROAM_SITES_MS 2000 /* The neighbours updated this often */
#ifdef CONFIG_DMR_SECTION
static struct tetraRoam roam __attribute__((section(CONFIG_DMR_SECTION)));
#else
static struct tetraRoam roam;
#endif
static bool roamCleared;
static long long roamSitesAt;
static long long lastTsbkAt; /* A trunking block read on the control channel */
static bool roamActive;      /* A control channel heard since the mode started:
                           not roaming off a conventional channel */
static uint8_t searchRequests; /* p25Status_searchRequests() handled */

/* A carrier's level for roaming, as TETRA's: the strongest of a few
 * readings once the receiver has settled (fades only read low) */
static int roamProbeLevel(void)
{
    delayMs(ROAM_SETTLE_MS);
    int level = radio_getRssi();
    for (int i = 1; i < ROAM_READINGS; i++) {
        delayMs(ROAM_READING_MS);
        int r = radio_getRssi();
        if (r > level)
            level = r;
    }
    return level;
}
#endif
#ifdef C62_P25_CAPTURE
/*
 * Phase 2 recordings, for developing its receiver (baseband dump builds
 * with the trigger): on a clear Phase 2 grant, tune to its voice channel,
 * trigger the dump after CAPTURE_LEAD_MS (the ring then holds the voice
 * channel only), stay until the burst is recorded, back to the control
 * channel. Not again while the burst is sent (~91 s at 115200 baud).
 */
#define CAPTURE_LEAD_MS 3500
#define CAPTURE_TAIL_MS 4500   /* The dump records 4 s after its trigger */
#define CAPTURE_GAP_MS 100000  /* Until the next one */
static int captureStage;       /* 0 idle, 1 waiting to trigger, 2 recording */
static long long captureAt;    /* Tick the stage started */
static long long captureLast;  /* Tick of the last capture's end */
static long long captureGrant; /* trunk.tdma.at of the grant captured */
#endif
#if defined(__ZEPHYR__) && defined(CONFIG_TETRA_LOG)
static uint32_t busyCycles;  /* Spent in the receiver since the last log */
static uint32_t busySamples; /* Samples it processed meanwhile */
#endif
#ifdef CONFIG_TETRA_LOG
static long long lastSignalLog;
static bool encryptedLogged;
/* Logged once each, until they change */
static uint32_t loggedSite;
static uint32_t loggedNet;
static uint16_t loggedBands;
/* Phase 2 calls logged lately: each logged once, again for a new talker
 * or after it was quiet for TDMA_LOG_QUIET_MS */
#define TDMA_LOGGED 8
#define TDMA_LOG_QUIET_MS 5000
static struct {
    uint32_t dst, hz, src;
    uint8_t slot;
    long long last;
} tdmaLogged[TDMA_LOGGED];
static long long loggedTdmaAt;

/** Whether this Phase 2 grant is worth a log line, and remember it */
static bool tdmaNew(const struct p25TdmaCall *c)
{
    unsigned oldest = 0;
    for (unsigned i = 0; i < TDMA_LOGGED; i++) {
        if (tdmaLogged[i].last != 0 && tdmaLogged[i].dst == c->grant.dst
            && tdmaLogged[i].hz == c->hz && tdmaLogged[i].slot == c->slot
            && c->at - tdmaLogged[i].last < TDMA_LOG_QUIET_MS) {
            tdmaLogged[i].last = c->at;
            if (c->grant.src == 0 || c->grant.src == tdmaLogged[i].src)
                return false;
            tdmaLogged[i].src = c->grant.src;
            return true;
        }
        if (tdmaLogged[i].last < tdmaLogged[oldest].last)
            oldest = i;
    }
    tdmaLogged[oldest].dst = c->grant.dst;
    tdmaLogged[oldest].hz = c->hz;
    tdmaLogged[oldest].slot = c->slot;
    tdmaLogged[oldest].src = c->grant.src;
    tdmaLogged[oldest].last = c->at;
    return true;
}

/** A call's party as logged: "TG 105 (Name)" from the list, or "to 1234" */
static const char *tgText(bool group, uint32_t dst)
{
    static char buf[2][48];
    static unsigned next;
    next = (next + 1) % 2;
    const char *name = NULL;
#ifdef CONFIG_CHLIST
    if (group)
        chlist_p25Talkgroup(dst, &name, NULL, NULL, NULL);
#endif
    if (name != NULL)
        snprintf(buf[next], sizeof(buf[next]), "TG %lu (%s)",
                 (unsigned long)dst, name);
    else
        snprintf(buf[next], sizeof(buf[next]), "%s %lu", group ? "TG" : "to",
                 (unsigned long)dst);
    return buf[next];
}

static const char *mhz(uint32_t hz)
{
    static char buf[2][16];
    static unsigned next;
    next = (next + 1) % 2;
    snprintf(buf[next], sizeof(buf[next]), "%lu.%05lu",
             (unsigned long)(hz / 1000000), (unsigned long)(hz % 1000000 / 10));
    return buf[next];
}
#endif

/** Log line for a call event */
static void logCall(const struct p25Event *ev)
{
#ifdef CONFIG_TETRA_LOG
    const struct p25Call *c = &ev->u.call.call;
    char ids[80] = "";

    if (c->ids)
        snprintf(ids, sizeof(ids), " %s from %lu", tgText(c->group, c->dst),
                 (unsigned long)c->src);
    else if (c->dstKnown)
        snprintf(ids, sizeof(ids), " %s", tgText(c->group, c->dst));

    switch (ev->u.call.what) {
        case P25_CALL_START:
        case P25_CALL_UPDATE: {
            char enc[24] = "";
            if (c->encKnown && c->encrypted)
                snprintf(enc, sizeof(enc), ", encrypted (alg %02x)", c->algId);
            PLOG("p25 NAC %03x call%s%s%s%s", c->nac,
                 ids[0] ? ids : " (not named yet)",
                 c->lateEntry ? " (joined late)" : "", enc,
                 c->emergency ? ", emergency" : "");
            break;
        }
        case P25_CALL_END:
            PLOG("p25 call end%s", ids);
            break;
    }
#else
    (void)ev;
#endif
}

/** A call started or was named: what it is, for the call history */
static void callSeen(const struct p25Event *ev)
{
#ifdef CONFIG_REPLAY
    const struct p25Call *c = &ev->u.call.call;
    struct replayTag tag;
    memset(&tag, 0, sizeof(tag));
    tag.mode = OPMODE_P25;
    tag.hz = rxHz;
    strncpy(tag.channel, state.channel.name, sizeof(tag.channel) - 1);
    tag.ids = c->ids || c->dstKnown;
    tag.group = c->group;
    tag.src = c->src;
    tag.dst = c->dst;
    replay_setTag(&tag);
#else
    (void)ev;
#endif
}

/** A trunking block on the control channel: to the follower, and the log */
static void controlBlock(const struct p25Event *ev)
{
    struct p25Tsbk m;
    if (!p25Trunk_parseTsbk(ev->u.tsbk.block, &m))
        return;
#ifdef CONFIG_P25_ROAM
    lastTsbkAt = getTick();
#endif
    enum p25TrunkAction a =
        p25Trunk_control(&trunk, &m, ev->nac, p25Status_follow(),
                         p25Status_hideEncrypted(), getTick());

#ifdef CONFIG_TETRA_LOG
    uint32_t site = ((uint32_t)trunk.sysid << 16) | ((uint32_t)trunk.rfss << 8)
                  | trunk.site;
    if (trunk.siteKnown && site != loggedSite) {
        loggedSite = site;
        PLOG("p25 site: system %03x, RFSS %u, site %u, NAC %03x on %s",
             trunk.sysid, trunk.rfss, trunk.site, ev->nac, mhz(trunk.ccHz));
    }
    if (trunk.netKnown && trunk.wacn != loggedNet) {
        loggedNet = trunk.wacn;
        PLOG("p25 network: WACN %05lx, system %03x", (unsigned long)trunk.wacn,
             trunk.sysid);
    }
    uint16_t bands = 0;
    for (unsigned i = 0; i < P25_TRUNK_BANDS; i++)
        if (trunk.band[i].valid)
            bands |= (uint16_t)(1u << i);
    if (bands != loggedBands) {
        for (unsigned i = 0; i < P25_TRUNK_BANDS; i++) {
            if ((bands & ~loggedBands) & (1u << i))
                PLOG("p25 band %u: %s MHz, %lu Hz apart, %s", i,
                     mhz(trunk.band[i].baseHz),
                     (unsigned long)trunk.band[i].spacingHz,
                     trunk.band[i].slots > 1 ? "TDMA (Phase 2)" : "FDMA");
        }
        loggedBands = bands;
    }
    if (trunk.tdma.at != 0 && trunk.tdma.at != loggedTdmaAt
        && tdmaNew(&trunk.tdma)) {
        PLOG("p25 Phase 2 call %s from %lu on %s slot %u%s%s",
             tgText(trunk.tdma.grant.group, trunk.tdma.grant.dst),
             (unsigned long)trunk.tdma.grant.src, mhz(trunk.tdma.hz),
             trunk.tdma.slot + 1,
             (trunk.tdma.grant.opts & 0x40) ? ", encrypted" : "",
             trunk.netKnown ? "" : ": not followed (WACN not known yet)");
    }
    if (trunk.tdma.at != 0)
        loggedTdmaAt = trunk.tdma.at;
    if (a == P25_TRUNK_FOLLOW)
        PLOG("p25 granted %s from %lu%s%s: following to %s%s",
             tgText(trunk.call.group, trunk.call.dst),
             (unsigned long)trunk.call.src,
             (trunk.call.opts & 0x80) ? " (emergency)" : "",
             (trunk.call.opts & 0x40) ? " (encrypted)" : "",
             mhz(trunk.trafficHz),
             !trunk.trafficTdma ? "" :
             trunk.trafficSlot  ? " slot 2" :
                                  " slot 1");
#endif
    if (a == P25_TRUNK_FOLLOW)
        followRequest = true;
}

static void onEvent(void *user, const struct p25Event *ev)
{
    (void)user;
    if (ev->type == P25_EV_TSBK) {
        controlBlock(ev);
        return;
    }
    if (ev->type == P25_EV_MBT)
        return;

    /*
     * On a voice channel: what keeps the follower there. A call heard
     * before its link control takes the names of its grant; an encrypted
     * one is left if the settings hide them
     */
    struct p25Event named;
    if (trunk.away) {
        if (ev->type == P25_EV_VOICE)
            trafficVoice = true;
        if (ev->type == P25_EV_CALL) {
            const struct p25Call *c = &ev->u.call.call;
            if (ev->u.call.what == P25_CALL_END)
                trafficEnded = true;
            else if (c->encKnown && c->encrypted && p25Status_hideEncrypted())
                leaveRequest = true;
            if (!c->ids) {
                named = *ev;
                struct p25Call *n = &named.u.call.call;
                n->ids = true;
                n->dstKnown = true;
                n->group = trunk.call.group;
                n->src = trunk.call.src;
                n->dst = trunk.call.dst;
                n->emergency = n->emergency || (trunk.call.opts & 0x80);
                ev = &named;
            }
        }
    }

    /* False for a call stopped on the keypad or hidden: not logged, played */
    if (!p25Status_onEvent(ev, getTick()))
        return;

    switch (ev->type) {
        case P25_EV_LOCK:
            PLOG("p25 %s", ev->u.lock.locked ? "locked" : "lock lost");
            break;
        case P25_EV_CALL:
            logCall(ev);
#ifdef CONFIG_TETRA_LOG
            if (ev->u.call.what == P25_CALL_START)
                encryptedLogged = false;
#endif
            if (ev->u.call.what != P25_CALL_END)
                callSeen(ev);
            break;
        case P25_EV_VOICE:
            /* Encrypted speech would be noise: not played; with encrypted
             * calls hidden, neither is speech not yet known to be clear */
            if (ev->u.voice.encrypted
                || (!ev->u.voice.encKnown && p25Status_hideEncrypted())) {
#ifdef CONFIG_TETRA_LOG
                if (!encryptedLogged)
                    PLOG("p25 speech encrypted: not played");
                encryptedLogged = true;
#endif
                break;
            }
            dmrSpeech_imbe(ev->u.voice.bits, ev->u.voice.soft);
            break;
        default:
            break;
    }
}

/** Phase 2 receiver events, on the TDMA voice channel followed */
/** The call followed on a Phase 2 channel, as the status shows it: who
 *  talks, whether it is encrypted (from its MAC messages) */
static void p2CallUpdate(void)
{
    struct p25Event e;
    memset(&e, 0, sizeof(e));
    e.type = P25_EV_CALL;
    e.nac = trunk.nac;
    e.u.call.what = P25_CALL_UPDATE;
    struct p25Call *c = &e.u.call.call;
    c->ids = true;
    c->dstKnown = true;
    c->group = trunk.call.group;
    c->dst = trunk.call.dst;
    c->src = (p2Talker != 0) ? p2Talker : trunk.call.src;
    c->nac = trunk.nac;
    c->emergency = (trunk.call.opts & 0x80) != 0;
    c->encKnown = true;
    c->encrypted = p2Encrypted;
    c->algId = p2Encrypted ? p2AlgId : P25_ALG_CLEAR;
    if (p25Status_onEvent(&e, getTick()))
        callSeen(&e);
}

/** Who talks, as the voice channel says: @return true if it changed */
static bool p2SetTalker(uint32_t src)
{
    if (src == 0 || src == 0xFFFFFF || src == p2Talker)
        return false;
    p2Talker = src;
    PLOG("p25 Phase 2 talker %lu on %s", (unsigned long)src,
         tgText(trunk.call.group, trunk.call.dst));
    return true;
}

/** Whether the call is encrypted, as the voice channel says: @return true
 *  if it changed */
static bool p2SetEncryption(bool encrypted, uint8_t algId)
{
    if (p2EncKnown && encrypted == p2Encrypted)
        return false;
    bool was = p2Encrypted;
    p2EncKnown = true;
    p2Encrypted = encrypted;
    p2AlgId = algId;
    if (trunk.call.group)
        p25Trunk_noteEncryption(&trunk, trunk.call.dst, encrypted);
    if (encrypted != was)
        PLOG("p25 Phase 2 %s is %s", tgText(trunk.call.group, trunk.call.dst),
             encrypted ? "encrypted: not played" : "clear");
    if (encrypted && p25Status_hideEncrypted())
        leaveRequest = true;
    return encrypted != was;
}

/** A MAC message of the Phase 2 channel followed */
static void p2Mac(const struct p25p2Event *ev)
{
    struct p25p2Mac m;
    if (!p25p2_parseMac(ev->u.mac.bytes, ev->u.mac.len, &m))
        return;

    /* Trunking messages, from either slot: learnt, and a grant to a call
     * of a higher priority moves there */
    for (unsigned i = 0; i < m.nTsbk; i++) {
        struct p25Tsbk t;
        if (!p25Trunk_parseTsbk(m.tsbk[i], &t))
            continue;
        uint32_t left = trunk.call.dst;
        bool leftGroup = trunk.call.group;
        (void)left;
        (void)leftGroup;
        if (p25Trunk_voiceChannel(&trunk, &t, p25Status_hideEncrypted(),
                                  getTick())
            == P25_TRUNK_FOLLOW) {
            PLOG("p25 priority call %s: leaving %s for %s%s",
                 tgText(trunk.call.group, trunk.call.dst),
                 tgText(leftGroup, left), mhz(trunk.trafficHz),
                 !trunk.trafficTdma ? "" :
                 trunk.trafficSlot  ? " slot 2" :
                                      " slot 1");
            followRequest = true;
            return;
        }
    }
    if (ev->u.mac.channel != trunk.trafficSlot)
        return;

    bool changed = false;
    switch (m.pdu) {
        case P25P2_MAC_PTT: {
            bool enc = (m.algId != P25_ALG_CLEAR && m.algId != 0);
            if (enc)
                PLOG("p25 Phase 2 PTT from %lu, algorithm %02x key %04x",
                     (unsigned long)m.src, m.algId, m.keyId);
            changed |= p2SetEncryption(enc, m.algId);
            changed |= p2SetTalker(m.src);
            break;
        }
        case P25P2_MAC_END_PTT:
            PLOG("p25 Phase 2 end of transmission (%s)",
                 tgText(trunk.call.group, trunk.call.dst));
            break;
        default:
            /* The channel released after the call: it is over */
            if (m.pdu == P25P2_MAC_IDLE && p2HadVoice)
                trafficEnded = true;
            if (m.user && m.userGroup == trunk.call.group
                && m.userDst == trunk.call.dst) {
                bool enc = (m.userOpts & 0x40) != 0;
                changed |= p2SetEncryption(enc, enc ? 0 : P25_ALG_CLEAR);
                changed |= p2SetTalker(m.userSrc);
            }
            break;
    }
    if (changed)
        p2CallUpdate();
}

/** Phase 2 receiver events, on the TDMA voice channel followed */
static void onP2Event(void *user, const struct p25p2Event *ev)
{
    (void)user;
    struct p25Event e;
    memset(&e, 0, sizeof(e));
    e.nac = trunk.nac;

    switch (ev->type) {
        case P25P2_EV_LOCK:
            PLOG("p25 Phase 2 %s", ev->u.lock.locked ? "locked" : "lock lost");
            e.type = P25_EV_LOCK;
            e.u.lock.locked = ev->u.lock.locked;
            p25Status_onEvent(&e, getTick());
            break;

        case P25P2_EV_BURST:
            if (ev->u.burst.channel == trunk.trafficSlot
                && (ev->u.burst.duid == P25P2_DUID_4V
                    || ev->u.burst.duid == P25P2_DUID_2V)) {
                trafficVoice = true;
                p2HadVoice = true;
            }
            break;

        case P25P2_EV_MAC:
            p2Mac(ev);
            break;

        case P25P2_EV_VOICE:
            if (ev->u.voice.channel != trunk.trafficSlot)
                break;
            /* The call's speech: the status keeps it on, a call stopped on
             * the keypad is not played */
            e.type = P25_EV_VOICE;
            e.u.voice.encrypted = p2Encrypted;
            if (!p25Status_onEvent(&e, getTick()))
                break;
#ifdef CONFIG_TETRA_LOG
            if (!p2Logged)
                PLOG("p25 Phase 2 speech on slot %u%s", trunk.trafficSlot + 1,
                     p2Encrypted ? ", encrypted: not played" : "");
            p2Logged = true;
#endif
            /* With encrypted calls hidden, the first speech waits for the
             * MAC to say whether it is encrypted (it comes first on most
             * systems); a call it never names plays after P2_ENC_WAIT */
            if (!p2EncKnown && p25Status_hideEncrypted()
                && p2Unknown < P2_ENC_WAIT) {
                p2Unknown++;
                break;
            }
            if (!p2Encrypted)
                dmrSpeech_frames(ev->u.voice.bits, ev->u.voice.soft, 1);
            break;
    }
}

/** The receiver for where the follower listens: forget the signal */
static void useReceiver(bool tdma)
{
    if (tdma) {
        if (phase2)
            p25p2_reset(&rx.p2);
        else {
            p25Link_reset(&rx.p1); /* A call on it ends */
            p25p2_init(&rx.p2, onP2Event, NULL);
        }
        p25p2_setSystem(&rx.p2, trunk.wacn, trunk.sysid, trunk.nac);
        phase2 = true;
        p2Encrypted = (trunk.call.opts & 0x40) != 0;
        p2EncKnown = false;
        p2Unknown = 0;
        p2AlgId = p2Encrypted ? 0 : P25_ALG_CLEAR;
        p2Talker = 0;
        p2HadVoice = false;
        p2Logged = false;
    } else if (phase2) {
        p25p2_reset(&rx.p2);
        p25Link_init(&rx.p1, onEvent, NULL);
        phase2 = false;
    } else {
        p25Link_reset(&rx.p1);
    }
}

/** Whether the receiver listening has the signal */
static bool rxLocked()
{
    return phase2 ? rx.p2.locked : rx.p1.locked;
}

#if defined(CONFIG_CHLIST) && defined(CONFIG_TETRA)
/**
 * The talkgroup filter picked with # and * (the list's filters, shared
 * with T mode): whether a talkgroup's calls pass. A TETRA talkgroup held
 * counts as "All".
 */
static bool tgPasses(uint32_t tg)
{
    size_t f = tetraIds_selectedFilter();
    if (f >= tetraIds_filterCount())
        f = 0;
    return chlist_tgPasses(CHLIST_P25_NAME, tg, f);
}
#endif

/** A talkgroup's flags for the follower, from the channel list (P25_TG)
 *  and the talkgroup filter */
static uint8_t tgFlags(uint32_t tg)
{
#ifdef CONFIG_CHLIST
    uint8_t prio = 0;
    bool skip = false, enc = false;
    uint8_t flags = 0;
    if (chlist_p25Talkgroup(tg, NULL, &prio, &skip, &enc))
        flags = (uint8_t)(P25_TG_LISTED | (prio & P25_TG_PRIORITY)
                          | (skip ? P25_TG_SKIP : 0) | (enc ? P25_TG_ENC : 0));
    if (!p25Status_tgPasses(tg))
        flags |= P25_TG_SKIP;
    return flags;
#else
    (void)tg;
    return 0;
#endif
}

#ifdef CONFIG_P25_ROAM
/** Start tracking from the control channel tuned, with the P25 channels of
 *  the list as the carriers to search */
static void roamInit(uint32_t home)
{
    channel_t ch;
    tetraRoam_init(&roam, home, getTick());
    roamSitesAt = 0;
    lastTsbkAt = getTick();
    for (uint16_t i = 0; cps_readChannel(&ch, i) == 0; i++) {
        if (ch.mode == OPMODE_P25 && ch.rx_frequency != home)
            tetraRoam_addScan(&roam, ch.rx_frequency);
    }
}
#endif

#ifdef CONFIG_P25_TX
/*
 * Transmission (C62_P25_TX): on PTT or VOX, a conventional P25 Phase 1 group
 * call: the header (HDU), LDU1 and LDU2 in turn while keyed and until the
 * speech said by then is sent and the roger beep (whole superframes), then
 * a terminator with the link control (TDULC). To the talkgroup and from the
 * radio ID in Settings > P25 (p25TxTg, p25TxId; 0: C62_P25_TX_TG,
 * C62_P25_TX_SRC), on the NAC heard on
 * the channel, else C62_P25_TX_NAC; a talk permit tone in the speaker first
 * when keyed with PTT. The voice frames carry the microphone's speech in
 * IMBE (DmrTxVoice.h), or silence without C62_DMR_VOICE or while the encoder
 * is behind. Not on a trunked control channel, nor while following a call.
 * Staying within your licence is up to you.
 */
#ifndef C62_P25_TX_NAC
#define C62_P25_TX_NAC 0x293 /* The default NAC */
#endif
#define TX_FINISH_MAX_MS 3000
/* Outer deviation 1800 Hz (C4FM: +-600 and +-1800 Hz), as M17's 2400 Hz is
 * reached (OpMode_DMR.cpp), scaled. The samples are 1500 Hz's: the filter's
 * peaks go over twice the outer level and clipped at 1800; the BK4819's TX
 * deviation makes up for it (C62_P25_TX_REG40, radio_C62.cpp) */
#define M17_RRC_GAIN 23000.0f
#ifdef PLATFORM_C62
#define P25_OVER_M17 (1500.0f / 2400.0f)
#else
#define P25_OVER_M17 (1800.0f / 2400.0f)
#endif

/* DMR's transmit buffer (OpMode_DMR.cpp): two periods of 60 ms fit */
extern int16_t dmrTxBuffer[2 * DMR_MOD_PERIOD_SAMPLES];
static_assert(P25_MOD_PERIOD_SAMPLES <= DMR_MOD_PERIOD_SAMPLES,
              "P25 periods in DMR's transmit buffer");

static struct p25Mod txMod;
/* The symbols to send: what is left of the last frame and the next one */
static uint8_t txSym[P25_MOD_PERIOD_SYMBOLS + P25_FRAME_MAX];
static unsigned txFill;
static uint8_t txVoice[P25_LDU_VOICE][P25_IMBE_BITS];
/* Speech from the encoder waiting for its LDU (P25Tx.h) */
static struct p25TxSpeech txSpeech;
static uint8_t txOne[P25_IMBE_BITS];
static uint8_t txLc[9];
static uint16_t txNac;
static uint16_t txTg;     /* Talkgroup called, read at key up */
static uint32_t txSrc;    /* This radio's ID, read at key up */
static struct p25TxCrypt txCrypt;
static bool txEnc;             /* AES-256 encrypting this call */
static uint8_t txAesKey[32];
static size_t txAesKeyBytes;
static uint64_t txMiVoice;     /* The current superframe's MI */
static uint8_t txKs[P25_CRYPT_OCTETS];
static unsigned txLdus;   /* LDUs built in this call */
static unsigned txSilent; /* Voice frames sent with silence */
static bool txPreamble;   /* The key-up preamble built */
static bool txHeader;     /* The HDU built */
static bool txFinishing;  /* Let go: the rest of the speech going out */
static bool txDone;       /* The terminator built */
static bool txTdu;        /* And the simple terminator after it */
static long long txFinishStart;
static long long txStart;
static pathId txPath = -1;
static streamId txStream = -1;
static stream_sample_t *txIdle;
static bool txByPtt; /* Keyed with PTT, not VOX */

/**
 * @return true while PTT or VOX keys the transmitter (VOX: not while a P25
 * signal is heard).
 */
static bool txKeyed(const rtxStatus_t *rtx)
{
    /* Transmit Off, or the TX timeout run out */
    if (rtx->txDisable || !dmrTx_bandAllowed(rtx->txFrequency)) {
#ifdef CONFIG_VOX
        dmrTxVoxBlocked();
#endif
        return false;
    }
    bool ptt = platform_getPttStatus();
    bool vox = false;
#ifdef CONFIG_VOX
    vox = dmrTxVox(rtx, rxLocked() || trunk.ccSeen);
#else
    (void)rtx;
#endif
    if ((rtx->opStatus != TX) && (ptt || vox))
        txByPtt = ptt;
    return ptt || vox;
}

/** @return true if PTT or VOX asks for a transmission allowed here */
static bool txWanted(const rtxStatus_t *rtx)
{
    return txKeyed(rtx) && !rtx->txDisable && !trunk.ccSeen && !trunk.away
        && !phase2;
}

/** Start a call: the transmitter on, the modulator's output stream open */
static bool txBegin(const rtxStatus_t *rtx)
{
    float dc = 0;
    for (size_t i = 0; i < M17::rrc_taps_48k.size(); i += DMR_MOD_SPS)
        dc += M17::rrc_taps_48k[i];
    float outer = 3.0f * M17_RRC_GAIN * dc * P25_OVER_M17;
#if defined(PLATFORM_C62)
    /* The modulator inverts, as for M17 and DMR */
    outer = -outer;
#endif
    p25Mod_init(&txMod, outer);

    txNac = rx.p1.nacKnown ? rx.p1.nac : (uint16_t)C62_P25_TX_NAC;
    txTg = p25Tx_talkgroup(0);
    txSrc = p25Tx_radioId(0);
#ifdef CONFIG_CHLIST
    /* A list channel with its own (P25_CHANNEL(..., TX, tg, id)) */
    {
        uint16_t chTg;
        uint32_t chId;
        if (chlist_p25ChannelTx(state.channel.name,
                                state.channel.rx_frequency, &chTg, &chId)) {
            txTg = chTg;
            txSrc = chId;
        }
        /* Its own NAC (NAC(0x293)) wins over the one heard */
        uint16_t chNac;
        if (chlist_p25ChannelNac(state.channel.name,
                                 state.channel.rx_frequency, &chNac))
            txNac = chNac;
    }
#endif
    p25Tx_lcGroup(txTg, txSrc, 0, txLc);
    memset(&txCrypt, 0, sizeof(txCrypt));
    txCrypt.algId = P25_ALG_CLEAR;
    txEnc = false;
#ifdef CONFIG_CHLIST
    /* A channel with an AES-256 key (KEY(P25, AES256, keyId, 64 hex)):
     * encrypt this transmission with it, from a fresh random MI */
    {
        int ch = state_listChannel(OPMODE_P25);
        size_t ci = (ch >= 0) ? (size_t)ch : CHLIST_KEY_EVERY;
        uint8_t alg, keyId, key[32];
        if (chlist_channelKey(ci, KEYRING_PROTO_P25, &alg, &keyId, key)
            && alg == KEYRING_ALG_AES256) {
            txEnc = true;
            memcpy(txAesKey, key, sizeof(txAesKey));
            txAesKeyBytes = AES_256_KEY_BYTES;
#ifdef __ZEPHYR__
            txMiVoice = ((uint64_t)k_cycle_get_32() << 32)
                        ^ ((uint64_t)getTick() << 8) ^ k_cycle_get_32();
#else
            txMiVoice = (uint64_t)getTick() * 2654435761u;
#endif
            if (txMiVoice == 0)
                txMiVoice = 1;
            txCrypt.algId = P25_ALG_AES256;
            txCrypt.keyId = keyId;
            for (int i = 0; i < 8; i++)
                txCrypt.mi[i] = (uint8_t)(txMiVoice >> (56 - 8 * i));
            txCrypt.mi[8] = 0;
        }
    }
#endif
    txFill = 0;
    txLdus = 0;
    txSilent = 0;
    p25TxSpeech_reset(&txSpeech);
    txPreamble = false;
    txHeader = false;
    txFinishing = false;
    txDone = false;
    txTdu = false;
    txStart = getTick();

    memset(dmrTxBuffer, 0, sizeof(dmrTxBuffer));
    bool voice = dmrTxVoice_startImbe();
    radio_enableTx();
    txPath = audioPath_request(SOURCE_MCU, SINK_RTX, PRIO_TX);
    if (txPath < 0)
        return false;
    txStream = audioStream_start(txPath, dmrTxBuffer,
                                 2 * P25_MOD_PERIOD_SAMPLES, P25_MOD_RATE,
                                 STREAM_OUTPUT | BUF_CIRC_DOUBLE);
    if (txStream < 0)
        return false;
    txIdle = outputStream_getIdleBuffer(txStream);
    PLOG("p25 tx on %s: TG %u from %u, NAC %03x, %s", mhz(rtx->txFrequency),
         (unsigned)txTg, (unsigned)txSrc, txNac, voice ? "speech" : "silence");
    if (txEnc)
        PLOG("p25 tx encrypted: AES-256, key ID %u", (unsigned)txCrypt.keyId);
    return true;
}

/** End the call: the stream, the transmitter */
static void txEnd(void)
{
    if (txStream >= 0)
        audioStream_stop(txStream);
    if (txPath >= 0)
        audioPath_release(txPath);
    txStream = -1;
    txPath = -1;
    radio_disableRtx();
    dmrTxVoice_stop();
    uint32_t frames, underruns, encodeUs;
    dmrTxVoice_stats(&frames, &underruns, &encodeUs);
    PLOG("p25 tx off: %u LDUs, %lu ms; speech %lu frames, %u voice frames "
         "silent, %u LDUs short, encode up to %lu us",
         txLdus, (unsigned long)(getTick() - txStart), (unsigned long)frames,
         txSilent, (unsigned)txSpeech.shortLdus, (unsigned long)encodeUs);
}

/**
 * Add the call's next frame to the symbols to send.
 *
 * @return false once the call is over.
 */
static bool txNextFrame(const rtxStatus_t *rtx)
{
    /* Let go (or VOX quiet): the speech said by then and the roger beep go
     * out, then the call ends at the end of a superframe */
    if (!txFinishing && !txKeyed(rtx)) {
#ifdef CONFIG_ROGER_BEEP
        static uint16_t tones[ROGER_BEEP_MAX_FRAMES];
        size_t n = rogerBeep_frames(state.settings.rogerBeep, tones,
                                    ROGER_BEEP_MAX_FRAMES);
        dmrTxVoice_finish(tones, n);
#else
        dmrTxVoice_finish(NULL, 0);
#endif
        txFinishing = true;
        txFinishStart = getTick();
    }

    uint8_t *out = &txSym[txFill];
    unsigned n;
    if (!txPreamble) {
        /* While the transmitter settles: the HDU was lost at key-up in one
         * of two calls recorded with an SDR (2026-12-14) */
        n = p25Tx_preamble(P25_TX_PREAMBLE_SYMBOLS, out);
        txPreamble = true;
    } else if (!txHeader) {
        n = p25Tx_hdu(txNac, txTg, 0, &txCrypt, out);
        txHeader = true;
    } else if (txDone) {
        if (txTdu)
            return false;
        /* The simple terminator too, as OP25's and MMDVMHost's transmitters
         * end: a receiver that missed the TDULC still ends the call */
        n = p25Tx_tdu(txNac, out);
        txTdu = true;
    } else if (txLdus % 2 == 0 && txFinishing
               && ((dmrTxVoice_drained() && txSpeech.count == 0)
                   || (getTick() - txFinishStart > TX_FINISH_MAX_MS))) {
        /* A superframe ended and nothing more to say */
        n = p25Tx_tdulc(txNac, txLc, out);
        txDone = true;
    } else {
        /* The speech encoded by now, then this LDU's frames from it: a
         * short LDU pads in front and keeps a few back (P25Tx.h) */
        while (!p25TxSpeech_full(&txSpeech) && dmrTxVoice_imbe(txOne))
            p25TxSpeech_push(&txSpeech, txOne);
        bool last = txFinishing && dmrTxVoice_drained();
        txSilent += P25_LDU_VOICE - p25TxSpeech_ldu(&txSpeech, last, txVoice);
        if (txEnc) {
            if (txLdus % 2 == 0) {
                /* A new superframe: step the MI (not on the first), make its
                 * keystream, encrypt LDU1's frames 0..8 */
                if (txLdus != 0)
                    txMiVoice = p25Crypt_nextMi(txMiVoice);
                p25Crypt_keystream(txAesKey, txAesKeyBytes, txMiVoice, txKs);
                for (unsigned j = 0; j < P25_LDU_VOICE; j++)
                    p25Crypt_applyFrame(txKs, j, txVoice[j]);
            } else {
                /* LDU2: encrypt frames 9..17, and carry the next
                 * superframe's MI in the ESS for the receiver */
                for (unsigned j = 0; j < P25_LDU_VOICE; j++)
                    p25Crypt_applyFrame(txKs, P25_LDU_VOICE + j, txVoice[j]);
                uint64_t miNext = p25Crypt_nextMi(txMiVoice);
                for (int i = 0; i < 8; i++)
                    txCrypt.mi[i] = (uint8_t)(miNext >> (56 - 8 * i));
                txCrypt.mi[8] = 0;
            }
        }
        n = (txLdus % 2 == 0) ? p25Tx_ldu1(txNac, txLc, txVoice, out) :
                                p25Tx_ldu2(txNac, &txCrypt, txVoice, out);
        txLdus++;
    }
    txFill += n;
    return true;
}

/**
 * Send the next period, 40 ms.
 *
 * @return false once the call is over.
 */
static bool txNext(const rtxStatus_t *rtx)
{
    while (txFill < P25_MOD_PERIOD_SYMBOLS) {
        if (!txNextFrame(rtx)) {
            if (txFill == 0)
                return false;
            /* After the terminator: the period filled out, -1 and +1 */
            for (unsigned k = txFill; k < P25_MOD_PERIOD_SYMBOLS; k++)
                txSym[k] = (k & 1) ? 0 : 2;
            txFill = P25_MOD_PERIOD_SYMBOLS;
        }
    }
    p25Mod_period(&txMod, txSym, txIdle);
    txFill -= P25_MOD_PERIOD_SYMBOLS;
    memmove(txSym, &txSym[P25_MOD_PERIOD_SYMBOLS], txFill);
    outputStream_sync(txStream, true);
    txIdle = outputStream_getIdleBuffer(txStream);
    return true;
}
#endif /* CONFIG_P25_TX */

OpMode_P25::OpMode_P25()
    : startRx(false)
    , startTx(false)
    , dataErrors(0)
    , settle(SETTLE_SAMPLES)
    , freq(0)
    , homeFreq(0)
    , basebandPath(-1)
    , basebandId(-1)
{
}

OpMode_P25::~OpMode_P25()
{
    disable();
}

void OpMode_P25::reset()
{
    settle = SETTLE_SAMPLES;
    useReceiver(false);
    p25Status_reset(freq);

    if (!trunkCleared) {
        memset(&trunk, 0, sizeof(trunk)); /* PSRAM: not zeroed at boot */
        trunkCleared = true;
    }
    p25Trunk_init(&trunk, freq);
    trunk.tdmaOk = true; /* Phase 2 calls followed (P25P2.h) */
    trunk.tgFlags = tgFlags;
#if defined(CONFIG_CHLIST) && defined(CONFIG_TETRA)
    p25Status_setTgFilter(tgPasses);
#endif
    trunk.listedOnly = p25Status_listedOnly();
#ifdef CONFIG_P25_ROAM
    if (!roamCleared) {
        memset(&roam, 0, sizeof(roam)); /* PSRAM: not zeroed at boot */
        roamCleared = true;
    }
    roamInit(freq);
    roamActive = false;
    searchRequests = p25Status_searchRequests();
    p25Status_setSearching(false);
#endif
    followRequest = false;
    leaveRequest = false;
    trafficVoice = false;
    trafficEnded = false;
    stopsSeen = p25Status_stops();
    p25Status_setTrunk(&trunk, freq);
#ifdef CONFIG_TETRA_LOG
    loggedSite = 0;
    loggedNet = 0;
    loggedBands = 0;
    memset(tdmaLogged, 0, sizeof(tdmaLogged));
    loggedTdmaAt = 0;
    if (freq != 0)
        PLOG("p25 start on %s", mhz(freq));
    lastSignalLog = getTick();
#endif
}

#ifdef __ZEPHYR__
/* Above the speech decoder while receiving, as in DMR (OpMode_DMR.cpp) */
static int rxPrio;
static bool rxPrioRaised;
#endif

void OpMode_P25::enable()
{
    static bool initialised;

    if (!initialised) {
        /* PSRAM: not zeroed at boot */
        memset(&rx, 0, sizeof(rx));
        p25Link_init(&rx.p1, onEvent, NULL);
        phase2 = false;
        initialised = true;
    }
    freq = 0;
    homeFreq = 0;
    reset();
    startRx = true;
    dmrSpeech_setMode(OPMODE_P25);
    dmrSpeech_start();
#ifdef __ZEPHYR__
    if (!rxPrioRaised) {
        rxPrio = k_thread_priority_get(k_current_get());
        /* Above the speech decoder (DmrSpeech.h) */
        k_thread_priority_set(k_current_get(), (rxPrio > DMR_RX_PRIORITY) ?
                                                   DMR_RX_PRIORITY :
                                                   rxPrio);
        rxPrioRaised = true;
    }
#endif
}

void OpMode_P25::disable()
{
    startRx = false;
    startTx = false;
#ifdef CONFIG_P25_TX
    /* The mode changed while transmitting: let the audio path go, or no
     * mode could transmit again */
    if (txStream >= 0 || txPath >= 0) {
        txEnd();
        platform_ledOff(RED);
    }
#endif
#ifdef __ZEPHYR__
    if (rxPrioRaised) {
        k_thread_priority_set(k_current_get(), rxPrio);
        rxPrioRaised = false;
    }
#endif
    dmrSpeech_stop();
    stopSampling();
    radio_disableRtx();
#if defined(CONFIG_P25_TX) && defined(CONFIG_VOX)
    dmrTxVoxOff();
#endif
    platform_ledOff(GREEN);
    useReceiver(false);
    p25Status_reset(0);
}

void OpMode_P25::startSampling()
{
    basebandPath = audioPath_request(SOURCE_RTX, SINK_MCU, PRIO_RX);
    basebandId = audioStream_start(basebandPath, baseband, 2 * HALF_SAMPLES,
                                   P25_DEMOD_IN_RATE,
                                   STREAM_INPUT | BUF_CIRC_DOUBLE);
}

void OpMode_P25::stopSampling()
{
    if (basebandId >= 0)
        audioStream_terminate(basebandId);
    if (basebandPath >= 0)
        audioPath_release(basebandPath);
    basebandId = -1;
    basebandPath = -1;
}

/**
 * Listen where the follower says: a voice channel, or back on the control
 * channel. The call followed is shown from its grant until the voice
 * channel names it, and ends on the way back.
 */
void OpMode_P25::retune()
{
    uint32_t hz = p25Trunk_target(&trunk);
    if (hz == 0 || rtxCfg == NULL)
        return;

    int there = radio_getRssi();
    (void)there;
    /* The receiver forgets the signal: a call on it ends. A Phase 2 voice
     * channel has its own receiver */
    useReceiver(trunk.away && trunk.trafficTdma);

    rtxCfg->rxFrequency = hz;
    radio_updateConfiguration();
    freq = hz;
    rxHz = hz;
    settle = RETUNE_SETTLE_SAMPLES;
    trafficVoice = false;
    trafficEnded = false;
    leaveRequest = false;

    struct p25Status st;
    p25_getStatus(&st);
    if (trunk.away && st.current.active
        && (st.current.call.dst != trunk.call.dst
            || st.current.call.group != trunk.call.group)) {
        /* Moved from one call to another (a priority call) */
        struct p25Event ev;
        memset(&ev, 0, sizeof(ev));
        ev.type = P25_EV_CALL;
        ev.nac = trunk.nac;
        ev.u.call.what = P25_CALL_END;
        ev.u.call.call = st.current.call;
        p25Status_onEvent(&ev, getTick());
        logCall(&ev);
        st.current.active = false;
    }
    if (trunk.away && !st.current.active) {
        struct p25Event ev;
        memset(&ev, 0, sizeof(ev));
        ev.type = P25_EV_CALL;
        ev.nac = trunk.nac;
        ev.u.call.what = P25_CALL_START;
        struct p25Call *c = &ev.u.call.call;
        c->ids = true;
        c->dstKnown = true;
        c->group = trunk.call.group;
        c->src = trunk.call.src;
        c->dst = trunk.call.dst;
        c->nac = trunk.nac;
        c->emergency = (trunk.call.opts & 0x80) != 0;
        c->encKnown = true;
        c->encrypted = (trunk.call.opts & 0x40) != 0;
        c->algId = P25_ALG_CLEAR;
        p25Status_onEvent(&ev, getTick());
        callSeen(&ev);
    } else if (!trunk.away && st.current.active) {
        struct p25Event ev;
        memset(&ev, 0, sizeof(ev));
        ev.type = P25_EV_CALL;
        ev.nac = trunk.nac;
        ev.u.call.what = P25_CALL_END;
        ev.u.call.call = st.current.call;
        p25Status_onEvent(&ev, getTick());
        logCall(&ev);
    }

    if (!trunk.away)
        PLOG("p25 back to the control channel %s: %s (%d dBm there)", mhz(hz),
             trunk.why ? trunk.why : "", there);
    p25Status_setTrunk(&trunk, hz);
}

/** The follower, once per block of samples */
void OpMode_P25::follow()
{
    long long now = getTick();

#ifdef C62_P25_CAPTURE
    if (captureStage == 0 && !trunk.away && trunk.ccSeen && trunk.tdma.at != 0
        && trunk.tdma.at != captureGrant && now - trunk.tdma.at < 500
        && !(trunk.tdma.grant.opts & 0x40)
        && (captureLast == 0 || now - captureLast > CAPTURE_GAP_MS)) {
        captureGrant = trunk.tdma.at;
        captureStage = 1;
        captureAt = now;
        char text[80];
        int n = snprintf(text, sizeof(text),
                         "p25 capture: TG %lu from %lu on %lu Hz slot %u",
                         (unsigned long)trunk.tdma.grant.dst,
                         (unsigned long)trunk.tdma.grant.src,
                         (unsigned long)trunk.tdma.hz, trunk.tdma.slot + 1);
        baseband_dump_send_text(text, (size_t)n);
        p25Link_reset(&rx.p1);
        rtxCfg->rxFrequency = trunk.tdma.hz;
        radio_updateConfiguration();
        freq = trunk.tdma.hz;
        rxHz = trunk.tdma.hz;
        settle = RETUNE_SETTLE_SAMPLES;
        return;
    }
    if (captureStage == 1) {
        if (now - captureAt >= CAPTURE_LEAD_MS) {
            baseband_dump_trigger();
            captureStage = 2;
            captureAt = now;
        }
        return;
    }
    if (captureStage == 2) {
        if (now - captureAt >= CAPTURE_TAIL_MS) {
            captureStage = 0;
            captureLast = now;
            retune(); /* Not away: back to the control channel */
        }
        return;
    }
#endif

    /* A grant just heard: tune first. The lock now is the control
     * channel's, not the voice channel's */
    if (followRequest) {
        followRequest = false;
        if (trunk.away) {
            retune();
            return;
        }
    }

    if (trunk.away) {
        p25Trunk_traffic(&trunk, rxLocked(), trafficVoice, trafficEnded, now);
        trafficVoice = false;
        trafficEnded = false;
    }

    /* Red on a followed call, an encrypted one hidden, or following turned
     * off: back, and not again while it goes on */
    uint32_t stops = p25Status_stops();
    if (trunk.away && !p25Status_follow())
        leaveRequest = true;
    if (stops != stopsSeen || leaveRequest) {
        stopsSeen = stops;
        if (leaveRequest && p25Status_follow())
            PLOG("p25 TG %lu is encrypted: not followed",
                 (unsigned long)trunk.call.dst);
        else if (leaveRequest)
            PLOG("p25 following turned off");
        leaveRequest = false;
        if (p25Trunk_leave(&trunk, now) == P25_TRUNK_RETURN) {
            retune();
            return;
        }
    }

    trunk.listedOnly = p25Status_listedOnly();

#ifdef CONFIG_P25_ROAM
    if (roamStep(now))
        return;
#endif

    if (p25Trunk_tick(&trunk, now) != P25_TRUNK_STAY)
        retune();
    else
        p25Status_setTrunk(&trunk, freq);
}

#ifdef CONFIG_P25_ROAM
/**
 * Roaming, on the control channel: the neighbours the system announces kept
 * up to date, a weak or lost control channel measured against them, a move
 * to a stronger one. Following a call holds it.
 *
 * @return true if it moved to another control channel.
 */
bool OpMode_P25::roamStep(long long now)
{
    if (trunk.ccSeen)
        roamActive = true;
    /* Long 0 on a trunked system: the strongest control channel */
    /* Asked while following a call: once back on the control channel */
    if (p25Status_searchRequests() != searchRequests && !trunk.away) {
        searchRequests = p25Status_searchRequests();
        if (roamActive) {
            PLOG("p25 roam: search asked, measuring the control channels");
            tetraRoam_search(&roam, now);
        }
    }
    p25Status_setSearching(roamActive && tetraRoam_searching(&roam));
    if (trunk.away || rtxCfg == NULL || !roamActive) {
        tetraRoam_hold(&roam, now);
        return false;
    }
    if (roamSitesAt == 0 || now - roamSitesAt >= ROAM_SITES_MS) {
        uint32_t hz[TETRA_ROAM_MAX_NEIGHBOURS];
        unsigned n = p25Trunk_sites(&trunk, hz, TETRA_ROAM_MAX_NEIGHBOURS);
        if (n > 0)
            tetraRoam_setNeighbours(&roam, hz, n);
        roamSitesAt = now;
    }

    enum tetraRoamState before = roam.state;
    (void)before;
    int rssi = radio_getRssi();
    bool decoding = now - lastTsbkAt < TETRA_ROAM_DEAF_MS;
    struct tetraRoamStep s = tetraRoam_tick(&roam, now, rx.p1.locked, decoding,
                                            false, rssi);

    switch (s.action) {
        case TETRA_ROAM_PROBE: {
            uint32_t back = rtxCfg->rxFrequency;
            rtxCfg->rxFrequency = s.freq;
            radio_updateConfiguration();
            int level = roamProbeLevel();
            rtxCfg->rxFrequency = back;
            radio_updateConfiguration();
            tetraRoam_probed(&roam, s.freq, level);
            return false;
        }

        case TETRA_ROAM_TUNE:
            PLOG("p25 roam: %s %s (%d dBm here)",
                 before == TETRA_ROAM_CHECK ? "stronger control channel" :
                                              "trying",
                 mhz(s.freq), rssi);
            p25Trunk_moveCc(&trunk, s.freq);
            lastTsbkAt = now;
            retune();
            return true;

        default:
            break;
    }
#ifdef CONFIG_TETRA_LOG
    if (roam.state == TETRA_ROAM_CHECK && before != TETRA_ROAM_CHECK)
        PLOG("p25 roam: weak control channel (%d dBm), measuring %u", rssi,
             roam.nCand);
    if (roam.state == TETRA_ROAM_SWEEP && before != TETRA_ROAM_SWEEP)
        PLOG("p25 roam: control channel lost, measuring %u carriers",
             roam.nCand);
    if (before == TETRA_ROAM_TRY && roam.state == TETRA_ROAM_LOCKED)
        PLOG("p25 roam: locked on %s", mhz(roam.serving));
#endif
    return false;
}
#endif

void OpMode_P25::update(rtxStatus_t *const rtx, const bool newCfg)
{
    switch (rtx->opStatus) {
        case OFF:
            radio_disableRtx();
#ifdef CONFIG_P25_TX
            rtxCfg = rtx;
            if (txWanted(rtx)) {
                rtx->opStatus = TX;
                startTx = true;
                return;
            }
#endif
            if (startRx) {
                rtx->opStatus = RX;
                return;
            }
            sleepFor(0, 30);
            return;

        case RX:
#ifdef CONFIG_P25_TX
            if (txWanted(rtx)) {
                stopSampling();
                useReceiver(false);
                rtx->opStatus = TX;
                startTx = true;
                return;
            }
#endif
            break;

#ifdef CONFIG_P25_TX
        case TX:
            if (startTx) {
                startTx = false;
#ifdef CONFIG_ROGER_BEEP
                /* Not for VOX: it would delay the start of what is said */
                if (txByPtt)
                    dmrTxTalkPermit(state.settings.talkPermit);
#endif
                platform_ledOn(RED);
                if (!txBegin(rtx)) {
                    PLOG("p25 tx: no output stream");
                    txEnd();
                    platform_ledOff(RED);
                    rtx->opStatus = OFF;
                    startRx = true;
                    settle = SETTLE_SAMPLES;
                    return;
                }
            }
            if (!txNext(rtx)) {
                txEnd();
                platform_ledOff(RED);
                rtx->opStatus = OFF;
                startRx = true;
                settle = SETTLE_SAMPLES;
            }
            return;
#endif

        default:
            /* Receive only */
            rtx->opStatus = OFF;
            startRx = true;
            return;
    }

    if (startRx) {
        startSampling();
        radio_enableRx();
        startRx = false;
    }

    /*
     * A new frequency: a new signal. Other settings changes put the
     * radio back on the channel tuned (the home frequency): while
     * following a call, back to its voice channel
     */
    rtxCfg = rtx;
    if ((newCfg || homeFreq == 0) && rtx->rxFrequency != homeFreq) {
        homeFreq = rtx->rxFrequency;
        freq = homeFreq;
        reset();
    } else if (newCfg && freq != 0 && rtx->rxFrequency != freq) {
        rtx->rxFrequency = freq;
        radio_updateConfiguration();
    }
    rxHz = freq;

    if (audioPath_getStatus(basebandPath) != PATH_OPEN) {
        sleepFor(0, 10);
        return;
    }

    /* A failed read means samples were lost: the frames' timing jumped */
    dataBlock_t block = inputStream_getData(basebandId);
    if (block.data == NULL) {
        if (dataErrors++ == 0) {
            useReceiver(phase2);
            PLOG("p25 samples lost: resync");
        } else {
            sleepFor(0, 10);
        }
        return;
    }
    dataErrors = 0;

    if (settle > 0) {
        settle -= (block.len < settle) ? block.len : settle;
        return;
    }

#if defined(__ZEPHYR__) && defined(CONFIG_TETRA_LOG)
    uint32_t start = k_cycle_get_32();
#endif
    if (phase2)
        p25p2_process(&rx.p2, block.data, (unsigned)block.len);
    else
        p25Link_process(&rx.p1, block.data, (unsigned)block.len);
#if defined(__ZEPHYR__) && defined(CONFIG_TETRA_LOG)
    busyCycles += k_cycle_get_32() - start;
    busySamples += (uint32_t)block.len;
#endif
    if (!phase2)
        p25Status_setLink(&rx.p1);
    follow();

#ifdef CONFIG_TETRA_LOG
    if (getTick() - lastSignalLog >= LOG_SIGNAL_MS) {
        lastSignalLog = getTick();
        unsigned load = 0;
#ifdef __ZEPHYR__
        if (busySamples != 0) {
            uint64_t sampleCycles = (uint64_t)busySamples
                                  * sys_clock_hw_cycles_per_sec()
                                  / P25_DEMOD_IN_RATE;
            load = (unsigned)((uint64_t)busyCycles * 100 / sampleCycles);
        }
        busyCycles = 0;
        busySamples = 0;
#endif
        if (phase2)
            PLOG("p25 Phase 2 signal %d dBm, %s, %lu syncs, %lu timeslots, "
                 "ISCH %lu bad, %lu voice frames, cpu %u%%",
                 radio_getRssi(), rx.p2.locked ? "locked" : "no lock",
                 (unsigned long)rx.p2.syncs, (unsigned long)rx.p2.slots,
                 (unsigned long)rx.p2.ischBad, (unsigned long)rx.p2.voiceFrames,
                 load);
        else
            PLOG("p25 signal %d dBm, %s, symbol error %u%%, frames %lu ok %lu "
                 "bad, TSBK %lu ok %lu bad%s%s, cpu %u%%",
                 radio_getRssi(), rx.p1.locked ? "locked" : "no lock",
                 (unsigned)(rx.p1.error * 100.0f),
                 (unsigned long)rx.p1.goodFrames,
                 (unsigned long)rx.p1.badFramesTotal,
                 (unsigned long)rx.p1.tsbkGood, (unsigned long)rx.p1.tsbkBad,
                 rx.p1.demod.inverted ? ", inverted" : "",
                 rx.p1.demod.lsm ? ", LSM" : "", load);
        if (trunk.ccSeen)
            PLOG("p25 trunked: %s %s%s",
                 trunk.away ? "following on" : "control channel", mhz(freq),
                 trunk.tdmaSite ? ", Phase 2 site" : "");
#ifdef CONFIG_DMR_VOICE
        uint32_t frames, errors, played, busy, decodeUs;
        dmrSpeech_stats(&frames, &errors, &played, &busy, &decodeUs);
        uint32_t dropped, late, delayMs, decodeAvgUs;
        dmrSpeech_queueStats(&dropped, &late, &delayMs, &decodeAvgUs);
        if (frames != 0)
            PLOG("p25 speech: %lu frames, %lu bit errors, %lu played, "
                 "%lu dropped, %lu late, decode %lu us on average, up to "
                 "%lu us",
                 (unsigned long)frames, (unsigned long)errors,
                 (unsigned long)played, (unsigned long)dropped,
                 (unsigned long)late, (unsigned long)decodeAvgUs,
                 (unsigned long)decodeUs);
#endif
    }
#endif

    struct p25Status s;
    p25_getStatus(&s);
    if (p25_shownCall(&s, getTick()) != NULL)
        platform_ledOn(GREEN);
    else
        platform_ledOff(GREEN);
}
