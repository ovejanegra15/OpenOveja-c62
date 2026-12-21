# SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
#
# SPDX-License-Identifier: GPL-3.0-or-later

#
# CMake configuration file for the Retevis C62 OpenRTX target
#
cmake_minimum_required(VERSION 3.20.0)

zephyr_compile_definitions(PSRAM_CHIP_SIZE=4) # 4MBytes PSRAM!

target_sources(app
  PRIVATE
    ${OPENRTX_ROOT}/platform/mcu/CSK6011B/drivers/delays.c

    ${OPENRTX_ROOT}/platform/drivers/GPIO/gpio_zephyr.c
    ${OPENRTX_ROOT}/platform/drivers/GPIO/gpio_bk4819.c
    ${OPENRTX_ROOT}/platform/drivers/SPI/spi_zephyr.c
    ${OPENRTX_ROOT}/platform/drivers/SPI/spi_zephyr_bus.c
    ${OPENRTX_ROOT}/platform/drivers/I2C/i2c_bitbang.c

    ${OPENRTX_ROOT}/platform/drivers/baseband/BK4819.c
    ${OPENRTX_ROOT}/platform/drivers/baseband/BK1080.c

    ${OPENRTX_ROOT}/platform/drivers/NVM/nvmem_c62.c
    ${OPENRTX_ROOT}/platform/drivers/NVM/eeep.c
    ${OPENRTX_ROOT}/platform/drivers/NVM/flash_zephyr.c
    ${OPENRTX_ROOT}/platform/drivers/stubs/cps_io_stub.c

    ${OPENRTX_ROOT}/platform/drivers/display/display_c62.c
    ${OPENRTX_ROOT}/platform/drivers/baseband/radio_C62.cpp
    ${OPENRTX_ROOT}/platform/drivers/keyboard/keyboard_c62.c
    ${OPENRTX_ROOT}/platform/drivers/audio/audio_c62.c
    ${OPENRTX_ROOT}/platform/drivers/audio/csk6_codec.c

    ${OPENRTX_ROOT}/platform/targets/c62/platform.c
    ${OPENRTX_ROOT}/platform/targets/c62/hwconfig.c
    ${OPENRTX_ROOT}/platform/targets/c62/dsp.c
    ${OPENRTX_ROOT}/platform/targets/c62/lsf.c
)

#
# Experimental RX options, set with e.g.
#   west build -b c62 -d build_c62 . -- -DC62_BASEBAND_DUMP_BAUD=2000000
# CMake caches them in the build directory: pass them again with a new value
# or use a fresh build directory to change them.
#
# C62_WIDE_RX: widest BK4819 RX channel filter in M17 mode (REG_43 0x7e28).
# C62_BASEBAND_DUMP: stream the raw 48 kHz RX audio over the console UART,
#   muting the log. See platform/drivers/audio/baseband_dump_c62.h and
#   scripts/c62_bbdump.py.
# C62_REG43_SWEEP: in M17 RX, cycle REG_43 through test values, each for
#   C62_REG43_SWEEP_MS. Use it with the dump to measure each setting.
#
option(C62_WIDE_RX "Widest BK4819 RX filter in M17 mode" ON)
option(C62_BASEBAND_DUMP "Stream raw RX baseband over UART" ON)
# C62_REMOTE: remote control over the programming cable, for automated tests
#   (scripts/c62_remote.py). The cable's TX line is the PTT pad, which
#   becomes UART RX: PTT does not work in these builds.
option(C62_REMOTE "Remote control over the programming cable (no PTT)" OFF)
# The C62 programming cables top out at 115200 baud (11.5 kB/s), far below
# the 96 kB/s of a 48 kHz s16 stream: use burst mode there. Streaming needs
# at least 1500000 baud for s16 or 921600 for 12-bit samples.
set(C62_BASEBAND_DUMP_BAUD 115200 CACHE STRING "Baseband dump baud rate")
set(C62_BASEBAND_DUMP_FORMAT 1 CACHE STRING
    "Baseband dump sample format: 1 = s16, 2 = 12-bit packed")
option(C62_BASEBAND_DUMP_BURST
       "Fill 1 MiB of PSRAM, send it, repeat (gapless at any baud rate)" ON)
