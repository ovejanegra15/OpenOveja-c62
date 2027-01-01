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
#include "protocols/DV/DvStatus.h"
#ifdef CONFIG_DSTAR
#include "protocols/DSTAR/DstarRx.h"
#endif
#ifdef CONFIG_YSF
#include "protocols/YSF/YsfDemod.h"
#include "protocols/YSF/YsfLink.h"
#endif
#include "rtx/OpMode_DV.hpp"
#ifdef CONFIG_DV_TX
#include "core/audio_path.h"
#include "core/audio_stream.h"
#include "core/state.h"
#include "protocols/DMR/DmrMod.h"
#include "protocols/DMR/DmrTxVoice.h"
#include "protocols/DV/DvTx.h"
#include "protocols/M17/DSP.hpp"
#include "rtx/OpMode_DMR.hpp"
#ifdef CONFIG_ROGER_BEEP
#include "core/roger_beep.h"
#endif
#endif
#ifdef CONFIG_TETRA_LOG
#include "protocols/TETRA/TetraLog.h"
#endif

/* 30 ms per half buffer, as DMR's */
#define HALF_SAMPLES 1440
#define IN_RATE 48000

/* Samples dropped after starting: the receiver and audio path settle */
#define SETTLE_SAMPLES (IN_RATE / 10)

/* A call with no frame for this long has ended (the end not heard), ms */
#define CALL_LOST_MS 600

/* Signal summary in the log this often, ms */
#define LOG_SIGNAL_MS 10000

/* The receive log is the TETRA one: lines start with "dstar" or "ysf" */
#ifdef CONFIG_TETRA_LOG
#define DLOG(...) tetraLog_printf(getTick(), __VA_ARGS__)
#else
#define DLOG(...) \
    do {          \
    } while (0)
#endif

/*
 * Large state: static, one mode runs at a time. The sample buffer is DMR's
 * (OpMode_DMR.cpp, the same size); the receivers share their memory
 */
extern int16_t dmrBaseband[2 * HALF_SAMPLES];
#define baseband dmrBaseband

union dvReceivers {
#ifdef CONFIG_DSTAR
    struct dstarRx dstar;
#endif
#ifdef CONFIG_YSF
    struct ysfDemod ysf;
#endif
};
#ifdef CONFIG_DMR_SECTION
static union dvReceivers rx __attribute__((section(CONFIG_DMR_SECTION)));
#else
static union dvReceivers rx;
#endif

static struct dvStatus st; /* The mode's own copy, published on changes */
static uint8_t modeOn;     /* OPMODE_DSTAR or OPMODE_YSF */
static long long lastSignalLog;
static uint32_t goodFrames, badFrames; /* For the log */

static const char *modeName(void)
{
    return (modeOn == OPMODE_DSTAR) ? "dstar" : "ysf";
}

static void callStart(long long now, bool late)
{
    memset(&st.call, 0, sizeof(st.call));
    st.call.active = true;
    st.call.late = late;
    st.call.start = now;
    st.call.last = now;
}

static void callLog(void)
{
    DLOG("%s call from %s to %s%s%s%s", modeName(),
         st.call.src[0] ? st.call.src : "?", st.call.dst[0] ? st.call.dst : "?",
         st.call.rpt1[0] ? " via " : "", st.call.rpt1,
         st.call.late ? " (joined late)" : "");
}

static void callEnd(long long now, const char *why)
{
    if (!st.call.active)
        return;
    st.call.active = false;
    st.call.last = now;
    DLOG("%s call from %s ended (%s), %lu ms", modeName(),
         st.call.src[0] ? st.call.src : "?", why,
         (unsigned long)(now - st.call.start));
}

