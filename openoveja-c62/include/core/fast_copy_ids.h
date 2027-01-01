/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef FAST_COPY_IDS_H
#define FAST_COPY_IDS_H

#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include "core/settings.h"
#include "rtx/rtx.h"
#ifdef CONFIG_DMR_RX
#include "protocols/DMR/DmrStatus.h"
#endif
#ifdef CONFIG_NXDN_RX
#include "protocols/NXDN/NxdnStatus.h"
#endif
#ifdef CONFIG_P25_RX
#include "protocols/P25/P25Status.h"
#endif

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Fast copy in a digital mode (core/fast_copy.h): once the frequency is
 * found, the radio tunes there in the mode and reads what the other radio
 * sends: the DMR colour code, NXDN RAN or P25 NAC, and the call's
 * talkgroup (or unit called) and talking radio. Calls hidden by the
 * filters count too: the status keeps the last one heard (heard).
 */

struct fastCopyIds {
    bool codeKnown; /**< code is known */
    uint16_t code;  /**< DMR colour code, NXDN RAN or P25 NAC */
    bool dstKnown;  /**< group and dst are known */
    bool group;     /**< dst is a talkgroup (else a unit called) */
    uint32_t dst;   /**< Talkgroup or unit called */
    bool srcKnown;  /**< src is known */
    uint32_t src;   /**< The talking radio */
};

#ifdef CONFIG_DMR_RX
/**
 * What a DMR status says, if it is of hz.
 *
 * @param s: the status (dmr_getStatus()).
 * @param hz: the frequency the copy tuned to.
 * @param out: what is known, all false if the status is of another one.
 */
static inline void fastCopyIds_dmr(const struct dmrStatus *s, uint32_t hz,
                                   struct fastCopyIds *out)
{
    memset(out, 0, sizeof(*out));
    if (s->tunedHz != hz)
        return;
    out->codeKnown = s->ccKnown;
    out->code = s->colourCode;
    if (s->heardKnown) {
        out->dstKnown = out->srcKnown = true;
        out->group = s->heard.group;
        out->dst = s->heard.dst;
        out->src = s->heard.src;
    }
}
#endif

#ifdef CONFIG_NXDN_RX
/** As fastCopyIds_dmr(), of an NXDN status (code: the RAN) */
static inline void fastCopyIds_nxdn(const struct nxdnStatus *s, uint32_t hz,
                                    struct fastCopyIds *out)
{
    memset(out, 0, sizeof(*out));
    if (s->tunedHz != hz)
        return;
    out->codeKnown = s->ranKnown;
    out->code = s->ran;
    if (s->heardKnown) {
        out->dstKnown = out->srcKnown = true;
        out->group = s->heard.group;
        out->dst = s->heard.dst;
        out->src = s->heard.src;
        if (!out->codeKnown && s->heard.ranKnown) {
            out->codeKnown = true;
            out->code = s->heard.ran;
        }
    }
}
#endif

#ifdef CONFIG_P25_RX
/** As fastCopyIds_dmr(), of a P25 status (code: the NAC) */
static inline void fastCopyIds_p25(const struct p25Status *s, uint32_t hz,
                                   struct fastCopyIds *out)
{
    memset(out, 0, sizeof(*out));
    if (s->tunedHz != hz)
        return;
    out->codeKnown = s->nacKnown;
    out->code = s->nac;
    if (s->heardKnown) {
        out->dstKnown = s->heard.ids || s->heard.dstKnown;
        out->group = s->heard.group;
        out->dst = s->heard.dst;
        out->srcKnown = s->heard.ids;
        out->src = s->heard.src;
        /* A call is only decoded with its NAC */
        if (!out->codeKnown) {
            out->codeKnown = true;
            out->code = s->heard.nac;
        }
    }
}
#endif

/**
 * Keep what was read, on green: DMR's colour code as the one shown and the
 * one sent, and a talkgroup as the one called; NXDN's RAN and talkgroup
 * the same way. P25 has nothing to set: its NAC and talkgroup are shown
 * only. A unit called is not a talkgroup, so it is not kept.
 *
 * @param s: the settings to change.
 * @param mode: OPMODE_DMR, _NXDN or _P25.
 * @param ids: what was read.
 * @return true if a setting changed (the filters then go to the receiver).
 */
static inline bool fastCopyIds_keep(settings_t *s, uint8_t mode,
                                    const struct fastCopyIds *ids)
{
    bool changed = false;
    (void)s;
    (void)ids;
#ifdef CONFIG_DMR_RX
    if (mode == OPMODE_DMR) {
        if (ids->codeKnown && ids->code < 16) {
            s->dmrColourCode = (uint8_t)(ids->code + 1);
            s->dmrTxCc = (uint8_t)(ids->code + 1);
            changed = true;
        }
        if (ids->dstKnown && ids->group && ids->dst != 0) {
            s->dmrTxTg = ids->dst;
            changed = true;
        }
    }
#endif
#ifdef CONFIG_NXDN_RX
    if (mode == OPMODE_NXDN) {
        if (ids->codeKnown && ids->code < 64) {
            s->nxdnRan = (uint8_t)(ids->code + 1);
            s->nxdnTxRan = (uint8_t)(ids->code + 1);
            changed = true;
        }
        if (ids->dstKnown && ids->group && ids->dst != 0
            && ids->dst <= 0xFFFF) {
            s->nxdnTxTg = (uint16_t)ids->dst;
            changed = true;
        }
    }
#endif
#ifdef CONFIG_P25_RX
    if (mode == OPMODE_P25) {
        if (ids->dstKnown && ids->group && ids->dst != 0
            && ids->dst <= 0xFFFF) {
            s->p25TxTg = (uint16_t)ids->dst;
            changed = true;
        }
    }
#endif
    (void)mode;
    return changed;
}

#ifdef __cplusplus
}
#endif

#endif /* FAST_COPY_IDS_H */
