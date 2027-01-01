/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenOveja-c62 Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "protocols/DMR/DmrTxVoice.h"

#ifdef CONFIG_DMR_TX_VOICE

#include <math.h>
#include <pthread.h>
#include <string.h>
#include <mbelib-neo/mbelib.h>
#include "core/audio_path.h"
#include "core/audio_stream.h"
#include "core/roger_beep.h"
#include "hwconfig.h" /* CONFIG_DMR_SECTION */
#include "protocols/DMR/DmrCrypt.h"
#include "protocols/DMR/DmrSpeech.h"
#ifdef CONFIG_REMOTE_AUDIO
#include "interfaces/remote_audio.h"
#endif
#include "protocols/DMR/DmrTx.h"
#include "protocols/DMR/DmrVoice.h"
#ifdef __ZEPHYR__
#include <zephyr/kernel.h>
#endif
#ifdef CONFIG_TETRA_LOG
#include "interfaces/delays.h"
#include "protocols/TETRA/TetraLog.h"
#endif

#ifndef M_PI
#define M_PI 3.14159265358979323846 /* Hidden by Zephyr's _ANSI_SOURCE */
#endif

#define FRAME_SAMPLES 160 /* 20 ms at 8 kHz */
/*
 * The microphone is taken at the DSP's 48 kHz and brought to 8 kHz here,
 * through a low-pass filter: the audio driver's own 8 kHz keeps every sixth
 * sample with no filter, and the microphone's sound above 4 kHz folded back
 * into the speech as a harsh, gargling noise.
 */
#define MIC_RATE 48000
#define DECIM (MIC_RATE / 8000)
#define MIC_FRAME (FRAME_SAMPLES * DECIM)
#define FIR_TAPS 160       /* Hamming windowed sinc */
#define FIR_CUTOFF 3600.0f /* Hz: -6 dB; flat to 3.3 kHz, -32 dB at 4 kHz */
/*
 * Then a high-pass filter, second order Butterworth, as the vocoder chips
 * have: below the voice, handling noise and hum take the vocoder's bits and
 * the gain's headroom
 */
#define HPF_HZ 120.0f
/* Above this, the level is eased toward full scale rather than clipped */
#define SOFT_KNEE 0.7f
/*
 * Automatic gain on the microphone, as the decoder's on the speaker
 * (DmrSpeech.c): down at once to keep the loudest of the last half second
 * at AGC_PEAK, up by 2% a frame at most (slow, so the noise between words
 * is not pumped up), between AGC_MIN and AGC_MAX. Speech peaks at a few
 * thousand: a gain of a few times.
 */
#define AGC_PEAK 0.5f
#define AGC_MIN 1.0f
#define AGC_MAX 32.0f
#define AGC_START 8.0f
#define AGC_RISE 1.02f
#define AGC_PEAKS 25
/*
 * Noise gate: when the loudest of the last half second (before the gain) is
 * below this, a fraction of full scale (about -50 dBFS: the microphone's
 * own noise, a peak of a few counts to a hundred), the frame is silence.
 * Without it the gain rose to AGC_MAX on the noise of an idle microphone
 * and the vocoder encoded that as a whirling, watery sound (2026-12-20).
 * Speech, even whispered, peaks far above. The half second keeps the gate
 * open through the pauses of speech; it opens on the first loud frame.
 */
#define GATE_PEAK 0.003f
#define QUEUE_FRAMES \
    48 /* 960 ms: the speech left at the end and a roger beep */
/*
 * The encoder keeps about 22 kB on the stack in its quantizer, 36 kB at
 * most down its deepest calls (clang -fstack-usage, x86-64): as the
 * decoder's thread (DmrSpeech.c), 48 kB, in PSRAM
 */
#define THREAD_STACK (48 * 1024)

#ifdef CONFIG_DMR_SECTION
#define LARGE __attribute__((section(CONFIG_DMR_SECTION)))
#else
#define LARGE
#endif

/* Queue from the encoding thread to the rtx thread */
static pthread_mutex_t queueMutex = PTHREAD_MUTEX_INITIALIZER;
/* Each frame's 49 bits before the FEC: encrypted, if at all, when sent */
typedef char ambeBits[49];
/* A queued frame: AMBE+2's 49 bits, or IMBE's 88 (P25, CONFIG_P25_TX) */
typedef char codeBits[88];
static codeBits queue[QUEUE_FRAMES] LARGE;
static unsigned queueHead;
static unsigned queueCount;

/* Encoding thread only. The encoder is made once and kept: mbelib-neo's
 * allocator on the C62 never frees (lib/mbelib-neo/openrtx_alloc.c) */
