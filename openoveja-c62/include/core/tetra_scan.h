/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenOveja-c62 Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef TETRA_SCAN_H
#define TETRA_SCAN_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Frequency step. TETRA carriers sit on a 25 kHz raster with 12.5 kHz offsets. */
#define TETRA_SCAN_STEP_HZ      12500U
/** Maximum number of cells remembered. */
#define TETRA_SCAN_MAX_HITS     8

/** The two scan ranges, selected with the F1 and F2 keys. */
#define TETRA_SCAN_P1_START_HZ  390000000U
#define TETRA_SCAN_P1_STOP_HZ   392000000U
#define TETRA_SCAN_P2_START_HZ  420000000U
#define TETRA_SCAN_P2_STOP_HZ   423000000U

enum tetraScanState
{
    TETRA_SCAN_IDLE = 0,    /**< Not scanning                                   */
    TETRA_SCAN_SETTLE,      /**< Waiting for the radio to settle after a retune */
    TETRA_SCAN_MEASURE,     /**< Surveying: measuring the signal level          */
    TETRA_SCAN_LINGER,      /**< Verifying a candidate: waiting for TETRA sync  */
    TETRA_SCAN_FOUND        /**< Synchronised to a cell, tuned and stopped      */
};

/** Longest range supported: 3 MHz / 12.5 kHz = 240 steps, plus one. */
#define TETRA_SCAN_MAX_STEPS    256
/** Candidates verified after every survey. */
#define TETRA_SCAN_MAX_CAND     6

/** Information about a cell or direct mode channel that has been found. */
struct tetraScanHit
{
    uint32_t freq;      /**< Tuned frequency, Hz                      */
    int32_t  rssi;      /**< Signal level when found, dBm             */
    bool     dmo;       /**< Direct mode channel                      */
    bool     info;      /**< mcc, mnc and cc are valid                */
    uint16_t mcc;
    uint16_t mnc;
    uint8_t  cc;
};

/** What the scanner observes of the radio at every call to update. */
struct tetraScanObs
{
    long long now;      /**< Time, ms                                  */
    int32_t   rssi;     /**< Signal level, dBm                         */
    bool      sync;     /**< The TETRA demodulator is synchronised     */
    bool      dmo;      /**< ... to a direct mode channel              */
    bool      info;     /**< Cell identity (MCC/MNC/CC) is available   */
    uint16_t  mcc;
    uint16_t  mnc;
    uint8_t   cc;
};

/**
 * The scanner works in two phases. A survey sweeps the whole range once,
 * recording the level of every step. Then the local maxima well above the
 * noise floor are verified one by one, strongest first, by waiting for TETRA
 * synchronism. A TETRA carrier is 25 kHz wide, so the steps next to it also
 * show a strong signal: only its peak is worth verifying.
 */
struct tetraScan
{
    enum tetraScanState state;
    bool      verifying;        /**< false: survey, true: verifying candidates */
    uint8_t   range;            /**< 1 = P1, 2 = P2                        */
    uint32_t  start;            /**< First frequency of the range, Hz      */
    uint32_t  stop;             /**< Last frequency of the range, Hz       */
    uint32_t  freq;             /**< Frequency being listened to, Hz       */
    long long tState;           /**< Time the current state started, ms    */
    long long tSync;            /**< Time synchronism was first seen, ms   */
    int32_t   rssi;             /**< Level of the current step, dBm        */
    int32_t   floorDbm;         /**< Noise floor of the last survey, dBm   */
    bool      floorValid;
    uint16_t  idx;              /**< Survey: index of the current step     */
    uint16_t  numSteps;         /**< Steps in the range                    */
    int8_t    level[TETRA_SCAN_MAX_STEPS];     /**< Survey: level per step */
    uint16_t  cand[TETRA_SCAN_MAX_CAND];       /**< Candidate step indexes */
    uint8_t   numCand;
    uint8_t   candPos;          /**< Candidate being verified              */
    uint32_t  sweeps;           /**< Completed surveys                     */
    uint8_t   numHits;
    struct tetraScanHit hits[TETRA_SCAN_MAX_HITS];
};

/**
 * Start scanning a range. The radio must be retuned to *tune.
 *
 * @param range: 1 for P1 (F1 key), 2 for P2 (F2 key).
 * @param now: current time, ms.
 * @param tune: frequency to tune, Hz.
 */
void tetraScan_start(struct tetraScan *s, uint8_t range, long long now,
                     uint32_t *tune);

/** Stop scanning. The radio stays tuned where it is. */
void tetraScan_stop(struct tetraScan *s);

/**
 * Continue after a cell was found. The radio must be retuned to *tune.
 */
void tetraScan_resume(struct tetraScan *s, long long now, uint32_t *tune);

/**
 * Advance the scanner. Call it often (every few milliseconds).
 *
 * @param o: observation of the radio.
 * @param tune: frequency to tune, written only when true is returned.
 * @return true if the radio has to be retuned to *tune.
 */
bool tetraScan_update(struct tetraScan *s, const struct tetraScanObs *o,
                      uint32_t *tune);

#ifdef __cplusplus
}
#endif

#endif /* TETRA_SCAN_H */
