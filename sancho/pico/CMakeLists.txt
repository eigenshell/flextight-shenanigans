# SPDX-License-Identifier: GPL-2.0-or-later
# Sancho's own firmware for the Pico 2 W on a BlueSCSI v2 Desktop board:
# the USB bridge (wire v1, sancho_bridge_wire.h), the Wi-Fi setup and the
# microcode step.
# Plain pico-sdk 2.2.0 (BSD-3); no BlueSCSI code.
#
#   export PATH=~/.local/opt/arm-gnu-toolchain-14.2.rel1-x86_64-arm-none-eabi/bin:$PATH
#   cmake -S sancho/pico -B /tmp/sancho-pico-build -G Ninja \
#     -DPICO_SDK_PATH=~/.local/opt/pico-sdk-2.2.0 \
#     -Dpicotool_DIR=~/.local/opt/picotool/picotool
#   cmake --build /tmp/sancho-pico-build    # -> sancho_pico.uf2
#   tools/sbtool.py flash /tmp/sancho-pico-build/sancho_pico.uf2
#
# (the build tree stays outside git: nothing ignores one in the repo)
#
# The portable setup core (sc_setup, sc_config, sc_record), the microcode
# step (sc_microcode, sc_microcode_store), libsancho's upload path
# (sc_firmware, sc_connect, sc_commands, sc_message: run unchanged over
# io_scsi_pico.c, ftio's seam on the initiator) and both pages are
# sancho/'s, libft's check and upload packets libft/core's, compiled from
# there.
cmake_minimum_required(VERSION 3.13)

set(PICO_BOARD pico2_w CACHE STRING "the board: a Pico 2 W (RP2350 + CYW43439)")
if(NOT PICO_SDK_PATH AND DEFINED ENV{PICO_SDK_PATH})
  set(PICO_SDK_PATH $ENV{PICO_SDK_PATH})
endif()
if(NOT EXISTS "${PICO_SDK_PATH}/pico_sdk_init.cmake")
  message(FATAL_ERROR "pass -DPICO_SDK_PATH=<pico-sdk 2.2.0 checkout>")
endif()
# pico_sdk_init.cmake must come before project()
include("${PICO_SDK_PATH}/pico_sdk_init.cmake")

project(sancho_pico C CXX ASM)
set(CMAKE_C_STANDARD 11)
pico_sdk_init()

if(NOT PICO_CYW43_SUPPORTED)
  message(FATAL_ERROR "Sancho needs the Wi-Fi board: -DPICO_BOARD=pico2_w")
endif()

set(SANCHO_DIR "${CMAKE_CURRENT_SOURCE_DIR}/.." CACHE PATH
  "sancho/ (sc_setup.c, sc_config.c, sc_record.c, portal/)")

set(LIBFT_CORE_DIR "${SANCHO_DIR}/../libft/core" CACHE PATH
  "libft/core/ (ft_sha256.c, ft_microcode.c, ft_upload.c)")

# The portal page and the microcode page, gzipped into C arrays at build
# time (never in git)
find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(PORTAL_PAGE_C "${CMAKE_CURRENT_BINARY_DIR}/sc_portal_page.c")
add_custom_command(
  OUTPUT ${PORTAL_PAGE_C}
  COMMAND ${Python3_EXECUTABLE} ${SANCHO_DIR}/portal/embed.py
          ${SANCHO_DIR}/portal/setup.html ${PORTAL_PAGE_C}
  DEPENDS ${SANCHO_DIR}/portal/embed.py ${SANCHO_DIR}/portal/setup.html
  COMMENT "Gzipping the Wi-Fi setup portal page"
)
set(MICROCODE_PAGE_C "${CMAKE_CURRENT_BINARY_DIR}/sc_microcode_page.c")
add_custom_command(
  OUTPUT ${MICROCODE_PAGE_C}
  COMMAND ${Python3_EXECUTABLE} ${SANCHO_DIR}/portal/embed.py
          ${SANCHO_DIR}/portal/microcode.html ${MICROCODE_PAGE_C}
          sc_microcode_page sc_microcode_page.h
  DEPENDS ${SANCHO_DIR}/portal/embed.py ${SANCHO_DIR}/portal/microcode.html
  COMMENT "Gzipping the microcode page"
)