static mbe_ambe2450_encoder *encoder;
#ifdef CONFIG_P25_TX
/* P25's IMBE encoder, made on the first P25 call and kept, as the other */
static mbe_imbe4400_encoder *imbeEncoder;
#endif
#ifdef CONFIG_DV_TX
/* D-STAR's AMBE encoder, made on the first D-STAR call and kept */
static mbe_ambe2400_encoder *dstarEncoder;
#endif
/* This call's codec */
enum codec { CODEC_AMBE2 = 0, CODEC_IMBE, CODEC_DSTAR };
static enum codec codec;
#define imbe (codec == CODEC_IMBE)
static mbe_parms curMp LARGE, prevMp LARGE, prevMpEnhanced LARGE;
static float in[FRAME_SAMPLES] LARGE;
static stream_sample_t micBuf[2 * MIC_FRAME] LARGE __attribute__((aligned(4)));
/* In RAM: the filter runs on every sample (0.64 M multiplies a second); the
 * first half of its symmetric taps */
static float firTaps[FIR_TAPS / 2];
static float firHist[2 * FIR_TAPS]; /* Each sample twice: no wrapping */
static unsigned firPos;
static unsigned firPhase;
static float hpB0, hpB1, hpB2, hpA1, hpA2; /* High-pass, normalised */
static float hpX1, hpX2, hpY1, hpY2;
static unsigned inFill;

/* Ending a call (dmrTxVoice_finish()): the encoding thread's side */
static uint16_t tail[ROGER_BEEP_MAX_FRAMES]; /* Tones, Hz, one per frame */
static volatile size_t tailLen;
/*
 * Level of the tones: AD of AMBE+2 tone frames (TIA-102.BABA-1 7.2), 127 for
 * -2.5 dB of full scale, 0.71 dB a step: 93 is about -26.3 dB, a sine of
 * a twentieth of full scale. Was 110 (-14.6 dB) until 2026-12-20, then 101:
 * both still too loud on air
 */
#define TONE_AD 93
/* Tone IDs of single tones: 31.25 Hz each, from 7 to 122 */
#define TONE_STEP_HZ 31.25f
#define TONE_ID_MIN 7
#define TONE_ID_MAX 122
/* IMBE's tones (P25) and AMBE's (D-STAR): a sine a twelfth of full scale,
 * as AMBE+2's (was a third until 2026-12-20: -12 dB) */
#define IMBE_TONE_PEAK 2731.0f
static volatile bool finishRequest; /* Set by the rtx thread */
static volatile bool finished;      /* The last frame is queued */
static codeBits quietFrame LARGE;   /* Silence encoded: pads the last burst */
static ambeBits silentBits; /* DMR's silence frame: fills a burst late */
static volatile bool quietKnown;

/*
 * Late frames. The first take of a call waits for PREFILL_FRAMES more than
 * it needs (20 ms): the encoder's frames come at the microphone's pace and
 * the transmitter's takes at its own, and with none to spare one frame
 * encoded late, or a little clock drift, left a burst silent. Once the call
 * is under way a take the encoder is late for is concealed rather than
 * sent silent: the last frame again, then silence (DMR's silence frame),
 * and the frames that come late go out after it. P25 polls for its frames
 * and pads LDUs itself (P25Tx.h): it takes no concealment.
 */
#define PREFILL_FRAMES 1
static bool primed;           /* The call's first frames taken */
static codeBits lastBits LARGE; /* The last frame taken, before encryption */
static unsigned lateRun;      /* Frames concealed since the last one taken */

static volatile uint32_t statFrames;
static volatile uint32_t statUnderruns;
static volatile uint32_t statEncodeUs;
static volatile uint32_t statEncodeSum; /* us, for the mean */
static volatile uint32_t statWaits;     /* Takes before the first frames */
static volatile uint32_t statConcealed; /* Frames concealed later */
static volatile uint32_t statQueueMax;  /* Frames queued, at most */
static volatile uint32_t statMicPeak; /* Before the gain */
static volatile uint64_t statMicSquares;
static volatile uint32_t statMicSamples;
static volatile float statGain;
static float agcPeaks[AGC_PEAKS];
static unsigned agcPos;
static float agcGain;
static volatile float micTrim = 1.0f; /* Settings > Transmit > Mic gain */

#ifdef __ZEPHYR__
static uint8_t threadStack[THREAD_STACK] LARGE __attribute__((aligned(8)));
#endif
static pthread_t thread;
static pthread_attr_t attr;
static pathId micPath = -1;
#ifdef CONFIG_REMOTE_AUDIO
static bool remote; /* This call's speech is the computer's, at 8 kHz */
#endif
static volatile bool running;
static volatile bool stopRequest;

