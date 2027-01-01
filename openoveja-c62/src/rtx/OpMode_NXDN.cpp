/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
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
#include "protocols/NXDN/NxdnLink.h"
#include "protocols/NXDN/NxdnStatus.h"
#include "protocols/NXDN/NxdnTrunk.h"
#ifdef CONFIG_CHLIST
#include "core/chlist.h"
#include "core/keyring.h"
#ifdef PLATFORM_C62
#include "c62_keys.h"
#endif
#endif
#if defined(CONFIG_CHLIST) && defined(CONFIG_TETRA)
#include "protocols/TETRA/TetraIds.h"
#endif
#include "interfaces/cps_io.h"
#ifdef C62_BASEBAND_DUMP_TRIGGER
#include "drivers/audio/baseband_dump_c62.h"
#endif
#include "core/state.h"
#ifdef PLATFORM_C62
#include "drivers/audio/csk6_codec.h"
#endif
#include "core/replay.h"
#include "rtx/OpMode_NXDN.hpp"
#include "interfaces/nvmem.h"
#ifdef CONFIG_NXDN_TX
#include "core/audio_path.h"
#include "core/audio_stream.h"
#include "protocols/DMR/DmrMod.h"
#include "protocols/DMR/DmrTxVoice.h"
#include "protocols/M17/DSP.hpp"
#include "protocols/NXDN/NxdnTx.h"
#include "rtx/OpMode_DMR.hpp"
#ifdef CONFIG_ROGER_BEEP
#include "core/roger_beep.h"
#endif
#endif
#ifdef CONFIG_TETRA_LOG
#include "protocols/TETRA/TetraLog.h"
#endif
#ifdef CONFIG_NXDN_ROAM
#include "protocols/TETRA/TetraRoam.h"
#endif

/* 30 ms per half buffer */
#define HALF_SAMPLES 1440

/* Samples dropped after starting: the receiver and audio path settle */
#define SETTLE_SAMPLES (NXDN_DEMOD_IN_RATE / 10)
/* After a retune of the follower: the synthesiser only */
#define RETUNE_SETTLE_SAMPLES (NXDN_DEMOD_IN_RATE / 25)
/* Measuring a frequency for the follower: after the retune, ms (at 5 ms
 * the BK4819 read ~10 dB low) */
#define MEASURE_MS 12

/* Signal summary in the log this often, ms */
#define LOG_SIGNAL_MS 10000

/* The receive log is the TETRA one: NXDN lines start with "nxdn" */
#ifdef CONFIG_TETRA_LOG
#define NLOG(...) tetraLog_printf(getTick(), __VA_ARGS__)
#else
#define NLOG(...) \
    do {          \
    } while (0)
#endif

/*
 * Large state: static, there is only one NXDN mode. The sample buffer is
 * DMR's (OpMode_DMR.cpp, the same size): one mode runs at a time
 */
extern int16_t dmrBaseband[2 * HALF_SAMPLES];
#define baseband dmrBaseband
#ifdef CONFIG_DMR_SECTION
static struct nxdnLink receiver __attribute__((section(CONFIG_DMR_SECTION)));
#else
static struct nxdnLink receiver;
#endif
#ifdef CONFIG_DMR_SECTION
static struct nxdnTrunk trunk __attribute__((section(CONFIG_DMR_SECTION)));
#else
static struct nxdnTrunk trunk;
#endif
static uint32_t rxHz;
static rtxStatus_t *rtxCfg; /* The receiver's configuration, for retunes */
/* Set by the event callback, acted on in update() (not while the receiver
 * is in the middle of a frame) */
static bool followRequest;
static bool measureRequest; /* Measure the candidates for the call */
static enum nxdnTrunkAction namedAction; /* Of a call named on the traffic
                                            channel */
static bool leaveRequest;                /* The followed call is encrypted */
static bool trafficVoice; /* Voice on the traffic channel since the last
                               look */
static uint32_t stopsSeen;
static bool trunkCleared; /* The PSRAM state cleared once */
#ifdef CONFIG_NXDN_ROAM
/*
 * Roaming between the sites of a trunked system, as TETRA moves between
 * cells and P25 between control channels (TetraRoam.h): the carriers are
 * the control channels of the list (NXDN_CHANNEL ... CC). A carrier counts
 * as locked while its control channel messages decode, so a traffic
 * channel's carrier is never taken for a site. Started by the first control
 * channel heard, with a search for the strongest; long 0 searches again.
 */
#ifdef CONFIG_DMR_SECTION
static struct tetraRoam roam __attribute__((section(CONFIG_DMR_SECTION)));
#else
static struct tetraRoam roam;
#endif
static bool roamCleared;
static bool roamActive;        /* A control channel heard, the list has some */
static bool roamStarted;       /* The first search made */
static uint8_t searchRequests; /* nxdnStatus_searchRequests() handled */
static long long lastCacAt;    /* A control channel message decoded */
static long long roamTunedAt;  /* The last move */
/* A control channel message within this: locked to the site, ms */
#define ROAM_LOCK_MS 1500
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
static uint16_t loggedCc1, loggedCc2, loggedCch;
static uint16_t loggedNoneCh, loggedNoneDst;
#endif

static const char *cipherName(uint8_t cipher)
{
    switch (cipher) {
        case NXDN_CIPHER_SCRAMBLER:
            return "scrambler";
        case NXDN_CIPHER_DES:
            return "DES";
        case NXDN_CIPHER_AES:
            return "AES";
        default:
            return "none";
    }
}

