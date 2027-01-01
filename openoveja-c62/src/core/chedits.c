/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "hwconfig.h"
#include "core/chedits.h"

#ifdef CONFIG_CHEDITS

#include <pthread.h>
#include <string.h>
#include "core/nvmem_access.h"
#include "interfaces/delays.h"
#ifdef CONFIG_MEMCH
#include "core/memch.h"
#endif

/* The settings storage (eeep) and the id of the edits' record in it */
#define STORE_INDEX 1
#define RECORD_ID 0x0003
#define RECORD_MAGIC 0xce01
#define SAVE_DELAY_MS 5000
#define SAVE_RETRY_MS 60000

/* Fields of an edit */
#define F_USED 0x0001
#define F_RX_TONE 0x0002
#define F_TX_TONE 0x0004
#define F_RX_DCS 0x0008
#define F_TX_DCS 0x0010
#define F_RX_DCS_INV 0x0020
#define F_TX_DCS_INV 0x0040

struct edit {
    uint16_t index; /* Place in the list */
    uint16_t flags;
    uint32_t rxHz;  /* The channel's frequency, to find it again */
    uint32_t power; /* mW */
    uint8_t bandwidth;
    uint8_t rxTone;
    uint8_t txTone;
    uint8_t pad;
} __attribute__((packed));

static struct {
    uint16_t magic;
    uint16_t count;
    struct edit edits[CHEDITS_MAX];
} __attribute__((packed)) record;

static pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;
static bool dirty;          /* The edits changed since stored */
static long long changedAt; /* Last change, ms */
#ifdef CONFIG_MEMCH
static bool savedPending;   /* A saved channel to write again */
static uint16_t savedSlot;
static channel_t savedChannel;
#endif

/** The edit of a list channel, or NULL */
static struct edit *find(uint16_t index, uint32_t rxHz)
{
    for (int i = 0; i < CHEDITS_MAX; i++) {
        struct edit *e = &record.edits[i];
        if ((e->flags & F_USED) && e->index == index && e->rxHz == rxHz)
            return e;
    }
    return NULL;
}

/** Whether two channels differ in what an edit keeps */
static bool differs(const channel_t *a, const channel_t *b)
{
    return a->bandwidth != b->bandwidth || a->power != b->power
        || a->fm.rxToneEn != b->fm.rxToneEn || a->fm.rxTone != b->fm.rxTone
        || a->fm.txToneEn != b->fm.txToneEn || a->fm.txTone != b->fm.txTone
        || a->rxDcs != b->rxDcs || a->txDcs != b->txDcs
        || a->rxDcsInv != b->rxDcsInv || a->txDcsInv != b->txDcsInv;
}

void chedits_init(void)
{
    pthread_mutex_lock(&mutex);
    memset(&record, 0, sizeof(record));
    if (nvm_read(STORE_INDEX, 0, RECORD_ID, &record, sizeof(record)) < 0
        || record.magic != RECORD_MAGIC)
        memset(&record, 0, sizeof(record));
    record.magic = RECORD_MAGIC;
    dirty = false;
    pthread_mutex_unlock(&mutex);
}

void chedits_apply(uint16_t index, channel_t *ch)
{
    pthread_mutex_lock(&mutex);
    const struct edit *e = find(index, ch->rx_frequency);
    if (e != NULL) {
        ch->bandwidth = e->bandwidth;
        ch->power = e->power;
        ch->fm.rxToneEn = (e->flags & F_RX_TONE) ? 1 : 0;
        ch->fm.rxTone = e->rxTone;
        ch->fm.txToneEn = (e->flags & F_TX_TONE) ? 1 : 0;
        ch->fm.txTone = e->txTone;
        ch->rxDcs = (e->flags & F_RX_DCS) ? 1 : 0;
        ch->txDcs = (e->flags & F_TX_DCS) ? 1 : 0;
        ch->rxDcsInv = (e->flags & F_RX_DCS_INV) ? 1 : 0;
        ch->txDcsInv = (e->flags & F_TX_DCS_INV) ? 1 : 0;
    }
    pthread_mutex_unlock(&mutex);
}

