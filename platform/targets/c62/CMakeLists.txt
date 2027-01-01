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
option(C62_BASEBAND_DUMP "Stream raw RX baseband over UART" OFF)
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
# C62_NXDN: NXDN48 receive mode ("N" under key 5): who calls whom, the RAN.
#   Receive only. OFF by default: -DC62_NXDN=ON. C62_P25: the same for P25 Phase 1 and Phase 2 (key 5, "P").
option(C62_NXDN "NXDN receive mode" OFF)
option(C62_P25 "P25 receive mode" ON)
# C62_DMR_VOICE: play the speech of DMR, NXDN and P25 calls, decoded with
#   mbelib-neo (lib/mbelib-neo). Needs room in the 1 MiB application slot:
#   if the image does not fit, build with -DC62_DMR_VOICE=OFF.
option(C62_DMR_VOICE "DMR, NXDN and P25 speech with mbelib-neo" ON)
# C62_DMR_TX: DMR transmit, in simplex: PTT in D mode sends a group call (a
#   header, voice bursts from the microphone encoded with mbelib-neo's AMBE+2
#   encoder, a terminator) to talkgroup C62_DMR_TX_TG from radio ID
#   C62_DMR_TX_SRC on colour code C62_DMR_TX_CC, at the channel's frequency
#   and power, within the frequencies set below. Needs
#   C62_DMR and C62_DMR_VOICE, else it sends silence.
option(C62_DMR_TX "DMR transmit (simplex, one talkgroup)" ON)
set(C62_DMR_TX_SRC 2143143 CACHE STRING "DMR transmit: this radio's ID")
set(C62_DMR_TX_TG 214128 CACHE STRING "DMR transmit: talkgroup called")
set(C62_DMR_TX_CC 12 CACHE STRING "DMR transmit: colour code (0 to 15)")
# The frequencies it transmits on, Hz (a VHF and a UHF range). The radio is
# rated for 137-174 MHz and 390-480 MHz. Transmit only where your licence or
# authorisation allows: the responsibility is yours. The amateur bands of
# IARU Region 1 are 144000000-146000000 and 430000000-440000000.
set(C62_DMR_TX_VHF_MIN 140000000 CACHE STRING "DMR transmit: VHF from, Hz")
set(C62_DMR_TX_VHF_MAX 174000000 CACHE STRING "DMR transmit: VHF to, Hz")
set(C62_DMR_TX_UHF_MIN 400000000 CACHE STRING "DMR transmit: UHF from, Hz")
set(C62_DMR_TX_UHF_MAX 470000000 CACHE STRING "DMR transmit: UHF to, Hz")
# C62_P25_TX: P25 Phase 1 transmit (C4FM), conventional: PTT in P mode sends
#   a group call (header, LDU1 and LDU2 in turn, a terminator) to talkgroup
#   C62_P25_TX_TG from radio ID C62_P25_TX_SRC on the NAC heard on the
#   channel, else C62_P25_TX_NAC; the speech in IMBE with C62_DMR_VOICE, else
#   silence. Within the frequencies of C62_DMR_TX_* above. Needs C62_P25,
#   C62_DMR and C62_DMR_TX. The talkgroup is 1 to 65535. Not tested on air by
#   its authors (super62): try it on a free frequency, at low power.
# C62_DMR_DATA_LOG: print on the console, in hex, what is in the data bursts
#   heard (a short message's header and blocks), to work out its format.
option(C62_DMR_DATA_LOG "Print DMR data bursts on the console" ON)
# C62_DMR_SMS: DMR short messages received (the text messages of the RT3S:
#   unconfirmed IP data to UDP port 4007, ETSI TS 102 361-1) in the message
#   inbox, Menu > Messages, in D mode. Receive only for now.
option(C62_DMR_SMS "DMR short messages (receive)" ON)
option(C62_P25_TX "P25 transmit (conventional group call)" ON)
set(C62_P25_TX_SRC 2143143 CACHE STRING "P25 transmit: this radio's ID")
set(C62_P25_TX_TG 1 CACHE STRING "P25 transmit: talkgroup called (1-65535)")
set(C62_P25_TX_NAC 0x293 CACHE STRING
    "P25 transmit: NAC when none is heard on the channel")