#ifdef CONFIG_DSTAR
static void onDstar(void *user, const struct dstarEvent *ev)
{
    (void)user;
    long long now = getTick();

    switch (ev->type) {
        case DSTAR_EV_LOCK:
            st.locked = ev->u.locked;
            break;

        case DSTAR_EV_HEADER: {
            const struct dstarHeader *h = &ev->u.header.h;
            if (!st.call.active)
                callStart(now, ev->u.header.late);
            if (h->sfx[0] != '\0')
                snprintf(st.call.src, sizeof(st.call.src), "%s/%s", h->my,
                         h->sfx);
            else
                snprintf(st.call.src, sizeof(st.call.src), "%s", h->my);
            snprintf(st.call.dst, sizeof(st.call.dst), "%s", h->ur);
            snprintf(st.call.rpt1, sizeof(st.call.rpt1), "%s", h->rpt1);
            snprintf(st.call.rpt2, sizeof(st.call.rpt2), "%s", h->rpt2);
            st.call.late = ev->u.header.late;
            goodFrames++;
            callLog();
            break;
        }

        case DSTAR_EV_TEXT:
            snprintf(st.call.text, sizeof(st.call.text), "%s", ev->u.text);
            DLOG("dstar message: %s", st.call.text);
            break;

        case DSTAR_EV_VOICE:
            if (!st.call.active)
                callStart(now, true);
            st.call.last = now;
            st.frames++;
            goodFrames++;
            if (!st.call.stopped)
                dmrSpeech_dstar(ev->u.voice);
            break;

        case DSTAR_EV_END:
            callEnd(now, "end heard");
            break;
    }
    dvStatus_set(&st);
}
#endif

#ifdef CONFIG_YSF
static void onYsf(void *user, const struct ysfFrame *fr)
{
    (void)user;
    long long now = getTick();
    struct ysfFich f;
    char cs[YSF_CALLSIGN_LEN + 1];

    if (!ysf_decodeFich(fr->bits, &f)) {
        badFrames++;
        return;
    }
    goodFrames++;
    st.locked = true;
    /* The polarity it decoded with is the receiver's from now on */
    rx.ysf.polarityKnown = true;

    if (f.fi == YSF_FI_HEADER || f.fi == YSF_FI_END) {
        uint8_t d[20];
        bool named = ysf_decodeData20(fr->bits, d);
        if (f.fi == YSF_FI_HEADER && !st.call.active)
            callStart(now, false);
        if (named && st.call.active) {
            ysf_callsign(d, cs);
            snprintf(st.call.dst, sizeof(st.call.dst), "%s", cs);
            ysf_callsign(d + 10, cs);
            snprintf(st.call.src, sizeof(st.call.src), "%s", cs);
        }
        st.call.dgid = f.dgid;
        if (f.fi == YSF_FI_HEADER)
            callLog();
        else
            callEnd(now, "end heard");
        dvStatus_set(&st);
        return;
    }

    if (!st.call.active)
        callStart(now, true);
    st.call.last = now;
    st.call.dgid = f.dgid;

    bool hadSrc = st.call.src[0] != '\0';
    if (f.dt == YSF_DT_VD2) {
        uint8_t d[10];
        if ((f.fn == 0 || f.fn == 1) && ysf_decodeVd2Data(fr->bits, d)) {
            ysf_callsign(d, cs);
            if (f.fn == 0)
                snprintf(st.call.dst, sizeof(st.call.dst), "%s", cs);
            else
                snprintf(st.call.src, sizeof(st.call.src), "%s", cs);
        }
        uint8_t ambe[YSF_VD2_VOICE_BITS];
        for (unsigned k = 0; k < 5 && !st.call.stopped; k++) {
            ysf_vd2Voice(fr->bits, k, ambe);
            dmrSpeech_ambe49(ambe);
        }
        st.frames += 5;
    } else if (f.fn == 0
               && (f.dt == YSF_DT_VD1 || f.dt == YSF_DT_VOICE_FR)) {
        /* Callsigns read, the voice not (full rate, V/D mode 1) */
        uint8_t d[20];
        if (ysf_decodeData20(fr->bits, d)) {
            ysf_callsign(d, cs);
            snprintf(st.call.dst, sizeof(st.call.dst), "%s", cs);
            ysf_callsign(d + 10, cs);
            snprintf(st.call.src, sizeof(st.call.src), "%s", cs);
        }
    }
    if (!hadSrc && st.call.src[0] != '\0')
        callLog();
    dvStatus_set(&st);
}
#endif

