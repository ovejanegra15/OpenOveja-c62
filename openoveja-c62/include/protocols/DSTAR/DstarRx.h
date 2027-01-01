/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef OPENRTX_DSTAR_RX_H
#define OPENRTX_DSTAR_RX_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * D-STAR digital voice receiver: GMSK at 4800 bit/s from the 48 kHz output
 * of an FM discriminator.
 *
 *  - bits: two samples averaged (24 kHz, 5 a bit), a one bit long moving
 *    sum, the bit timing kept on the zero crossings
 *  - a transmission: a preamble, the frame sync, the radio header (660
 *    bits: scrambled, interleaved, rate 1/2 convolutional code, CRC), then
 *    voice frames of 96 bits every 20 ms: 72 bits of AMBE (3600x2400) and
 *    24 of slow data, every 21st frame's slow data the data sync. It ends
 *    with the end pattern
 *  - joined late: the data sync locks too, and the slow data carries the
 *    header again
 *  - slow data: two frames' 3 bytes (scrambled) make a 6 byte block whose
 *    first byte gives its type: 0x40 to 0x43 the 20 character message,
 *    0x50 the header
 *
 * Bits are sent first to last, each byte's lowest bit first.
 */

#define DSTAR_IN_RATE 48000
#define DSTAR_HEADER_BYTES 41
#define DSTAR_HEADER_BITS 660 /* Coded */
#define DSTAR_VOICE_BITS 72
#define DSTAR_FRAME_BITS 96
#define DSTAR_SUPERFRAME 21 /* Frames from one data sync to the next */
#define DSTAR_TEXT_LEN 20

struct dstarHeader {
    uint8_t flags[3];
    char rpt2[9]; /**< Callsigns, 8 characters and a zero */
    char rpt1[9];
    char ur[9];   /**< Who it is for: CQCQCQ, or a callsign or command */
    char my[9];   /**< Who talks */
    char sfx[5];  /**< Their suffix, 4 characters */
};

enum dstarEventType {
    DSTAR_EV_LOCK,   /**< Lock gained or lost */
    DSTAR_EV_HEADER, /**< The header, from the start or the slow data */
    DSTAR_EV_TEXT,   /**< The 20 character message, complete */
    DSTAR_EV_VOICE,  /**< A voice frame */
    DSTAR_EV_END,    /**< The end pattern, or the frames lost */
};

struct dstarEvent {
    enum dstarEventType type;
    union {
        bool locked;
        struct {
            struct dstarHeader h;
            bool late; /**< From the slow data */
        } header;
        const char *text;     /**< Printable ASCII, trailing spaces cut */
        const uint8_t *voice; /**< 72 bits, one a byte, in the order sent */
    } u;
};

typedef void (*dstarEventFn)(void *user, const struct dstarEvent *ev);

struct dstarRx {
    /* Bits */
    float pending;
    bool havePending;
    float box[5];
    unsigned boxPos;
    float sum;
    float prev; /**< Last filtered sample, DC taken off */
    float dc;
    float pos;  /**< Place in the bit, samples: decided at 5 */
    bool inverted;
    uint64_t reg; /**< Last bits, the newest lowest, as received */

    /* Frames */
    bool locked;
    bool inHeader;
    unsigned hdrCount;
    uint8_t hdr[DSTAR_HEADER_BITS];
    uint8_t frame[DSTAR_FRAME_BITS];
    unsigned frameBits;
    unsigned seq;    /**< Frame in the superframe: 0 the data sync's */
    unsigned missed; /**< Data syncs missed in a row */

    /* Slow data */
    uint8_t block[6];
    bool secondHalf;
    char text[DSTAR_TEXT_LEN + 1];
    uint8_t textHave;
    uint8_t sdHeader[45];
    unsigned sdHeaderLen;
    bool headerKnown; /**< A header given for this transmission */
    bool probing;     /**< Locked on one data sync alone (joined late):
                           silent until the next one confirms it */

    /* Statistics */
    uint32_t headers, headersBad, frames;

    dstarEventFn onEvent;
    void *user;
};

void dstarRx_init(struct dstarRx *r, dstarEventFn onEvent, void *user);

/** Forget the signal (retune); the polarity is kept */
void dstarRx_reset(struct dstarRx *r);

/**
 * Process discriminator samples, 48 kHz.
 */
void dstarRx_process(struct dstarRx *r, const int16_t *samples, unsigned n);

/**
 * Decode a radio header.
 *
 * @param bits: the 660 bits after the frame sync, in the order received.
 * @param out: the 41 bytes.
 * @return true if its CRC is right.
 */
bool dstar_decodeHeader(const uint8_t bits[DSTAR_HEADER_BITS],
                        uint8_t out[DSTAR_HEADER_BYTES]);

/**
 * Encode a radio header (tests, a transmitter): its CRC is set.
 */
void dstar_encodeHeader(uint8_t hdr[DSTAR_HEADER_BYTES],
                        uint8_t bits[DSTAR_HEADER_BITS]);

/** Read the fields of a 41 byte header */
void dstar_headerFields(const uint8_t in[DSTAR_HEADER_BYTES],
                        struct dstarHeader *h);

/** The CRC of a header's first 39 bytes, as stored in its last two */
uint16_t dstar_crc(const uint8_t *data, unsigned n);

/** The sync patterns, as received (first bit highest) */
#define DSTAR_FRAME_SYNC 0x557650u   /* 24 bits */
#define DSTAR_DATA_SYNC 0xAAB468u    /* 24 bits */
#define DSTAR_END_SYNC 0xAAAAAAAA135Eull /* 48 bits */

/** The slow data scrambler, the first 3 bytes */
extern const uint8_t dstar_scrambler[3];

#ifdef __cplusplus
}
#endif

#endif /* OPENRTX_DSTAR_RX_H */