/** The size of this call's frames */
static size_t frameBytes(void)
{
    return imbe ? sizeof(codeBits) : sizeof(ambeBits);
}

static void push(const char *f)
{
    pthread_mutex_lock(&queueMutex);
    /* On overflow drop the oldest frame */
    if (queueCount == QUEUE_FRAMES) {
        queueHead = (queueHead + 1) % QUEUE_FRAMES;
        queueCount--;
    }
    memcpy(queue[(queueHead + queueCount) % QUEUE_FRAMES], f, frameBytes());
    queueCount++;
    if (queueCount > statQueueMax)
        statQueueMax = queueCount;
    pthread_mutex_unlock(&queueMutex);
}

/** The low-pass filter, cut off at FIR_CUTOFF, unity gain */
static void firInit(void)
{
    /* Symmetric to the last bit: decimate() adds each pair's samples first */
    float sum = 0;
    for (int n = 0; n < FIR_TAPS / 2; n++) {
        float t = (float)n - (float)(FIR_TAPS - 1) / 2.0f;
        float x = 2.0f * (float)M_PI * FIR_CUTOFF / MIC_RATE * t;
        float sinc = (fabsf(x) < 1e-6f) ? 1.0f : sinf(x) / x;
        float w = 0.54f - 0.46f * cosf(2.0f * (float)M_PI * n / (FIR_TAPS - 1));
        firTaps[n] = sinc * w;
        sum += 2.0f * firTaps[n];
    }
    for (int n = 0; n < FIR_TAPS / 2; n++)
        firTaps[n] /= sum;
    memset(firHist, 0, sizeof(firHist));
    firPos = firPhase = 0;

    /* RBJ's high-pass biquad, Q 1/sqrt(2) */
    float w0 = 2.0f * (float)M_PI * HPF_HZ / 8000.0f;
    float alpha = sinf(w0) / (2.0f * 0.70710678f);
    float c = cosf(w0);
    float a0 = 1.0f + alpha;
    hpB0 = (1.0f + c) / 2.0f / a0;
    hpB1 = -(1.0f + c) / a0;
    hpB2 = hpB0;
    hpA1 = -2.0f * c / a0;
    hpA2 = (1.0f - alpha) / a0;
    hpX1 = hpX2 = hpY1 = hpY2 = 0;
    inFill = 0;
}

/** One 48 kHz sample in; true with an 8 kHz sample out in *y */
static bool decimate(stream_sample_t x, float *y)
{
    float v = (float)x / 32768.0f;
    firHist[firPos] = v;
    firHist[firPos + FIR_TAPS] = v;
    if (++firPos == FIR_TAPS)
        firPos = 0;
    if (++firPhase < DECIM)
        return false;
    firPhase = 0;

    /* firHist[firPos] onwards: the last FIR_TAPS samples, oldest first. The
     * taps are symmetric: half the multiplies */
    const float *h = &firHist[firPos];
    float acc = 0;
    for (int k = 0; k < FIR_TAPS / 2; k++)
        acc += firTaps[k] * (h[k] + h[FIR_TAPS - 1 - k]);

    /* Then the high-pass filter */
    float out = hpB0 * acc + hpB1 * hpX1 + hpB2 * hpX2 - hpA1 * hpY1
              - hpA2 * hpY2;
    hpX2 = hpX1;
    hpX1 = acc;
    hpY2 = hpY1;
    hpY1 = out;
    *y = out;
    return true;
}

/** The high-pass filter alone: for speech already at 8 kHz */
static float highPass(float acc)
{
    float out = hpB0 * acc + hpB1 * hpX1 + hpB2 * hpX2 - hpA1 * hpY1
              - hpA2 * hpY2;
    hpX2 = hpX1;
    hpX1 = acc;
    hpY2 = hpY1;
    hpY1 = out;
    return out;
}

/** A level eased above SOFT_KNEE toward full scale, never past it */
static float softLimit(float v)
{
    float a = (v < 0) ? -v : v;
    if (a <= SOFT_KNEE)
        return v;
    float over = (a - SOFT_KNEE) / (1.0f - SOFT_KNEE);
    float eased = SOFT_KNEE + (1.0f - SOFT_KNEE) * over / (1.0f + over);
    return (v < 0) ? -eased : eased;
}

/** Encode the frame in in[] as it is (no gain), and queue it */
static void encodeRaw(bool quiet);

