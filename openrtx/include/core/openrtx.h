/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenOveja-c62 Contributors
 * 
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef OpenOveja-c62_H
#define OpenOveja-c62_H

#include <stddef.h>

/**
 * Initialisation of all the OpenOveja-c62 components, to be called before the main
 * entrypoint.
 */
void OpenOveja-c62_init();

/**
 * Entrypoint of the OpenOveja-c62 firmware.
 * This function returns only on linux emulator, when the main program terminates.
 * Return type is void* to make this function be used as a pthread thread body.
 */
void *OpenOveja-c62_run(void *arg);

#endif /* OpenOveja-c62_H */
