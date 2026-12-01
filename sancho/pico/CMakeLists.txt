# SPDX-License-Identifier: GPL-2.0-or-later
# Sancho's own firmware for the Pico 2 W on a BlueSCSI v2 Desktop board,
# two images:
#   sancho_pico         the server (the Pico port, Parts C-F): Sancho
#                       standalone. Wi-Fi, HTTPS with the page inside, the
#                       API and its queue (the executor on core 1), the
#                       scanner over the board's initiator; the USB port
#                       prints the log.
#   sancho_pico_bridge  the USB bridge (wire v1, sancho_bridge_wire.h),
#                       the Wi-Fi setup and the microcode step, one core
# Plain pico-sdk 2.2.0 (BSD-3); no BlueSCSI code.
#
#   make -C quixote                         # the page's ftweb.wasm first
#   export PATH=~/.local/opt/arm-gnu-toolchain-14.2.rel1-x86_64-arm-none-eabi/bin:$PATH
#   cmake -S sancho/pico -B /tmp/sancho-pico-build -G Ninja \
#     -DPICO_SDK_PATH=~/.local/opt/pico-sdk-2.2.0 \
#     -Dpicotool_DIR=~/.local/opt/picotool/lib/cmake/picotool
#   cmake --build /tmp/sancho-pico-build    # -> sancho_pico.uf2
#   # BOOTSEL held while plugging in, then:
#   ~/.local/opt/picotool/picotool/picotool load -x \
#     /tmp/sancho-pico-build/sancho_pico.uf2
#
# (the build tree stays outside git: nothing ignores one in the repo)
#
# The portable units (sancho/core/, api/, setup/: libsancho, the setup
# core, the microcode step) and the pages are sancho/'s and quixote/'s,
# libft's units libft/'s, compiled from there.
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
  "sancho/ (its components: core/, api/, setup/ with portal/)")
# sancho's components the firmware builds on (sancho/test/layering.sh)
set(SANCHO_INCLUDE_DIRS
  ${SANCHO_DIR}/core
  ${SANCHO_DIR}/api
  ${SANCHO_DIR}/setup
)

set(LIBFT_CORE_DIR "${SANCHO_DIR}/../libft/core" CACHE PATH
  "libft/core/ (ft_sha256.c, ft_microcode.c, ft_upload.c)")