/** Encode the frame of 8 kHz microphone samples in in[] */
static void encode(void)
{
    for (unsigned i = 0; i < FRAME_SAMPLES; i++) {
        int32_t raw = (int32_t)(in[i] * 32768.0f);
        uint32_t mag = (uint32_t)(raw < 0 ? -raw : raw);
        if (mag > statMicPeak)
            statMicPeak = mag;
        statMicSquares += (uint64_t)((int64_t)raw * raw);
        statMicSamples++;
    }

    /* The gain for this frame, from its peak and the last half second's */
    float max = 0;
    for (unsigned i = 0; i < FRAME_SAMPLES; i++) {
        float a = (in[i] < 0) ? -in[i] : in[i];
        if (a > max)
            max = a;
    }
    agcPeaks[agcPos] = max;
    agcPos = (agcPos + 1) % AGC_PEAKS;
    for (unsigned i = 0; i < AGC_PEAKS; i++)
        if (agcPeaks[i] > max)
            max = agcPeaks[i];
    if (max < GATE_PEAK) {
        /* Nothing but the microphone's noise: silence, the gain kept */
        for (unsigned i = 0; i < FRAME_SAMPLES; i++)
            in[i] = 0.0f;
        encodeRaw(false);
        return;
    }
    float want = (max > 0) ? AGC_PEAK / max : AGC_MAX;
    if (want > AGC_MAX)
        want = AGC_MAX;
    if (want < AGC_MIN)
        want = AGC_MIN;
    if (want < agcGain)
        agcGain = want;
    else if (want > AGC_RISE * agcGain)
        agcGain *= AGC_RISE;
    else
        agcGain = want;
    statGain = agcGain;

    for (unsigned i = 0; i < FRAME_SAMPLES; i++)
        in[i] = softLimit(in[i] * agcGain * micTrim);

    encodeRaw(false);
}

static void encodeRaw(bool quiet)
{
    codeBits f;
#ifdef __ZEPHYR__
    uint32_t start = k_cycle_get_32();
#endif
    int status;
#ifdef CONFIG_P25_TX
    if (imbe)
        status = mbe_encodeImbe4400Parms(imbeEncoder, in, f, &curMp, &prevMp);
    else
#endif
#ifdef CONFIG_DV_TX
        if (codec == CODEC_DSTAR)
        status = mbe_encodeAmbe2400Parms(dstarEncoder, in, f, &curMp, &prevMp);
    else
#endif
        status = mbe_encodeAmbe2450Parms(encoder, in, f, &curMp, &prevMp);
    if (status < 0)
        return;
    mbe_moveMbeParms(&curMp, &prevMp);
#ifdef __ZEPHYR__
    /* Wall time: a thread above this one running meanwhile counts too */
    uint32_t us = k_cyc_to_us_floor32(k_cycle_get_32() - start);
    if (us > statEncodeUs)
        statEncodeUs = us;
    statEncodeSum += us;
#endif
    if (quiet && !quietKnown) {
        memcpy(quietFrame, f, sizeof(codeBits));
        quietKnown = true;
    }
    push(f);
    statFrames++;
}

/**
 * An AMBE+2 tone frame (TIA-102.BABA-1 7.2, Table 10), as mbelib-neo's
 * encoder packs them (ambe2450_enc_pack_tone()): u0 = 63 then AD(6..1), the
 * tone ID four times from bit 12, AD(0) at bit 44. Decoders play it as a
 * clean tone: a speech encoder given a tone makes a buzz of it.
 *
 * @param hz: frequency, 0 for silence (the lowest level).
 * @param ambeD: the frame's 49 bits.
 */
static void toneFrame(uint16_t hz, ambeBits ambeD)
{
    int ad = (hz != 0) ? TONE_AD : 0;
    int id = (int)((float)hz / TONE_STEP_HZ + 0.5f);
    if (id < TONE_ID_MIN)
        id = TONE_ID_MIN;
    if (id > TONE_ID_MAX)
        id = TONE_ID_MAX;

    memset(ambeD, 0, sizeof(ambeBits));
    for (int i = 0; i < 6; i++) {
        ambeD[i] = 1;
        ambeD[6 + i] = (char)((ad >> (6 - i)) & 1);
    }
    for (int i = 0; i < 32; i++)
        ambeD[12 + i] = (char)((id >> (7 - (i % 8))) & 1);
    ambeD[44] = (char)(ad & 1);
}

/**
 * The end of a call: silence encoded to flush the encoder (its analysis lags
 * by 10 ms), which also fills the last voice burst, then the roger beep as
 * tone frames.
 */
