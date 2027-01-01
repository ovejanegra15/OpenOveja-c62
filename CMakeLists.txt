# SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
#
# SPDX-License-Identifier: GPL-3.0-or-later

cmake_minimum_required(VERSION 3.20.0)

#
# Zephyr build system imposes to have a fixed folder structure for the target-specific
# files, that is [...]/boards/ARCH/BOARDNAME because it infers the target
# architecture by looking at the name of the parent folder of the board folder.
#
# This does not make sense, because:
# 1) The folder with the target-specific files should be put anywhere, given that
#    the project using Zephyr may have its own conventions.
# 2) Inferring the target architecture only from the folder tree is an idiocy.
#
# So: to make Zephyr play happily in his sandpit without complaints, we create a
# board_root subfolder inside the build one and we copy the board-specific config
# files there from our platform/targets tree creating the necessary folder tree.
#
# NOTE: the board-specific CMakeLists.txt files have to use the ${OPENRTX_ROOT}
# variable as the base path. E.g. ${OPENRTX_ROOT}/platform/drivers/somedriver.c
#
get_filename_component(WEST_TOPDIR $ENV{ZEPHYR_BASE} DIRECTORY)

if (${BOARD} STREQUAL "ttwrplus")
    set(ARCH xtensa)
    set(CONF_FILE ${CMAKE_CURRENT_LIST_DIR}/platform/mcu/ESP32S3/zephyr.conf)

    list(APPEND ZEPHYR_EXTRA_MODULES ${WEST_TOPDIR}/modules/hal/espressif)
elseif (${BOARD} STREQUAL "c62")
    set(ARCH arm)
    set(Zephyr-sdk_DIR $ENV{ZEPHYR_16_SDK_INSTALL_DIR}/cmake/)
    set(CONF_FILE ${CMAKE_CURRENT_LIST_DIR}/platform/mcu/CSK6011B/zephyr.conf)

    list(APPEND ZEPHYR_EXTRA_MODULES ${WEST_TOPDIR}/csk)
    list(APPEND ZEPHYR_EXTRA_MODULES ${WEST_TOPDIR}/modules/hal/cmsis)
    list(APPEND ZEPHYR_EXTRA_MODULES ${WEST_TOPDIR}/modules/hal/listenai/csk6_cm33)
    list(APPEND ZEPHYR_EXTRA_MODULES ${WEST_TOPDIR}/modules/lib/af)
    list(APPEND ZEPHYR_EXTRA_MODULES ${WEST_TOPDIR}/modules/lib/freertos_shims)
    list(APPEND ZEPHYR_EXTRA_MODULES ${WEST_TOPDIR}/modules/lib/lsf)
    list(APPEND ZEPHYR_EXTRA_MODULES ${WEST_TOPDIR}/modules/lib/urpc)
endif()

#
# Create the board_root folder and the proper folder tree for the targets
#
execute_process(COMMAND ${CMAKE_COMMAND} -E copy_directory
                ${CMAKE_CURRENT_LIST_DIR}/platform/targets/${BOARD}
                ${CMAKE_CURRENT_LIST_DIR}/build/board_root/boards/${ARCH}/${BOARD})

#
# Set the BOARD_ROOT and OPENRTX_ROOT variables
#
set(BOARD_ROOT ${CMAKE_CURRENT_LIST_DIR}/build/board_root)
set(OPENRTX_ROOT ${CMAKE_CURRENT_LIST_DIR})

#
# Finally, set up the project
#
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(openrtx)

execute_process(COMMAND git describe --tags --dirty --always
                OUTPUT_VARIABLE GIT_VER_ID
                ERROR_QUIET
                OUTPUT_STRIP_TRAILING_WHITESPACE)

target_compile_definitions(app
  PRIVATE
    _GNU_SOURCE
    FONT_UBUNTU_REGULAR
    CODEC2_MODE_EN_DEFAULT=0
    FREEDV_MODE_EN_DEFAULT=0
    CODEC2_MODE_3200_EN=1
    M_PI=3.14159265358979323846f
    GIT_VERSION="${GIT_VER_ID}"
)

# Optional AES-256 key for M17 voice streams: 64 hex digits, taken from the
# M17_AES_KEY environment variable (CI secret) or from -DM17_AES_KEY=...
# Without a key the encryption code is compiled out of use and M17 behaves as
# a plain, unencrypted stream. The key is never printed.
if(NOT DEFINED M17_AES_KEY AND DEFINED ENV{M17_AES_KEY})
  set(M17_AES_KEY "$ENV{M17_AES_KEY}")
endif()
if(DEFINED M17_AES_KEY AND NOT "${M17_AES_KEY}" STREQUAL "")
  if(NOT "${M17_AES_KEY}" MATCHES "^[0-9a-fA-F]+$" OR NOT "${M17_AES_KEY}" MATCHES "^................................................................$")
    message(FATAL_ERROR "M17_AES_KEY must be exactly 64 hexadecimal digits (256 bits)")
  endif()
  target_compile_definitions(app PRIVATE
    M17_AES_KEY_HEX="${M17_AES_KEY}")
  message(STATUS "M17: AES-256 encryption ENABLED")
