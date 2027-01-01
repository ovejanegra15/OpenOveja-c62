/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef OPENRTX_YSF_LINK_H
#define OPENRTX_YSF_LINK_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Yaesu System Fusion link layer, receive side, from the 960 bits of a
 * frame (YsfDemod.h: the 40 sync bits first):
 *
 *  - FICH, bits 40 to 239: frame information (header, voice or end), data
 *    type and frame number. Rate 1/2, K = 5 convolutional code over four
 *    Golay(24,12) words, CRC-CCITT
 *  - payload, bits 240 to 959: five blocks of 144 bits
 *    - V/D mode 2 ("DN", what most radios send): 40 bits of data channel
 *      and 104 of voice channel each; the voice is AMBE+2, 49 bits a block,
 *      27 sent three times and 22 once
 *    - header, end, V/D mode 1 and data: 72 bits of data channel each; the
 *      header and end carry the destination and source callsigns
 *
 * Voice full rate ("VW") is not decoded: its callsigns are read, its voice
 * is not.
 */

#define YSF_FI_HEADER 0
#define YSF_FI_COMMS 1
#define YSF_FI_END 2

#define YSF_DT_VD1 0
#define YSF_DT_DATA 1
#define YSF_DT_VD2 2
#define YSF_DT_VOICE_FR 3

#define YSF_CALLSIGN_LEN 10
#define YSF_VD2_VOICE_BITS 49

struct ysfFich {
    uint8_t fi;   /**< Frame information: YSF_FI_* */
    uint8_t cs;   /**< Callsign information */
    uint8_t cm;   /**< Call mode: 0 group, 3 individual */
    uint8_t bn;   /**< Block number */
    uint8_t bt;   /**< Block total */
    uint8_t fn;   /**< Frame number, 0 to ft */
    uint8_t ft;   /**< Frame total */
    uint8_t dt;   /**< Data type: YSF_DT_* */
    uint8_t mr;   /**< Message route */
    bool dev;     /**< Narrow deviation */
    uint8_t dgid; /**< Digital group ID, 0 to 127 */
};

/**
 * Decode the FICH of a frame.
 *
 * @param bits: the 960 bits of a frame, one a byte.
 * @return true if it decoded with a good CRC.
 */
bool ysf_decodeFich(const uint8_t *bits, struct ysfFich *f);

/** Encode a FICH into bits 40 to 239 of a frame (tests, transmitters) */
void ysf_encodeFich(const struct ysfFich *f, uint8_t *bits);

/**
 * Decode the data channel of a V/D mode 2 frame: 10 bytes, dewhitened.
 * Frame 0 carries the destination callsign, frame 1 the source.
 *
 * @return true if the CRC is good.
 */
bool ysf_decodeVd2Data(const uint8_t *bits, uint8_t out[10]);
void ysf_encodeVd2Data(const uint8_t data[10], uint8_t *bits);

/**
 * Decode the 72 bit data channel (header, end, V/D mode 1, data, voice full
 * rate): 20 bytes, dewhitened. In a header or end: the destination
 * callsign, then the source.
 *
 * @return true if the CRC is good.
 */
bool ysf_decodeData20(const uint8_t *bits, uint8_t out[20]);
void ysf_encodeData20(const uint8_t data[20], uint8_t *bits);

/**
 * The voice bits of one V/D mode 2 block, in AMBE+2's order (as
 * mbe_processAmbe2450Dataf() takes them).
 *
 * @param bits: the 960 bits of a frame.
 * @param block: 0 to 4.
 * @param ambe: 49 bits, one a byte.
 * @return the repeated bits that disagreed (0 to 27).
 */
unsigned ysf_vd2Voice(const uint8_t *bits, unsigned block, uint8_t ambe[49]);
void ysf_encodeVd2Voice(const uint8_t ambe[49], unsigned block,
                        uint8_t *bits);

/** Write the sync word into bits 0 to 39 of a frame */
void ysf_encodeSync(uint8_t *bits);

/**
 * A callsign from its 10 bytes: printable characters, trailing spaces
 * and padding removed.
 */
void ysf_callsign(const uint8_t *in, char out[YSF_CALLSIGN_LEN + 1]);

#ifdef __cplusplus
}
#endif

#endif /* OPENRTX_YSF_LINK_H */