# The portal page and the microcode page, gzipped into C arrays at build
# time (never in git)
find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(PORTAL_PAGE_C "${CMAKE_CURRENT_BINARY_DIR}/sc_portal_page.c")
add_custom_command(
  OUTPUT ${PORTAL_PAGE_C}
  COMMAND ${Python3_EXECUTABLE} ${SANCHO_DIR}/setup/portal/embed.py
          ${SANCHO_DIR}/setup/portal/setup.html ${PORTAL_PAGE_C}
  DEPENDS ${SANCHO_DIR}/setup/portal/embed.py
          ${SANCHO_DIR}/setup/portal/setup.html
  COMMENT "Gzipping the Wi-Fi setup portal page"
)
set(MICROCODE_PAGE_C "${CMAKE_CURRENT_BINARY_DIR}/sc_microcode_page.c")
add_custom_command(
  OUTPUT ${MICROCODE_PAGE_C}
  COMMAND ${Python3_EXECUTABLE} ${SANCHO_DIR}/setup/portal/embed.py
          ${SANCHO_DIR}/setup/portal/microcode.html ${MICROCODE_PAGE_C}
          sc_microcode_page sc_microcode_page.h
  DEPENDS ${SANCHO_DIR}/setup/portal/embed.py
          ${SANCHO_DIR}/setup/portal/microcode.html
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

# ---- the bridge firmware (sancho_pico_bridge): the USB bridge, the
# Wi-Fi setup and the microcode step, one core (Q5: it goes once the
# server firmware works on the scanner)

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
# sancho/'s portable units: setup/ (the setup core, the microcode step)
# and core/'s upload path (sc_firmware and what it calls), unchanged
set(SANCHO_CORE_SOURCES
  ${SANCHO_DIR}/setup/sc_setup.c
  ${SANCHO_DIR}/setup/sc_config.c
  ${SANCHO_DIR}/setup/sc_record.c
  ${SANCHO_DIR}/setup/sc_microcode.c
  ${SANCHO_DIR}/setup/sc_microcode_store.c
  ${SANCHO_DIR}/core/sc_firmware.c
  ${SANCHO_DIR}/core/sc_commands.c
  ${SANCHO_DIR}/core/sc_connect.c
  ${SANCHO_DIR}/core/sc_message.c
)
# libft's core units those call: the microcode check and the upload's
# packets
set(LIBFT_SOURCES
  ${LIBFT_CORE_DIR}/ft.c
  ${LIBFT_CORE_DIR}/ft_sha256.c
  ${LIBFT_CORE_DIR}/ft_microcode.c
  ${LIBFT_CORE_DIR}/ft_upload.c
)

add_executable(sancho_pico_bridge
  ${SANCHO_PICO_SOURCES}
  ${SANCHO_CORE_SOURCES}
  ${LIBFT_SOURCES}
  ${PORTAL_PAGE_C}
  ${MICROCODE_PAGE_C}
)
add_dependencies(sancho_pico_bridge sancho_version)
# this directory holds lwipopts.h and tusb_config.h, which the SDK's
# lwIP and TinyUSB look for on the include path; the build's holds
# sc_version.h
target_include_directories(sancho_pico_bridge PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}
  ${CMAKE_CURRENT_BINARY_DIR}
  ${SANCHO_INCLUDE_DIRS}
  ${SANCHO_DIR}/../ftio
  ${LIBFT_CORE_DIR}
)
target_compile_definitions(sancho_pico_bridge PRIVATE
  # core 1 never runs: flash_safe_execute only stops core 0's interrupts
  PICO_FLASH_ASSUME_CORE1_SAFE=1
  # core 0's stack takes all of SCRATCH_Y (core 1 never runs)
  PICO_STACK_SIZE=0x1000
  # sc_say's text sits on that stack: no host paths here
  SC_MESSAGE_MAX=1024
)
target_link_libraries(sancho_pico_bridge PRIVATE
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
pico_enable_stdio_uart(sancho_pico_bridge 0)
pico_enable_stdio_usb(sancho_pico_bridge 0)
pico_add_extra_outputs(sancho_pico_bridge)

# ---- the server firmware (sancho_pico): Sancho standalone (the Pico
# port, Parts C-F). Core 0: USB's log, Wi-Fi, HTTPS, the API; core 1:
# the queue's executor. The page inside the image.

# the page's folder (quixote/www, with ftweb.wasm built: make -C quixote)
set(PAGE_DIR "${SANCHO_DIR}/../quixote/www" CACHE PATH
  "the page's files, embedded gzipped into the server firmware")
# the gzipped page's budget (the update spec's 1.75 MB slot holds the
# firmware and the page)
set(PAGE_BUDGET 819200 CACHE STRING "the gzipped page's bytes at most")
# the image must end below the store (sc_pico_flash.h: 0x3A0000)
set(IMAGE_MAX 3801088)

# ftweb.wasm made (again) from the engine's sources before the page is
# embedded: a stale one lacks what the page's newer JS calls. make does
# nothing when it is current.
find_program(MAKE_PROGRAM NAMES make gmake REQUIRED)
add_custom_target(sancho_page_wasm
  COMMAND ${MAKE_PROGRAM} -s -C ${SANCHO_DIR}/../quixote/engine www
  COMMENT "Making the page's ftweb.wasm (quixote/engine)"
)
file(GLOB PAGE_FILES CONFIGURE_DEPENDS "${PAGE_DIR}/*")
set(PAGE_C "${CMAKE_CURRENT_BINARY_DIR}/sc_pico_page.c")
add_custom_command(
  OUTPUT ${PAGE_C}
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/embed_page.py
          ${PAGE_DIR} ${PAGE_C} --max ${PAGE_BUDGET}
  DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/embed_page.py ${PAGE_FILES}
          sancho_page_wasm
  COMMENT "Gzipping the page into the server firmware"
)

set(SERVER_SOURCES
  sc_pico_server_main.c
  sc_pico_runtime.c
  sc_thread_pico.c
  sc_pico_sancho.c
  sc_pico_server.c
  sc_pico_tls.c
  sc_pico_store.c
  sc_pico_platform.c
  sc_pico_scanner.c
  sc_pico_usb.c
  sc_pico_log.c
  sc_pico_flash.c
  sc_pico_wifi.c
  sc_pico_dhcp.c
  sc_pico_dns.c
  sc_pico_http.c
  sc_pico_scsi.c
  sc_pico_scsi_bus.c
  io_scsi_pico.c
)
# libsancho whole, core/ and api/ (posix/'s pthreads seam is
# sc_thread_pico.c here), the setup core, the scanner section; ftwebd's
# outputs (the data ring and the progress lines: stdio only)
set(SERVER_SANCHO_SOURCES
  ${SANCHO_DIR}/core/sc_connect.c
  ${SANCHO_DIR}/core/sc_commands.c
  ${SANCHO_DIR}/core/sc_firmware.c
  ${SANCHO_DIR}/core/sc_message.c
  ${SANCHO_DIR}/core/sc_motion.c
  ${SANCHO_DIR}/core/sc_stream.c
  ${SANCHO_DIR}/core/sc_scan.c
  ${SANCHO_DIR}/core/sc_run.c
  ${SANCHO_DIR}/core/sc_safety.c
  ${SANCHO_DIR}/core/sc_window.c
  ${SANCHO_DIR}/core/sc_holder_code.c
  ${SANCHO_DIR}/core/sc_task.c
  ${SANCHO_DIR}/core/sc_queue.c
  ${SANCHO_DIR}/core/sc_ledger.c
  ${SANCHO_DIR}/core/sc_session.c
  ${SANCHO_DIR}/core/sc_focusmap.c
  ${SANCHO_DIR}/core/sc_data.c
  ${SANCHO_DIR}/api/sc_http.c
  ${SANCHO_DIR}/api/sc_ws.c
  ${SANCHO_DIR}/api/sc_body.c
  ${SANCHO_DIR}/api/sc_api_reply.c
  ${SANCHO_DIR}/api/sc_api.c
  ${SANCHO_DIR}/api/sc_api_socket.c
  ${SANCHO_DIR}/api/sc_events.c
  ${SANCHO_DIR}/api/sc_caps.c
  ${SANCHO_DIR}/api/sc_conn.c
  ${SANCHO_DIR}/setup/sc_setup.c
  ${SANCHO_DIR}/setup/sc_config.c
  ${SANCHO_DIR}/setup/sc_record.c
  ${SANCHO_DIR}/setup/sc_microcode_store.c
  ${SANCHO_DIR}/server/outputs.c
)
# libft's scanner tier, and the lens and Dmax parsers check_file runs
set(LIBFT_DIR "${SANCHO_DIR}/../libft")
set(SERVER_LIBFT_SOURCES
  ${LIBFT_DIR}/core/ft.c
  ${LIBFT_DIR}/core/ft_endian.c
  ${LIBFT_DIR}/core/ft_focus.c
  ${LIBFT_DIR}/core/ft_geom.c
  ${LIBFT_DIR}/core/ft_plan.c
  ${LIBFT_DIR}/core/ft_preview.c
  ${LIBFT_DIR}/core/ft_upload.c
  ${LIBFT_DIR}/core/ft_focusmap.c
  ${LIBFT_DIR}/core/ft_companding.c
  ${LIBFT_DIR}/core/ft_holder_code.c
  ${LIBFT_DIR}/core/ft_holder.c
  ${LIBFT_DIR}/core/ft_sha256.c
  ${LIBFT_DIR}/core/ft_microcode.c
  ${LIBFT_DIR}/core/ft_progress.c
  ${LIBFT_DIR}/core/ft_focus_text.c
  ${LIBFT_DIR}/core/ft_text.c
  ${LIBFT_DIR}/science/ft_dmax_text.c
  ${LIBFT_DIR}/science/ft_dmax_cal.c
  ${LIBFT_DIR}/science/ft_noise_model.c
)

add_executable(sancho_pico
  ${SERVER_SOURCES}
  ${SERVER_SANCHO_SOURCES}
  ${SERVER_LIBFT_SOURCES}
  ${PORTAL_PAGE_C}
  ${PAGE_C}
  # the certificate writer's subjectAltName (mbedTLS 3.6 moved it here;
  # the SDK's list predates that)
  ${PICO_SDK_PATH}/lib/mbedtls/library/x509write.c
)
add_dependencies(sancho_pico sancho_version)
target_include_directories(sancho_pico PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}
  ${CMAKE_CURRENT_BINARY_DIR}
  ${SANCHO_INCLUDE_DIRS}
  ${SANCHO_DIR}/server
  ${SANCHO_DIR}/../ftio
  ${LIBFT_DIR}
  ${LIBFT_DIR}/core
  ${LIBFT_DIR}/science
)
target_compile_definitions(sancho_pico PRIVATE
  SC_PICO_SERVER=1
  # sc_thread.h's RP2350 side (sc_thread_pico.c)
  SC_THREAD_PICO=1
  # a connection's buffers (sc_conn.h): a pull's least out, 1 KiB in
  SC_CONN_IN_BYTES=1024
  SC_CONN_OUT_BYTES=4096
  # the data ring: two of the widest lines (sc_data.h), not 128 KiB
  SC_DATA_RING_BYTES=98304
  # the USB port is the log's: not a bridge to hosts
  SC_PICO_USB_PRODUCT="Sancho"
  SC_MESSAGE_MAX=1024
  # the boot stack is used only until core 0's own (sc_pico_runtime.c)
  PICO_STACK_SIZE=0x800
  # a heap that runs short says NULL (a body's 503, a TLS session not
  # taken), never a panic
  PICO_MALLOC_PANIC=0
)
target_link_libraries(sancho_pico PRIVATE
  pico_stdlib
  pico_multicore
  pico_cyw43_arch_lwip_poll
  pico_lwip_mdns
  pico_mbedtls
  pico_sha256
  pico_rand
  pico_unique_id
  pico_flash
  hardware_flash
  hardware_watchdog
  tinyusb_device
)
pico_enable_stdio_uart(sancho_pico 0)
pico_enable_stdio_usb(sancho_pico 0)
pico_add_extra_outputs(sancho_pico)
# the image below the store
add_custom_command(TARGET sancho_pico POST_BUILD
  COMMAND ${Python3_EXECUTABLE} -c
    "import os,sys; n=os.path.getsize(sys.argv[1]); print(f'sancho_pico.bin: {n} bytes of {sys.argv[2]}'); sys.exit(n > int(sys.argv[2]))"
    $<TARGET_FILE_DIR:sancho_pico>/sancho_pico.bin ${IMAGE_MAX}
  VERBATIM
)

# warnings for our files only (the SDK's, lwIP's and mbedTLS's build
# into the same targets)
set_source_files_properties(${SANCHO_PICO_SOURCES} ${SANCHO_CORE_SOURCES}
  ${LIBFT_SOURCES} ${SERVER_SOURCES} ${SERVER_SANCHO_SOURCES}
  ${SERVER_LIBFT_SOURCES}
  PROPERTIES COMPILE_OPTIONS "-Wall;-Wextra"
)
