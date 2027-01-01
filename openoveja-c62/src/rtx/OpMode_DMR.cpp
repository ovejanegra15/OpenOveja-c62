/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenOveja-c62 Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "rtx/rtx.h"
#include <stdio.h>
#ifdef __ZEPHYR__
#include <zephyr/kernel.h>
#endif
#include <string.h>
#include "interfaces/audio.h"
#include "interfaces/delays.h"
#include "interfaces/platform.h"
#include "interfaces/radio.h"
#include "protocols/DMR/DmrLink.h"
#ifdef PLATFORM_C62
#include "drivers/audio/csk6_codec.h"
#endif
#ifdef C62_BASEBAND_DUMP_TRIGGER
#include "drivers/audio/baseband_dump_c62.h"
#endif
#ifdef CONFIG_DMR_TX
#include "protocols/DMR/DmrMod.h"
#ifdef CONFIG_DMR_TX_PULSED
#include "interfaces/tx_pulse.h"
#include "protocols/DMR/DmrPulse.h"
#endif
#include "protocols/DMR/DmrTx.h"
#include "protocols/DMR/DmrTxVoice.h"
#ifdef CONFIG_DMR_TX_VOICE
#include <mbelib-neo/mbelib.h>
#include "protocols/DMR/DmrVoice.h"
#endif
#include "protocols/M17/DSP.hpp"
#include "core/audio_path.h"
#include "core/audio_stream.h"
#include "core/state.h"
#ifdef CONFIG_ROGER_BEEP
#include "core/roger_beep.h"
#endif
#ifdef CONFIG_VOX
#include "core/vox.h"
#endif
#endif
#include "protocols/DMR/DmrCrypt.h"
#include "protocols/DMR/DmrSpeech.h"
#include "protocols/DMR/DmrStatus.h"
#ifdef CONFIG_DMR_SMS
#include <errno.h>
#include "protocols/DMR/DmrSms.h"
#endif
#include "core/state.h"
#include "core/replay.h"
#ifdef CONFIG_CHLIST
#include "core/chlist.h"
#include "core/keyring.h"
#ifdef PLATFORM_C62
#include "c62_keys.h"
#endif
#endif
#include "rtx/OpMode_DMR.hpp"
#ifdef CONFIG_FAST_COPY
#include "core/fast_copy.h"
#endif
#ifdef CONFIG_TETRA_LOG
#include "protocols/TETRA/TetraLog.h"
#endif

/* 30 ms per half buffer: one timeslot */
#define HALF_SAMPLES 1440

/* Samples dropped after starting: the receiver and audio path settle */
#define SETTLE_SAMPLES (DMR_DEMOD_IN_RATE / 10)

/* Signal summary in the log this often, ms */
#define LOG_SIGNAL_MS 10000

/*
 * The receive log is the TETRA one (same UART and history): DMR lines start
 * with "dmr".
 */
#ifdef CONFIG_TETRA_LOG
#define DLOG(...) tetraLog_printf(getTick(), __VA_ARGS__)
#else
#define DLOG(...) \
    do {          \
    } while (0)
#endif

/*
 * Large state: static, there is only one DMR mode. The sample buffer is
 * also NXDN's (OpMode_NXDN.cpp): one mode runs at a time, and RAM is short
 */
int16_t dmrBaseband[2 * HALF_SAMPLES];
#define baseband dmrBaseband
#ifdef CONFIG_DMR_SECTION
static struct dmrLink receiver __attribute__((section(CONFIG_DMR_SECTION)));
#else
static struct dmrLink receiver;
#endif
#ifdef CONFIG_DMR_SMS
/*
 * Short messages: the receiver of the bursts of data, and the descriptor the
 * inbox gave to receive one (addPacketRx()). Only plain loads and stores and
 * a barrier are used in the handover between threads, as in OpMode_M17.
 */
#ifdef CONFIG_DMR_SECTION
static struct dmrSms smsRx __attribute__((section(CONFIG_DMR_SECTION)));
static struct dmrSmsMsg smsMsg __attribute__((section(CONFIG_DMR_SECTION)));
#else
static struct dmrSms smsRx;
static struct dmrSmsMsg smsMsg;
#endif
static struct pktDesc *volatile smsRxDesc;
static volatile bool smsActive;

static inline void smsBarrier()
{
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
}

/** A data burst: to the receiver of messages, and the message to the inbox */
static void smsBurst(const struct dmrEvent *ev)
{
    if (ev->u.data.dataType == DMR_DT_IDLE)
        return;

    enum dmrSmsResult r = dmrSms_burst(&smsRx, ev->u.data.dataType,
                                       ev->u.data.info, ev->u.data.infoOk,
                                       &smsMsg);
    if (r != DMR_SMS_MESSAGE || smsMsg.repeat)
        return;

    struct pktDesc *d = smsRxDesc;
    if (d == NULL || d->buffer == NULL
        || d->size < DMR_SMS_PKT_HEADER + 2)
        return;                      /* the sender repeats it: try again then */

    unsigned cap = (unsigned)d->size - DMR_SMS_PKT_HEADER - 1; /* a NUL */
    unsigned len = smsMsg.textLen;
    if (len > cap) {
        len = cap;
        while (len > 0 && ((uint8_t)smsMsg.text[len] & 0xC0) == 0x80)
            len--;                   /* do not cut a letter in two */
    }

    struct dmrSmsPkt *pk = (struct dmrSmsPkt *)d->buffer;
    pk->src = smsMsg.src;
    pk->dst = smsMsg.dst;
    pk->group = smsMsg.group ? 1 : 0;
    pk->flags = smsMsg.flags;
    pk->msgId = smsMsg.msgId;
    pk->textLen = (uint16_t)len;
    memcpy(pk->text, smsMsg.text, len);
    pk->text[len] = '\0';

    if (smsRxDesc == d) {
        smsRxDesc = NULL;
        smsBarrier();
        d->res = (int)(DMR_SMS_PKT_HEADER + len);
        d->status = PKT_STATUS_DONE;
        dmrSms_delivered(&smsRx, &smsMsg);
    }
}
#endif

#ifdef CONFIG_DMR_TX
/*
 * Transmission (C62_DMR_TX): on PTT or VOX, a group call as a mobile in
 * simplex, to the talkgroup, from the ID and on the colour code of Settings
 * > DMR: the voice LC header three times, voice superframes while keyed and
 * until the speech said by then and the roger beep are sent, then the
 * terminator twice. The voice bursts carry the microphone's speech
 * (DmrTxVoice.h), or silence without C62_DMR_VOICE or while the encoder is
 * behind; the headers give it 180 ms to get ahead. A talk permit tone plays
 * in the speaker before a call keyed with PTT.
 * The carrier stays on for the whole call (the modulator fills the half of
 * each 60 ms period after the burst), or with C62_DMR_TX_PULSED is keyed on
 * only for the burst, as a DMR radio's own timeslot (DmrPulse.h,
 * tx_pulse.h), on any frequency the radio tunes:
 * staying within your licence is up to you.
 */
