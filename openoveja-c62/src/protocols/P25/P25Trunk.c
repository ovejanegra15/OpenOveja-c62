/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenOveja-c62 Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <string.h>
#include "protocols/P25/P25Trunk.h"

/**
 * A field of a trunking block taken as one 96-bit number, the first byte
 * the most significant: width bits from bit shift up (OP25's shifts).
 */
static uint32_t field(const uint8_t b[12], unsigned shift, unsigned width)
{
    uint32_t v = 0;
    for (unsigned i = 0; i < width; i++) {
        unsigned bit = shift + width - 1 - i; /* From the LSB of byte 11 */
        unsigned byte = 11 - bit / 8;
        v = (v << 1) | ((b[byte] >> (bit % 8)) & 1);
    }
    return v;
}

/** opts: the service options, -1 if the message has none */
static void grantOf(struct p25Tsbk *m, bool group, int opts, uint16_t ch,
                    uint32_t dst, uint32_t src)
{
    if (m->nGrants >= 2)
        return;
    struct p25Grant *g = &m->grant[m->nGrants++];
    g->group = group;
    g->optsKnown = (opts >= 0);
    g->opts = (opts >= 0) ? (uint8_t)opts : 0;
    g->channel = ch;
    g->dst = dst;
    g->src = src;
}

/** Transmit offset of an IDEN_UP_VU or IDEN_UP_TDMA: sign bit 13, 1 for
 *  above, in spacings */
static int32_t offsetVu(uint32_t raw, uint32_t spacingHz)
{
    int32_t n = (int32_t)(raw & 0x1FFF);
    if ((raw & 0x2000) == 0)
        n = -n;
    return n * (int32_t)spacingHz;
}

