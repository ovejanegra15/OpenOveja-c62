/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <pthread.h>
#include <string.h>
#include "protocols/DV/DvStatus.h"

static pthread_mutex_t statusMutex = PTHREAD_MUTEX_INITIALIZER;
static struct dvStatus status;
static volatile bool stopAsked;

void dv_getStatus(struct dvStatus *out)
{
    pthread_mutex_lock(&statusMutex);
    *out = status;
    pthread_mutex_unlock(&statusMutex);
}

const struct dvCall *dv_shownCall(const struct dvStatus *s, long long now)
{
    if (s->call.stopped)
        return NULL;
    if (s->call.active)
        return &s->call;
    if (s->call.last != 0 && now - s->call.last < DV_STATUS_HANG_MS)
        return &s->call;
    return NULL;
}

bool dvStatus_stopCall(void)
{
    pthread_mutex_lock(&statusMutex);
    bool on = status.call.active && !status.call.stopped;
    if (on) {
        status.call.stopped = true;
        stopAsked = true;
    }
    pthread_mutex_unlock(&statusMutex);
    return on;
}

bool dvStatus_takeStop(void)
{
    pthread_mutex_lock(&statusMutex);
    bool asked = stopAsked;
    stopAsked = false;
    pthread_mutex_unlock(&statusMutex);
    return asked;
}

void dvStatus_reset(uint8_t mode, uint32_t hz)
{
    pthread_mutex_lock(&statusMutex);
    memset(&status, 0, sizeof(status));
    stopAsked = false;
    status.mode = mode;
    status.tunedHz = hz;
    pthread_mutex_unlock(&statusMutex);
}

void dvStatus_set(const struct dvStatus *s)
{
    pthread_mutex_lock(&statusMutex);
    status = *s;
    pthread_mutex_unlock(&statusMutex);
}