static void encodeTail(void)
{
    memset(in, 0, sizeof(in));
    encodeRaw(true);

    size_t len = tailLen;
    for (size_t i = 0; i < len; i++) {
#ifdef CONFIG_DV_TX
        if (codec == CODEC_DSTAR) {
            /* D-STAR tone frames from the encoder (which codes all else as
             * speech, mbelib.h); a pause as silence */
            ambeBits f;
            if (tail[i] == 0
                || mbe_openrtxAmbe2400Tone(dstarEncoder, tail[i],
                                           IMBE_TONE_PEAK, f, &curMp, &prevMp)
                       < 0) {
                memset(in, 0, sizeof(in));
                encodeRaw(false);
                continue;
            }
            mbe_moveMbeParms(&curMp, &prevMp);
            push(f);
            statFrames++;
            continue;
        }
#endif
#ifdef CONFIG_P25_TX
        if (imbe) {
            /* IMBE tone frames from the encoder; a pause as silence */
            codeBits f;
            if (tail[i] == 0
                || mbe_openrtxImbe4400Tone(imbeEncoder, tail[i], IMBE_TONE_PEAK,
                                           f, &curMp, &prevMp)
                       < 0) {
                memset(in, 0, sizeof(in));
                encodeRaw(false);
                continue;
            }
            mbe_moveMbeParms(&curMp, &prevMp);
            push(f);
            statFrames++;
            continue;
        }
#endif
        ambeBits f;
        toneFrame(tail[i], f);
        push(f);
        statFrames++;
    }
}

/**
 * DMR's silence frame as bits, for a burst the encoder is late for. Here, on
 * the encoding thread: mbelib-neo's decoder needs more stack than the rtx
 * thread's (it overflowed there).
 */
static void silentInit(void)
{
    static uint8_t speech[216], burst[264];
    static dmrAmbeFrame frames[DMR_VOICE_FRAMES];

    dmrTx_silence(speech);
    memcpy(&burst[0], &speech[0], 108);
    memset(&burst[108], 0, 48);
    memcpy(&burst[156], &speech[108], 108);
    dmrVoice_frames(burst, frames);
    mbe_decodeAmbe3600x2450Frame(frames[0], silentBits, NULL);
}

#ifdef CONFIG_REMOTE_AUDIO
/**
 * The computer's speech (remote_audio.h): 20 ms frames already at 8 kHz,
 * high-passed and encoded as the microphone's are.
 */
static void encodeRemote(void)
{
    static int16_t pcm[FRAME_SAMPLES];

    while (!stopRequest) {
        if (finishRequest) {
            encodeTail();
            finished = true;
            return;
        }
        remoteAudio_read(pcm, FRAME_SAMPLES);
        for (unsigned i = 0; i < FRAME_SAMPLES; i++)
            in[i] = highPass((float)pcm[i] / 32768.0f);
        encode();
    }
    finished = true;
}
#endif

static void *encodeThread(void *arg)
{
    (void)arg;
#ifdef __ZEPHYR__
    /*
     * Above the UI and the other OpenRTX threads (the lowest priority, no
     * time slicing), as the speech decoder's thread: there a screen redraw,
     * or any of them busy, held the encoder back until its frames came late.
     * Still below the rtx thread, which every mode sending speech raises to
     * DMR_RX_PRIORITY or above. It waits on the microphone for each frame,
     * so the threads below get the time it leaves.
     */
    k_thread_priority_set(k_current_get(), DMR_SPEECH_PRIORITY);
#endif
    silentInit();
    firInit();
#ifdef CONFIG_REMOTE_AUDIO
    if (remote) {
        encodeRemote();
        return NULL;
    }
#endif

    streamId stream = audioStream_start(micPath, micBuf, 2 * MIC_FRAME,
                                        MIC_RATE,
                                        STREAM_INPUT | BUF_CIRC_DOUBLE);
    if (stream < 0)
        return NULL;

    while (!stopRequest && audioPath_getStatus(micPath) == PATH_OPEN) {
        if (finishRequest) {
            encodeTail();
            finished = true;
            break;
        }
        dataBlock_t audio = inputStream_getData(stream);
        if (audio.data == NULL || audio.len == 0)
            break;
        /* Each block is one half of the buffer: 20 ms, one frame */
        for (size_t i = 0; i < audio.len; i++) {
            float y;
            if (!decimate(audio.data[i], &y))
                continue;
            in[inFill++] = y;
            if (inFill == FRAME_SAMPLES) {
                encode();
                inFill = 0;
            }
        }
    }

    audioStream_terminate(stream);
    /* Ended otherwise (stopped, the path taken): nothing more will come */
    finished = true;
    return NULL;
}