bool p25Trunk_parseTsbk(const uint8_t tsbk[12], struct p25Tsbk *out)
{
    memset(out, 0, sizeof(*out));
    /* A protected (encrypted) block says nothing readable */
    if (tsbk[0] & 0x40)
        return false;
    out->opcode = tsbk[0] & 0x3F;
    out->mfid = tsbk[1];
    const uint8_t *b = tsbk;
    bool std = (out->mfid == 0x00 || out->mfid == 0x01);
    bool mot = (out->mfid == P25_MFID_MOTOROLA);

    switch (out->opcode) {
        case P25_TSBK_GRP_V_CH_GRANT:
            if (!std)
                return false;
            grantOf(out, true, (uint8_t)field(b, 72, 8),
                    (uint16_t)field(b, 56, 16), field(b, 40, 16),
                    field(b, 16, 24));
            return true;

        case P25_TSBK_GRP_V_CH_GRANT_UPDT:
            if (mot) {
                /* A patch (supergroup) grant */
                grantOf(out, true, -1, (uint16_t)field(b, 56, 16),
                        field(b, 40, 16), field(b, 16, 24));
                return true;
            }
            if (!std)
                return false;
            grantOf(out, true, -1, (uint16_t)field(b, 64, 16), field(b, 48, 16),
                    0);
            if (field(b, 16, 16) != 0
                && (field(b, 32, 16) != field(b, 64, 16)
                    || field(b, 16, 16) != field(b, 48, 16)))
                grantOf(out, true, -1, (uint16_t)field(b, 32, 16),
                        field(b, 16, 16), 0);
            return true;

        case P25_TSBK_GRP_V_CH_GRANT_UPDT_EXP:
            if (mot) {
                grantOf(out, true, -1, (uint16_t)field(b, 64, 16),
                        field(b, 48, 16), 0);
                if (field(b, 16, 16) != 0
                    && (field(b, 32, 16) != field(b, 64, 16)
                        || field(b, 16, 16) != field(b, 48, 16)))
                    grantOf(out, true, -1, (uint16_t)field(b, 32, 16),
                            field(b, 16, 16), 0);
                return true;
            }
            if (!std)
                return false;
            /* The channel the site transmits on */
            grantOf(out, true, (uint8_t)field(b, 72, 8),
                    (uint16_t)field(b, 48, 16), field(b, 16, 16), 0);
            return true;

        case P25_TSBK_UU_V_CH_GRANT:
        case P25_TSBK_UU_V_CH_GRANT_UPDT:
            if (!std)
                return false;
            grantOf(out, false, -1, (uint16_t)field(b, 64, 16),
                    field(b, 40, 24), field(b, 16, 24));
            return true;

        case P25_TSBK_TDMA_SYNC_BCST:
            return std;

        case P25_TSBK_IDEN_UP_TDMA: {
            if (!std)
                return false;
            static const uint8_t slots[16] = { 1, 1, 1, 2, 4, 2, 2, 2,
                                               2, 2, 2, 2, 2, 2, 2, 2 };
            out->band = (uint8_t)field(b, 76, 4);
            struct p25Band *bd = &out->bandInfo;
            bd->valid = true;
            bd->slots = slots[field(b, 72, 4)];
            bd->spacingHz = field(b, 48, 10) * 125;
            bd->txOffsetHz = offsetVu(field(b, 58, 14), bd->spacingHz);
            bd->baseHz = field(b, 16, 32) * 5;
            return true;
        }

        case P25_TSBK_IDEN_UP_VU: {
            out->band = (uint8_t)field(b, 76, 4);
            struct p25Band *bd = &out->bandInfo;
            bd->valid = true;
            bd->slots = 1;
            bd->spacingHz = field(b, 48, 10) * 125;
            bd->txOffsetHz = offsetVu(field(b, 58, 14), bd->spacingHz);
            bd->baseHz = field(b, 16, 32) * 5;
            return true;
        }

        case P25_TSBK_IDEN_UP: {
            out->band = (uint8_t)field(b, 76, 4);
            struct p25Band *bd = &out->bandInfo;
            bd->valid = true;
            bd->slots = 1;
            bd->spacingHz = field(b, 48, 10) * 125;
            uint32_t off = field(b, 58, 9);
            int32_t n = (int32_t)(off & 0xFF);
            if ((off & 0x100) == 0)
                n = -n;
            bd->txOffsetHz = n * 250000;
            bd->baseHz = field(b, 16, 32) * 5;
            return true;
        }

        case P25_TSBK_RFSS_STS_BCST:
            out->sysid = (uint16_t)field(b, 56, 12);
            out->rfss = (uint8_t)field(b, 48, 8);
            out->site = (uint8_t)field(b, 40, 8);
            out->ccChannel = (uint16_t)field(b, 24, 16);
            return true;

        case P25_TSBK_NET_STS_BCST:
            out->wacn = field(b, 52, 20);
            out->sysid = (uint16_t)field(b, 40, 12);
            out->ccChannel = (uint16_t)field(b, 24, 16);
            return true;

        case P25_TSBK_ADJ_STS_BCST:
            out->sysid = (uint16_t)field(b, 56, 12);
            out->rfss = (uint8_t)field(b, 48, 8);
            out->site = (uint8_t)field(b, 40, 8);
            out->ccChannel = (uint16_t)field(b, 24, 16);
            return true;

        case P25_TSBK_SCCB:
            out->rfss = (uint8_t)field(b, 72, 8);
            out->site = (uint8_t)field(b, 64, 8);
            out->ccChannel = (uint16_t)field(b, 48, 16);
            out->ccChannel2 = (uint16_t)field(b, 24, 16);
            return true;

        default:
            return false;
    }
}

void p25Trunk_init(struct p25Trunk *t, uint32_t hz)
{
    bool same = (hz != 0 && hz == t->ccHz);
    if (same) {
        p25Trunk_moveCc(t, hz);
        t->netKnown = false;
        t->wacn = 0;
        return;
    }
    memset(t, 0, sizeof(*t));
    t->ccHz = hz;
}

void p25Trunk_moveCc(struct p25Trunk *t, uint32_t hz)
{
    struct p25Band band[P25_TRUNK_BANDS];
    uint32_t encTg[P25_TRUNK_ENC_TGS];
    struct p25Site sites[P25_TRUNK_SITES];
    uint8_t nEncTg = (t->nEncTg <= P25_TRUNK_ENC_TGS) ? t->nEncTg : 0;
    uint8_t nSites = (t->nSites <= P25_TRUNK_SITES) ? t->nSites : 0;
    bool netKnown = t->netKnown;
    uint32_t wacn = t->wacn;
    uint16_t sysid = t->sysid;
    bool tdmaSite = t->tdmaSite;
    uint8_t (*tgFlags)(uint32_t) = t->tgFlags;
    bool listedOnly = t->listedOnly;
    bool tdmaOk = t->tdmaOk;
    memcpy(band, t->band, sizeof(band));
    memcpy(encTg, t->encTg, sizeof(encTg));
    memcpy(sites, t->sites, sizeof(sites));

    memset(t, 0, sizeof(*t));
    t->ccHz = hz;
    memcpy(t->band, band, sizeof(band));
    memcpy(t->encTg, encTg, sizeof(encTg));
    memcpy(t->sites, sites, sizeof(sites));
    t->nEncTg = nEncTg;
    t->nSites = nSites;
    t->netKnown = netKnown;
    t->wacn = wacn;
    t->sysid = sysid;
    t->tdmaSite = tdmaSite;
    t->tgFlags = tgFlags;
    t->listedOnly = listedOnly;
    t->tdmaOk = tdmaOk;
}