void chedits_note(uint16_t index, const channel_t *base, const channel_t *ch)
{
    pthread_mutex_lock(&mutex);
    struct edit *e = find(index, base->rx_frequency);

    if (!differs(base, ch)) {
        /* Back to the list's: the edit goes */
        if (e != NULL) {
            memset(e, 0, sizeof(*e));
            dirty = true;
            changedAt = getTick();
        }
        pthread_mutex_unlock(&mutex);
        return;
    }

    if (e == NULL) {
        for (int i = 0; i < CHEDITS_MAX && e == NULL; i++)
            if (!(record.edits[i].flags & F_USED))
                e = &record.edits[i];
    }
    if (e == NULL) {
        /* Full: the channel's edit is not kept past this session */
        pthread_mutex_unlock(&mutex);
        return;
    }

    e->index = index;
    e->rxHz = base->rx_frequency;
    e->power = ch->power;
    e->bandwidth = ch->bandwidth;
    e->rxTone = ch->fm.rxTone;
    e->txTone = ch->fm.txTone;
    e->flags = F_USED | (ch->fm.rxToneEn ? F_RX_TONE : 0)
             | (ch->fm.txToneEn ? F_TX_TONE : 0) | (ch->rxDcs ? F_RX_DCS : 0)
             | (ch->txDcs ? F_TX_DCS : 0) | (ch->rxDcsInv ? F_RX_DCS_INV : 0)
             | (ch->txDcsInv ? F_TX_DCS_INV : 0);
    dirty = true;
    changedAt = getTick();
    pthread_mutex_unlock(&mutex);
}

void chedits_noteSaved(uint16_t slot, const channel_t *ch)
{
#ifdef CONFIG_MEMCH
    pthread_mutex_lock(&mutex);
    savedPending = true;
    savedSlot = slot;
    savedChannel = *ch;
    changedAt = getTick();
    pthread_mutex_unlock(&mutex);
#else
    (void)slot;
    (void)ch;
#endif
}

void chedits_task(void)
{
    pthread_mutex_lock(&mutex);
    bool due = (getTick() - changedAt) >= SAVE_DELAY_MS;
    bool write = due && dirty;
    uint16_t count = 0;
    for (int i = 0; i < CHEDITS_MAX; i++)
        if (record.edits[i].flags & F_USED)
            count++;
    record.count = count;
#ifdef CONFIG_MEMCH
    bool writeSaved = due && savedPending;
    uint16_t slot = savedSlot;
    channel_t saved = savedChannel;
    if (writeSaved)
        savedPending = false;
#endif
    pthread_mutex_unlock(&mutex);

    if (write) {
        if (nvm_write(STORE_INDEX, 0, RECORD_ID, &record, sizeof(record))
            == 0) {
            pthread_mutex_lock(&mutex);
            dirty = false;
            pthread_mutex_unlock(&mutex);
        } else {
            /* Not again at once: the flash is not to be hammered */
            pthread_mutex_lock(&mutex);
            changedAt = getTick() + SAVE_RETRY_MS - SAVE_DELAY_MS;
            pthread_mutex_unlock(&mutex);
        }
    }
#ifdef CONFIG_MEMCH
    if (writeSaved)
        memch_save(slot, &saved);
#endif
}

#else  /* CONFIG_CHEDITS */

void chedits_init(void)
{
}

void chedits_apply(uint16_t index, channel_t *ch)
{
    (void)index;
    (void)ch;
}

void chedits_note(uint16_t index, const channel_t *base, const channel_t *ch)
{
    (void)index;
    (void)base;
    (void)ch;
}

void chedits_noteSaved(uint16_t slot, const channel_t *ch)
{
    (void)slot;
    (void)ch;
}

void chedits_task(void)
{
}

#endif /* CONFIG_CHEDITS */