set(C62_REG43_SWEEP_MS 1400 CACHE STRING "REG_43 sweep dwell time, ms")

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

if(C62_DMR OR C62_NXDN OR C62_P25)
  # The three digital modes share DMR's speech glue (DmrSpeech.c: a silent
  # stub without C62_DMR_VOICE) and the receiver's state in PSRAM
  target_sources(app PRIVATE
    ${OPENRTX_ROOT}/openoveja-c62/src/protocols/DMR/DmrSpeech.c
    ${OPENRTX_ROOT}/openoveja-c62/src/protocols/DMR/DmrVoice.c
    ${OPENRTX_ROOT}/openoveja-c62/src/protocols/DMR/DmrFec.c
    ${OPENRTX_ROOT}/openoveja-c62/src/core/aes.c)
endif()
if(C62_DMR)
  target_sources(app PRIVATE
    ${OPENRTX_ROOT}/openoveja-c62/src/protocols/DMR/DmrDemod.c
    ${OPENRTX_ROOT}/openoveja-c62/src/protocols/DMR/DmrAlias.c
    ${OPENRTX_ROOT}/openoveja-c62/src/protocols/DMR/DmrLink.c
    ${OPENRTX_ROOT}/openoveja-c62/src/protocols/DMR/DmrStatus.c
    ${OPENRTX_ROOT}/openoveja-c62/src/protocols/DMR/DmrCrypt.c
    ${OPENRTX_ROOT}/openoveja-c62/src/rtx/OpMode_DMR.cpp)
  target_compile_definitions(app PRIVATE CONFIG_DMR_RX)
  if(C62_DMR_DATA_LOG)
    target_compile_definitions(app PRIVATE CONFIG_DMR_DATA_LOG)
  endif()
  if(C62_DMR_SMS)
    target_sources(app PRIVATE
      ${OPENRTX_ROOT}/openoveja-c62/src/protocols/DMR/DmrSms.c
      ${OPENRTX_ROOT}/openoveja-c62/src/protocols/DMR/DmrMessageSource.c)
    target_compile_definitions(app PRIVATE CONFIG_DMR_SMS)
  endif()
endif()
if(C62_DMR AND C62_DMR_TX)
  target_sources(app PRIVATE
    ${OPENRTX_ROOT}/openoveja-c62/src/protocols/DMR/DmrTx.c
    ${OPENRTX_ROOT}/openoveja-c62/src/protocols/DMR/DmrMod.c
    ${OPENRTX_ROOT}/openoveja-c62/src/protocols/DMR/DmrTxVoice.c)
  target_compile_definitions(app PRIVATE CONFIG_DMR_TX
    C62_DMR_TX_SRC=${C62_DMR_TX_SRC} C62_DMR_TX_TG=${C62_DMR_TX_TG}
    C62_DMR_TX_CC=${C62_DMR_TX_CC} C62_DMR_TX_TDMA_DIRECT=0
    C62_DMR_TX_VHF_MIN=${C62_DMR_TX_VHF_MIN}u C62_DMR_TX_VHF_MAX=${C62_DMR_TX_VHF_MAX}u
    C62_DMR_TX_UHF_MIN=${C62_DMR_TX_UHF_MIN}u C62_DMR_TX_UHF_MAX=${C62_DMR_TX_UHF_MAX}u)
endif()
if(C62_NXDN)
  target_sources(app PRIVATE
    ${OPENRTX_ROOT}/openoveja-c62/src/protocols/NXDN/NxdnDemod.c
    ${OPENRTX_ROOT}/openoveja-c62/src/protocols/NXDN/NxdnCoding.c
    ${OPENRTX_ROOT}/openoveja-c62/src/protocols/NXDN/NxdnLink.c
    ${OPENRTX_ROOT}/openoveja-c62/src/protocols/NXDN/NxdnStatus.c
    ${OPENRTX_ROOT}/openoveja-c62/src/protocols/NXDN/NxdnTrunk.c
    ${OPENRTX_ROOT}/openoveja-c62/src/protocols/NXDN/NxdnCrypt.c
    ${OPENRTX_ROOT}/openoveja-c62/src/rtx/OpMode_NXDN.cpp)
  target_compile_definitions(app PRIVATE CONFIG_NXDN_RX)