else()
  message(STATUS "M17: AES-256 encryption disabled (no M17_AES_KEY)")
endif()

target_include_directories(app
  PRIVATE

    openoveja-c62/include
    platform

    subprojects/codec2
    subprojects/codec2/src

    lib/minmea/include
    lib/qdec/include
    lib/QRCode/include
)

target_sources(app
  PRIVATE

    openoveja-c62/src/main.c
    openoveja-c62/src/core/state.c
    openoveja-c62/src/core/threads.c
    openoveja-c62/src/core/battery.c
    openoveja-c62/src/core/graphics.c
    openoveja-c62/src/core/input.c
    openoveja-c62/src/core/utils.c
    openoveja-c62/src/core/queue.c
    openoveja-c62/src/core/chan.c
    openoveja-c62/src/core/gps.c
    openoveja-c62/src/core/dsp.cpp
    openoveja-c62/src/core/cps.c
    openoveja-c62/src/core/crc.c
    openoveja-c62/src/core/datetime.c
    openoveja-c62/src/core/openrtx.c
    openoveja-c62/src/core/audio_codec.c
    openoveja-c62/src/core/codec2_pool.c
    openoveja-c62/src/core/messages.c
    openoveja-c62/src/core/notify_tone.c
    openoveja-c62/src/core/tetra_scan.c
    openoveja-c62/src/core/audio_stream.c
    openoveja-c62/src/core/audio_path.cpp
    openoveja-c62/src/core/data_conversion.c
    openoveja-c62/src/core/memory_profiling.cpp
    openoveja-c62/src/core/voicePrompts.c
    openoveja-c62/src/core/voicePromptUtils.c
    openoveja-c62/src/core/voicePromptData.S
    openoveja-c62/src/core/nvmem_access.c
    openoveja-c62/src/core/chlist.c
    openoveja-c62/src/core/keyring.c
    openoveja-c62/src/rtx/rtx.cpp
    openoveja-c62/src/rtx/OpMode_FM.cpp
    openoveja-c62/src/rtx/OpMode_M17.cpp
    openoveja-c62/src/protocols/M17/DSP.cpp
    openoveja-c62/src/protocols/M17/Golay.cpp
    openoveja-c62/src/protocols/M17/Callsign.cpp
    openoveja-c62/src/protocols/M17/Crypto.cpp
    openoveja-c62/src/protocols/M17/SmsPacket.cpp
    openoveja-c62/src/protocols/M17/PacketFramer.cpp
    openoveja-c62/src/protocols/M17/PacketDeframer.cpp
    openoveja-c62/src/protocols/M17/MessageSource.cpp
    openoveja-c62/src/protocols/M17/MetaText.cpp
    openoveja-c62/src/protocols/M17/Modulator.cpp
    openoveja-c62/src/protocols/M17/Demodulator.cpp
    openoveja-c62/src/protocols/M17/FrameEncoder.cpp
    openoveja-c62/src/protocols/M17/FrameDecoder.cpp
    openoveja-c62/src/protocols/M17/LinkSetupFrame.cpp

    openoveja-c62/src/ui/default/ui.c
    openoveja-c62/src/ui/default/ui_main.c
    openoveja-c62/src/ui/default/ui_menu.c
    openoveja-c62/src/ui/default/ui_messages.c
    openoveja-c62/src/ui/default/ui_strings.c

    subprojects/codec2/src/dump.c
    subprojects/codec2/src/lpc.c
    subprojects/codec2/src/nlp.c
    subprojects/codec2/src/phase.c
    subprojects/codec2/src/quantise.c
    subprojects/codec2/src/postfilter.c
    subprojects/codec2/src/codec2.c
    subprojects/codec2/src/codec2_fft.c
    subprojects/codec2/src/lsp.c
    subprojects/codec2/src/sine.c
    subprojects/codec2/src/interp.c
    subprojects/codec2/src/kiss_fft.c
    subprojects/codec2/src/kiss_fftr.c
    subprojects/codec2/src/newamp1.c
    subprojects/codec2/src/codebook.c
    subprojects/codec2/src/codebookd.c
    subprojects/codec2/src/pack.c
    subprojects/codec2/src/codebooknewamp1.c
    subprojects/codec2/src/codebooknewamp1_energy.c

    lib/minmea/minmea.c
    lib/QRCode/qrcode.c
)

# Codec2 allocates from a pool of its own (core/codec2_pool.h)
if (${BOARD} STREQUAL "c62")
    get_target_property(APP_SOURCES app SOURCES)
    list(FILTER APP_SOURCES INCLUDE REGEX "subprojects/codec2/src/")
    set_source_files_properties(${APP_SOURCES} PROPERTIES COMPILE_OPTIONS
        "-include;${CMAKE_CURRENT_LIST_DIR}/openoveja-c62/include/core/codec2_pool_alloc.h")
endif()