#ifdef CONFIG_DMR_TX_PULSED
#ifndef C62_DMR_TX_PULSE_OFFSET_US
#define C62_DMR_TX_PULSE_OFFSET_US 0
#endif
#ifndef C62_DMR_TX_PULSE_GUARD_US
#define C62_DMR_TX_PULSE_GUARD_US 1000
#endif
static struct dmrPulseTimes txPulseTimes;
#endif
#define TX_HEADERS 3
#define TX_TERMINATORS 2
/* Longest wait, once let go, for the rest of the speech and the roger beep */
#define TX_FINISH_MAX_MS 3000
/* Outer deviation 1944 Hz, as M17's 2400 Hz is reached (Modulator.cpp:
 * symbols times 23000 through its filter), scaled */
#define M17_RRC_GAIN 23000.0f
#define DMR_OVER_M17 (1944.0f / 2400.0f)

/* Shared with NXDN's transmitter (OpMode_NXDN.cpp): one mode at a time */
#ifdef CONFIG_DMR_SECTION
int16_t dmrTxBuffer[2 * DMR_MOD_PERIOD_SAMPLES]
    __attribute__((section(CONFIG_DMR_SECTION), aligned(4)));
#else
int16_t dmrTxBuffer[2 * DMR_MOD_PERIOD_SAMPLES];
#endif
#define txBuffer dmrTxBuffer
static struct dmrMod txMod;
static struct dmrTxCall txCall;
static unsigned txSeq;   /* Bursts sent in this call */
static unsigned txLeft;  /* Terminators still to send, once ending */
static bool txEnding;
static uint8_t txSlots;  /* dmrTx_slot(): 0 simplex, 1 or 2 */
static uint8_t txCc;     /* Colour code of this call */
static bool txFinishing; /* Let go: the rest of the speech going out */
static long long txFinishStart;
static bool txByPtt;     /* Keyed with PTT, not VOX */
static bool txEncrypted; /* Encrypted (Enhanced Privacy) */
static uint8_t txKey[DMR_CRYPT_KEY_BYTES];
static uint8_t txKeyId;
static uint8_t txBp; /* Basic Privacy key index, 0 for none */
static uint8_t txHbp[DMR_CRYPT_HBP_MAX_BYTES]; /* Hytera Basic Privacy key */
static uint8_t txHbpLen; /* its bytes (5, 16 or 32), 0 for none */
static bool txAes;   /* AES-256 (channel list KEY(DMR, AES256, ...)) */
static uint8_t txAesKey[DMR_CRYPT_AES_KEY_BYTES];
static uint32_t txMi;      /* This superframe's MI */
#ifdef CONFIG_VOX
static bool voxKeyed;      /* VOX has the transmitter keyed */
static bool voxMonitoring; /* The microphone is kept captured */
static bool voxWaitQuiet;  /* After VOX_MAX_MS: not again until quiet */
static long long voxLoud;  /* Last time the microphone was loud enough */
static long long voxStart; /* When VOX keyed up */
static long long voxBusy;  /* Last time a DMR signal was heard */
#endif
static long long txStart;
static long long txLast;   /* When the last burst was handed over */
static long long txGapMax; /* Longest between two, ms: 60 if on time */
#ifdef __ZEPHYR__
static int txPrio; /* The rtx thread's own priority, raised during a call */
static bool txPrioRaised;
#endif
static pathId txPath = -1;
static streamId txStream = -1;
static stream_sample_t *txIdle;
static void txEnd(void);
#ifdef CONFIG_DMR_TX_VOICE
static struct dmrTxSpeech txSpeech; /* Frames in hand (DmrTx.h) */
static uint8_t txSilent[DMR_TX_AMBE_BITS]; /* The silence frame, as bits */
#endif
#endif

#ifdef __ZEPHYR__
/*
 * Receiving, the rtx thread is above the speech decoder too: they had the
 * same priority, no time slicing, and the decoder (about half the CPU, a
 * burst's three frames at a time) kept the receiver from its samples for
 * longer than its buffer holds. Samples were lost, the bursts' timing
 * jumped, two syncs in a row were missed and the lock went, on a strong
 * signal, with garbled frames (beeps) around it.
 */
static int rxPrio;
static bool rxPrioRaised;
#endif

#ifdef CONFIG_TETRA_LOG
static long long lastSignalLog;
static uint32_t busyCycles;  /* Spent in the receiver since the last log */
static uint32_t busySamples; /* Samples it processed meanwhile */
#endif

static const char *syncName(enum dmrSync s)
{
    switch (s) {
        case DMR_SYNC_BS:
            return "base station";
        case DMR_SYNC_MS:
            return "mobile";
        case DMR_SYNC_TDMA1:
            return "direct TS1";
        case DMR_SYNC_TDMA2:
            return "direct TS2";
        default:
            return "none";
    }
}

/** Log line for a call event */
static void logCall(const struct dmrEvent *ev)
{
#ifdef CONFIG_TETRA_LOG
    const struct dmrCall *c = &ev->u.call.call;
    char slot[8], ids[48] = "";

    if (c->slot != 0)
        snprintf(slot, sizeof(slot), "TS%u", c->slot);
    else
        snprintf(slot, sizeof(slot), "simplex");
    if (c->ids)
        snprintf(ids, sizeof(ids), " %s %lu from %lu", c->group ? "TG" : "to",
                 (unsigned long)c->dst, (unsigned long)c->src);

    switch (ev->u.call.what) {
        case DMR_CALL_START:
            DLOG("dmr %s CC%u call%s%s%s", slot, c->colourCode,
                 c->ids ? ids : " (not named yet)",
                 c->encrypted ? ", encrypted" : "",
                 (c->options & DMR_OPT_EMERGENCY) ? ", emergency" : "");
            break;
        case DMR_CALL_UPDATE:
            DLOG("dmr %s CC%u call%s%s%s", slot, c->colourCode, ids,
                 c->lateEntry ? " (joined late)" : "",
                 c->encrypted ? ", encrypted" : "");
            break;
        case DMR_CALL_END:
            DLOG("dmr %s call end%s; LC FID %02x options %02x, EMB PI %u "
                 "of %u, embedded LC %s FID %02x options %02x",
                 slot, ids, c->fid, c->options, c->embsPi, c->embs,
                 c->embLc ? "heard," : "not heard,", c->embFid, c->embOpts);
            break;
    }
#else
    (void)ev;
#endif
}

/**
 * The Enhanced Privacy key of the channel in use, if it is one of the channel
 * list with a key (a VFO has none).
 *
 * @param key: destination, 5 bytes.
 * @param keyId: destination.
 * @return true if the channel has a key.
 */