option(C62_REG43_SWEEP "Cycle REG_43 test values in M17 RX" OFF)
# C62_TETRA: TETRA TMO downlink and DMO receive mode ("T" under key 5), decoded with
#   libtetra, which west fetches to modules/lib/libtetra.
option(C62_TETRA "TETRA receive mode" ON)
# C62_TETRA_IF_DC_FILTER: keep the BK4819 RX IF DC filter on in T mode (the
#   flat audio mode bypasses it). OFF to compare.
option(C62_TETRA_IF_DC_FILTER "BK4819 RX IF DC filter in TETRA mode" ON)
# C62_TETRA_SPEECH: play clear TETRA speech with OpenACELP, which west
#   fetches to modules/lib/openacelp.
option(C62_TETRA_SPEECH "TETRA speech with OpenACELP" ON)
# C62_DMR: DMR receive mode ("D" after T under key 5): who calls whom on each
#   timeslot, from the link control (openoveja-c62/include/protocols/DMR/
#   DmrLink.h), the talker alias, the colour code. Receive only: the radio
#   never transmits in this mode. The speech is not played yet.
option(C62_DMR "DMR receive mode" ON)
set(C62_REG43_SWEEP_MS 1400 CACHE STRING "REG_43 sweep dwell time, ms")

# --- Protocolos añadidos desde Super62 (DMR TX/VOICE, NXDN, P25, DV, D-STAR, YSF) ---
option(C62_NXDN "NXDN receive mode" ON)
option(C62_NXDN_TX "NXDN transmit test" OFF)
option(C62_P25 "P25 Phase 1 receive mode" ON)
option(C62_P25_TX "P25 transmit test" OFF)
set(C62_P25_TX_TG 1 CACHE STRING "P25 transmit test: talkgroup")
set(C62_P25_TX_SRC 1 CACHE STRING "P25 transmit test: this radio")
set(C62_P25_TX_NAC 0x293 CACHE STRING "P25 transmit test: NAC")
option(C62_P25_ROAM "P25 roaming between control channels" ON)
option(C62_NXDN_ROAM "NXDN roaming between control channels" ON)
option(C62_DV "D-STAR and YSF receive modes" ON)
option(C62_DV_TX "D-STAR and YSF transmit" OFF)
option(C62_DMR_TX "DMR transmit test" OFF)
option(C62_DMR_VOICE "DMR speech, with mbelib-neo" OFF)
set(C62_DMR_TX_SRC 1 CACHE STRING "DMR transmit test: this radio")
set(C62_DMR_TX_TG 1 CACHE STRING "DMR transmit test: talkgroup")

if(C62_WIDE_RX)
  target_compile_definitions(app PRIVATE C62_WIDE_RX)
endif()
if(C62_REG43_SWEEP)
  target_compile_definitions(app PRIVATE C62_REG43_SWEEP
                             C62_REG43_SWEEP_MS=${C62_REG43_SWEEP_MS})
endif()
if(C62_REMOTE AND NOT C62_BASEBAND_DUMP)
  message(FATAL_ERROR "C62_REMOTE needs C62_BASEBAND_DUMP: its replies are "
                      "dump control packets")
endif()
if(C62_REMOTE)
  target_sources(app PRIVATE ${OPENRTX_ROOT}/platform/drivers/audio/c62_remote.c)
  target_compile_definitions(app PRIVATE C62_REMOTE)
endif()
if(C62_BASEBAND_DUMP)
  target_sources(app PRIVATE
    ${OPENRTX_ROOT}/platform/drivers/audio/baseband_dump_c62.c)
  target_compile_definitions(app PRIVATE C62_BASEBAND_DUMP
    C62_BASEBAND_DUMP_BAUD=${C62_BASEBAND_DUMP_BAUD}
    C62_BASEBAND_DUMP_FORMAT=${C62_BASEBAND_DUMP_FORMAT})
  if(C62_BASEBAND_DUMP_BURST)
    target_compile_definitions(app PRIVATE C62_BASEBAND_DUMP_BURST=1)
  else()
    target_compile_definitions(app PRIVATE C62_BASEBAND_DUMP_BURST=0)
  endif()