/** Log line for a call event */
static void logCall(const struct nxdnEvent *ev)
{
#ifdef CONFIG_TETRA_LOG
    const struct nxdnCall *c = &ev->u.call.call;
    char ids[48] = "", ran[12] = "";

    if (c->ids)
        snprintf(ids, sizeof(ids), " %s %u from %u", c->group ? "TG" : "to",
                 c->dst, c->src);
    if (c->ranKnown)
        snprintf(ran, sizeof(ran), " RAN%u", c->ran);

    switch (ev->u.call.what) {
        case NXDN_CALL_START:
        case NXDN_CALL_UPDATE:
            NLOG(
                "nxdn%s call%s%s%s%s%s", ran, c->ids ? ids : " (not named yet)",
                c->lateEntry ? " (joined late)" : "",
                (c->ids && c->cipher != NXDN_CIPHER_NONE) ? ", encrypted " : "",
                (c->ids && c->cipher != NXDN_CIPHER_NONE) ?
                    cipherName(c->cipher) :
                    "",
                c->emergency ? ", emergency" : "");
            break;
        case NXDN_CALL_END:
            NLOG("nxdn call end%s", ids);
            break;
    }
#else
    (void)ev;
    (void)cipherName;
#endif
}

/** A call started or was named: what it is, for the call history */
static void callSeen(const struct nxdnEvent *ev)
{
#ifdef CONFIG_REPLAY
    const struct nxdnCall *c = &ev->u.call.call;
    struct replayTag tag;
    memset(&tag, 0, sizeof(tag));
    tag.mode = OPMODE_NXDN;
    tag.hz = rxHz;
    strncpy(tag.channel, state.channel.name, sizeof(tag.channel) - 1);
    tag.ids = c->ids;
    tag.group = c->group;
    tag.src = c->src;
    tag.dst = c->dst;
    replay_setTag(&tag);
#else
    (void)ev;
#endif
}

#ifdef CONFIG_TETRA_LOG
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
    return chlist_tgPasses(CHLIST_NXDN_NAME, tg, f);
}
#endif

/** A control channel message: to the follower, and the log */
static void controlMessage(const struct nxdnEvent *ev)
{
#ifdef CONFIG_NXDN_ROAM
    if (!trunk.away && !trunk.hunting)
        lastCacAt = getTick();
#endif
    struct nxdnCcMsg m;
    if (!nxdnTrunk_parse(ev->u.control.msg, trunk.dfa, &m))
        return;
    /* The NXDN settings: assignments not followed, or not on this RAN */
    uint8_t ranShown = nxdnStatus_ranFilter();
    if ((m.type == NXDN_MSG_VCALL_ASSGN || m.type == NXDN_MSG_VCALL_ASSGN_DUP)
        && (!nxdnStatus_follow()
            || (ranShown != 0 && ev->u.control.ran != ranShown - 1)
            || (m.group && !nxdnStatus_tgPasses(m.dst))))
        return;
    enum nxdnTrunkAction a = nxdnTrunk_control(&trunk, &m, ev->u.control.ran,
                                               getTick());

#ifdef CONFIG_TETRA_LOG
    switch (m.type) {
        case NXDN_MSG_SITE_INFO:
            if (m.location != loggedSite || m.cc1 != loggedCc1
                || m.cc2 != loggedCc2) {
                loggedSite = m.location;
                loggedCc1 = m.cc1;
                loggedCc2 = m.cc2;
                NLOG("nxdn site %06lx RAN%u on %s: control channels %u, %u%s",
                     (unsigned long)m.location, ev->u.control.ran,
                     mhz(trunk.ccHz), m.cc1, m.cc2,
                     m.dfa ? ", direct frequencies" : "");
            }
            break;
        case NXDN_MSG_CCH_INFO:
            if (m.cc1 != loggedCch) {
                loggedCch = m.cc1;
                NLOG("nxdn control channel info: %u%s, %u (on %s)", m.cc1,
                     m.cc1Current ? " (this one)" : "", m.cc2, mhz(trunk.ccHz));
            }
            break;
        case NXDN_MSG_VCALL_ASSGN:
        case NXDN_MSG_VCALL_ASSGN_DUP:
            if (a == NXDN_TRUNK_FOLLOW) {
                NLOG("nxdn assigned %s %u from %u%s, channel %u: following "
                     "to %s",
                     m.group ? "TG" : "to", m.dst, m.src,
                     m.emergency ? " (emergency)" : "", m.channel,
                     mhz(trunk.trafficHz));
                loggedNoneCh = 0;
            } else if (a == NXDN_TRUNK_MEASURE) {
                NLOG("nxdn assigned %s %u from %u%s, channel %u: not known "
                     "yet, looking on %u list channels",
                     m.group ? "TG" : "to", m.dst, m.src,
                     m.emergency ? " (emergency)" : "", m.channel, trunk.nCand);
                loggedNoneCh = 0;
            } else if (!trunk.away && !trunk.hunting
                       && nxdnTrunk_channelHz(&trunk, m.channel) == 0
                       && (m.channel != loggedNoneCh
                           || m.dst != loggedNoneDst)) {
                loggedNoneCh = m.channel;
                loggedNoneDst = m.dst;
                NLOG("nxdn assigned %s %u from %u, channel %u: no list "
                     "channel left to look on",
                     m.group ? "TG" : "to", m.dst, m.src, m.channel);
            }
            break;
        default:
            break;
    }
#endif
    if (a == NXDN_TRUNK_FOLLOW)
        followRequest = true;
    else if (a == NXDN_TRUNK_MEASURE)
        measureRequest = true;
}

