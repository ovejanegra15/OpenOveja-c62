/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenOveja-c62 Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef OPENRTX_DMR_ALIAS_H
#define OPENRTX_DMR_ALIAS_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * DMR talker alias (ETSI TS 102 361-2, 7.2.18 and 7.2.19): the talking
 * radio's name or callsign, sent in the embedded link control of its voice
 * superframes as a header (FLCO 4) and up to three blocks (FLCO 5 to 7),
 * feature set 0. The header gives the format and the length:
 *
 *  - 7 bit: 7 bit characters from the header's 8th data bit
 *  - ISO 8 bit, UTF-8: bytes from the header's second byte
 *  - UTF-16 (big endian): 16 bit units from the same place
 *
 * Only printable ASCII is kept: other characters become '?'.
 */

#define DMR_ALIAS_LEN 32 /**< Text kept, with its terminating zero */

#define DMR_FLCO_ALIAS_HEADER 4
#define DMR_FLCO_ALIAS_BLOCK3 7

struct dmrAlias {
    uint8_t data[4][7]; /**< Header and blocks, the 7 bytes after the FID */
    uint8_t have;       /**< Bit n: data[n] received */
    uint8_t format;     /**< From the header: 0 7 bit, 1 ISO, 2 UTF-8,
                             3 UTF-16 */
    uint8_t length;     /**< Characters (bytes for UTF-8) */
    bool done;          /**< The text was handed over */
};

/**
 * Forget the alias (a call ended or started).
 */
void dmrAlias_reset(struct dmrAlias *a);

/**
 * Take a link control.
 *
 * @param a: alias being received.
 * @param lc: a decoded link control, 9 bytes.
 * @param out: the text, when complete.
 * @return true when this link control completed the alias (once per
 * alias); false otherwise, also for a link control that is no alias.
 */
bool dmrAlias_take(struct dmrAlias *a, const uint8_t lc[9],
                   char out[DMR_ALIAS_LEN]);

/**
 * @return true if the link control (9 bytes) is a talker alias header or
 * block.
 */
bool dmrAlias_isAlias(const uint8_t lc[9]);

#ifdef __cplusplus
}
#endif

#endif /* OPENRTX_DMR_ALIAS_H */