# Sancho's version and build (SC_VERSION, SC_BUILD, SC_STAMP), stamped
# from git at every build by tools/release/release.py stamp: the same
# release.py signs into the update manifest, and HELLO's name. The file
# is rewritten only when they changed (a byproduct: ninja then rebuilds
# only when it did).
set(SC_VERSION_H "${CMAKE_CURRENT_BINARY_DIR}/sc_version.h")
add_custom_target(sancho_version
  COMMAND ${Python3_EXECUTABLE} ${SANCHO_DIR}/../tools/release/release.py
          stamp ${SC_VERSION_H}
  BYPRODUCTS ${SC_VERSION_H}
  COMMENT "Stamping Sancho's version from git"
)

# Our sources; the SCSI initiator is sc_pico_scsi.c (protocol) and
# sc_pico_scsi_bus.c (the board's pins)
set(SANCHO_PICO_SOURCES
  sc_pico_main.c
  sc_pico_bridge.c
  sc_pico_usb.c
  sc_pico_log.c
  sc_pico_flash.c
  sc_pico_wifi.c
  sc_pico_dhcp.c
  sc_pico_dns.c
  sc_pico_http.c
  sc_pico_scsi.c
  sc_pico_scsi_bus.c
  sc_pico_microcode.c
  io_scsi_pico.c
)
# sancho/'s portable units: the setup core, the microcode step, and
# libsancho's upload path (sc_firmware and what it calls), unchanged
set(SANCHO_CORE_SOURCES
  ${SANCHO_DIR}/sc_setup.c
  ${SANCHO_DIR}/sc_config.c
  ${SANCHO_DIR}/sc_record.c
  ${SANCHO_DIR}/sc_microcode.c
  ${SANCHO_DIR}/sc_microcode_store.c
  ${SANCHO_DIR}/sc_firmware.c
  ${SANCHO_DIR}/sc_commands.c
  ${SANCHO_DIR}/sc_connect.c
  ${SANCHO_DIR}/sc_message.c
)
# libft's core units those call: the microcode check and the upload's
# packets
set(LIBFT_SOURCES
  ${LIBFT_CORE_DIR}/ft.c
  ${LIBFT_CORE_DIR}/ft_sha256.c
  ${LIBFT_CORE_DIR}/ft_microcode.c
  ${LIBFT_CORE_DIR}/ft_upload.c
)

add_executable(sancho_pico
  ${SANCHO_PICO_SOURCES}
  ${SANCHO_CORE_SOURCES}
  ${LIBFT_SOURCES}
  ${PORTAL_PAGE_C}
  ${MICROCODE_PAGE_C}
)
add_dependencies(sancho_pico sancho_version)
# warnings for our files only (the SDK's and lwIP's build into the same
# target)
set_source_files_properties(${SANCHO_PICO_SOURCES} ${SANCHO_CORE_SOURCES}
  ${LIBFT_SOURCES}
  PROPERTIES COMPILE_OPTIONS "-Wall;-Wextra"
)
# this directory holds lwipopts.h and tusb_config.h, which the SDK's
# lwIP and TinyUSB look for on the include path; the build's holds
# sc_version.h
target_include_directories(sancho_pico PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}
  ${CMAKE_CURRENT_BINARY_DIR}
  ${SANCHO_DIR}
  ${LIBFT_CORE_DIR}
)
target_compile_definitions(sancho_pico PRIVATE
  # core 1 never runs: flash_safe_execute only stops core 0's interrupts
  PICO_FLASH_ASSUME_CORE1_SAFE=1
  # core 0's stack takes all of SCRATCH_Y (core 1 never runs)
  PICO_STACK_SIZE=0x1000
  # sc_say's text sits on that stack: no host paths here
  SC_MESSAGE_MAX=1024
)
target_link_libraries(sancho_pico PRIVATE
  pico_stdlib
  pico_cyw43_arch_lwip_poll
  pico_sha256
  pico_rand
  pico_unique_id
  pico_flash
  hardware_flash
  hardware_watchdog
  tinyusb_device
)
# printf goes to the log ring (sc_pico_log.c), not to a UART or USB: the
# board's GPIOs belong to the SCSI bus, USB to the bridge
pico_enable_stdio_uart(sancho_pico 0)
pico_enable_stdio_usb(sancho_pico 0)
pico_add_extra_outputs(sancho_pico)