static void onEvent(void *user, const struct nxdnEvent *ev)
{
    (void)user;
    if (ev->type == NXDN_EV_CONTROL) {
        controlMessage(ev);
        return;
    }

    /*
     * On a traffic channel: what keeps the follower there, and whether
     * the call there is the one assigned. A call heard before its names
     * takes them from its assignment; an encrypted one is left for
     * something to hear. While a frequency is being tried, what is heard
     * there is not shown or played: it may be another call
     */
    struct nxdnEvent named;
    if (trunk.away) {
        bool ranOk = receiver.ranKnown && receiver.ran == trunk.ran;
        if (ev->type == NXDN_EV_VOICE)
            trafficVoice = true;
        if (ev->type == NXDN_EV_CALL && ev->u.call.what != NXDN_CALL_END) {
            const struct nxdnCall *c = &ev->u.call.call;
            if (c->ids) {
                bool trying = trunk.hunting;
                enum nxdnTrunkAction a = nxdnTrunk_named(&trunk, c->dst, ranOk,
                                                         getTick());
                if (a != NXDN_TRUNK_STAY)
                    namedAction = a;
                if (trying && a == NXDN_TRUNK_STAY && trunk.learnt)
                    NLOG("nxdn learnt channel %u = %s (%u known)",
                         trunk.call.channel, mhz(trunk.trafficHz), trunk.nMap);
                if (a == NXDN_TRUNK_STAY && c->cipher != NXDN_CIPHER_NONE)
                    leaveRequest = true;
            } else {
                named = *ev;
                named.u.call.call.ids = true;
                named.u.call.call.group = trunk.call.group;
                named.u.call.call.src = trunk.call.src;
                named.u.call.call.dst = trunk.call.dst;
                named.u.call.call.emergency = trunk.call.emergency;
                ev = &named;
            }
        }
        if ((trunk.hunting || namedAction != NXDN_TRUNK_STAY)
            && ev->type != NXDN_EV_LOCK)
            return;
    }

    /* False for a call stopped on the keypad: not logged or played */
    if (!nxdnStatus_onEvent(ev, getTick()))
        return;

    switch (ev->type) {
        case NXDN_EV_LOCK:
            NLOG("nxdn %s", ev->u.lock.locked ? "locked" : "lock lost");
#ifdef C62_BASEBAND_DUMP_TRIGGER
            /* A recording of what made it lock (baseband_dump_c62.h) */
            if (ev->u.lock.locked)
                baseband_dump_trigger();
#endif
            break;
        case NXDN_EV_CALL:
            logCall(ev);
#ifdef CONFIG_TETRA_LOG
            if (ev->u.call.what == NXDN_CALL_START)
                encryptedLogged = false;
#endif
            if (ev->u.call.what != NXDN_CALL_END)
                callSeen(ev);
            break;
        case NXDN_EV_VOICE:
            if (ev->u.voice.cipher == NXDN_CIPHER_SCRAMBLER) {
#ifdef CONFIG_CHLIST
                /* Scrambler (not encryption): descramble with the channel's
                 * key or the keyring's, or play unmodified if the key ID is unknown */
                int ch = chlist_find(state.channel.name,
                                     sizeof(state.channel.name), OPMODE_NXDN);
                const struct keyringEntry *e =
                    keyring_find(KEYRING_PROTO_NXDN, ev->u.voice.keyId, ch);
                if (e != NULL && e->alg == KEYRING_ALG_NXDN_SCRAMBLER
                    && ev->u.voice.pos != 0xFF) {
                    uint16_t k = (uint16_t)(e->key[0]
                                            | ((uint16_t)e->key[1] << 8));
                    dmrSpeech_framesScrambled(ev->u.voice.bits,
                                              ev->u.voice.soft,
                                              ev->u.voice.frames, k,
                                              ev->u.voice.pos);
                } else {
#ifdef CONFIG_TETRA_LOG
                    if (!encryptedLogged && e == NULL)
                        NLOG("nxdn scrambler key %u unknown: played scrambled",
                             ev->u.voice.keyId);
                    encryptedLogged = true;
#endif
                    dmrSpeech_frames(ev->u.voice.bits, ev->u.voice.soft,
                                     ev->u.voice.frames);
                }
#else
                /* No keyring: a scrambled call is played as it is */
                dmrSpeech_frames(ev->u.voice.bits, ev->u.voice.soft,
                                 ev->u.voice.frames);
#endif
                break;
            }
            /* DES or AES encryption would be noise: not played */
            if (ev->u.voice.encrypted) {
#ifdef CONFIG_TETRA_LOG
                if (!encryptedLogged)
                    NLOG("nxdn speech encrypted: not played");
                encryptedLogged = true;
#endif
                break;
            }
            dmrSpeech_frames(ev->u.voice.bits, ev->u.voice.soft,
                             ev->u.voice.frames);
            break;
        case NXDN_EV_CONTROL:
            break;
    }
}

#ifdef CONFIG_NXDN_TX
/*
 * Transmission (C62_NXDN_TX): on PTT or VOX, a conventional group call to the
 * talkgroup, from the unit ID and on the RAN of Settings > NXDN: the header
 * twice, voice frames while keyed and until the speech said by then is
 * sent and the roger beep (whole superframes), then TX_REL; a talk permit
 * tone in the speaker first when keyed with PTT. The voice frames carry the
 * microphone's speech (DmrTxVoice.h), or silence without C62_DMR_VOICE or
 * while the encoder is behind; the headers give it 160 ms to get ahead.
 * Not on a trunked control channel, nor while following. Staying within
 * your licence is up to you.
 */
#define TX_FINISH_MAX_MS 3000
/* Outer deviation 1050 Hz (NXDN48: +-350 and +-1050 Hz), as M17's 2400 Hz is
 * reached (OpMode_DMR.cpp), scaled */
#define M17_RRC_GAIN 23000.0f
#define NXDN_OVER_M17 (1050.0f / 2400.0f)

/* DMR's transmit buffer (OpMode_DMR.cpp): two periods of 40 ms fit */
extern int16_t dmrTxBuffer[2 * DMR_MOD_PERIOD_SAMPLES];
static_assert(NXDN_MOD_SAMPLES <= DMR_MOD_PERIOD_SAMPLES,
              "NXDN periods in DMR's transmit buffer");

static struct nxdnMod txMod;
static struct nxdnTxCall txCall;
static uint8_t txFrame[384];
static uint8_t txVch[NXDN_TX_VOICE_FRAMES * NXDN_VCH_BITS];
static unsigned txHalf;   /* Half of txFrame sent next */
static unsigned txSeq;    /* Frames built in this call */
static unsigned txVoice;  /* Voice frames among them */
static unsigned txSilent; /* Voice frames sent with silence */
static bool txFinishing;  /* Let go: the rest of the speech going out */
static bool txEnding;     /* TX_REL next */
static bool txDone;       /* TX_REL built */
static long long txFinishStart;
static long long txStart;
static pathId txPath = -1;
static streamId txStream = -1;
static stream_sample_t *txIdle;
static bool txByPtt; /* Keyed with PTT, not VOX */