static bool channelKey(uint8_t key[DMR_CRYPT_KEY_BYTES], uint8_t *keyId)
{
#ifdef CONFIG_CHLIST
    int ch = state_listChannel(OPMODE_DMR);
    return ch >= 0 && chlist_dmrKey((size_t)ch, key, keyId);
#else
    (void)key;
    (void)keyId;
    return false;
#endif
}

/*
 * The channel's Basic Privacy key index, or 0 if it has none.
 *
 * Unlike Enhanced Privacy (RC4/AES), Basic Privacy is not signalled
 * reliably over the air: some base stations set no privacy flag in the LC
 * options or the EMB at all, so there is nothing to "detect". A real radio
 * descrambles every voice burst on the channel with the key programmed on
 * it. This returns that key so the voice handler can do the same.
 */
static uint8_t channelBpKey(void)
{
#ifdef CONFIG_CHLIST
    int ch = state_listChannel(OPMODE_DMR);
    /* The VFO too: a key without a channel is for everything */
    const struct keyringEntry *e = keyring_find(KEYRING_PROTO_DMR, 0, ch);
    if (e != NULL && e->alg == KEYRING_ALG_MOTO_BP)
        return e->key[0];
#endif
    return 0;
}

/**
 * The channel's Hytera Basic Privacy key (KEY(DMR, HBP, ...)).
 *
 * @param key: destination, DMR_CRYPT_HBP_MAX_BYTES.
 * @return its length in bytes (5, 16 or 32), 0 if the channel has none.
 */
static uint8_t channelHbpKey(uint8_t key[DMR_CRYPT_HBP_MAX_BYTES])
{
#ifdef CONFIG_CHLIST
    int ch = state_listChannel(OPMODE_DMR);
    /* The VFO too: a key without a channel is for everything */
    const struct keyringEntry *e = keyring_find(KEYRING_PROTO_DMR, 0, ch);
    if (e != NULL && e->alg == KEYRING_ALG_HYTERA_BP
        && dmrCrypt_hbpKeyLen(e->keyLen)) {
        memcpy(key, e->key, e->keyLen);
        return e->keyLen;
    }
#else
    (void)key;
#endif
    return 0;
}

/* The frequency received, for channelKey() from the receiver's events */
static uint32_t rxHz;

#ifdef CONFIG_FAST_COPY
/* Each burst to fast copy's colour code reading too (core/fast_copy_cc.h),
 * then to the link layer */
static void fastCopyBurst(void *link, const struct dmrBurst *b)
{
    fastCopy_dmrBurst(rxHz, b);
    dmrLink_burst(link, b);
}
#endif

/* An encrypted call's privacy logged, for each timeslot (index 0 to 2) */
static bool privacyLogged[3];
/* An emergency call's alarm sounded, for each timeslot */
static bool emergencyAlerted[3];

/**
 * A call started or was named: what it is, for the call history, and the
 * alarm once for an emergency call.
 */
static void callSeen(const struct dmrEvent *ev)
{
    const struct dmrCall *c = &ev->u.call.call;
    if (c->slot > 2)
        return;

#ifdef CONFIG_REPLAY
    struct replayTag tag;
    memset(&tag, 0, sizeof(tag));
    tag.mode = OPMODE_DMR;
    tag.hz = rxHz;
    strncpy(tag.channel, state.channel.name, sizeof(tag.channel) - 1);
    tag.ids = c->ids;
    tag.group = c->group;
    tag.src = c->src;
    tag.dst = c->dst;
    replay_setTag(&tag);
#endif

    if (c->ids && (c->options & DMR_OPT_EMERGENCY)
        && !emergencyAlerted[c->slot]) {
        emergencyAlerted[c->slot] = true;
        DLOG("dmr TS%u emergency call from %lu", c->slot,
             (unsigned long)c->src);
        dmrSpeech_alert();
    }
}

/**
 * Log an encrypted call's privacy once: what its PI header says, and
 * whether the channel's key decrypts it.
 */
static void logPrivacy(const struct dmrEvent *ev, bool keyed)
{
    uint8_t slot = ev->u.voice.slot;
    if (slot > 2 || privacyLogged[slot])
        return;
    privacyLogged[slot] = true;
    if (!ev->u.voice.miKnown) {
        DLOG("dmr TS%u privacy: no PI header heard (joined late, or Basic "
             "Privacy), FID %02x",
             slot, ev->u.voice.fid);
        return;
    }
    DLOG("dmr TS%u privacy: alg %02x, key ID %u, MI %08lx: %s", slot,
         ev->u.voice.alg, ev->u.voice.keyId, (unsigned long)ev->u.voice.mi,
         ((ev->u.voice.alg & 0x07) != 0x01) ? "not RC4, not decrypted" :
         keyed ? "decrypted with the channel's key" :
                 "no key on this channel");
}

