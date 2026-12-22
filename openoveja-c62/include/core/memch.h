/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef MEMCH_H
#define MEMCH_H

#include <stdbool.h>
#include <stdint.h>
#include "core/cps.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Memory channels saved on the radio (CONFIG_MEMCH), as on the Quansheng
 * UV-K5: numbered slots that the radio fills, renames and clears itself,
 * kept in flash. Memory mode shows them after the channels of the flashed
 * channel list, which stays read only. Any mode the radio receives: the
 * frequency, transmit frequency, receive only, a name; FM also the width,
 * power and tones; DMR, NXDN and M17 also the codes of struct memchCodes,
 * which are radio-wide settings, set when the channel is chosen. The
 * multi-mode slots are after Ultra62's (ralfstingervip): a slot saved by
 * firmware before them reads as FM.
 *
 * Slots are numbered from 0 here, from 1 (M1) on the screen.
 */

/** Saved channel slots */
#define MEMCH_SLOTS 200

/** Characters of a saved channel's name */
#define MEMCH_NAME_LEN 15

/**
 * A saved channel's codes, 0 for none; else the code + 1:
 * DMR: rx the colour code received (settings.dmrColourCode), tx the one
 *   sent (dmrTxCc), txTg the talkgroup called (dmrTxTg, 0 the built-in one).
 * NXDN: rx the RAN received (nxdnRan), tx the one sent (nxdnTxRan), txTg
 *   the talkgroup called (nxdnTxTg, 0 for 1).
 * P25: txTg the talkgroup called (p25TxTg, 0 the built-in one).
 * M17: rx the CAN (settings.m17_can, 0 leaves it).
 */
struct memchCodes {
    uint8_t rx;
    uint8_t tx;
    uint32_t txTg;
};

/** @return true if the store could be read (or started empty). */
bool memch_ready(void);

/** @return true if the slot holds a channel. */
bool memch_used(uint16_t slot);

/**
 * Read a saved channel.
 *
 * @param slot: slot number.
 * @param ch: the channel, an FM channel.
 * @return false if the slot is empty.
 */
bool memch_read(uint16_t slot, channel_t *ch);

/**
 * A saved channel's codes.
 *
 * @return false if the slot is empty (codes all 0).
 */
bool memch_codes(uint16_t slot, struct memchCodes *codes);

/**
 * Save a channel to a slot, replacing what was there. A channel without a
 * name is named after its frequency. Writes the flash: takes a fraction of
 * a second.
 *
 * @param slot: slot number.
 * @param ch: the channel.
 * @param codes: its codes; NULL keeps the slot's if it holds the same mode.
 * @return 0 on success, a negative value if the mode cannot be saved or
 * the write failed.
 */
int memch_write(uint16_t slot, const channel_t *ch,
                const struct memchCodes *codes);

/** memch_write() keeping the slot's codes. */
int memch_save(uint16_t slot, const channel_t *ch);

/**
 * Rename a saved channel.
 *
 * @return 0 on success, a negative value if the slot is empty or the write
 * failed.
 */
int memch_rename(uint16_t slot, const char *name);

/**
 * Clear a slot.
 *
 * @return 0 on success, a negative value if the write failed.
 */
int memch_delete(uint16_t slot);

/** @return the number of slots in use. */
uint16_t memch_count(void);

/**
 * @param n: 0 for the first used slot, 1 for the next...
 * @return the slot of the n-th channel saved, in slot order, or -1.
 */
int memch_nth(uint16_t n);

#ifdef __cplusplus
}
#endif

#endif /* MEMCH_H */