uint32_t p25Trunk_channelHz(const struct p25Trunk *t, uint16_t channel,
                            uint8_t *slot)
{
    const struct p25Band *b = &t->band[channel >> 12];
    uint16_t n = channel & 0xFFF;
    if (slot != NULL)
        *slot = 0xFF;
    if (!b->valid || b->baseHz == 0)
        return 0;
    if (b->slots > 1) {
        if (slot != NULL)
            *slot = (uint8_t)(n % b->slots);
        n = (uint16_t)(n / b->slots);
    }
    return b->baseHz + b->spacingHz * n;
}

static bool skipped(struct p25Trunk *t, uint32_t dst, long long now)
{
    if (!t->skipOn)
        return false;
    if (now - t->skipLast > P25_TRUNK_SKIP_MS) {
        t->skipOn = false;
        return false;
    }
    if (dst != t->skipDst)
        return false;
    t->skipLast = now;
    return true;
}

/**
 * A talkgroup's grants with service options say whether it is encrypted;
 * an update (none) takes what the last one said
 */
static void encryption(struct p25Trunk *t, struct p25Grant *g)
{
    if (!g->group)
        return;
    unsigned i = 0;
    while (i < t->nEncTg && t->encTg[i] != g->dst)
        i++;
    bool listed = (i < t->nEncTg);

    if (!g->optsKnown) {
        if (listed)
            g->opts |= 0x40;
        return;
    }
    if (listed) { /* Out of the list, back in front if still encrypted */
        memmove(&t->encTg[i], &t->encTg[i + 1],
                (t->nEncTg - i - 1) * sizeof(t->encTg[0]));
        t->nEncTg--;
    }
    if (!(g->opts & 0x40))
        return;
    if (t->nEncTg == P25_TRUNK_ENC_TGS)
        t->nEncTg--; /* The oldest goes */
    memmove(&t->encTg[1], &t->encTg[0], t->nEncTg * sizeof(t->encTg[0]));
    t->encTg[0] = g->dst;
    t->nEncTg++;
}

void p25Trunk_noteEncryption(struct p25Trunk *t, uint32_t tg, bool encrypted)
{
    struct p25Grant g;
    memset(&g, 0, sizeof(g));
    g.group = true;
    g.optsKnown = true;
    g.opts = encrypted ? 0x40 : 0;
    g.dst = tg;
    encryption(t, &g);
}

/** Remember another site's control channel, or another of this site's */
static void noteSite(struct p25Trunk *t, uint16_t channel, uint16_t sysid,
                     uint8_t rfss, uint8_t site, bool own, long long now)
{
    if (channel == 0)
        return;
    unsigned i = 0;
    while (i < t->nSites && t->sites[i].channel != channel)
        i++;
    if (i == t->nSites) {
        if (t->nSites < P25_TRUNK_SITES) {
            t->nSites++;
        } else { /* The oldest goes */
            i = 0;
            for (unsigned j = 1; j < P25_TRUNK_SITES; j++)
                if (t->sites[j].last < t->sites[i].last)
                    i = j;
        }
    }
    t->sites[i].channel = channel;
    t->sites[i].sysid = sysid;
    t->sites[i].rfss = rfss;
    t->sites[i].site = site;
    t->sites[i].own = own;
    t->sites[i].last = now;
}