/**
 * @return true while PTT or VOX keys the transmitter (VOX: not while an
 * NXDN signal is heard).
 */
static bool txKeyed(const rtxStatus_t *rtx)
{
    /* Transmit Off, or the TX timeout run out */
    if (rtx_txBlocked(rtx->opStatus == TX))
        return false;
    bool ptt = platform_getPttStatus();
    bool vox = false;
#ifdef CONFIG_VOX
    vox = dmrTxVox(rtx, receiver.locked || trunk.ccSeen);
#endif
    if ((rtx->opStatus != TX) && (ptt || vox))
        txByPtt = ptt;
    return ptt || vox;
}

/** @return true if PTT or VOX asks for a transmission allowed here */
static bool txWanted(const rtxStatus_t *rtx)
{
    return txKeyed(rtx) && !rtx->txDisable && !trunk.ccSeen && !trunk.away;
}

/** Start a call: the transmitter on, the modulator's output stream open */
static bool txBegin(const rtxStatus_t *rtx)
{
    float dc = 0;
    for (size_t i = 0; i < M17::rrc_taps_48k.size(); i += DMR_MOD_SPS)
        dc += M17::rrc_taps_48k[i];
    float outer = 3.0f * M17_RRC_GAIN * dc * NXDN_OVER_M17;
#if defined(PLATFORM_C62)
    /* The modulator inverts, as for M17 and DMR */
    outer = -outer;
#endif
    nxdnMod_init(&txMod, outer);

    txCall.group = true;
    txCall.dst = nxdnTx_talkgroup(state.settings.nxdnTxTg);
    txCall.src = nxdnTx_unitId(state.settings.nxdnTxId);
    txCall.ran = nxdnTx_ran(state.settings.nxdnTxRan);
    txHalf = 0;
    txSeq = 0;
    txVoice = 0;
    txSilent = 0;
    txFinishing = false;
    txEnding = false;
    txDone = false;
    txStart = getTick();

    memset(dmrTxBuffer, 0, sizeof(dmrTxBuffer));
    bool voice = dmrTxVoice_start();
    radio_enableTx();
    txPath = audioPath_request(SOURCE_MCU, SINK_RTX, PRIO_TX);
    if (txPath < 0)
        return false;
    txStream = audioStream_start(txPath, dmrTxBuffer, 2 * NXDN_MOD_SAMPLES,
                                 NXDN_MOD_RATE,
                                 STREAM_OUTPUT | BUF_CIRC_DOUBLE);
    if (txStream < 0)
        return false;
    txIdle = outputStream_getIdleBuffer(txStream);
    NLOG("nxdn tx on %lu.%05lu: TG %u from %u, RAN %u, %s",
         (unsigned long)(rtx->txFrequency / 1000000),
         (unsigned long)(rtx->txFrequency % 1000000 / 10), txCall.dst,
         txCall.src, txCall.ran, voice ? "speech" : "silence");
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
    NLOG("nxdn tx off: %u frames, %lu ms; speech %lu frames, %u voice "
         "frames silent, encode up to %lu us",
         txSeq, (unsigned long)(getTick() - txStart), (unsigned long)frames,
         txSilent, (unsigned long)encodeUs);
}

/**
 * Build the call's next frame.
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

    if (txSeq < NXDN_TX_HEADERS) {
        nxdnTx_headerFrame(txFrame, &txCall);
    } else if (!txEnding) {
        unsigned part = txVoice % 4;
        if (!dmrTxVoice_frames72(txVch)) {
            nxdnTx_silence(txVch);
            txSilent++;
        }
        nxdnTx_voiceFrame(txFrame, &txCall, part, txVch);
        txVoice++;
        if ((part == 3) && txFinishing
            && (dmrTxVoice_drained()
                || (getTick() - txFinishStart > TX_FINISH_MAX_MS)))
            txEnding = true;
    } else if (!txDone) {
        nxdnTx_endFrame(txFrame, &txCall);
        txDone = true;
    } else {
        return false;
    }
    txSeq++;
    return true;
}

/**
 * Send the next half frame, one 40 ms period.
 *
 * @return false once the call is over.
 */
static bool txNext(const rtxStatus_t *rtx)
{
    if (txHalf == 0 && !txNextFrame(rtx))
        return false;
    nxdnMod_period(&txMod, &txFrame[192 * txHalf], txIdle);
    outputStream_sync(txStream, true);
    txIdle = outputStream_getIdleBuffer(txStream);
    txHalf ^= 1;
    return true;
}
#endif

/*
 * The trunk table kept across power off: the channels learnt for the site
 * last heard, loaded when its SITE_INFO names it again, saved at most every
 * TABLE_SAVE_MS when it changed, while on the control channel (a flash
 * write holds the receiver up for a moment).
 */
#define TABLE_SAVE_MS 30000
#define CC_KEPT 8
struct savedTable {
    uint32_t location;
    uint32_t n;
    struct nxdnTrunkMap map[NXDN_TRUNK_MAP];
    uint32_t nCc;
    uint32_t cc[CC_KEPT]; /* Frequencies that carried a control channel */
};
static struct savedTable table;
static uint32_t tableLocation; /* The site loaded for, 0: none yet */
/* Control channel frequencies known, for the strongest search and kept */
static uint32_t ccHz[CC_KEPT];
static uint8_t nCc;

static void addCc(uint32_t hz)
{
    if (hz == 0)
        return;
    for (uint8_t i = 0; i < nCc; i++)
        if (ccHz[i] == hz)
            return;
    if (nCc == CC_KEPT) {
        memmove(ccHz, ccHz + 1, (CC_KEPT - 1) * sizeof(ccHz[0]));
        nCc--;
    }
    ccHz[nCc++] = hz;
}
static uint32_t tableHash; /* Of the table as saved or loaded */
static long long tableSavedAt;