#ifdef CONFIG_DV_TX
/*
 * Transmission (C62_DV_TX): on PTT or VOX, a direct call. D-STAR: the
 * header, voice frames while keyed and until the speech said by then and
 * the roger beep are sent, the end pattern; 40 ms periods of 192 bits.
 * YSF: the header frame, V/D mode 2 frames, the end frame; 50 ms periods,
 * half a frame each. The speech from the microphone (DmrTxVoice.h), or
 * silence without C62_DMR_VOICE or while the encoder is behind. Staying
 * within your licence is up to you.
 */
#define TX_FINISH_MAX_MS 3000
/* As M17's 2400 Hz is reached (OpMode_DMR.cpp), scaled */
#define M17_RRC_GAIN 23000.0f
/* D-STAR: GMSK at +-1200 Hz (modulation index 0.5) */
#define DSTAR_DEV_HZ 1200.0f
/* YSF: outer symbols at +-2700 Hz, inner at +-900 Hz (a modulation index
 * of about 1, more than P25's 1800 Hz); not measured on a Yaesu radio */
#define YSF_OUTER_HZ 2700.0f
/* D-STAR's ones at the negative deviation, as the receiver's tests send */
#define DSTAR_ONE_NEGATIVE 1
#define DSTAR_PERIOD_BITS 192
#define DSTAR_PERIOD_SAMPLES (DSTAR_PERIOD_BITS * GMSK_MOD_SPS)
#define FIFO_BITS 2048

extern int16_t dmrTxBuffer[2 * DMR_MOD_PERIOD_SAMPLES];
static_assert(YSF_MOD_SAMPLES <= DMR_MOD_PERIOD_SAMPLES,
              "YSF periods in DMR's transmit buffer");
static_assert(DSTAR_PERIOD_SAMPLES <= DMR_MOD_PERIOD_SAMPLES,
              "D-STAR periods in DMR's transmit buffer");

enum txStage { TX_HEADER, TX_VOICE, TX_END, TX_DONE };

struct dvTx {
    union {
        struct gmskMod gmsk;
        struct ysfMod ysf;
    } mod;
    union {
        struct dstarTxCall dstar;
        struct ysfTxCall ysf;
    } call;
    uint8_t fifo[FIFO_BITS];
    unsigned fill;
    uint8_t ambe[5 * 49];
    uint8_t dstarVoice[9];
};
#ifdef CONFIG_DMR_SECTION
static struct dvTx tx __attribute__((section(CONFIG_DMR_SECTION)));
#else
static struct dvTx tx;
#endif
static enum txStage txStage;
static unsigned txFrames;  /* Voice frames built */
static unsigned txSilent;  /* Voice frames sent with silence */
static bool txFinishing;   /* Let go: the rest of the speech going out */
static long long txFinishStart;
static long long txStart;
static pathId txPath = -1;
static streamId txStream = -1;
static stream_sample_t *txIdle;
static bool txByPtt; /* Keyed with PTT, not VOX */

/** @return true while PTT or VOX keys the transmitter */
static bool txKeyed(const rtxStatus_t *rtx)
{
    /* Transmit Off, or the TX timeout run out */
    if (rtx_txBlocked(rtx->opStatus == TX))
        return false;
    bool ptt = platform_getPttStatus();
    bool vox = false;
#ifdef CONFIG_VOX
    vox = dmrTxVox(rtx, st.locked || st.call.active);
#endif
    if ((rtx->opStatus != TX) && (ptt || vox))
        txByPtt = ptt;
    return ptt || vox;
}

static bool txWanted(const rtxStatus_t *rtx)
{
    return txKeyed(rtx) && !rtx->txDisable;
}

/** The callsign of Settings > M17, else N0CALL */
static const char *myCall(void)
{
    static char cs[sizeof(state.settings.callsign) + 1];
    memcpy(cs, state.settings.callsign, sizeof(state.settings.callsign));
    cs[sizeof(state.settings.callsign)] = '\0';
    return (cs[0] != '\0') ? cs : "N0CALL";
}

