/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 * 
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef THREADS_H
#define THREADS_H

#include <stddef.h>

/**
 * Threads' stack sizes
 */
#if defined(PLATFORM_C62)
/*
 * The C62 screens measure and format text in nested helpers (TETRA idle,
 * call and log screens): newlib's snprintf alone takes about 1 KB.
 */
#define UI_THREAD_STKSIZE     6144
#else
#define UI_THREAD_STKSIZE     2048
#endif
#if defined(PLATFORM_C62) && defined(CONFIG_TETRA)
/*
 * The TETRA mode decodes in the rtx thread: libtetra needs up to about 1.5
 * KB (Viterbi, MAC, SDS), plus the event callback and newlib's snprintf.
 * Measured on the radio (debug console "th"): 3552 of 4096 bytes used after
 * a few minutes on a busy network. The stack is malloc'd, without a guard.
 */
#define RTX_THREAD_STKSIZE    6144
#elif defined(PLATFORM_C62)
#define RTX_THREAD_STKSIZE    1024
#else
#define RTX_THREAD_STKSIZE    512
#endif
#define CODEC2_THREAD_STKSIZE 16384
#define AUDIO_THREAD_STKSIZE  512

/**
 * Thread priority levels, UNIX-like: lower level, higher thread priority
 */
#ifdef _MIOSIX
#define THREAD_PRIO_RT      0
#define THREAD_PRIO_HIGH    1
#define THREAD_PRIO_NORMAL  2
#define THREAD_PRIO_LOW     3
#endif

/**
 * Spawn all the threads for the various functionalities.
 */
void create_threads();

#endif /* THREADS_H */