static uint32_t hashOfTrunk(void)
{
    uint32_t h = 2166136261u ^ trunk.location;
    for (uint8_t i = 0; i < trunk.nMap; i++) {
        h = (h ^ trunk.map[i].channel) * 16777619u;
        h = (h ^ trunk.map[i].hz) * 16777619u;
    }
    for (uint8_t i = 0; i < nCc; i++)
        h = (h ^ ccHz[i]) * 16777619u;
    return h;
}

static void keepTable(long long now)
{
    if (trunk.ccSeen && !trunk.away)
        addCc(trunk.ccHz);
    for (uint8_t i = 0; i < trunk.nKnown; i++)
        if (trunk.control[i])
            addCc(trunk.known[i]);
    if (trunk.location == 0)
        return;
    if (tableLocation != trunk.location) {
        tableLocation = trunk.location;
        if (nvm_readNxdnTable(&table, sizeof(table))
            && table.location == trunk.location && table.n <= NXDN_TRUNK_MAP) {
            for (uint32_t i = 0; i < table.n; i++)
                nxdnTrunk_restore(&trunk, table.map[i].channel,
                                  table.map[i].hz);
            for (uint32_t i = 0; i < table.nCc && i < CC_KEPT; i++) {
                addCc(table.cc[i]);
                for (uint8_t k = 0; k < trunk.nKnown; k++)
                    if (trunk.known[k] == table.cc[i])
                        trunk.control[k] = true;
            }
            NLOG("nxdn table: %lu channels kept for site %06lx",
                 (unsigned long)table.n, (unsigned long)trunk.location);
        }
        tableHash = hashOfTrunk();
        return;
    }
    if (trunk.away || trunk.hunting || now - tableSavedAt < TABLE_SAVE_MS)
        return;
    uint32_t h = hashOfTrunk();
    if (h == tableHash)
        return;
    table.location = trunk.location;
    table.n = trunk.nMap;
    memset(table.map, 0, sizeof(table.map));
    memcpy(table.map, trunk.map, trunk.nMap * sizeof(trunk.map[0]));
    table.nCc = nCc;
    memset(table.cc, 0, sizeof(table.cc));
    memcpy(table.cc, ccHz, nCc * sizeof(ccHz[0]));
    tableSavedAt = now;
    if (nvm_writeNxdnTable(&table, sizeof(table)) == 0) {
        tableHash = h;
        NLOG("nxdn table: %u channels saved for site %06lx", trunk.nMap,
             (unsigned long)trunk.location);
    }
}

OpMode_NXDN::OpMode_NXDN()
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

OpMode_NXDN::~OpMode_NXDN()
{
    disable();
}

void OpMode_NXDN::reset()
{
    settle = SETTLE_SAMPLES;
    nxdnLink_reset(&receiver);
    nxdnStatus_reset(freq);

    /* A trunked system's channels: the list's NXDN ones, where its traffic
     * channels are looked for */
    if (!trunkCleared) {
        memset(&trunk, 0, sizeof(trunk)); /* PSRAM: not zeroed at boot */
        trunkCleared = true;
    }
    nxdnTrunk_init(&trunk, freq);
    /* A map cleared for another channel is loaded again for its site */
    if (trunk.nMap == 0)
        tableLocation = 0;
#if defined(CONFIG_CHLIST) && defined(CONFIG_TETRA)
    nxdnStatus_setTgFilter(tgPasses);
#endif
#ifdef CONFIG_CHLIST
    /* With channels marked CC or TRUNK, only those: the others are
     * conventional channels (NXDN_CHANNEL in chlist.py) */
    struct chlistChannel c;
    bool marked = false;
    for (size_t i = 0; chlist_channel(i, &c); i++)
        if (c.mode == OPMODE_NXDN
            && (c.flags & (CHLIST_CONTROL | CHLIST_TRAFFIC)) != 0)
            marked = true;
    /* A site: its CC lines, then its TRUNK lines */
    uint8_t site = 0;
    bool inCcs = false;
    for (size_t i = 0; freq != 0 && chlist_channel(i, &c); i++) {
        if (c.mode != OPMODE_NXDN)
            continue;
        if (c.flags & CHLIST_CONTROL) {
            if (!inCcs && site < 255)
                nxdnTrunk_setSite(&trunk, ++site);
            inCcs = true;
            nxdnTrunk_addControl(&trunk, c.rxHz);
            continue;
        }
        inCcs = false;
        if (!marked || (c.flags & CHLIST_TRAFFIC))
            nxdnTrunk_addKnown(&trunk, c.rxHz);
    }
#else
    channel_t ch;
    for (uint16_t i = 0; freq != 0 && cps_readChannel(&ch, i) == 0; i++) {
        if (ch.mode == OPMODE_NXDN)
            nxdnTrunk_addKnown(&trunk, ch.rx_frequency);
    }
#endif
#ifdef CONFIG_NXDN_ROAM
    if (!roamCleared) {
        memset(&roam, 0, sizeof(roam)); /* PSRAM: not zeroed at boot */
        roamCleared = true;
    }
    tetraRoam_init(&roam, freq, getTick());
#ifdef CONFIG_CHLIST
    for (size_t i = 0; freq != 0 && chlist_channel(i, &c); i++)
        if (c.mode == OPMODE_NXDN && (c.flags & CHLIST_CONTROL)
            && c.rxHz != freq)
            tetraRoam_addScan(&roam, c.rxHz);
#endif
    roamActive = false;
    roamStarted = false;
    lastCacAt = 0;
    roamTunedAt = getTick();
    searchRequests = nxdnStatus_searchRequests();
    nxdnStatus_setSearching(false);
#endif
    followRequest = false;
    measureRequest = false;
    namedAction = NXDN_TRUNK_STAY;
    leaveRequest = false;
    trafficVoice = false;
    stopsSeen = nxdnStatus_stops();
#ifdef CONFIG_TETRA_LOG
    loggedSite = 0;
    loggedCc1 = loggedCc2 = loggedCch = 0;
    loggedNoneCh = loggedNoneDst = 0;
#endif
#ifdef CONFIG_TETRA_LOG
    if (freq != 0)
        NLOG("nxdn start on %lu.%05lu", (unsigned long)(freq / 1000000),
             (unsigned long)(freq % 1000000 / 10));
    lastSignalLog = getTick();
#endif
}