endif()
if(C62_P25)
  target_sources(app PRIVATE
    ${OPENRTX_ROOT}/openoveja-c62/src/protocols/P25/P25Coding.c
    ${OPENRTX_ROOT}/openoveja-c62/src/protocols/P25/P25Demod.c
    ${OPENRTX_ROOT}/openoveja-c62/src/protocols/P25/P25Link.c
    ${OPENRTX_ROOT}/openoveja-c62/src/protocols/P25/P25P2.c
    ${OPENRTX_ROOT}/openoveja-c62/src/protocols/P25/P25Status.c
    ${OPENRTX_ROOT}/openoveja-c62/src/protocols/P25/P25Trunk.c
    ${OPENRTX_ROOT}/openoveja-c62/src/protocols/P25/P25Crypt.c
    ${OPENRTX_ROOT}/openoveja-c62/src/rtx/OpMode_P25.cpp)
  target_compile_definitions(app PRIVATE CONFIG_P25_RX)
endif()
if(C62_P25 AND C62_P25_TX AND C62_DMR AND C62_DMR_TX)
  target_sources(app PRIVATE
    ${OPENRTX_ROOT}/openoveja-c62/src/protocols/P25/P25Mod.c
    ${OPENRTX_ROOT}/openoveja-c62/src/protocols/P25/P25Tx.c)
  target_compile_definitions(app PRIVATE CONFIG_P25_TX
    C62_P25_TX_TG=${C62_P25_TX_TG} C62_P25_TX_SRC=${C62_P25_TX_SRC}
    C62_P25_TX_NAC=${C62_P25_TX_NAC})