endif()
if(C62_TETRA)
  set(C62_LIBTETRA ${WEST_TOPDIR}/modules/lib/libtetra)
  if(NOT EXISTS ${C62_LIBTETRA}/CMakeLists.txt)
    message(FATAL_ERROR "libtetra not found in ${C62_LIBTETRA}: run "
                        "'west update --group-filter +csk6', or build with "
                        "-DC62_TETRA=OFF")
  endif()
  add_subdirectory(${C62_LIBTETRA} ${CMAKE_BINARY_DIR}/libtetra)
  # Build it with the Zephyr compiler flags (CPU, FPU, ABI), without a link
  # dependency on zephyr_interface: libtetra may export its target
  target_compile_options(tetra PRIVATE
    $<TARGET_PROPERTY:zephyr_interface,INTERFACE_COMPILE_OPTIONS>)
  target_compile_definitions(tetra PRIVATE
    $<TARGET_PROPERTY:zephyr_interface,INTERFACE_COMPILE_DEFINITIONS>)
  target_include_directories(tetra PRIVATE
    $<TARGET_PROPERTY:zephyr_interface,INTERFACE_INCLUDE_DIRECTORIES>)
  target_include_directories(tetra SYSTEM PRIVATE
    $<TARGET_PROPERTY:zephyr_interface,INTERFACE_SYSTEM_INCLUDE_DIRECTORIES>)
  target_link_libraries(app PRIVATE tetra)
  target_sources(app PRIVATE
    ${OPENRTX_ROOT}/openoveja-c62/src/protocols/TETRA/TetraBurst.c
    ${OPENRTX_ROOT}/openoveja-c62/src/protocols/TETRA/TetraDemod.c
    ${OPENRTX_ROOT}/openoveja-c62/src/protocols/TETRA/TetraStatus.c
    ${OPENRTX_ROOT}/openoveja-c62/src/rtx/OpMode_TETRA.cpp)
  target_compile_definitions(app PRIVATE CONFIG_TETRA)
  if(C62_TETRA_IF_DC_FILTER)
    target_compile_definitions(app PRIVATE C62_TETRA_IF_DC_FILTER)
  endif()

  if(C62_TETRA_SPEECH)
    set(C62_OPENACELP ${WEST_TOPDIR}/modules/lib/openacelp)
    if(NOT EXISTS ${C62_OPENACELP}/src/oa_tables_tetra.c)
      message(FATAL_ERROR "OpenACELP not found in ${C62_OPENACELP}: run "
                          "'west update --group-filter +csk6', or build with "
                          "-DC62_TETRA_SPEECH=OFF")
    endif()
    target_sources(app PRIVATE
      ${C62_OPENACELP}/src/oa_dsp.c
      ${C62_OPENACELP}/src/oa_bits.c
      ${C62_OPENACELP}/src/oa_dec.c
      ${C62_OPENACELP}/src/oa_tables_tetra.c)
    target_include_directories(app PRIVATE
      ${C62_OPENACELP}/include ${C62_OPENACELP}/src)
    target_compile_definitions(app PRIVATE CONFIG_TETRA_SPEECH)
  endif()
  target_sources(app PRIVATE
    ${OPENRTX_ROOT}/openoveja-c62/src/protocols/TETRA/TetraSpeech.c)
endif()