unsigned p25Trunk_sites(const struct p25Trunk *t, uint32_t *hz, unsigned max)
{
    unsigned n = 0;
    bool taken[P25_TRUNK_SITES] = { false };
    for (unsigned pass = 0; pass < 2; pass++) {
        for (;;) {
            int best = -1;
            for (unsigned i = 0; i < t->nSites; i++) {
                if (taken[i] || t->sites[i].own != (pass == 0))
                    continue;
                if (best < 0 || t->sites[i].last > t->sites[best].last)
                    best = (int)i;
            }
            if (best < 0)
                break;
            taken[best] = true;
            uint8_t slot;
            uint32_t f = p25Trunk_channelHz(t, t->sites[best].channel, &slot);
            if (f == 0 || f == t->ccHz || slot != 0xFF || n >= max)
                continue;
            bool dup = false;
            for (unsigned k = 0; k < n; k++)
                dup |= (hz[k] == f);
            if (!dup)
                hz[n++] = f;
        }
    }
    return n;
}

/** What a trunking block says of the system, wherever it is heard */
static bool learn(struct p25Trunk *t, const struct p25Tsbk *m, long long now)
{
    switch (m->opcode) {
        case P25_TSBK_IDEN_UP:
        case P25_TSBK_IDEN_UP_VU:
        case P25_TSBK_IDEN_UP_TDMA:
            if (m->nGrants == 0 && m->bandInfo.valid) {
                t->band[m->band & 0xF] = m->bandInfo;
                if (m->bandInfo.slots > 1)
                    t->tdmaSite = true;
            }
            return true;
        case P25_TSBK_TDMA_SYNC_BCST:
            t->tdmaSite = true;
            return true;
        case P25_TSBK_RFSS_STS_BCST:
            if (t->away)
                return true; /* The voice channel's site is the same */
            t->siteKnown = true;
            t->sysid = m->sysid;
            t->rfss = m->rfss;
            t->site = m->site;
            return true;
        case P25_TSBK_NET_STS_BCST:
            t->netKnown = true;
            t->wacn = m->wacn;
            t->sysid = m->sysid;
            return true;
        case P25_TSBK_ADJ_STS_BCST:
            noteSite(t, m->ccChannel, m->sysid, m->rfss, m->site, false, now);
            return true;
        case P25_TSBK_SCCB:
            noteSite(t, m->ccChannel, t->sysid, m->rfss, m->site, true, now);
            noteSite(t, m->ccChannel2, t->sysid, m->rfss, m->site, true, now);
            return true;
        default:
            return false;
    }
}

/** A talkgroup's flags from the caller, 0 for a unit */
static uint8_t flagsOf(const struct p25Trunk *t, const struct p25Grant *g)
{
    return (g->group && t->tgFlags != NULL) ? t->tgFlags(g->dst) : 0;
}

/** Whether a grant's call is one to follow, by the list and settings */
static bool wanted(struct p25Trunk *t, const struct p25Grant *g,
                   bool hideEncrypted, long long now)
{
    uint8_t f = flagsOf(t, g);
    if (f & P25_TG_SKIP)
        return false;
    if (t->listedOnly && !(f & P25_TG_LISTED))
        return false;
    if (skipped(t, g->dst, now))
        return false;
    if (hideEncrypted && (g->opts & 0x40)) {
        t->skipOn = true;
        t->skipDst = g->dst;
        t->skipLast = now;
        return false;
    }
    return true;
}

/** Start following a grant */
static void startFollow(struct p25Trunk *t, const struct p25Grant *g,
                        uint32_t hz, uint8_t slot, long long now)
{
    t->away = true;
    t->trafficHz = hz;
    t->trafficTdma = (slot != 0xFF);
    t->trafficSlot = (slot != 0xFF) ? slot : 0;
    t->call = *g;
    t->tunedAt = now;
    t->lastLock = 0;
    t->lastVoice = 0;
    t->endedAt = 0;
    t->locked = false;
    t->everLocked = false;
    t->why = NULL;
}