static void onEvent(void *user, const struct dmrEvent *ev)
{
    (void)user;
    bool wanted = dmrStatus_onEvent(ev, getTick());

    switch (ev->type) {
        case DMR_EV_LOCK:
            if (ev->u.lock.locked) {
                DLOG("dmr lock: %s", syncName(ev->u.lock.sync));
            } else {
                /* With the signal level: a strong one means the signal was
                 * still there, and the receiver lost it */
                rssi_t rssi = radio_getRssi();
                DLOG("dmr lock lost (%d dBm)", (int)rssi);
#ifdef C62_BASEBAND_DUMP_TRIGGER
                /* A recording of a lock lost on a strong signal, a few
                 * seconds before and after it (baseband_dump_c62.h); not
                 * the end of a transmission */
                if (rssi > -80)
                    baseband_dump_trigger();
#endif
            }
            break;
        case DMR_EV_CALL:
            if (ev->u.call.what != DMR_CALL_UPDATE
                && ev->u.call.call.slot <= 2) {
                privacyLogged[ev->u.call.call.slot] = false;
                emergencyAlerted[ev->u.call.call.slot] = false;
            }
            if (wanted)
                logCall(ev);
            if (wanted && ev->u.call.what != DMR_CALL_END)
                callSeen(ev);
            break;
        case DMR_EV_VOICE: {
            if (!wanted)
                break;
            /* A call with a PI header and a known MI is Enhanced Privacy
             * (RC4/AES); Basic Privacy never carries one. */
            bool enhanced = ev->u.voice.miKnown;
            /* Hytera Basic Privacy: only a call of Hytera's feature set
             * (FID 0x68) flagged private, with no PI header, as DSD-FME
             * decides it; any other call on the channel plays as it is */
            uint8_t hbp[DMR_CRYPT_HBP_MAX_BYTES];
            uint8_t hbpLen = channelHbpKey(hbp);
            if (hbpLen != 0 && !enhanced && ev->u.voice.encrypted
                && ev->u.voice.fid == DMR_CRYPT_HBP_FID) {
                logPrivacy(ev, true);
                dmrSpeech_burstHbp(ev->u.voice.slot, ev->u.voice.bits,
                                   ev->u.voice.soft, hbp, hbpLen,
                                   ev->u.voice.pos);
                break;
            }
            uint8_t bpIndex = channelBpKey();
            if (bpIndex != 0 && !enhanced) {
                /* The channel has a Basic Privacy key: descramble every
                 * voice burst with it, whether or not the over-the-air
                 * privacy flag was seen (this base station sends none). */
                logPrivacy(ev, true);
                dmrSpeech_burstBp(ev->u.voice.slot, ev->u.voice.bits,
                                  ev->u.voice.soft, bpIndex);
                break;
            }
            if (!ev->u.voice.encrypted) {
                dmrSpeech_burst(ev->u.voice.slot, ev->u.voice.bits,
                                ev->u.voice.soft);
                break;
            }
            /* Privacy scrambles the speech: played only decrypted, with
             * the channel's key, for Enhanced Privacy (RC4) from its PI
             * header. A call flagged private with no PI header and no
             * channel BP key stays silent (unknown scrambler). */
            uint8_t key[DMR_CRYPT_KEY_BYTES], keyId;
            bool keyed = channelKey(key, &keyId);
            logPrivacy(ev, keyed);
            if (ev->u.voice.miKnown && (ev->u.voice.alg & 0x07) == 0x01
                && keyed) {
                dmrSpeech_burstCrypt(ev->u.voice.slot, ev->u.voice.bits,
                                     ev->u.voice.soft, key, ev->u.voice.mi,
                                     ev->u.voice.pos);
            }
            break;
        }
        case DMR_EV_ALIAS:
            DLOG("dmr TS%u talker alias \"%s\"", ev->u.alias.slot,
                 ev->u.alias.text);
            break;

        case DMR_EV_DATA:
#ifdef CONFIG_DMR_SMS
            smsBurst(ev);
#endif
#ifdef CONFIG_DMR_DATA_LOG
            if (ev->u.data.dataType != DMR_DT_IDLE) {
                char line[160];
                unsigned n = (unsigned)snprintf(line, sizeof(line),
                    "[dmrdata] t=%lu TS%u CC%u dt=%u ok=%u info=",
                    (unsigned long)getTick(), (unsigned)ev->u.data.slot,
                    (unsigned)ev->u.data.colourCode,
                    (unsigned)ev->u.data.dataType,
                    (unsigned)ev->u.data.infoOk);
                for (unsigned i = 0; i < 12 && n + 3 < sizeof(line); i++)
                    n += (unsigned)snprintf(line + n, sizeof(line) - n, "%02x",
                                            ev->u.data.info[i]);
                n += (unsigned)snprintf(line + n, sizeof(line) - n, " raw=");
                for (unsigned i = 0; i < 25 && n + 3 < sizeof(line); i++)
                    n += (unsigned)snprintf(line + n, sizeof(line) - n, "%02x",
                                            ev->u.data.raw[i]);
#ifdef __ZEPHYR__
                printk("%s\n", line);
#else
                printf("%s\n", line);
#endif
            }
#endif
            if (ev->u.data.dataType == DMR_DT_CSBK && ev->u.data.crcOk)
                DLOG("dmr TS%u CC%u CSBK opcode %u", ev->u.data.slot,
                     ev->u.data.colourCode, ev->u.data.csbko);
            break;
    }
}

OpMode_DMR::OpMode_DMR()
    : startRx(false)
    , startTx(false)
    , dataErrors(0)
    , settle(SETTLE_SAMPLES)
    , freq(0)
    , basebandPath(-1)
    , basebandId(-1)
{
}

OpMode_DMR::~OpMode_DMR()
{
    disable();
}

void OpMode_DMR::reset()
{
    settle = SETTLE_SAMPLES;
    dmrLink_reset(&receiver);
    dmrStatus_reset(freq);
#ifdef CONFIG_TETRA_LOG
    if (freq != 0)
        DLOG("dmr start on %lu.%05lu", (unsigned long)(freq / 1000000),
             (unsigned long)(freq % 1000000 / 10));
    lastSignalLog = getTick();
#endif
}