static bool txBegin(const rtxStatus_t *rtx)
{
    float dc = 0;
    for (size_t i = 0; i < M17::rrc_taps_48k.size(); i += DMR_MOD_SPS)
        dc += M17::rrc_taps_48k[i];
    /* Sample value of a sustained deviation of 1 Hz */
    float perHz = 3.0f * M17_RRC_GAIN * dc / 2400.0f;
#if defined(PLATFORM_C62)
    /* The modulator inverts, as for M17 and DMR */
    perHz = -perHz;
#endif

    memset(&tx, 0, sizeof(tx)); /* PSRAM: not zeroed at boot */
    bool voice;
    if (modeOn == OPMODE_DSTAR) {
        float dev = perHz * DSTAR_DEV_HZ;
        gmskMod_init(&tx.mod.gmsk, DSTAR_ONE_NEGATIVE ? -dev : dev);
        dstarTx_init(&tx.call.dstar, myCall(), "", "CQCQCQ", "", "",
                     "Super62");
        voice = dmrTxVoice_startDstar();
    } else {
        ysfMod_init(&tx.mod.ysf, perHz * YSF_OUTER_HZ);
        ysfTx_init(&tx.call.ysf, "ALL", myCall(), 0);
        voice = dmrTxVoice_start();
    }
    txStage = TX_HEADER;
    txFrames = 0;
    txSilent = 0;
    txFinishing = false;
    txStart = getTick();

    memset(dmrTxBuffer, 0, sizeof(dmrTxBuffer));
    radio_enableTx();
    txPath = audioPath_request(SOURCE_MCU, SINK_RTX, PRIO_TX);
    if (txPath < 0)
        return false;
    unsigned period = (modeOn == OPMODE_DSTAR) ? DSTAR_PERIOD_SAMPLES :
                                                 YSF_MOD_SAMPLES;
    txStream = audioStream_start(txPath, dmrTxBuffer, 2 * period, IN_RATE,
                                 STREAM_OUTPUT | BUF_CIRC_DOUBLE);
    if (txStream < 0)
        return false;
    txIdle = outputStream_getIdleBuffer(txStream);
    DLOG("%s tx on %lu.%05lu from %s, %s", modeName(),
         (unsigned long)(rtx->txFrequency / 1000000),
         (unsigned long)(rtx->txFrequency % 1000000 / 10), myCall(),
         voice ? "speech" : "silence");
    return true;
}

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
    DLOG("%s tx off: %u voice frames (%u silent), %lu ms; speech %lu "
         "frames, encode up to %lu us",
         modeName(), txFrames, txSilent,
         (unsigned long)(getTick() - txStart), (unsigned long)frames,
         (unsigned long)encodeUs);
}