endif()
if(C62_DMR_VOICE AND (C62_DMR OR C62_NXDN OR C62_P25))
  # mbelib-neo's AMBE+2 and IMBE decoders and the FFT they use
  # (lib/mbelib-neo/README.OpenRTX): its allocations in PSRAM
  set(MBELIB_NEO ${OPENRTX_ROOT}/lib/mbelib-neo)
  set(MBELIB_SOURCES
      ${MBELIB_NEO}/src/core/mbelib.c
      ${MBELIB_NEO}/src/core/mbe_voiced.c
      ${MBELIB_NEO}/src/core/mbe_pcm_convert.c
      ${MBELIB_NEO}/src/core/mbe_adaptive.c
      ${MBELIB_NEO}/src/core/mbe_subframe.c
      ${MBELIB_NEO}/src/core/mbe_unvoiced_fft.c
      ${MBELIB_NEO}/src/core/mbe_cpu.c
      ${MBELIB_NEO}/src/ambe/ambe3600x2450.c
      ${MBELIB_NEO}/src/ambe/ambe3600x2400.c
      ${MBELIB_NEO}/src/ambe/ambe_common.c
      ${MBELIB_NEO}/src/ecc/ecc.c
      ${MBELIB_NEO}/src/ecc/ecc_const.c
      ${MBELIB_NEO}/src/ecc/ecc_soft.c
      ${MBELIB_NEO}/src/ecc/ecc_soft_search.c
      ${MBELIB_NEO}/src/imbe/imbe7200x4400.c
      ${MBELIB_NEO}/pffft/src/pffft.c
      ${MBELIB_NEO}/pffft/src/pffft_common.c
      ${MBELIB_NEO}/openrtx_alloc.c)
  # With DMR transmit, its AMBE+2 encoder too: the speech of the calls sent
  if(C62_DMR_TX AND C62_DMR)
    list(APPEND MBELIB_SOURCES
        ${MBELIB_NEO}/src/ambe/ambe3600x2450_enc.c
        ${MBELIB_NEO}/src/ambe/ambe3600x2400_enc.c
        ${MBELIB_NEO}/src/ambe/ambe_encoder.c
        ${MBELIB_NEO}/src/ambe/ambe_enc_search.c
        ${MBELIB_NEO}/src/core/mbe_encoder.c
        ${MBELIB_NEO}/src/core/mbe_speech_analysis.c
        ${MBELIB_NEO}/src/core/mbe_tone_detect.c
        ${MBELIB_NEO}/src/core/mbe_tone_fit.c)
    # With P25 transmit, the IMBE encoder too
    if(C62_P25 AND C62_P25_TX)
      list(APPEND MBELIB_SOURCES
          ${MBELIB_NEO}/src/imbe/imbe7200x4400_enc.c)
    endif()
  endif()
  # Single precision (openrtx_float.h): doubles ran in software on the
  # single-precision FPU. Not PFFFT and the allocator, which need doubles
  set(MBELIB_DOUBLE_SOURCES
      ${MBELIB_NEO}/pffft/src/pffft.c
      ${MBELIB_NEO}/pffft/src/pffft_common.c
      ${MBELIB_NEO}/openrtx_alloc.c)
  set(MBELIB_FLOAT_SOURCES ${MBELIB_SOURCES})
  list(REMOVE_ITEM MBELIB_FLOAT_SOURCES ${MBELIB_DOUBLE_SOURCES})
  set_source_files_properties(${MBELIB_FLOAT_SOURCES} PROPERTIES
    COMPILE_OPTIONS
      "-include;${MBELIB_NEO}/openrtx_float.h;-fsingle-precision-constant")
  # A library of its own, so that its options apply to its sources only,
  # with the Zephyr compiler flags, as libtetra
  add_library(mbelib_neo STATIC ${MBELIB_SOURCES})
  target_compile_options(mbelib_neo PRIVATE
    $<TARGET_PROPERTY:zephyr_interface,INTERFACE_COMPILE_OPTIONS>
    -O2 -w -include ${MBELIB_NEO}/openrtx_alloc.h
    -ffp-contract=fast -fno-math-errno)
  target_compile_definitions(mbelib_neo PRIVATE
    $<TARGET_PROPERTY:zephyr_interface,INTERFACE_COMPILE_DEFINITIONS>
    MBE_OPENRTX MBE_STATIC PFFFT_STATIC_DEFINE PFFFT_SIMD_DISABLE=1)
  target_include_directories(mbelib_neo PRIVATE
    $<TARGET_PROPERTY:zephyr_interface,INTERFACE_INCLUDE_DIRECTORIES>
    ${MBELIB_NEO}/include
    ${MBELIB_NEO}/src/internal
    ${MBELIB_NEO}/pffft/include
    ${MBELIB_NEO}/pffft/include/pffft
    ${MBELIB_NEO}/pffft/src)
  target_include_directories(mbelib_neo SYSTEM PRIVATE
    $<TARGET_PROPERTY:zephyr_interface,INTERFACE_SYSTEM_INCLUDE_DIRECTORIES>)
  target_link_libraries(app PRIVATE mbelib_neo)
  # DmrSpeech.c descrambles NXDN speech with it, also without NXDN's receiver
  if(NOT C62_NXDN)
    target_sources(app PRIVATE
      ${OPENRTX_ROOT}/openoveja-c62/src/protocols/NXDN/NxdnCrypt.c)
  endif()
  target_include_directories(app PRIVATE ${MBELIB_NEO}/include)
  target_compile_definitions(app PRIVATE MBE_STATIC CONFIG_DMR_VOICE)
  if(C62_DMR_TX AND C62_DMR)
    target_compile_definitions(mbelib_neo PRIVATE MBE_OPENRTX_ENCODER)
    target_compile_definitions(app PRIVATE CONFIG_DMR_TX_VOICE)
    # Room for the IMBE encoder as well as the AMBE+2 one
    if(C62_P25 AND C62_P25_TX)
      target_compile_definitions(mbelib_neo PRIVATE MBE_OPENRTX_ENCODER_P25)
    endif()
  endif()
endif()

message(STATUS "C62: wide RX ${C62_WIDE_RX}, TETRA ${C62_TETRA} "
               "(speech ${C62_TETRA_SPEECH}), DMR ${C62_DMR}, "
               "NXDN ${C62_NXDN}, P25 ${C62_P25} (speech ${C62_DMR_VOICE}), "
               "DMR TX ${C62_DMR_TX}, P25 TX ${C62_P25_TX}, DMR SMS ${C62_DMR_SMS}, "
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