/** Start, for AMBE+2 (DMR, NXDN, YSF), IMBE (P25) or AMBE (D-STAR) */
static bool start(enum codec want)
{
    if (running)
        return codec == want;

#ifdef CONFIG_DV_TX
    if (want == CODEC_DSTAR) {
        if (dstarEncoder == NULL)
            dstarEncoder = mbe_ambe2400EncoderAlloc();
        if (dstarEncoder == NULL)
            return false;
        mbe_ambe2400EncoderReset(dstarEncoder);
    } else
#endif
#ifdef CONFIG_P25_TX
    if (want == CODEC_IMBE) {
        if (imbeEncoder == NULL)
            imbeEncoder = mbe_imbe4400EncoderAlloc();
        if (imbeEncoder == NULL)
            return false;
        mbe_imbe4400EncoderReset(imbeEncoder);
    } else
#endif
    {
        if (want != CODEC_AMBE2)
            return false;
        if (encoder == NULL)
            encoder = mbe_ambe2450EncoderAlloc();
        if (encoder == NULL)
            return false;
        mbe_ambe2450EncoderReset(encoder);
    }
    codec = want;
    mbe_initMbeParms(&curMp, &prevMp, &prevMpEnhanced);

    pthread_mutex_lock(&queueMutex);
    queueHead = queueCount = 0;
    pthread_mutex_unlock(&queueMutex);
    statFrames = statUnderruns = statEncodeUs = 0;
    statEncodeSum = statWaits = statConcealed = statQueueMax = 0;
    primed = false;
    lateRun = 0;
    statMicPeak = statMicSamples = 0;
    statMicSquares = 0;
    memset(agcPeaks, 0, sizeof(agcPeaks));
    agcPos = 0;
    agcGain = statGain = AGC_START;
    tailLen = 0;
    finishRequest = false;
    finished = false;
    quietKnown = false;

#ifdef CONFIG_REMOTE_AUDIO
    /* A computer's PTT: its speech, not the microphone */
    remote = remoteAudio_active();
    if (remote)
        micPath = -1;
    else
#endif
        micPath = audioPath_request(SOURCE_MIC, SINK_MCU, PRIO_TX);
#ifdef CONFIG_REMOTE_AUDIO
    if (micPath < 0 && !remote)
        return false;
#else
    if (micPath < 0)
        return false;
#endif

    stopRequest = false;
    pthread_attr_init(&attr);
#ifdef __ZEPHYR__
    pthread_attr_setstack(&attr, threadStack, THREAD_STACK);
#else
    pthread_attr_setstacksize(&attr, THREAD_STACK);
#endif
    running = pthread_create(&thread, &attr, encodeThread, NULL) == 0;
    if (!running) {
        audioPath_release(micPath);
        micPath = -1;
    }
    return running;
}

void dmrTxVoice_setMicGain(int8_t steps)
{
    static const float trim[9] = { 0.25f, 0.354f, 0.5f, 0.708f, 1.0f,
                                   1.413f, 2.0f, 2.825f, 4.0f };
    micTrim = (steps >= -4 && steps <= 4) ? trim[steps + 4] : 1.0f;
}

bool dmrTxVoice_start(void)
{
    return start(CODEC_AMBE2);
}

bool dmrTxVoice_startImbe(void)
{
    return start(CODEC_IMBE);
}

bool dmrTxVoice_startDstar(void)
{
#ifdef CONFIG_DV_TX
    return start(CODEC_DSTAR);
#else
    return false;
#endif
}

void dmrTxVoice_stop(void)
{
    if (!running)
        return;

    stopRequest = true;
    pthread_join(thread, NULL);
    running = false;
    audioPath_release(micPath);
    micPath = -1;
#ifdef CONFIG_TETRA_LOG
    /* On the rtx thread, as the modes' own lines */
    static const char *const names[] = { "ambe+2", "imbe", "dstar ambe" };
    uint32_t n = statFrames;
    tetraLog_printf(getTick(),
                    "voice tx %s: %lu frames, encode mean %lu us, max %lu "
                    "us; %lu takes before the first, %lu frames concealed, "
                    "queue up to %lu",
                    names[codec], (unsigned long)n,
                    (unsigned long)(n ? statEncodeSum / n : 0),
                    (unsigned long)statEncodeUs, (unsigned long)statWaits,
                    (unsigned long)statConcealed,
                    (unsigned long)statQueueMax);
#endif
}

/** How take() fills frames the encoder is late for */
enum late {
    LATE_POLL,    /* Not at all (P25 polls), and no prefill */
    LATE_REPEAT,  /* The last frame once, then not (D-STAR) */
    LATE_SILENCE, /* The last frame once, then DMR's silence (AMBE+2) */
};

/**
 * Take n frames from the queue; the last ones of a call are padded with
 * silence. Once the call's speech is under way, a take the encoder is late
 * for is concealed as `late` says (PREFILL_FRAMES above).
 *
 * @return false if they are not ready, nor concealed.
 */