#ifdef __ZEPHYR__
/* Above the speech decoder while receiving, as in DMR (OpMode_DMR.cpp) */
static int rxPrio;
static bool rxPrioRaised;
#endif

void OpMode_NXDN::enable()
{
    static bool initialised;

    if (!initialised) {
        nxdnLink_init(&receiver, onEvent, NULL);
#if defined(CONFIG_CHLIST) && defined(PLATFORM_C62)
        keyring_loadText(c62KeysText);
#endif
        initialised = true;
    }
    freq = 0;
    homeFreq = 0;
    reset();
    startRx = true;
    dmrSpeech_setMode(OPMODE_NXDN);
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

void OpMode_NXDN::disable()
{
    startRx = false;
#ifdef __ZEPHYR__
    if (rxPrioRaised) {
        k_thread_priority_set(k_current_get(), rxPrio);
        rxPrioRaised = false;
    }
#endif
    dmrSpeech_stop();
    stopSampling();
    radio_disableRtx();
#if defined(CONFIG_NXDN_TX) && defined(CONFIG_VOX)
    dmrTxVoxOff();
#endif
    platform_ledOff(GREEN);
    nxdnLink_reset(&receiver);
    nxdnStatus_reset(0);
}

void OpMode_NXDN::startSampling()
{
    basebandPath = audioPath_request(SOURCE_RTX, SINK_MCU, PRIO_RX);
    basebandId = audioStream_start(basebandPath, baseband, 2 * HALF_SAMPLES,
                                   NXDN_DEMOD_IN_RATE,
                                   STREAM_INPUT | BUF_CIRC_DOUBLE);
}

void OpMode_NXDN::stopSampling()
{
    if (basebandId >= 0)
        audioStream_terminate(basebandId);
    if (basebandPath >= 0)
        audioPath_release(basebandPath);
    basebandId = -1;
    basebandPath = -1;
}

/**
 * Listen where the follower says: a traffic channel (or a frequency it may
 * be on), or back on the control channel. The call followed is shown from
 * its assignment until the traffic channel names it, and ends on the way
 * back.
 */
void OpMode_NXDN::retune()
{
    uint32_t hz = nxdnTrunk_target(&trunk);
    if (hz == 0 || rtxCfg == NULL)
        return;

    /* The signal where it was, for the log */
    int there = radio_getRssi();
    (void)there;
    /* The receiver forgets the signal: a call on it ends */
    bool ranKnown = receiver.ranKnown;
    uint8_t ran = receiver.ran;
    nxdnLink_reset(&receiver);

    rtxCfg->rxFrequency = hz;
    radio_updateConfiguration();
    freq = hz;
    rxHz = hz;
    settle = RETUNE_SETTLE_SAMPLES;
    trafficVoice = false;
    leaveRequest = false;
    namedAction = NXDN_TRUNK_STAY;

    struct nxdnStatus st;
    nxdn_getStatus(&st);
    if (trunk.away && !st.current.active) {
        struct nxdnEvent ev;
        memset(&ev, 0, sizeof(ev));
        ev.type = NXDN_EV_CALL;
        ev.u.call.what = NXDN_CALL_START;
        struct nxdnCall *c = &ev.u.call.call;
        c->ids = true;
        c->group = trunk.call.group;
        c->src = trunk.call.src;
        c->dst = trunk.call.dst;
        c->emergency = trunk.call.emergency;
        c->ranKnown = ranKnown || trunk.ccSeen;
        c->ran = ranKnown ? ran : trunk.ran;
        nxdnStatus_onEvent(&ev, getTick());
        callSeen(&ev);
    } else if (!trunk.away && st.current.active) {
        struct nxdnEvent ev;
        memset(&ev, 0, sizeof(ev));
        ev.type = NXDN_EV_CALL;
        ev.u.call.what = NXDN_CALL_END;
        ev.u.call.call = st.current.call;
        nxdnStatus_onEvent(&ev, getTick());
        logCall(&ev);
    }

    if (trunk.away && trunk.hunting)
        NLOG("nxdn trying %s (%d dBm) for channel %u", mhz(hz),
             trunk.candDbm[trunk.candAt], trunk.call.channel);
    else if (!trunk.away)
        NLOG("nxdn back to the control channel %s: %s (%d dBm there)", mhz(hz),
             trunk.why ? trunk.why : "", there);
    nxdnStatus_setTrunk(trunk.ccSeen && !trunk.away, hz, trunk.away ? hz : 0,
                        trunk.location);
}

/**
 * Measure the frequencies the call may be on, a few ms each, then try the
 * strongest
 */
void OpMode_NXDN::measure()
{
    int16_t dbm[NXDN_TRUNK_HUNT];
    for (uint8_t i = 0; i < trunk.nCand; i++) {
        rtxCfg->rxFrequency = trunk.cand[i];
        radio_updateConfiguration();
        delayMs(MEASURE_MS);
        dbm[i] = (int16_t)radio_getRssi();
    }
    enum nxdnTrunkAction a = nxdnTrunk_measured(&trunk, dbm, getTick());
#ifdef CONFIG_TETRA_LOG
    char list[96] = "";
    size_t at = 0;
    for (uint8_t i = 0; i < trunk.nCand && i < 4 && at < sizeof(list); i++)
        at += snprintf(list + at, sizeof(list) - at, "%s%s %d", i ? ", " : "",
                       mhz(trunk.cand[i]), trunk.candDbm[i]);
    NLOG("nxdn measured: %s", trunk.nCand ? list : "none strong enough");
#endif
    if (a == NXDN_TRUNK_FOLLOW) {
        retune();
        return;
    }
    /* Back on the control channel: its frames were cut */
    rtxCfg->rxFrequency = freq;
    radio_updateConfiguration();
    nxdnLink_reset(&receiver);
    settle = RETUNE_SETTLE_SAMPLES;
}

/**
 * The strongest search (# in N mode): each frequency asked for measured as
 * the follower's candidates are, the control channels among them only if
 * any are known (OnQ: its control channel, not a busy traffic channel), and
 * the strongest handed to the UI, which tunes to its channel.
 */
void OpMode_NXDN::strongest()
{
    if (trunk.away || trunk.hunting)
        return;
    uint32_t hz[NXDN_STRONGEST_MAX];
    uint8_t n = nxdnStatus_takeStrongestRequest(hz);
    if (n == 0)
        return;
    uint8_t m = 0;
    for (uint8_t i = 0; i < n; i++)
        for (uint8_t k = 0; k < nCc; k++)
            if (ccHz[k] == hz[i]) {
                hz[m++] = hz[i];
                break;
            }
    if (m == 0)
        m = n;

    uint32_t best = 0;
    int16_t bestDbm = -200;
    for (uint8_t i = 0; i < m; i++) {
        rtxCfg->rxFrequency = hz[i];
        radio_updateConfiguration();
        delayMs(MEASURE_MS);
        int16_t dbm = (int16_t)radio_getRssi();
        if (dbm > bestDbm) {
            bestDbm = dbm;
            best = hz[i];
        }
    }
    rtxCfg->rxFrequency = freq;
    radio_updateConfiguration();
    nxdnLink_reset(&receiver);
    settle = RETUNE_SETTLE_SAMPLES;
    NLOG("nxdn strongest of %u%s: %s at %d dBm", m,
         (m < n) ? " control channels" : "", mhz(best), bestDbm);
    nxdnStatus_setStrongest(best, bestDbm);
}

/** The follower, once per block of samples */
void OpMode_NXDN::follow()
{
    long long now = getTick();

    /* An assignment just heard: tune first. The lock now is the control
     * channel's, not the traffic channel's */
    if (measureRequest) {
        measureRequest = false;
        followRequest = false;
        if (trunk.hunting) {
            measure();
            return;
        }
    }
    if (followRequest) {
        followRequest = false;
        if (trunk.away) {
            retune();
            return;
        }
    }

    if (trunk.away) {
        bool ranOk = receiver.ranKnown && receiver.ran == trunk.ran;
        nxdnTrunk_traffic(&trunk, receiver.locked,
                          receiver.locked && receiver.control, ranOk,
                          trafficVoice, now);
        trafficVoice = false;
    }

    /* The call named there is not the one assigned */
    if (namedAction != NXDN_TRUNK_STAY) {
        if (trunk.why)
            NLOG("nxdn not on %s: %s", mhz(freq), trunk.why);
        namedAction = NXDN_TRUNK_STAY;
        retune();
        return;
    }

    /* Red on a followed call, or an encrypted one: back, and not again
     * while it goes on */
    uint32_t stops = nxdnStatus_stops();
    if (trunk.away && !nxdnStatus_follow())
        leaveRequest = true;
    if (stops != stopsSeen || leaveRequest) {
        stopsSeen = stops;
        if (leaveRequest && nxdnStatus_follow())
            NLOG("nxdn TG %u is encrypted: not followed", trunk.call.dst);
        else if (leaveRequest)
            NLOG("nxdn following turned off");
        leaveRequest = false;
        if (nxdnTrunk_leave(&trunk, now) == NXDN_TRUNK_RETURN) {
            retune();
            return;
        }
    }

#ifdef CONFIG_NXDN_ROAM
    if (roamStep(now))
        return;
#endif

    bool trying = trunk.away && trunk.hunting;
    uint32_t was = freq;
    (void) was;
    enum nxdnTrunkAction a = nxdnTrunk_tick(&trunk, now);
    if (a != NXDN_TRUNK_STAY) {
        if (trying && trunk.away)
            NLOG("nxdn not on %s: %s", mhz(was), trunk.why ? trunk.why : "");
        retune();
    } else {
        nxdnStatus_setTrunk(trunk.ccSeen && !trunk.away, freq,
                            trunk.away ? trunk.trafficHz : 0, trunk.location);
    }
}

#ifdef CONFIG_NXDN_ROAM
/**
 * Roaming, on the control channel: a weak or lost one measured against the
 * other control channels of the list, a move to a stronger one; a search
 * for the strongest at the start and on request (long 0). Following a call
 * holds it.
 *
 * @return true if it moved to another control channel.
 */
bool OpMode_NXDN::roamStep(long long now)
{
    if (trunk.ccSeen && roam.nScan > 0)
        roamActive = true;
    bool search = false;
    /* Asked while following a call: once back on the control channel */
    if (nxdnStatus_searchRequests() != searchRequests && !trunk.away
        && !trunk.hunting) {
        searchRequests = nxdnStatus_searchRequests();
        search = roamActive;
        if (search)
            NLOG("nxdn roam: search asked, measuring %u control channels",
                 roam.nScan + 1);
    }
    if (roamActive && !roamStarted) {
        roamStarted = true;
        search = true;
        NLOG("nxdn roam: started, measuring %u control channels",
             roam.nScan + 1);
    }
    if (search && !trunk.away && !trunk.hunting)
        tetraRoam_search(&roam, now);
    nxdnStatus_setSearching(roamActive && tetraRoam_searching(&roam));
    if (trunk.away || trunk.hunting || rtxCfg == NULL || !roamActive) {
        tetraRoam_hold(&roam, now);
        return false;
    }

    enum tetraRoamState before = roam.state;
    (void)before;
    int rssi = radio_getRssi();
    /* Its control channel decoding since the last move: locked to a site */
    bool heard = lastCacAt >= roamTunedAt;
    bool locked = heard && now - lastCacAt < ROAM_LOCK_MS;
    bool decoding = heard && now - lastCacAt < TETRA_ROAM_DEAF_MS;
    struct tetraRoamStep s = tetraRoam_tick(&roam, now, locked, decoding, false,
                                            rssi);

    switch (s.action) {
        case TETRA_ROAM_PROBE: {
            uint32_t back = rtxCfg->rxFrequency;
            rtxCfg->rxFrequency = s.freq;
            radio_updateConfiguration();
            delayMs(MEASURE_MS);
            int level = radio_getRssi();
            rtxCfg->rxFrequency = back;
            radio_updateConfiguration();
            /* Its frames were cut */
            nxdnLink_reset(&receiver);
            settle = RETUNE_SETTLE_SAMPLES;
            tetraRoam_probed(&roam, s.freq, level);
            return false;
        }

        case TETRA_ROAM_TUNE:
            NLOG("nxdn roam: %s %s (%d dBm here)",
                 before == TETRA_ROAM_CHECK ? "stronger control channel" :
                                              "trying",
                 mhz(s.freq), rssi);
            nxdnTrunk_moveCc(&trunk, s.freq);
            trunk.why = "roaming";
            roamTunedAt = now;
            retune();
            return true;

        default:
            break;
    }
#ifdef CONFIG_TETRA_LOG
    if (roam.state == TETRA_ROAM_CHECK && before != TETRA_ROAM_CHECK)
        NLOG("nxdn roam: weak control channel (%d dBm), measuring %u", rssi,
             roam.nCand);
    if (roam.state == TETRA_ROAM_SWEEP && before != TETRA_ROAM_SWEEP)
        NLOG("nxdn roam: control channel lost, measuring %u", roam.nCand);
    if (before == TETRA_ROAM_TRY && roam.state == TETRA_ROAM_LOCKED)
        NLOG("nxdn roam: on %s", mhz(roam.serving));
#endif
    return false;
}
#endif

void OpMode_NXDN::update(rtxStatus_t *const rtx, const bool newCfg)
{
    switch (rtx->opStatus) {
        case OFF:
            radio_disableRtx();
#ifdef CONFIG_NXDN_TX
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
#ifdef CONFIG_NXDN_TX
            if (txWanted(rtx)) {
                stopSampling();
                nxdnLink_reset(&receiver);
                rtx->opStatus = TX;
                startTx = true;
                return;
            }
#endif
            break;

#ifdef CONFIG_NXDN_TX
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
                    NLOG("nxdn tx: no output stream");
                    txEnd();
                    platform_ledOff(RED);
                    rtx->opStatus = OFF;
                    startRx = true;
                    return;
                }
            }
            if (!txNext(rtx)) {
                txEnd();
                platform_ledOff(RED);
                rtx->opStatus = OFF;
                startRx = true;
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
     * following a call, back to its traffic channel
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
            nxdnLink_reset(&receiver);
            NLOG("nxdn samples lost: resync");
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
    nxdnLink_process(&receiver, block.data, (unsigned)block.len);
#if defined(__ZEPHYR__) && defined(CONFIG_TETRA_LOG)
    /* Processing time against the samples' time, for the log */
    busyCycles += k_cycle_get_32() - start;
    busySamples += (uint32_t)block.len;
#endif
    nxdnStatus_setLink(&receiver);
    follow();
    keepTable(getTick());
    strongest();

#ifdef CONFIG_TETRA_LOG
    if (getTick() - lastSignalLog >= LOG_SIGNAL_MS) {
        lastSignalLog = getTick();
        unsigned load = 0;
#ifdef __ZEPHYR__
        if (busySamples != 0) {
            uint64_t sampleCycles = (uint64_t)busySamples
                                  * sys_clock_hw_cycles_per_sec()
                                  / NXDN_DEMOD_IN_RATE;
            load = (unsigned)((uint64_t)busyCycles * 100 / sampleCycles);
        }
        busyCycles = 0;
        busySamples = 0;
#endif
        NLOG("nxdn signal %d dBm, %s, symbol error %u%%, frames %lu ok %lu "
             "bad%s, cpu %u%%",
             radio_getRssi(), receiver.locked ? "locked" : "no lock",
             /* Past 100 %: noise, not a figure that means more */
             (unsigned)((receiver.error < 1.0f ? receiver.error : 1.0f)
                        * 100.0f),
             (unsigned long)receiver.goodFrames,
             (unsigned long)receiver.badFramesTotal,
             receiver.demod.inverted ? ", inverted" : "", load);
        if (trunk.ccSeen)
            NLOG("nxdn trunked: %s %s, site %06lx, %u channels learnt",
                 trunk.away ? "following on" : "control channel", mhz(freq),
                 (unsigned long)trunk.location, trunk.nMap);
#ifdef CONFIG_DMR_VOICE
        uint32_t frames, errors, played, busy, decodeUs;
        dmrSpeech_stats(&frames, &errors, &played, &busy, &decodeUs);
        if (frames != 0)
            NLOG("nxdn speech: %lu frames, %lu bit errors, %lu played, "
                 "%lu busy, decode slowest %lu us (not a call's first frame)",
                 (unsigned long)frames, (unsigned long)errors,
                 (unsigned long)played, (unsigned long)busy,
                 (unsigned long)decodeUs);
        uint32_t dropped, late, delayMs, decodeAvgUs;
        dmrSpeech_queueStats(&dropped, &late, &delayMs, &decodeAvgUs);
        if (frames != 0)
            NLOG("nxdn speech queue: %lu dropped, %lu late, waited up to "
                 "%lu ms, decode %lu us on average",
                 (unsigned long)dropped, (unsigned long)late,
                 (unsigned long)delayMs, (unsigned long)decodeAvgUs);
#ifdef PLATFORM_C62
        {
            uint32_t under, minQ, gap;
            csk6codec_speakerStats(&under, &minQ, &gap);
            if (frames != 0)
                NLOG("nxdn speaker: %lu underruns in all, DSP queue down to "
                     "%lu ms, writes up to %lu ms apart",
                     (unsigned long)under, (unsigned long)minQ,
                     (unsigned long)gap);
        }
#endif
#endif
    }
#endif

    struct nxdnStatus s;
    nxdn_getStatus(&s);
    if (nxdn_shownCall(&s, getTick()) != NULL)
        platform_ledOn(GREEN);
    else
        platform_ledOff(GREEN);
}