/** Let go (or VOX quiet): the rest of the speech, the roger beep */
static void txCheckRelease(const rtxStatus_t *rtx)
{
    if (txFinishing || txKeyed(rtx))
        return;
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

static bool txSpeechOver(void)
{
    return txFinishing
        && (dmrTxVoice_drained()
            || (getTick() - txFinishStart > TX_FINISH_MAX_MS));
}

/** Add the call's next part to the fifo; false once nothing is left */
static bool txBuild(void)
{
    uint8_t *at = &tx.fifo[tx.fill];
    bool dstar = (modeOn == OPMODE_DSTAR);

    switch (txStage) {
        case TX_HEADER:
            if (dstar)
                tx.fill += dstarTx_header(&tx.call.dstar, at);
            else {
                ysfTx_header(&tx.call.ysf, at);
                tx.fill += YSF_TX_FRAME_BITS;
            }
            txStage = TX_VOICE;
            return true;

        case TX_VOICE:
            if (dstar) {
                bool ok = dmrTxVoice_dstar(tx.dstarVoice);
                dstarTx_frame(&tx.call.dstar, ok ? tx.dstarVoice : NULL, at);
                tx.fill += DSTAR_TX_FRAME_BITS;
                txSilent += !ok;
            } else {
                bool ok = dmrTxVoice_ambe49(tx.ambe, 5);
                ysfTx_voiceFrame(&tx.call.ysf, ok ? tx.ambe : NULL, at);
                tx.fill += YSF_TX_FRAME_BITS;
                txSilent += !ok;
            }
            txFrames++;
            if (txSpeechOver())
                txStage = TX_END;
            return true;

        case TX_END:
            if (dstar)
                tx.fill += dstarTx_end(at);
            else {
                ysfTx_end(&tx.call.ysf, at);
                tx.fill += YSF_TX_FRAME_BITS;
            }
            txStage = TX_DONE;
            return true;

        default:
            return false;
    }
}

/**
 * Send the next period.
 *
 * @return false once the call is over.
 */
static bool txNext(const rtxStatus_t *rtx)
{
    bool dstar = (modeOn == OPMODE_DSTAR);
    unsigned want = dstar ? DSTAR_PERIOD_BITS : 2 * YSF_MOD_SYMBOLS;

    txCheckRelease(rtx);
    while (tx.fill < want && txBuild()) {
    }
    if (tx.fill == 0)
        return false;
    /* The last period: padded, D-STAR's with its preamble pattern */
    for (unsigned i = tx.fill; i < want; i++)
        tx.fifo[i] = dstar ? (uint8_t)(i & 1) : 0;
    if (tx.fill < want)
        tx.fill = want;

    if (dstar)
        gmskMod_bits(&tx.mod.gmsk, tx.fifo, want, txIdle);
    else
        ysfMod_period(&tx.mod.ysf, tx.fifo, txIdle);
    tx.fill -= want;
    memmove(tx.fifo, &tx.fifo[want], tx.fill);

    outputStream_sync(txStream, true);
    txIdle = outputStream_getIdleBuffer(txStream);
    return true;
}
#endif

OpMode_DV::OpMode_DV(opmode id)
    : id(id)
    , startRx(false)
    , startTx(false)
    , dataErrors(0)
    , settle(SETTLE_SAMPLES)
    , freq(0)
    , basebandPath(-1)
    , basebandId(-1)
{
}

OpMode_DV::~OpMode_DV()
{
    disable();
}

void OpMode_DV::reset()
{
    settle = SETTLE_SAMPLES;
    memset(&rx, 0, sizeof(rx)); /* PSRAM: not zeroed at boot */
#ifdef CONFIG_DSTAR
    if (id == OPMODE_DSTAR)
        dstarRx_init(&rx.dstar, onDstar, NULL);
#endif
#ifdef CONFIG_YSF
    if (id == OPMODE_YSF)
        ysfDemod_init(&rx.ysf, onYsf, NULL);
#endif
    memset(&st, 0, sizeof(st));
    st.mode = (uint8_t)id;
    st.tunedHz = freq;
    dvStatus_reset((uint8_t)id, freq);
    goodFrames = 0;
    badFrames = 0;
    lastSignalLog = getTick();
    if (freq != 0)
        DLOG("%s start on %lu.%05lu", modeName(),
             (unsigned long)(freq / 1000000),
             (unsigned long)(freq % 1000000 / 10));
}

#ifdef __ZEPHYR__
/* Above the speech decoder while receiving, as in DMR (OpMode_DMR.cpp) */
static int rxPrio;
static bool rxPrioRaised;
#endif

void OpMode_DV::enable()
{
    modeOn = (uint8_t)id;
    freq = 0;
    reset();
    startRx = true;
    dmrSpeech_setMode((uint8_t)id);
    dmrSpeech_start();
#ifdef __ZEPHYR__
    if (!rxPrioRaised) {
        rxPrio = k_thread_priority_get(k_current_get());
        k_thread_priority_set(k_current_get(), (rxPrio > DMR_RX_PRIORITY) ?
                                                   DMR_RX_PRIORITY :
                                                   rxPrio);
        rxPrioRaised = true;
    }
#endif
}

void OpMode_DV::disable()
{
    startRx = false;
#ifdef CONFIG_DV_TX
    if (txStream >= 0 || txPath >= 0) {
        txEnd();
        platform_ledOff(RED);
    }
#ifdef CONFIG_VOX
    dmrTxVoxOff();
#endif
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
    platform_ledOff(GREEN);
    dvStatus_reset(0, 0);
}

void OpMode_DV::startSampling()
{
    basebandPath = audioPath_request(SOURCE_RTX, SINK_MCU, PRIO_RX);
    basebandId = audioStream_start(basebandPath, baseband, 2 * HALF_SAMPLES,
                                   IN_RATE, STREAM_INPUT | BUF_CIRC_DOUBLE);
}

void OpMode_DV::stopSampling()
{
    if (basebandId >= 0)
        audioStream_terminate(basebandId);
    if (basebandPath >= 0)
        audioPath_release(basebandPath);
    basebandId = -1;
    basebandPath = -1;
}

void OpMode_DV::update(rtxStatus_t *const rtx, const bool newCfg)
{
    (void)newCfg;

    switch (rtx->opStatus) {
        case OFF:
            radio_disableRtx();
#ifdef CONFIG_DV_TX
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
#ifdef CONFIG_DV_TX
            if (txWanted(rtx)) {
                stopSampling();
                callEnd(getTick(), "transmitting");
                dvStatus_set(&st);
                rtx->opStatus = TX;
                startTx = true;
                return;
            }
#endif
            break;

#ifdef CONFIG_DV_TX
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
                    DLOG("%s tx: no output stream", modeName());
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
                /* The receiver starts over after the transmission */
                freq = 0;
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
    if (rtx->rxFrequency != freq) {
        freq = rtx->rxFrequency;
        reset();
    }

    if (audioPath_getStatus(basebandPath) != PATH_OPEN) {
        sleepFor(0, 10);
        return;
    }

    /* A failed read means samples were lost: the timing jumped */
    dataBlock_t block = inputStream_getData(basebandId);
    if (block.data == NULL) {
        if (dataErrors++ == 0) {
#ifdef CONFIG_DSTAR
            if (id == OPMODE_DSTAR)
                dstarRx_reset(&rx.dstar);
#endif
#ifdef CONFIG_YSF
            if (id == OPMODE_YSF)
                ysfDemod_reset(&rx.ysf);
#endif
            DLOG("%s samples lost: resync", modeName());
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

#ifdef CONFIG_DSTAR
    if (id == OPMODE_DSTAR)
        dstarRx_process(&rx.dstar, block.data, (unsigned)block.len);
#endif
#ifdef CONFIG_YSF
    if (id == OPMODE_YSF) {
        ysfDemod_process(&rx.ysf, block.data, (unsigned)block.len);
        bool locked = ysfDemod_locked(&rx.ysf);
        if (locked != st.locked) {
            st.locked = locked;
            dvStatus_set(&st);
        }
    }
#endif

    long long now = getTick();
    /* Red on the main screen: the call on, hidden and silent until it
     * ends (the UI marked its copy, this is the mode's) */
    if (dvStatus_takeStop() && st.call.active) {
        st.call.stopped = true;
        DLOG("%s call from %s stopped on the keypad", modeName(),
             st.call.src[0] ? st.call.src : "?");
    }
    if (st.call.active && now - st.call.last > CALL_LOST_MS) {
        callEnd(now, "signal lost");
        dvStatus_set(&st);
    }

    if (now - lastSignalLog >= LOG_SIGNAL_MS) {
        lastSignalLog = now;
        DLOG("%s signal %d dBm, %s, frames %lu ok %lu bad", modeName(),
             radio_getRssi(), st.locked ? "locked" : "no lock",
             (unsigned long)goodFrames, (unsigned long)badFrames);
    }

    if (dv_shownCall(&st, now) != NULL)
        platform_ledOn(GREEN);
    else
        platform_ledOff(GREEN);
}