static bool take(char *bits, size_t stride, unsigned n, enum late late)
{
    pthread_mutex_lock(&queueMutex);
    bool last = finished && quietKnown && (queueCount > 0);
    unsigned need = n;
    if (!primed && late != LATE_POLL)
        need += PREFILL_FRAMES;
    bool ready = running && ((queueCount >= need) || last);
    if (ready) {
        for (unsigned i = 0; i < n; i++) {
            if (queueCount == 0) {
                memcpy(&bits[i * stride], quietFrame, stride);
                continue;
            }
            memcpy(&bits[i * stride], queue[queueHead], stride);
            memcpy(lastBits, queue[queueHead], stride);
            queueHead = (queueHead + 1) % QUEUE_FRAMES;
            queueCount--;
        }
        primed = true;
        lateRun = 0;
    } else if (running && primed && !finished && late != LATE_POLL
               && (late == LATE_SILENCE || lateRun == 0)) {
        for (unsigned i = 0; i < n; i++, lateRun++)
            memcpy(&bits[i * stride], (lateRun == 0) ? lastBits : silentBits,
                   stride);
        statConcealed += n;
        statUnderruns++; /* Counted with the takes left silent */
        ready = true;
    } else if (!primed) {
        statWaits++;
    }
    pthread_mutex_unlock(&queueMutex);
    return ready;
}

bool dmrTxVoice_frames72(uint8_t *vch)
{
    /* Static: the rtx thread calls this, and its stack is small */
    static ambeBits bits[4];
    static dmrAmbeFrame frame;

    if (codec != CODEC_AMBE2
        || !take(bits[0], sizeof(ambeBits), 4, LATE_SILENCE)) {
        statUnderruns++;
        return false;
    }
    for (int i = 0; i < 4; i++) {
        mbe_encodeAmbe3600x2450Frame(bits[i], frame);
        dmrVoice_packFrame(frame, &vch[i * DMR_VOICE_FRAME_BITS]);
    }
    return true;
}

bool dmrTxVoice_burst(uint8_t *speech, const uint8_t *key,
                      const uint8_t *aesKey, uint32_t mi, unsigned pos,
                      uint8_t bp, const uint8_t *hbp, uint8_t hbpLen)
{
    /* Static: the rtx thread calls this, and its stack is small */
    static ambeBits bits[DMR_VOICE_FRAMES];
    static dmrAmbeFrame frames[DMR_VOICE_FRAMES];
    uint8_t aesStream[DMR_CRYPT_AES_STREAM];

    bool ready = (codec == CODEC_AMBE2)
              && take(bits[0], sizeof(ambeBits), DMR_VOICE_FRAMES,
                      LATE_SILENCE);

    if (!ready) {
        statUnderruns++;
        /* Clear calls send DMR's silence burst; encrypted ones encrypt it */
        if (key == NULL && aesKey == NULL && bp == 0 && hbpLen == 0)
            return false;
        for (int i = 0; i < DMR_VOICE_FRAMES; i++)
            memcpy(bits[i], silentBits, sizeof(ambeBits));
    }

    if (aesKey != NULL)
        dmrCrypt_aesKeystream(aesKey, mi, aesStream);

    for (int i = 0; i < DMR_VOICE_FRAMES; i++) {
        if (aesKey != NULL)
            dmrCrypt_aesFrame(aesStream, pos * DMR_VOICE_FRAMES + i, bits[i]);
        else if (key != NULL)
            dmrCrypt_frame(key, mi, pos * DMR_VOICE_FRAMES + i, bits[i]);
        else if (bp != 0)
            dmrCrypt_bpFrame(bp, bits[i]);
        else if (hbpLen != 0)
            dmrCrypt_hbpFrame(hbp, hbpLen, pos * DMR_VOICE_FRAMES + i, false,
                              bits[i]);
        mbe_encodeAmbe3600x2450Frame(bits[i], frames[i]);
    }
    dmrVoice_pack(frames, speech);
    return true;
}

bool dmrTxVoice_imbe(uint8_t *bits)
{
#ifdef CONFIG_P25_TX
    /* Static: the rtx thread calls this, and its stack is small */
    static codeBits d;
    static char fr[8][23];
    /* Codewords c0 to c7 as sent, the first bit of each in mbelib's highest
     * place (as DmrSpeech.c reads them) */
    static const uint8_t len[8] = { 23, 23, 23, 23, 15, 15, 15, 7 };

    /* P25 polls until this is false (OpMode_P25.cpp): not an underrun */
    if (!imbe || !take(d, sizeof(codeBits), 1, LATE_POLL))
        return false;
    mbe_encodeImbe7200x4400Frame(d, fr);
    unsigned k = 0;
    for (unsigned i = 0; i < 8; i++)
        for (unsigned j = 0; j < len[i]; j++, k++)
            bits[k] = (uint8_t)(fr[i][len[i] - 1 - j] & 1);
    return true;
#else
    (void)bits;
    return false;
#endif
}