if(C62_DMR)
  target_sources(app PRIVATE
    ${OPENRTX_ROOT}/openoveja-c62/src/protocols/DMR/DmrFec.c
    ${OPENRTX_ROOT}/openoveja-c62/src/protocols/DMR/DmrDemod.c
    ${OPENRTX_ROOT}/openoveja-c62/src/protocols/DMR/DmrAlias.c
    ${OPENRTX_ROOT}/openoveja-c62/src/protocols/DMR/DmrLink.c
    ${OPENRTX_ROOT}/openoveja-c62/src/protocols/DMR/DmrStatus.c
    ${OPENRTX_ROOT}/openoveja-c62/src/protocols/DMR/DmrVoice.c
    ${OPENRTX_ROOT}/openoveja-c62/src/protocols/DMR/DmrSpeech.c
    ${OPENRTX_ROOT}/openoveja-c62/src/protocols/DMR/DmrCrypt.c
    ${OPENRTX_ROOT}/openoveja-c62/src/protocols/NXDN/NxdnCrypt.c
    ${OPENRTX_ROOT}/openoveja-c62/src/rtx/OpMode_DMR.cpp)
    set(C62_MBELIB_NEO ${OPENRTX_ROOT}/lib/mbelib-neo)
  if(EXISTS ${C62_MBELIB_NEO}/include/mbelib-neo/mbelib.h)
    file(GLOB C62_MBELIB_SOURCES
      ${C62_MBELIB_NEO}/openrtx_alloc.c
      ${C62_MBELIB_NEO}/src/core/*.c
      ${C62_MBELIB_NEO}/src/ecc/*.c
      ${C62_MBELIB_NEO}/src/ambe/ambe3600x2450.c
      ${C62_MBELIB_NEO}/src/ambe/ambe3600x2400.c
      ${C62_MBELIB_NEO}/src/ambe/ambe_common.c
      ${C62_MBELIB_NEO}/src/imbe/*.c
      ${C62_MBELIB_NEO}/pffft/src/pffft.c
      ${C62_MBELIB_NEO}/pffft/src/pffft_common.c
    )
    list(FILTER C62_MBELIB_SOURCES EXCLUDE REGEX ".*_enc\\.c$")
    target_sources(app PRIVATE ${C62_MBELIB_SOURCES})
    set_source_files_properties(${C62_MBELIB_SOURCES} PROPERTIES
      COMPILE_OPTIONS "-include;${C62_MBELIB_NEO}/openrtx_alloc.h;-include;${C62_MBELIB_NEO}/openrtx_float.h;-fsingle-precision-constant"
    )
    set_source_files_properties(
      ${C62_MBELIB_NEO}/openrtx_alloc.c
      ${C62_MBELIB_NEO}/pffft/src/pffft.c
      ${C62_MBELIB_NEO}/pffft/src/pffft_common.c
      PROPERTIES
      COMPILE_OPTIONS "-include;${C62_MBELIB_NEO}/openrtx_alloc.h"
    )
    target_include_directories(app PRIVATE
      ${C62_MBELIB_NEO}/include
      ${C62_MBELIB_NEO}/pffft/include
      ${C62_MBELIB_NEO}/pffft/include/pffft
      ${C62_MBELIB_NEO}/src/internal
    )
    target_compile_definitions(app PRIVATE CONFIG_DMR_RX CONFIG_DMR_VOICE MBE_OPENRTX)
  else()
    target_compile_definitions(app PRIVATE CONFIG_DMR_RX)
  endif()
endif()

# --- Protocolos añadidos desde Super62: NXDN, P25, DV, D-STAR, YSF, DMR TX ---
if(C62_NXDN)
  target_sources(app PRIVATE
    ${OPENRTX_ROOT}/openoveja-c62/src/protocols/NXDN/NxdnCoding.c
    ${OPENRTX_ROOT}/openoveja-c62/src/protocols/NXDN/NxdnDemod.c
    ${OPENRTX_ROOT}/openoveja-c62/src/protocols/NXDN/NxdnLink.c
    ${OPENRTX_ROOT}/openoveja-c62/src/protocols/NXDN/NxdnStatus.c
    ${OPENRTX_ROOT}/openoveja-c62/src/protocols/NXDN/NxdnTrunk.c
    ${OPENRTX_ROOT}/openoveja-c62/src/protocols/NXDN/NxdnCrypt.c
    ${OPENRTX_ROOT}/openoveja-c62/src/rtx/OpMode_NXDN.cpp)
  target_compile_definitions(app PRIVATE CONFIG_NXDN_RX)
  if(C62_NXDN_ROAM)
    target_compile_definitions(app PRIVATE CONFIG_NXDN_ROAM)
  endif()
endif()

if(C62_P25)
  target_sources(app PRIVATE
    ${OPENRTX_ROOT}/openoveja-c62/src/protocols/P25/P25Coding.c
    ${OPENRTX_ROOT}/openoveja-c62/src/protocols/P25/P25Demod.c
    ${OPENRTX_ROOT}/openoveja-c62/src/protocols/P25/P25Link.c
    ${OPENRTX_ROOT}/openoveja-c62/src/protocols/P25/P25P2.c
    ${OPENRTX_ROOT}/openoveja-c62/src/protocols/P25/P25Status.c
    ${OPENRTX_ROOT}/openoveja-c62/src/protocols/P25/P25Trunk.c
    ${OPENRTX_ROOT}/openoveja-c62/src/rtx/OpMode_P25.cpp)
  target_compile_definitions(app PRIVATE CONFIG_P25_RX)
  if(C62_P25_ROAM)
    target_compile_definitions(app PRIVATE CONFIG_P25_ROAM)
  endif()
endif()

if(C62_DV)
  target_sources(app PRIVATE
    ${OPENRTX_ROOT}/openoveja-c62/src/protocols/conv.c
    ${OPENRTX_ROOT}/openoveja-c62/src/protocols/DSTAR/DstarRx.c
    ${OPENRTX_ROOT}/openoveja-c62/src/protocols/YSF/YsfDemod.c
    ${OPENRTX_ROOT}/openoveja-c62/src/protocols/YSF/YsfLink.c
    ${OPENRTX_ROOT}/openoveja-c62/src/protocols/DV/DvStatus.c
    ${OPENRTX_ROOT}/openoveja-c62/src/rtx/OpMode_DV.cpp)
  target_compile_definitions(app PRIVATE CONFIG_DSTAR CONFIG_YSF)
endif()

if(C62_DMR_TX)
  target_sources(app PRIVATE
    ${OPENRTX_ROOT}/openoveja-c62/src/protocols/DMR/DmrTx.c
    ${OPENRTX_ROOT}/openoveja-c62/src/protocols/DMR/DmrMod.c
    ${OPENRTX_ROOT}/openoveja-c62/src/protocols/DMR/DmrTxVoice.c)
  if(C62_NXDN AND C62_NXDN_TX)
    target_sources(app PRIVATE
      ${OPENRTX_ROOT}/openoveja-c62/src/protocols/NXDN/NxdnTx.c)
    target_compile_definitions(app PRIVATE CONFIG_NXDN_TX)
  endif()
  if(C62_DV AND C62_DV_TX)
    target_sources(app PRIVATE
      ${OPENRTX_ROOT}/openoveja-c62/src/protocols/DV/DvTx.c)
    target_compile_definitions(app PRIVATE CONFIG_DV_TX)
  endif()
  if(C62_P25 AND C62_P25_TX)
    target_sources(app PRIVATE
      ${OPENRTX_ROOT}/openoveja-c62/src/protocols/P25/P25Mod.c
      ${OPENRTX_ROOT}/openoveja-c62/src/protocols/P25/P25Tx.c)
    target_compile_definitions(app PRIVATE CONFIG_P25_TX
      C62_P25_TX_TG=${C62_P25_TX_TG} C62_P25_TX_SRC=${C62_P25_TX_SRC}
      C62_P25_TX_NAC=${C62_P25_TX_NAC})
  endif()
  target_compile_definitions(app PRIVATE CONFIG_DMR_TX
    C62_DMR_TX_SRC=${C62_DMR_TX_SRC} C62_DMR_TX_TG=${C62_DMR_TX_TG})
endif()


# C62_KEYS: a plain-text descrambler keyring (core/keyring.h), compiled into
# the firmware and loaded when a digital mode starts. Personal and local, like
# the channel list; unset means an empty keyring (every call passes through).
if(C62_KEYS)
  get_filename_component(C62_KEYS_FILE ${C62_KEYS} ABSOLUTE
                         BASE_DIR ${OPENRTX_ROOT})
  if(NOT EXISTS ${C62_KEYS_FILE})
    message(FATAL_ERROR "C62_KEYS: ${C62_KEYS_FILE} not found")
  endif()
  file(READ ${C62_KEYS_FILE} C62_KEYS_CONTENT)
else()
  set(C62_KEYS_CONTENT "")
endif()
configure_file(${OPENRTX_ROOT}/platform/targets/c62/c62_keys_gen.cpp.in
               ${CMAKE_CURRENT_BINARY_DIR}/c62_keys_gen.cpp @ONLY)
target_sources(app PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/c62_keys_gen.cpp)

target_compile_definitions(app PRIVATE CONFIG_CHLIST)

message(STATUS "C62: wide RX ${C62_WIDE_RX}, TETRA ${C62_TETRA} "
               "(speech ${C62_TETRA_SPEECH}), DMR ${C62_DMR}, "
               "NXDN ${C62_NXDN}, P25 ${C62_P25}, DV ${C62_DV}, "
               "DMR TX ${C62_DMR_TX}, DMR VOICE ${C62_DMR_VOICE}, "
               "REG_43 sweep ${C62_REG43_SWEEP}, "
               "baseband dump ${C62_BASEBAND_DUMP} "
               "(${C62_BASEBAND_DUMP_BAUD} baud, format "
               "${C62_BASEBAND_DUMP_FORMAT}, burst ${C62_BASEBAND_DUMP_BURST})")

add_subdirectory(services)
zephyr_library_link_libraries(lsf_client)
zephyr_linker_sources(DATA_SECTIONS lsf_service.ld)

target_include_directories(app
  PRIVATE
    ${OPENRTX_ROOT}/platform/targets/c62
    ${OPENRTX_ROOT}/openoveja-c62/include
)

target_compile_definitions(app PRIVATE PLATFORM_C62)

#
# DSP firmware, flashed separately at 0x100000 (dsp_firmware partition). The
# firmware does not boot without it, and it must match the audio code, so the
# build pins one image by hash: by default it is downloaded from OpenRTX's
# lsf-zephyr-sdk, or C62_DSP_FIRMWARE (CMake or environment variable) gives a
# local copy for offline builds. Either way it ends up next to zephyr.bin.
#
set(C62_DSP_FIRMWARE_URL
    "https://github.com/sp5wwp/openoveja-c62/releases/download/c62-latest/dsp_firmware.bin")
set(C62_DSP_FIRMWARE_SHA256
    "9579b617f048c646465118f6d0b9e1b765b4d7d811ff9c8649c5754fe45a8903")
set(C62_DSP_FIRMWARE_OUT ${CMAKE_BINARY_DIR}/zephyr/dsp_firmware.bin)

if(NOT DEFINED C62_DSP_FIRMWARE AND NOT DEFINED ENV{C62_DSP_FIRMWARE})
  set(C62_DSP_FIRMWARE "dsp_firmware.bin")
endif()
if(NOT DEFINED C62_DSP_FIRMWARE AND DEFINED ENV{C62_DSP_FIRMWARE})
  set(C62_DSP_FIRMWARE $ENV{C62_DSP_FIRMWARE})
endif()

# A relative path is from the OpenRTX root. Check the hash here, as a
# mismatch in file(DOWNLOAD) stops with CMake's own error.
if(C62_DSP_FIRMWARE)
  get_filename_component(c62_dsp_local "${C62_DSP_FIRMWARE}" ABSOLUTE
                         BASE_DIR "${OPENRTX_ROOT}")
  if(EXISTS "${c62_dsp_local}")
    file(SHA256 "${c62_dsp_local}" c62_dsp_local_sha256)
  endif()
  if(NOT "${c62_dsp_local_sha256}" STREQUAL "${C62_DSP_FIRMWARE_SHA256}")
    message(FATAL_ERROR "C62_DSP_FIRMWARE ${c62_dsp_local} is missing or is "
                        "not the pinned DSP firmware (sha256 "
                        "${C62_DSP_FIRMWARE_SHA256}).")
  endif()
  configure_file("${c62_dsp_local}" "${C62_DSP_FIRMWARE_OUT}" COPYONLY)
else()
  # Skipped when the file is already there with the expected hash
  file(DOWNLOAD "${C62_DSP_FIRMWARE_URL}" "${C62_DSP_FIRMWARE_OUT}"
       EXPECTED_HASH SHA256=${C62_DSP_FIRMWARE_SHA256}
       TLS_VERIFY ON
       STATUS c62_dsp_status)
  list(GET c62_dsp_status 0 c62_dsp_error)
  if(c62_dsp_error)
    list(GET c62_dsp_status 1 c62_dsp_message)
    message(FATAL_ERROR "Could not get the C62 DSP firmware from "
                        "${C62_DSP_FIRMWARE_URL} (${c62_dsp_message}). Set "
                        "C62_DSP_FIRMWARE to a local copy with sha256 "
                        "${C62_DSP_FIRMWARE_SHA256}.")
  endif()
endif()

message(STATUS "C62 DSP firmware: ${C62_DSP_FIRMWARE_OUT}, flash at 0x100000")
