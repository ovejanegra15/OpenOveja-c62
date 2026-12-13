/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenOveja-c62 Contributors
 * 
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "core/openrtx.h"

#ifdef PLATFORM_MD9600
#include "interfaces/platform.h"
#include "interfaces/delays.h"
#endif

#ifdef PLATFORM_LINUX
#include "emulator/sdl_engine.h"
#endif

int main(void)
{
    // MD-9600 does not have a proper power on/off mechanism and the MCU is
    // always powered on. We thus need to place a busy wait on the power on
    // button to manage the on/off mechanism.
    // A do-while block is used to avoid re-powering on after a power off due to
    // MCU rebooting before user stops pressing the power button.
    #ifdef PLATFORM_MD9600
    do
    {
        sleepFor(1, 0);
    }
    while(!platform_pwrButtonStatus());
    #endif

    openovejac62_init();

#ifndef PLATFORM_LINUX
    openovejac62_run(NULL);
#else
    // macOS requires SDL main loop to run on the main thread.
    // Here we create a new thread for OpenOveja-c62 main program and utilize the main
    // thread for the SDL main loop.
    pthread_t openovejac62_thread;
    pthread_create(&openovejac62_thread, NULL, openovejac62_run, NULL);

    sdlEngine_run();
    pthread_join(openovejac62_thread, NULL);
#endif
}