bool dmrTxVoice_ambe49(uint8_t *bits, unsigned n)
{
    /* Static: the rtx thread calls this, and its stack is small */
    static ambeBits f[5];

    if (n > 5 || codec != CODEC_AMBE2
        || !take(f[0], sizeof(ambeBits), n, LATE_SILENCE)) {
        statUnderruns++;
        return false;
    }
    for (unsigned i = 0; i < n; i++)
        for (unsigned k = 0; k < sizeof(ambeBits); k++)
            bits[i * sizeof(ambeBits) + k] = (uint8_t)(f[i][k] & 1);
    return true;
}

bool dmrTxVoice_dstar(uint8_t bytes[9])
{
#ifdef CONFIG_DV_TX
    /* Static: the rtx thread calls this, and its stack is small */
    static ambeBits d;
    static char fr[4][24];

    if (codec != CODEC_DSTAR || !take(d, sizeof(ambeBits), 1, LATE_REPEAT)) {
        statUnderruns++;
        return false;
    }
    mbe_encodeAmbe3600x2400Frame(d, fr);
    /* In the receiver's bit order (DmrSpeech.c) */
    dmrSpeech_dstarPack((const char(*)[24])fr, bytes);
    return true;
#else
    (void)bytes;
    return false;
#endif
}

void dmrTxVoice_finish(const uint16_t *tones, size_t n)
{
    if (!running || finishRequest)
        return;
    if (n > ROGER_BEEP_MAX_FRAMES)
        n = ROGER_BEEP_MAX_FRAMES;
    if (n > 0)
        memcpy(tail, tones, n * sizeof(uint16_t));
    tailLen = n;
    finishRequest = true;
}

bool dmrTxVoice_drained(void)
{
    if (!running)
        return true;
    pthread_mutex_lock(&queueMutex);
    bool empty = (queueCount == 0);
    pthread_mutex_unlock(&queueMutex);
    return finished && empty;
}

void dmrTxVoice_stats(uint32_t *frames, uint32_t *underruns, uint32_t *encodeUs)
{
    *frames = statFrames;
    *underruns = statUnderruns;
    *encodeUs = statEncodeUs;
}

void dmrTxVoice_micLevel(uint32_t *peak, uint32_t *rms, uint32_t *gain)
{
    *gain = (uint32_t)(statGain + 0.5f);
    *peak = statMicPeak;
    uint32_t n = statMicSamples;
    uint64_t mean = n ? statMicSquares / n : 0;
    uint32_t r = 0;
    while ((uint64_t)(r + 1) * (r + 1) <= mean)
        r++;
    *rms = r;
}

#else  /* CONFIG_DMR_TX_VOICE */

void dmrTxVoice_finish(const uint16_t *tones, size_t n)
{
    (void)tones;
    (void)n;
}

bool dmrTxVoice_drained(void)
{
    return true;
}

void dmrTxVoice_setMicGain(int8_t steps)
{
    (void)steps;
}

bool dmrTxVoice_start(void)
{
    return false;
}

bool dmrTxVoice_startImbe(void)
{
    return false;
}

bool dmrTxVoice_startDstar(void)
{
    return false;
}

bool dmrTxVoice_ambe49(uint8_t *bits, unsigned n)
{
    (void)bits;
    (void)n;
    return false;
}

bool dmrTxVoice_dstar(uint8_t bytes[9])
{
    (void)bytes;
    return false;
}

void dmrTxVoice_stop(void)
{
}

bool dmrTxVoice_imbe(uint8_t *bits)
{
    (void)bits;
    return false;
}

bool dmrTxVoice_burst(uint8_t *speech, const uint8_t *key,
                      const uint8_t *aesKey, uint32_t mi, unsigned pos,
                      uint8_t bp, const uint8_t *hbp, uint8_t hbpLen)
{
    (void)speech;
    (void)key;
    (void)aesKey;
    (void)mi;
    (void)pos;
    (void)bp;
    (void)hbp;
    (void)hbpLen;
    return false;
}

bool dmrTxVoice_frames72(uint8_t *vch)
{
    (void)vch;
    return false;
}

void dmrTxVoice_stats(uint32_t *frames, uint32_t *underruns, uint32_t *encodeUs)
{
    *frames = *underruns = *encodeUs = 0;
}

void dmrTxVoice_micLevel(uint32_t *peak, uint32_t *rms, uint32_t *gain)
{
    *peak = *rms = *gain = 0;
}

#endif /* CONFIG_DMR_TX_VOICE */
