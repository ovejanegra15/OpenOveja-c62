/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef OPENRTX_DV_TX_H
#define OPENRTX_DV_TX_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * D-STAR and Yaesu System Fusion transmit (CONFIG_DV_TX): the bits of a
 * voice call, as the receivers (DstarRx.h, YsfLink.h) read them, and the
 * modulators that turn them into 48 kHz samples for the transmitter's
 * flat modulation input.
 *
 * D-STAR: preamble, frame sync and the radio header, then voice frames of
 * 96 bits (72 of AMBE, 24 of slow data or, every 21st frame, the data sync),
 * then the end pattern. The slow data carries a 20 character message and
 * the header again, for a receiver that joins late. GMSK, 4800 bit/s,
 * BT 0.5.
 *
 * YSF: a header frame, voice frames in V/D mode 2 (DN: five AMBE+2 frames
 * of 49 bits each, the callsigns in the data channel), then an end frame;
 * 960 bits a frame, 100 ms. C4FM, 4800 symbols/s, root raised cosine
 * (roll-off 0.2).
 */

/* ---- D-STAR ---- */

/*
 * The preamble (1010...) before the frame sync: about 100 ms, as MMDVM's TX delay,
 * not the 64 bits of the standard. The C62 puts its carrier up first, and
 * 64 bits (13 ms) were too few for a receiver to lock on before the header:
 * an SDR recording heard the header only late, from the slow data.
 */
#define DSTAR_TX_PREAMBLE_BITS 512 /**< A multiple of 64 */
#define DSTAR_TX_HEADER_BITS (DSTAR_TX_PREAMBLE_BITS + 24 + 660) /**< Preamble, sync, header */
#define DSTAR_TX_FRAME_BITS 96
#define DSTAR_TX_END_BITS (48 + 16) /**< End pattern, then a little more */

struct dstarTxCall {
    uint8_t header[41];
    char text[20];
    unsigned frame;  /**< Voice frames built */
    unsigned block;  /**< Slow data blocks built */
    uint8_t sd[6];   /**< The slow data block being sent */
};

/**
 * A call: the header's fields, space padded (8 characters, the suffix 4).
 * An empty rpt1 makes a direct (simplex) call: both repeaters "DIRECT".
 *
 * @param text: the slow data message, at most 20 characters.
 */
void dstarTx_init(struct dstarTxCall *c, const char *my, const char *sfx,
                  const char *ur, const char *rpt1, const char *rpt2,
                  const char *text);

/**
 * Preamble, frame sync and the coded header.
 *
 * @param bits: DSTAR_TX_HEADER_BITS bits, one per byte.
 * @return DSTAR_TX_HEADER_BITS.
 */
unsigned dstarTx_header(struct dstarTxCall *c, uint8_t *bits);

/**
 * The next voice frame.
 *
 * @param voice: 9 bytes of AMBE as sent, each byte's lowest bit first
 * (mbe_encodeDStarDVData()); NULL for silence.
 * @param bits: DSTAR_TX_FRAME_BITS bits.
 */
void dstarTx_frame(struct dstarTxCall *c, const uint8_t *voice,
                   uint8_t *bits);

/**
 * The end pattern.
 *
 * @param bits: DSTAR_TX_END_BITS bits.
 * @return DSTAR_TX_END_BITS.
 */
unsigned dstarTx_end(uint8_t *bits);

/** D-STAR's AMBE silence frame, 9 bytes as sent */
extern const uint8_t dstarTx_silence[9];

#define GMSK_MOD_SPS 10 /**< 4800 bit/s at 48 kHz */
#define GMSK_MOD_TAPS 25

struct gmskMod {
    float h[GMSK_MOD_TAPS];
    float gain;                     /**< Sample value at full deviation */
    int8_t hist[GMSK_MOD_TAPS - 1]; /**< Last levels of the previous bits */
};

/**
 * @param dev: sample value of a long run of ones (full deviation); its
 * sign sets the polarity.
 */
void gmskMod_init(struct gmskMod *m, float dev);

/**
 * Modulate bits, one per byte: a one is the positive deviation.
 *
 * @param out: n * GMSK_MOD_SPS samples.
 */
void gmskMod_bits(struct gmskMod *m, const uint8_t *bits, unsigned n,
                  int16_t *out);

/* ---- YSF ---- */

#define YSF_TX_FRAME_BITS 960

struct ysfTxCall {
    char dest[10]; /**< Space padded */
    char src[10];
    uint8_t dgid;
    unsigned fn; /**< Next voice frame's number, 0 to 7 */
};

void ysfTx_init(struct ysfTxCall *c, const char *dest, const char *src,
                uint8_t dgid);

/** The header frame */
void ysfTx_header(const struct ysfTxCall *c, uint8_t *bits);

/**
 * The next V/D mode 2 frame.
 *
 * @param ambe: five frames of 49 bits, one per byte, in AMBE+2's order;
 * NULL for silence.
 */
void ysfTx_voiceFrame(struct ysfTxCall *c, const uint8_t *ambe,
                      uint8_t *bits);

/** The end frame */
void ysfTx_end(const struct ysfTxCall *c, uint8_t *bits);

/** An AMBE+2 frame of silence, 49 bits */
void ysfTx_silence(uint8_t *ambe);

#define YSF_MOD_SPS 10
#define YSF_MOD_TAPS 81
#define YSF_MOD_SYMBOLS 240 /**< Each period: half a frame, 50 ms */
#define YSF_MOD_SAMPLES (YSF_MOD_SYMBOLS * YSF_MOD_SPS)

struct ysfMod {
    float h[YSF_MOD_TAPS];
    float gain;     /**< Sample value of a +3 symbol, sustained */
    int8_t hist[8]; /**< Last symbols of the previous period */
};

/** @param outer: sample value of a sustained +3 symbol */
void ysfMod_init(struct ysfMod *m, float outer);

/**
 * One 50 ms period: 240 symbols, dibits as YSF maps them (01 +3, 00 +1,
 * 10 -1, 11 -3).
 *
 * @param bits: 480 bits, one per byte.
 * @param out: YSF_MOD_SAMPLES samples.
 */
void ysfMod_period(struct ysfMod *m, const uint8_t *bits, int16_t *out);

#ifdef __cplusplus
}
#endif

#endif /* OPENRTX_DV_TX_H */
