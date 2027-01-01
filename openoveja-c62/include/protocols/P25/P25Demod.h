/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenOveja-c62 Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef OPENRTX_P25_DEMOD_H
#define OPENRTX_P25_DEMOD_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * P25 Phase 1 physical layer receiver: C4FM at 4800 symbols/s from the
 * 48 kHz output of an FM discriminator (the radio's flat RX audio).
 *
 *  1. two samples averaged into one: 24 kHz, 5 samples per symbol
 *  2. the C4FM receive filter: the response of one symbol's integration
 *     (it undoes the transmitter's 1/sinc shaping, leaving the raised
 *     cosine, alpha 0.2) up to the signal's edge, 2880 Hz, nothing above
 *     4 kHz
 *  3. synchronisation: the frame sync, 24 symbols of +3 and -3; its best
 *     fit gives the symbol timing (to a fraction of a sample), the DC
 *     offset, the deviation and the discriminator's polarity
 *  4. symbols: one at a time from the sync on, with the DC and deviation
 *     followed from the symbols decided; the link layer (P25Link.h) says
 *     when the frame ends, its length depending on what it is. The next
 *     sync is looked for where the frame ends; a frame whose sync is not
 *     found there is taken as one anyway, up to P25_DEMOD_MISSED in a row
 *     (the link layer drops it if its NID does not decode).
 *
 * Symbols are handed over as values (P25Coding.h: +3 is +96), polarity
 * applied, the sync's 24 not included: symbol k of a frame is the k-th
 * sent from its first sync symbol, status symbols included.
 *
 * Simulcast sites send LSM (CQPSK) instead of C4FM. Through the
 * discriminator, each LSM symbol is a phase step, its frequency integrated
 * over the symbol, with spikes where the signal fades and clicks of a whole
 * turn. Each symbol is read both ways: by the C4FM filter, and integrated
 * over the symbol and decided modulo a turn. The way handed over is lsm;
 * the other one's values of the sync and NID are kept in alt, and the link
 * layer reads the NID both ways and keeps the way with fewer errors for the
 * rest of the frame (and the next ones).
 */

#define P25_DEMOD_IN_RATE 48000
#define P25_DEMOD_SPS 5
#define P25_DEMOD_TAPS 81   /* +-8 symbols */
#define P25_DEMOD_RING 1024 /* Filtered samples kept, power of two */
#define P25_DEMOD_MISSED 3  /* Frames without sync before searching again */
/** A frame of a length not known (a packet) is cut after this many
 *  symbols if no sync came */
#define P25_DEMOD_MAX_OPEN 4000
/** Symbols of a frame read the other way kept, for the NID (sync 24, NID
 *  33) */
#define P25_DEMOD_ALT 64

/** What the link layer says after each symbol */
enum p25SymAnswer {
    P25_SYM_MORE, /**< The frame goes on, its length known */
    P25_SYM_OPEN, /**< It goes on, length not known: a sync may cut it */
    P25_SYM_END,  /**< It ends with this symbol: the next sync follows */
    P25_SYM_LOST, /**< Not a frame (NID wrong): look for a sync again */
};

struct p25SyncInfo {
    bool found;     /**< Its sync was found (else where it should be) */
    float score;    /**< Sync correlation, 0 to 1 */
    float level;    /**< Outer symbol level, in input units */
    float dc;       /**< DC offset of the discriminator, input units */
    bool inverted;  /**< The discriminator's polarity is inverted */
    uint32_t index; /**< Frame count since the lock */
};

typedef void (*p25DemodSyncFn)(void *user, const struct p25SyncInfo *s);
typedef enum p25SymAnswer (*p25DemodSymbolFn)(void *user, unsigned k,
                                              int8_t value);

enum p25DemodState {
    P25_DEMOD_SEARCH, /**< No frame: looking for a sync */
    P25_DEMOD_FRAME,  /**< Handing over a frame's symbols */
    P25_DEMOD_EXPECT, /**< A frame ended: the next sync expected */
};

struct p25Demod {
    /* Decimation and filter */
    float pending;
    bool havePending;
    float in[2 * P25_DEMOD_TAPS];
    unsigned inPos;
    float ring[P25_DEMOD_RING];    /**< C4FM receive filter */
    float ringLsm[P25_DEMOD_RING]; /**< Integrated over a symbol, for LSM */
    uint32_t n;                    /**< Filtered samples so far */

    enum p25DemodState state;
    /* Sync search */
    bool candidate;
    uint32_t candidateEnd;
    float peakLevel;
    uint32_t peakAt;
    float peakScore, peakDc;
    bool peakInverted;

    /* The frame */
    double t0;       /**< Sample position of its first sync symbol */
    unsigned next;   /**< Next symbol to hand over */
    uint32_t emitAt; /**< Not before this sample */
    uint32_t expectLo, expectHi; /**< Next sync's window; Hi 0: not set */
    bool open;                   /**< Its length is not known */
    float level, dc;             /**< Of the C4FM filter */
    float levelLsm, dcLsm;       /**< Of the LSM integration */
    bool lsm;                    /**< Symbols handed over read as LSM */
    bool polarityKnown;          /**< A frame was read: inverted is right, the
                             search looks for that polarity only */
    int8_t alt[P25_DEMOD_ALT];   /**< Symbol k read the other way */
    bool inverted;
    bool syncFound;
    float syncScore;
    unsigned missed; /**< Frames in a row without their sync */
    uint32_t frames;
    float errSum;    /**< Squared symbol errors of this frame */
    unsigned errN;

    p25DemodSyncFn onSync;
    p25DemodSymbolFn onSymbol;
    void *user;
};

/**
 * Initialise.
 *
 * @param onSync: called when a frame starts.
 * @param onSymbol: called for each of its symbols after the sync.
 * @param user: passed to both.
 */
void p25Demod_init(struct p25Demod *d, p25DemodSyncFn onSync,
                   p25DemodSymbolFn onSymbol, void *user);

/**
 * Forget the signal (retune, gap in the samples).
 */
void p25Demod_reset(struct p25Demod *d);

/**
 * \brief The matched filter's taps, for the tests.
 *
 * @return P25_DEMOD_TAPS coefficients.
 */
const float *p25Demod_filterTaps(void);

/**
 * Process discriminator samples.
 *
 * @param samples: 48 kHz samples.
 * @param n: number of samples.
 */
void p25Demod_process(struct p25Demod *d, const int16_t *samples, unsigned n);

/**
 * @return true while following a signal's frames.
 */
bool p25Demod_locked(const struct p25Demod *d);

/**
 * @return the RMS distance of the current frame's symbols from the ideal
 * levels, as a fraction of the outer level.
 */
float p25Demod_frameError(const struct p25Demod *d);

#ifdef __cplusplus
}
#endif

#endif /* OPENRTX_P25_DEMOD_H */