enum p25TrunkAction p25Trunk_voiceChannel(struct p25Trunk *t,
                                          const struct p25Tsbk *m,
                                          bool hideEncrypted, long long now)
{
    if (learn(t, m, now) || !t->away)
        return P25_TRUNK_STAY;
    unsigned current = flagsOf(t, &t->call) & P25_TG_PRIORITY;
    for (uint8_t i = 0; i < m->nGrants; i++) {
        struct p25Grant grant = m->grant[i];
        struct p25Grant *g = &grant;
        if (!g->group || g->dst == t->call.dst)
            continue;
        encryption(t, g);
        if (flagsOf(t, g) & P25_TG_ENC)
            g->opts |= 0x40;
        unsigned prio = flagsOf(t, g) & P25_TG_PRIORITY;
        if (prio <= current || !wanted(t, g, hideEncrypted, now))
            continue;
        uint8_t slot;
        uint32_t hz = p25Trunk_channelHz(t, g->channel, &slot);
        if (hz == 0 || (slot != 0xFF && (!t->tdmaOk || !t->netKnown)))
            continue;
        startFollow(t, g, hz, slot, now);
        t->preempted = true;
        return P25_TRUNK_FOLLOW;
    }
    return P25_TRUNK_STAY;
}

enum p25TrunkAction p25Trunk_control(struct p25Trunk *t,
                                     const struct p25Tsbk *m, uint16_t nac,
                                     bool follow, bool hideEncrypted,
                                     long long now)
{
    if (t->away)
        return P25_TRUNK_STAY;
    t->ccSeen = true;
    t->lastTsbk = now;
    t->nac = nac;
    if (learn(t, m, now))
        return P25_TRUNK_STAY;

    for (uint8_t i = 0; i < m->nGrants; i++) {
        struct p25Grant grant = m->grant[i];
        struct p25Grant *g = &grant;
        encryption(t, g);
        if (flagsOf(t, g) & P25_TG_ENC)
            g->opts |= 0x40;
        uint8_t slot;
        uint32_t hz = p25Trunk_channelHz(t, g->channel, &slot);
        if (hz == 0)
            continue;
        if (slot != 0xFF) {
            /* Phase 2: named; followed when the receiver can */
            t->tdma.grant = *g;
            t->tdma.hz = hz;
            t->tdma.slot = slot;
            t->tdma.at = now;
            if (!t->tdmaOk || !t->netKnown)
                continue;
        }
        if (!follow || !wanted(t, g, hideEncrypted, now))
            continue;
        if (hz == t->ccHz)
            continue;
        startFollow(t, g, hz, slot, now);
        t->preempted = false;
        return P25_TRUNK_FOLLOW;
    }
    return P25_TRUNK_STAY;
}

void p25Trunk_traffic(struct p25Trunk *t, bool locked, bool voice, bool ended,
                      long long now)
{
    if (!t->away)
        return;
    t->locked = locked;
    if (locked) {
        t->lastLock = now;
        t->everLocked = true;
    }
    if (voice) {
        t->lastVoice = now;
        t->endedAt = 0;
    }
    if (ended && t->endedAt == 0)
        t->endedAt = now;
}

static enum p25TrunkAction goBack(struct p25Trunk *t, const char *why)
{
    t->away = false;
    t->why = why;
    return P25_TRUNK_RETURN;
}

enum p25TrunkAction p25Trunk_tick(struct p25Trunk *t, long long now)
{
    if (!t->away)
        return P25_TRUNK_STAY;
    if (!t->everLocked) {
        if (now - t->tunedAt > P25_TRUNK_ACQUIRE_MS)
            return goBack(t, "no signal on the voice channel");
        return P25_TRUNK_STAY;
    }
    long long lostMs = t->trafficTdma ? P25_TRUNK_LOST_TDMA_MS :
                                        P25_TRUNK_LOST_MS;
    if (!t->locked && now - t->lastLock > lostMs)
        return goBack(t, "signal lost");
    if (t->endedAt != 0 && now - t->endedAt > P25_TRUNK_END_MS)
        return goBack(t, "call ended");
    long long since = (t->lastVoice != 0) ? t->lastVoice : t->tunedAt;
    if (now - since > P25_TRUNK_HANG_MS)
        return goBack(t, "no voice");
    if (now - t->tunedAt > P25_TRUNK_MAX_MS)
        return goBack(t, "too long");
    return P25_TRUNK_STAY;
}

enum p25TrunkAction p25Trunk_leave(struct p25Trunk *t, long long now)
{
    if (!t->away)
        return P25_TRUNK_STAY;
    t->skipOn = true;
    t->skipDst = t->call.dst;
    t->skipLast = now;
    return goBack(t, "call left");
}

uint32_t p25Trunk_target(const struct p25Trunk *t)
{
    return t->away ? t->trafficHz : t->ccHz;
}