void OpMode_DMR::enable()
{
    static bool initialised;

    if (!initialised) {
        dmrLink_init(&receiver, onEvent, NULL);
#ifdef CONFIG_FAST_COPY
        receiver.demod.onBurst = fastCopyBurst;
#endif
#if defined(CONFIG_CHLIST) && defined(PLATFORM_C62)
        keyring_loadText(c62KeysText);
#endif
        initialised = true;
    }
    freq = 0;
    reset();
#ifdef CONFIG_DMR_SMS
    dmrSms_init(&smsRx);
    smsRxDesc = NULL;
    smsBarrier();
    smsActive = true;
#endif
    startRx = true;
    dmrSpeech_setMode(OPMODE_DMR);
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

#ifdef CONFIG_DMR_SMS
int OpMode_DMR::addPacketRx(struct pktDesc *desc)
{
    if (desc == NULL || desc->buffer == NULL
        || desc->size <= DMR_SMS_PKT_HEADER + 1)
        return -EINVAL;

    if (!smsActive)
        return -ENODEV;

    struct pktDesc *prev = smsRxDesc;

    desc->status = PKT_STATUS_SUBMITTED;
    smsBarrier();
    smsRxDesc = desc;
    smsBarrier();

    // Only one descriptor is kept: hand back one that was still pending
    if (prev != NULL && prev != desc)
        prev->status = PKT_STATUS_ERROR;

    // The mode may have been disabled meanwhile: take it back
    if (!smsActive && smsRxDesc == desc) {
        smsRxDesc = NULL;
        smsBarrier();
        desc->status = PKT_STATUS_IDLE;
        return -ENODEV;
    }

    return 0;
}
#endif

void OpMode_DMR::disable()
{
    startRx = false;
    startTx = false;
#ifdef CONFIG_DMR_SMS
    // Hand back the descriptor of the inbox, as the mode is left
    smsActive = false;
    smsBarrier();
    struct pktDesc *pendingRx = smsRxDesc;
    smsRxDesc = NULL;
    smsBarrier();
    if (pendingRx != NULL)
        pendingRx->status = PKT_STATUS_ERROR;
#endif
#ifdef __ZEPHYR__
    if (rxPrioRaised) {
        k_thread_priority_set(k_current_get(), rxPrio);
        rxPrioRaised = false;
    }
#endif
#ifdef CONFIG_DMR_TX
    if (txStream >= 0 || txPath >= 0) {
        txEnd();
        platform_ledOff(RED);
    }
#ifdef CONFIG_VOX
    if (voxMonitoring)
        audio_setMicMonitor(false);
    voxMonitoring = false;
    voxKeyed = false;
#endif
#endif
    dmrSpeech_stop();
    stopSampling();
    radio_disableRtx();
    platform_ledOff(GREEN);
    dmrLink_reset(&receiver);
    dmrStatus_reset(0);
}

void OpMode_DMR::startSampling()
{
    basebandPath = audioPath_request(SOURCE_RTX, SINK_MCU, PRIO_RX);
    basebandId = audioStream_start(basebandPath, baseband, 2 * HALF_SAMPLES,
                                   DMR_DEMOD_IN_RATE,
                                   STREAM_INPUT | BUF_CIRC_DOUBLE);
}

void OpMode_DMR::stopSampling()
{
    if (basebandId >= 0)
        audioStream_terminate(basebandId);
    if (basebandPath >= 0)
        audioPath_release(basebandPath);
    basebandId = -1;
    basebandPath = -1;
}

#ifdef CONFIG_DMR_TX
#ifdef CONFIG_VOX
/**
 * VOX, as in FM (OpMode_FM.cpp): keys up when the microphone is loud
 * enough, not while a DMR signal is heard or just after, and unkeys after
 * the hang time without speech or after VOX_MAX_MS.
 *
 * @param rtx: the rtx status.
 * @param busy: a DMR signal is heard.
 * @return true while VOX wants the transmitter keyed.
 */
static bool voxUpdate(const rtxStatus_t *rtx, bool busy)
{
    uint8_t level = state.settings.voxLevel;
    long long now = getTick();
    bool on = (level != 0) && (rtx->txDisable == 0);

    if (on != voxMonitoring) {
        audio_setMicMonitor(on);
        voxMonitoring = on;
    }
    if (!on) {
        voxKeyed = false;
        voxWaitQuiet = false;
        return false;
    }

    if (busy)
        voxBusy = now;

    bool loud = platform_getMicLevel() >= vox_threshold(level);
    if (voxKeyed) {
        if (loud)
            voxLoud = now;
        if ((now - voxLoud) > (long long)vox_hangMs(state.settings.voxDelay))
            voxKeyed = false;
        else if ((now - voxStart) > VOX_MAX_MS) {
            voxKeyed = false;
            voxWaitQuiet = true;
        }
        return voxKeyed;
    }

    if (voxWaitQuiet) {
        if (!loud)
            voxWaitQuiet = false;
        return false;
    }

    if (loud && (rtx->opStatus != TX) && !busy
        && ((now - voxBusy) > VOX_RX_GUARD_MS)) {
        voxKeyed = true;
        voxLoud = now;
        voxStart = now;
    }
    return voxKeyed;
}
#endif

/**
 * @param rtx: the rtx status.
 * @return true while PTT or VOX keys the transmitter.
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
    vox = voxUpdate(rtx, receiver.locked);
#endif
    if ((rtx->opStatus != TX) && (ptt || vox))
        txByPtt = ptt;
    return ptt || vox;
}

#ifdef CONFIG_VOX
bool dmrTxVox(const rtxStatus_t *rtx, bool busy)
{
    return voxUpdate(rtx, busy);
}

void dmrTxVoxBlocked(void)
{
    if (voxKeyed) {
        voxKeyed = false;
        voxWaitQuiet = true;
    }
}

void dmrTxVoxOff(void)
{
    if (voxMonitoring)
        audio_setMicMonitor(false);
    voxMonitoring = false;
    voxKeyed = false;
}
#endif

/** @return true if PTT or VOX asks for a transmission allowed here */
static bool txWanted(const rtxStatus_t *rtx)
{
    return txKeyed(rtx) && !rtx->txDisable;
}

#ifdef CONFIG_ROGER_BEEP
/**
 * Play a talk permit tone in the radio's own speaker, blocking until it
 * ends, before the transmitter keys up (the player shared by every mode).
 *
 * @param style: talk permit style, 0 for none.
 */
static void playTalkPermit(uint8_t style)
{
    talkPermit_playLocal(style);
}

void dmrTxTalkPermit(uint8_t style)
{
    playTalkPermit(style);
}
#endif

#ifdef CONFIG_DMR_TX_VOICE
/** DMR's silence frame as the 49 bits the encoder works on */
static void txSilentInit(void)
{
    static uint8_t speech[216], burst[264];
    static dmrAmbeFrame frames[DMR_VOICE_FRAMES];

    dmrTx_silence(speech);
    memcpy(&burst[0], &speech[0], 108);
    memset(&burst[108], 0, 48);
    memcpy(&burst[156], &speech[108], 108);
    dmrVoice_frames(burst, frames);
    char d[DMR_TX_AMBE_BITS];
    mbe_decodeAmbe3600x2450Frame(frames[0], d, NULL);
    for (unsigned i = 0; i < DMR_TX_AMBE_BITS; i++)
        txSilent[i] = (uint8_t)(d[i] & 1);
}

/**
 * Move the encoder's frames to ours: a burst and the margin, no more (what
 * is left stays queued and the delay stays short; asking for more than
 * the encoder has made would also count as a late take)
 */
static void txSpeechFill(void)
{
    uint8_t f[DMR_TX_AMBE_BITS];
    uint32_t frames, before, after, encodeUs;

    while (txSpeech.count < DMR_TX_BURST_FRAMES + DMR_TX_SPEECH_MARGIN) {
        dmrTxVoice_stats(&frames, &before, &encodeUs);
        if (!dmrTxVoice_ambe49(f, 1))
            break;
        /* The encoder was late and a stand-in came: not speech, and not
         * kept: the next burst is padded here, with the margin kept */
        dmrTxVoice_stats(&frames, &after, &encodeUs);
        if (after != before)
            break;
        dmrTxSpeech_push(&txSpeech, f);
    }
}

/** The speech all sent: the encoder's and ours */
static bool txSpeechDrained(void)
{
    return dmrTxVoice_drained() && txSpeech.count == 0;
}

/**
 * The speech of burst n of a superframe, encrypted if the call is.
 * Frames in hand go out three at a time with a margin kept (DmrTx.h).
 */
static void txSpeechBurst(uint8_t *speech, unsigned pos)
{
    static uint8_t frames[DMR_TX_BURST_FRAMES][DMR_TX_AMBE_BITS];
    static dmrAmbeFrame coded[DMR_VOICE_FRAMES];
    char bits[DMR_TX_BURST_FRAMES][DMR_TX_AMBE_BITS];
    uint8_t aesStream[DMR_CRYPT_AES_STREAM];

    txSpeechFill();
    unsigned used = dmrTxSpeech_burst(&txSpeech, dmrTxVoice_drained(),
                                      txSilent, frames);
    /* A clear burst without speech is DMR's silence burst, as it was */
    if (used == 0 && !txEncrypted && !txAes && txBp == 0 && txHbpLen == 0) {
        dmrTx_silence(speech);
        return;
    }
    for (unsigned i = 0; i < DMR_TX_BURST_FRAMES; i++)
        for (unsigned k = 0; k < DMR_TX_AMBE_BITS; k++)
            bits[i][k] = (char)frames[i][k];
    if (txAes)
        dmrCrypt_aesKeystream(txAesKey, txMi, aesStream);
    for (unsigned i = 0; i < DMR_TX_BURST_FRAMES; i++) {
        if (txAes)
            dmrCrypt_aesFrame(aesStream, pos * DMR_TX_BURST_FRAMES + i,
                              bits[i]);
        else if (txEncrypted)
            dmrCrypt_frame(txKey, txMi, pos * DMR_TX_BURST_FRAMES + i,
                           bits[i]);
        else if (txBp != 0)
            dmrCrypt_bpFrame(txBp, bits[i]);
        else if (txHbpLen != 0)
            dmrCrypt_hbpFrame(txHbp, txHbpLen, pos * DMR_TX_BURST_FRAMES + i,
                              false, bits[i]);
        mbe_encodeAmbe3600x2450Frame(bits[i], coded[i]);
    }
    dmrVoice_pack(coded, speech);
}
#else
static bool txSpeechDrained(void)
{
    return dmrTxVoice_drained();
}
#endif

/** Start a call: the transmitter on, the modulator's output stream open */
static bool txBegin(const rtxStatus_t *rtx)
{
    float dc = 0;
    for (size_t i = 0; i < M17::rrc_taps_48k.size(); i += DMR_MOD_SPS)
        dc += M17::rrc_taps_48k[i];
    float outer = 3.0f * M17_RRC_GAIN * dc * DMR_OVER_M17;
#if defined(PLATFORM_C62)
    /* The modulator inverts, as for M17 (OpMode_M17.cpp invertTxPhase) */
    outer = -outer;
#endif
    dmrMod_init(&txMod, outer);
#ifdef CONFIG_DMR_TX_PULSED
    dmrMod_setPulsed(&txMod, true);
    dmrPulse_times(&txPulseTimes, C62_DMR_TX_PULSE_OFFSET_US,
                   C62_DMR_TX_PULSE_GUARD_US);
#endif

    txCall.group = true;
    txCall.dst = dmrTx_talkgroup(state.settings.dmrTxTg);
    txCall.src = dmrTx_radioId(state.settings.dmrTxId);
    txCc = dmrTx_colourCode(state.settings.dmrTxCc);
    txSlots = dmrTx_slot(1);
    txCall.slot = txSlots;
    /* A channel with a key: encrypted, from a new MI, never 0 */
    txEncrypted = channelKey(txKey, &txKeyId);
    /* Else an AES-256 key (KEY(DMR, AES256, ...)), or the channel's Basic
     * Privacy key (KEY(DMR, BP, ...)), as received with: a scrambler, sent
     * with no PI header */
    txAes = false;
    txBp = 0;
    txHbpLen = 0;
#ifdef CONFIG_CHLIST
    if (!txEncrypted) {
        int ch = state_listChannel(OPMODE_DMR);
        uint8_t alg, kid, akey[32];
        size_t ci = (ch >= 0) ? (size_t)ch : CHLIST_KEY_EVERY;
        if (chlist_channelKey(ci, KEYRING_PROTO_DMR, &alg, &kid, akey)
            && alg == KEYRING_ALG_AES256) {
            txAes = true;
            memcpy(txAesKey, akey, sizeof(txAesKey));
            txKeyId = kid;
        }
        if (!txAes) {
            const struct keyringEntry *e =
                keyring_find(KEYRING_PROTO_DMR, 0, ch);
            if (e != NULL && e->alg == KEYRING_ALG_MOTO_BP && e->key[0] != 0)
                txBp = e->key[0];
            /* Hytera Basic Privacy (KEY(DMR, HBP, ...)): the same, with
             * Hytera's feature set ID in the link control */
            else if (e != NULL && e->alg == KEYRING_ALG_HYTERA_BP
                     && dmrCrypt_hbpKeyLen(e->keyLen)) {
                memcpy(txHbp, e->key, e->keyLen);
                txHbpLen = e->keyLen;
            }
        }
    }
#endif
    txCall.privacy = txEncrypted || txAes || (txBp != 0) || (txHbpLen != 0);
    txCall.basic = !txEncrypted && !txAes && (txBp != 0 || txHbpLen != 0);
    txCall.hytera = !txEncrypted && !txAes && txBp == 0 && txHbpLen != 0;
#ifdef __ZEPHYR__
    txMi = k_cycle_get_32() ^ ((uint32_t)getTick() << 16);
#else
    txMi = (uint32_t)getTick() * 2654435761u;
#endif
    if (txMi == 0)
        txMi = 1;
    txSeq = 0;
    txLeft = TX_TERMINATORS;
    txEnding = false;
    txFinishing = false;
    txStart = getTick();
    txLast = 0;
    txGapMax = 0;
#ifdef __ZEPHYR__
    /*
     * Above the speech encoder (same priority, no time slicing) while
     * sending: a burst late by more than a period goes out repeated or
     * garbled. The encoder's thread is at the lowest priority already
     */
    if (!txPrioRaised) {
        txPrio = k_thread_priority_get(k_current_get());
        k_thread_priority_set(k_current_get(), txPrio - 1);
        txPrioRaised = true;
    }
#endif

    memset(txBuffer, 0, sizeof(txBuffer));
    bool voice = dmrTxVoice_start();
#ifdef CONFIG_DMR_TX_VOICE
    dmrTxSpeech_reset(&txSpeech);
    txSilentInit();
#endif
    /* The amplifier is on from here: the first burst, the headers, starts
     * with RF on, and txNext() switches it off after the burst */
    radio_enableTx();
#ifdef CONFIG_DMR_TX_PULSED
    txPulse_open();
#endif
    txPath = audioPath_request(SOURCE_MCU, SINK_RTX, PRIO_TX);
    if (txPath < 0)
        return false;
    txStream = audioStream_start(txPath, txBuffer, 2 * DMR_MOD_PERIOD_SAMPLES,
                                 DMR_MOD_RATE, STREAM_OUTPUT | BUF_CIRC_DOUBLE);
    if (txStream < 0)
        return false;
    txIdle = outputStream_getIdleBuffer(txStream);
#ifdef CONFIG_DMR_TX_PULSED
    DLOG("dmr tx pulsed: PA on %ld to off %ld us from the period start "
         "(offset %ld, guard %lu us), audio latency %ld us",
         (long)txPulseTimes.onUs, (long)txPulseTimes.offUs,
         (long)C62_DMR_TX_PULSE_OFFSET_US,
         (unsigned long)C62_DMR_TX_PULSE_GUARD_US, (long)txPulse_latencyUs());
#else
    DLOG("dmr tx continuous: carrier on throughout");
#endif
    DLOG("dmr tx on %lu.%05lu: %s, TG %lu from %lu, CC%u, %s",
         (unsigned long)(rtx->txFrequency / 1000000),
         (unsigned long)(rtx->txFrequency % 1000000 / 10),
         (txSlots == 1) ? "TS1 direct" :
         (txSlots == 2) ? "TS2 direct" : "simplex",
         (unsigned long)txCall.dst, (unsigned long)txCall.src, txCc,
         voice ? "speech" : "silence");
    if (txEncrypted)
        DLOG("dmr tx encrypted: Enhanced Privacy, key ID %u, MI %08lx", txKeyId,
             (unsigned long)txMi);
    else if (txAes)
        DLOG("dmr tx encrypted: AES-256, key ID %u, MI %08lx", txKeyId,
             (unsigned long)txMi);
    else if (txBp != 0)
        DLOG("dmr tx scrambled: Basic Privacy"); /* No key in logs */
    else if (txHbpLen != 0)
        DLOG("dmr tx scrambled: Hytera Basic Privacy, %u-bit key",
             (unsigned)txHbpLen * 8);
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
#ifdef CONFIG_DMR_TX_PULSED
    /* No switch after this: then the transmitter off for good */
    txPulse_close();
    struct dmrPulseStats ps;
    txPulse_stats(&ps);
    DLOG("dmr tx pulse: %lu switches (%lu on, %lu off), on %ld..%ld us, off "
         "%ld..%ld us after the buffer hand-over; %lu late (max %lu us), "
         "%lu dropped, switch up to %lu us",
         (unsigned long)ps.switches, (unsigned long)ps.ons,
         (unsigned long)ps.offs, (long)ps.onMin, (long)ps.onMax,
         (long)ps.offMin, (long)ps.offMax, (unsigned long)ps.late,
         (unsigned long)ps.lateMax, (unsigned long)ps.dropped,
         (unsigned long)ps.durMax);
#ifdef CONFIG_DMR_TX_RAMP
    DLOG("dmr tx ramp: %lu bias steps (%lu late), up to %lu us each; "
         "%u us in %u steps",
         (unsigned long)ps.biases, (unsigned long)ps.biasLate,
         (unsigned long)ps.biasDurMax, (unsigned)C62_DMR_TX_RAMP_US,
         (unsigned)C62_DMR_TX_RAMP_STEPS);
#endif
#endif
    radio_disableRtx();
    dmrTxVoice_stop();
#ifdef __ZEPHYR__
    if (txPrioRaised) {
        k_thread_priority_set(k_current_get(), txPrio);
        txPrioRaised = false;
    }
#endif
    uint32_t frames, underruns, encodeUs, micPeak, micRms, micGain;
    dmrTxVoice_stats(&frames, &underruns, &encodeUs);
    dmrTxVoice_micLevel(&micPeak, &micRms, &micGain);
    DLOG("dmr tx off: %u bursts, %lu ms, gap up to %lu ms", txSeq,
         (unsigned long)(getTick() - txStart), (unsigned long)txGapMax);
#ifdef CONFIG_DMR_TX_VOICE
    DLOG("dmr tx speech: %lu frames, %u bursts short (%u frames silent), "
         "%lu late takes, encode up to %lu us",
         (unsigned long)frames, txSpeech.shortBursts, txSpeech.silentFrames,
         (unsigned long)underruns, (unsigned long)encodeUs);
#else
    DLOG("dmr tx speech: %lu frames, %lu bursts silent, encode up to %lu us",
         (unsigned long)frames, (unsigned long)underruns,
         (unsigned long)encodeUs);
#endif
    DLOG("dmr tx mic: peak %lu, rms %lu, gain x%lu", (unsigned long)micPeak,
         (unsigned long)micRms, (unsigned long)micGain);
}

/**
 * Send the call's next burst, one 60 ms period.
 *
 * @return false once the call is over.
 */
static bool txNext(const rtxStatus_t *rtx)
{
    uint8_t bits[DMR_BURST_BITS];
    txCall.slot = txSlots;

    /* Let go (or VOX quiet): the speech said by then and the roger beep go
     * out, then the call ends at the end of a superframe */
    if (!txFinishing && !txKeyed(rtx)) {
        size_t n = 0;
#ifdef CONFIG_ROGER_BEEP
        static uint16_t tones[ROGER_BEEP_MAX_FRAMES];
        n = rogerBeep_frames(state.settings.rogerBeep, tones,
                             ROGER_BEEP_MAX_FRAMES);
        dmrTxVoice_finish(tones, n);
#else
        dmrTxVoice_finish(NULL, n);
#endif
        txFinishing = true;
        txFinishStart = getTick();
    }

    if (txSeq < TX_HEADERS) {
        /* Encrypted: the last header is the PI header, with the MI */
        if ((txEncrypted || txAes) && txSeq == TX_HEADERS - 1)
            dmrTx_piBurst(bits, txCc,
                          txAes ? DMR_CRYPT_ALG_AES256 : DMR_CRYPT_ALG_RC4,
                          txKeyId, txMi, txCall.dst, txSlots);
        else
            dmrTx_lcBurst(bits, txCc, DMR_DT_VOICE_LC_HEADER, &txCall);
    } else if (!txEnding) {
        static uint8_t speech[216];
        unsigned n = (txSeq - TX_HEADERS) % 6;
        /* Each superframe after the first: the next MI */
        if ((txEncrypted || txAes) && n == 0 && txSeq != TX_HEADERS)
            txMi = txAes ? dmrCrypt_aesNextMi(txMi) : dmrCrypt_nextMi(txMi);
#ifdef CONFIG_DMR_TX_VOICE
        txSpeechBurst(speech, n);
#else
        if (!dmrTxVoice_burst(speech, txEncrypted ? txKey : NULL,
                              txAes ? txAesKey : NULL, txMi, n, txBp,
                              txHbp, txHbpLen))
            dmrTx_silence(speech);
#endif
        dmrTx_voiceBurst(bits, txCc, n, &txCall, speech);
        if ((n == 5) && txFinishing
            && (txSpeechDrained()
                || (getTick() - txFinishStart > TX_FINISH_MAX_MS)))
            txEnding = true;
    } else if (txLeft > 0) {
        dmrTx_lcBurst(bits, txCc, DMR_DT_TERMINATOR_LC, &txCall);
        txLeft--;
    } else {
        return false;
    }

    dmrMod_period(&txMod, bits, txIdle);
    outputStream_sync(txStream, true);
#ifdef CONFIG_DMR_TX_PULSED
    /* The period just handed over starts at the DAC one latency after the
     * boundary this returned at */
    txPulse_schedule(&txPulseTimes);
#endif
    txIdle = outputStream_getIdleBuffer(txStream);
    long long now = getTick();
    if (txLast != 0 && now - txLast > txGapMax)
        txGapMax = now - txLast;
    txLast = now;
    txSeq++;
    return true;
}
#endif

void OpMode_DMR::update(rtxStatus_t *const rtx, const bool newCfg)
{
    switch (rtx->opStatus) {
        case OFF:
            radio_disableRtx();
#ifdef CONFIG_DMR_TX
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
#ifdef CONFIG_DMR_TX
            if (txWanted(rtx)) {
                stopSampling();
                dmrLink_reset(&receiver);
                rtx->opStatus = TX;
                startTx = true;
                return;
            }
#endif
            break;

#ifdef CONFIG_DMR_TX
        case TX:
            if (startTx) {
                startTx = false;
#ifdef CONFIG_ROGER_BEEP
                /* Not for VOX: it would delay the start of what is said */
                if (txByPtt)
                    playTalkPermit(state.settings.talkPermit);
#endif
                platform_ledOn(RED);
                if (!txBegin(rtx)) {
                    DLOG("dmr tx: no output stream");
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

    /* A new frequency: a new signal */
    if ((newCfg || freq == 0) && rtx->rxFrequency != freq) {
        freq = rtx->rxFrequency;
        reset();
    }
    rxHz = freq;

    if (audioPath_getStatus(basebandPath) != PATH_OPEN) {
        sleepFor(0, 10);
        return;
    }

    /* A failed read means samples were lost: the bursts' timing jumped */
    dataBlock_t block = inputStream_getData(basebandId);
    if (block.data == NULL) {
        if (dataErrors++ == 0) {
            dmrLink_reset(&receiver);
            DLOG("dmr samples lost: resync");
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
    dmrDemod_setSlotOnly(&receiver.demod, state.settings.dmrSlotFilter);
    dmrLink_process(&receiver, block.data, (unsigned)block.len);
#ifdef CONFIG_FAST_COPY
    /* Fast copy read the colour code with the other polarity: a call
     * joined late, never a data burst to learn it from. Flipped here, the
     * receiver decodes the call too */
    if (fastCopy_dmrFlip()) {
        dmrDemod_setInverted(&receiver.demod, !receiver.demod.inverted);
        dmrLink_reset(&receiver);
        DLOG("dmr fast copy: polarity flipped");
    }
#endif
#if defined(__ZEPHYR__) && defined(CONFIG_TETRA_LOG)
    /* Processing time against the samples' time, for the log */
    busyCycles += k_cycle_get_32() - start;
    busySamples += (uint32_t)block.len;
#endif
    dmrStatus_setDemod(receiver.error, dmrLink_inverted(&receiver),
                       receiver.goodBursts, receiver.badBursts);

#ifdef CONFIG_TETRA_LOG
    /* Each second of a lock: what changes when the speech goes bad */
    static long long lastSecondLog;
    static uint32_t secBad, secMisses, secFrames, secErrors;
    if (receiver.locked && getTick() - lastSecondLog >= 1000) {
        lastSecondLog = getTick();
        uint32_t f = 0, e = 0;
#ifdef CONFIG_DMR_VOICE
        uint32_t p, b, d;
        dmrSpeech_stats(&f, &e, &p, &b, &d);
#endif
        DLOG("dmr 1s: %d dBm, symbol error %u%%, dc %d, level %d, frac %d%%, "
             "+%lu bad bursts, +%lu syncs missed, +%lu frames, +%lu bit "
             "errors",
             radio_getRssi(), (unsigned)(receiver.error * 100.0f),
             (int)receiver.demod.dc, (int)receiver.demod.level,
             (int)(receiver.demod.frac * 100.0f),
             (unsigned long)(receiver.badBursts - secBad),
             (unsigned long)(receiver.demod.syncMisses - secMisses),
             (unsigned long)(f - secFrames), (unsigned long)(e - secErrors));
        secBad = receiver.badBursts;
        secMisses = receiver.demod.syncMisses;
        secFrames = f;
        secErrors = e;
    }

    if (getTick() - lastSignalLog >= LOG_SIGNAL_MS) {
        lastSignalLog = getTick();
        unsigned load = 0;
#ifdef __ZEPHYR__
        if (busySamples != 0) {
            uint64_t sampleCycles = (uint64_t)busySamples
                                  * sys_clock_hw_cycles_per_sec()
                                  / DMR_DEMOD_IN_RATE;
            load = (unsigned)((uint64_t)busyCycles * 100 / sampleCycles);
        }
        busyCycles = 0;
        busySamples = 0;
#endif
        DLOG("dmr signal %d dBm, %s, symbol error %u%%, bursts %lu ok %lu "
             "bad%s, cpu %u%%",
             radio_getRssi(), receiver.locked ? "locked" : "no lock",
             (unsigned)(receiver.error * 100.0f),
             (unsigned long)receiver.goodBursts,
             (unsigned long)receiver.badBursts,
             dmrLink_inverted(&receiver) ? ", inverted" : "", load);
        if (receiver.demod.syncMisses != 0)
            DLOG("dmr sync: %lu missed, the last: score %u%%, %u symbols "
                 "wrong, spread %u%%, level %u%% (passing: score 60%%, "
                 "4 wrong, spread 50%%)",
                 (unsigned long)receiver.demod.syncMisses,
                 (unsigned)(receiver.demod.missScore * 100.0f),
                 (unsigned)receiver.demod.missErrors,
                 (unsigned)(receiver.demod.missSpread * 100.0f),
                 (unsigned)(receiver.demod.missLevel * 100.0f));
#ifdef CONFIG_DMR_VOICE
        uint32_t frames, errors, played, busy, decodeUs;
        dmrSpeech_stats(&frames, &errors, &played, &busy, &decodeUs);
        if (frames != 0)
            DLOG("dmr speech: %lu frames, %lu bit errors, %lu played, "
                 "%lu busy, decode slowest %lu us (not a call's first frame)",
                 (unsigned long)frames, (unsigned long)errors,
                 (unsigned long)played, (unsigned long)busy,
                 (unsigned long)decodeUs);
        uint32_t dropped, late, delayMs, decodeAvgUs;
        dmrSpeech_queueStats(&dropped, &late, &delayMs, &decodeAvgUs);
        if (frames != 0)
            DLOG("dmr speech queue: %lu dropped, %lu late, waited up to "
                 "%lu ms, decode %lu us on average",
                 (unsigned long)dropped, (unsigned long)late,
                 (unsigned long)delayMs, (unsigned long)decodeAvgUs);
#if defined(PLATFORM_C62) && defined(CONFIG_DMR_SPEAKER_STATS)
        {
            uint32_t under, minQ, gap;
            csk6codec_speakerStats(&under, &minQ, &gap);
            if (frames != 0)
                DLOG("dmr speaker: %lu underruns in all, DSP queue down to "
                     "%lu ms, writes up to %lu ms apart",
                     (unsigned long)under, (unsigned long)minQ,
                     (unsigned long)gap);
        }
#endif
#endif
    }
#endif

    struct dmrStatus s;
    dmr_getStatus(&s);
    if (dmr_shownCall(&s, getTick()) != NULL)
        platform_ledOn(GREEN);
    else
        platform_ledOff(GREEN);
}
