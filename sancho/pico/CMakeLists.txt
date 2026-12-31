# SPDX-License-Identifier: GPL-2.0-or-later
cmake_minimum_required(VERSION 3.13)

set(PICO_BOARD pico2_w CACHE STRING "the board: a Pico 2 W (RP2350 + CYW43439)")
if(NOT PICO_SDK_PATH AND DEFINED ENV{PICO_SDK_PATH})
  set(PICO_SDK_PATH $ENV{PICO_SDK_PATH})
endif()
if(NOT EXISTS "${PICO_SDK_PATH}/pico_sdk_init.cmake")
  message(FATAL_ERROR "pass -DPICO_SDK_PATH=<pico-sdk 2.2.0 checkout>")
endif()
include("${PICO_SDK_PATH}/pico_sdk_init.cmake")

project(sancho_pico C CXX ASM)
set(CMAKE_C_STANDARD 11)
pico_sdk_init()

if(NOT PICO_CYW43_SUPPORTED)
  message(FATAL_ERROR "Sancho needs the Wi-Fi board: -DPICO_BOARD=pico2_w")
endif()

set(SANCHO_DIR "${CMAKE_CURRENT_SOURCE_DIR}/.." CACHE PATH
  "sancho/ (its components: core/, api/, setup/ with portal/, app/)")
set(SANCHO_INCLUDE_DIRS
  ${SANCHO_DIR}/core
  ${SANCHO_DIR}/api
  ${SANCHO_DIR}/setup
  ${SANCHO_DIR}/holders
)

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

set(HOLDERS_EMBEDDED_C "${CMAKE_CURRENT_BINARY_DIR}/sc_holders_embedded.c")
file(GLOB HOLDER_FILES CONFIGURE_DEPENDS "${SANCHO_DIR}/../holders/*")
list(LENGTH HOLDER_FILES EMBEDDED_HOLDER_COUNT)
add_custom_command(
  OUTPUT ${HOLDERS_EMBEDDED_C}
  COMMAND ${Python3_EXECUTABLE} ${SANCHO_DIR}/holders/embed_holders.py
          ${SANCHO_DIR}/../holders ${HOLDERS_EMBEDDED_C}
  DEPENDS ${SANCHO_DIR}/holders/embed_holders.py ${HOLDER_FILES}
  COMMENT "Embedding the holder definitions"
)

set(SC_VERSION_H "${CMAKE_CURRENT_BINARY_DIR}/sc_version.h")
add_custom_target(sancho_version
  COMMAND ${Python3_EXECUTABLE} ${SANCHO_DIR}/../tools/release/release.py
          stamp ${SC_VERSION_H}
  BYPRODUCTS ${SC_VERSION_H}
  COMMENT "Stamping Sancho's version from git"
)
set(SC_BUILD_DAY_H "${CMAKE_CURRENT_BINARY_DIR}/sc_pico_build_day.h")
add_custom_target(sancho_build_day
  COMMAND ${CMAKE_COMMAND} -DOUT=${SC_BUILD_DAY_H}
          -P ${CMAKE_CURRENT_SOURCE_DIR}/stamp_build_day.cmake
  BYPRODUCTS ${SC_BUILD_DAY_H}
  COMMENT "Stamping the build day from git"
)

set(PAGE_DIR "${SANCHO_DIR}/../quixote/www" CACHE PATH
  "the page's files, embedded gzipped into the server firmware")
math(EXPR STORE_PARTITION_OFFSET "0x3A0000" OUTPUT_FORMAT DECIMAL)
math(EXPR OTA_PARTITION_TABLE_BYTES "0x2000" OUTPUT_FORMAT DECIMAL)
math(EXPR OTA_SLOT_BYTES
  "(${STORE_PARTITION_OFFSET} - ${OTA_PARTITION_TABLE_BYTES}) / 2")
set(FIRMWARE_WITHOUT_THE_PAGE_BYTES_WHEN_BUDGETED 683288)
math(EXPR FIRMWARE_GROWTH_ALLOWED_BYTES "120 * 1024")
math(EXPR FIRMWARE_MAX_BYTES
  "${FIRMWARE_WITHOUT_THE_PAGE_BYTES_WHEN_BUDGETED} + ${FIRMWARE_GROWTH_ALLOWED_BYTES}")
math(EXPR PAGE_HARD_LIMIT_GZIPPED_BYTES
  "${OTA_SLOT_BYTES} - ${FIRMWARE_MAX_BYTES}")
math(EXPR PAGE_MARGIN_UNDER_THE_HARD_LIMIT_BYTES "100 * 1024")
math(EXPR PAGE_SOFT_LIMIT_GZIPPED_BYTES
  "${PAGE_HARD_LIMIT_GZIPPED_BYTES} - ${PAGE_MARGIN_UNDER_THE_HARD_LIMIT_BYTES}")
set(FLASH_BUDGET_REPORT "${CMAKE_CURRENT_BINARY_DIR}/flash_budget.json")

math(EXPR DATA_RING_OF_THREE_WAITING_6_CM_LINES_BYTES "192 * 1024")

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
          ${PAGE_DIR} ${PAGE_C} --max ${PAGE_HARD_LIMIT_GZIPPED_BYTES}
          --soft ${PAGE_SOFT_LIMIT_GZIPPED_BYTES}
  DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/embed_page.py ${PAGE_FILES}
          sancho_page_wasm
  COMMENT "Gzipping the page into the server firmware"
)

set(SERVER_SOURCES
  sc_pico_server_main.c
  sc_pico_runtime.c
  sc_thread_pico.c
  sc_pico_sancho.c
  sc_pico_net_tcp.c
  sc_pico_store.c
  sc_pico_platform.c
  sc_pico_usb.c
  sc_pico_usb_net.c
  sc_pico_log.c
  sc_pico_flash.c
  sc_pico_wifi.c
  sc_pico_dhcp.c
  sc_pico_dns.c
  sc_pico_scsi.c
  sc_pico_bus_diary.c
  sc_pico_scsi_bus.c
  io_scsi_pico.c
)
set(SERVER_SANCHO_SOURCES
  ${SANCHO_DIR}/core/sc_connect.c
  ${SANCHO_DIR}/core/sc_commands.c
  ${SANCHO_DIR}/core/sc_microcode_upload.c
  ${SANCHO_DIR}/core/sc_message.c
  ${SANCHO_DIR}/core/sc_motion.c
  ${SANCHO_DIR}/core/sc_stream.c
  ${SANCHO_DIR}/core/sc_scan.c
  ${SANCHO_DIR}/core/sc_drum.c
  ${SANCHO_DIR}/core/sc_run.c
  ${SANCHO_DIR}/core/sc_safety.c
  ${SANCHO_DIR}/core/sc_window.c
  ${SANCHO_DIR}/core/sc_holder_code.c
  ${SANCHO_DIR}/core/sc_task.c
  ${SANCHO_DIR}/core/sc_queue.c
  ${SANCHO_DIR}/core/sc_ledger.c
  ${SANCHO_DIR}/core/sc_session.c
  ${SANCHO_DIR}/core/sc_focusmap.c
  ${SANCHO_DIR}/core/sc_motor_positions.c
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
  ${SANCHO_DIR}/api/sc_api_holders.c
  ${SANCHO_DIR}/setup/sc_setup.c
  ${SANCHO_DIR}/setup/sc_config.c
  ${SANCHO_DIR}/setup/sc_record.c
  ${SANCHO_DIR}/setup/sc_microcode_store.c
  ${SANCHO_DIR}/app/sc_outputs.c
  ${SANCHO_DIR}/app/sc_scanner.c
  ${SANCHO_DIR}/app/sc_microcode.c
  ${SANCHO_DIR}/app/sc_app.c
  ${SANCHO_DIR}/app/sc_tls.c
  ${SANCHO_DIR}/app/sc_tls_buffers.c
  ${SANCHO_DIR}/app/sc_server.c
  ${SANCHO_DIR}/app/sc_machine_names.c
  ${SANCHO_DIR}/app/sc_portal.c
)
set(LIBFT_DIR "${SANCHO_DIR}/../libft")
set(SERVER_LIBFT_SOURCES
  ${LIBFT_DIR}/core/ft.c
  ${LIBFT_DIR}/core/ft_format.c
  ${LIBFT_DIR}/core/ft_decimal.c
  ${LIBFT_DIR}/core/ft_endian.c
  ${LIBFT_DIR}/core/ft_focus.c
  ${LIBFT_DIR}/core/ft_geom.c
  ${LIBFT_DIR}/core/ft_plan.c
  ${LIBFT_DIR}/core/ft_preview.c
  ${LIBFT_DIR}/core/ft_upload.c
  ${LIBFT_DIR}/core/ft_bus_watchdog.c
  ${LIBFT_DIR}/core/ft_line_period.c
  ${LIBFT_DIR}/core/ft_focusmap.c
  ${LIBFT_DIR}/core/ft_companding.c
  ${LIBFT_DIR}/core/ft_holder_code.c
  ${LIBFT_DIR}/core/ft_holder.c
  ${LIBFT_DIR}/core/ft_sha256.c
  ${LIBFT_DIR}/core/ft_microcode.c
  ${LIBFT_DIR}/core/ft_label.c
  ${LIBFT_DIR}/core/ft_progress.c
  ${LIBFT_DIR}/core/ft_focus_text.c
  ${LIBFT_DIR}/core/ft_scanner_mark.c
  ${LIBFT_DIR}/core/ft_motor_positions.c
  ${LIBFT_DIR}/core/ft_motor_positions_page.c
  ${LIBFT_DIR}/core/ft_text.c
  ${LIBFT_DIR}/science/ft_faulty_pixels.c
  ${LIBFT_DIR}/science/ft_faulty_list.c
  ${LIBFT_DIR}/science/ft_dark_history.c
  ${LIBFT_DIR}/science/ft_dmax_text.c
  ${LIBFT_DIR}/science/ft_dmax_cal.c
  ${LIBFT_DIR}/science/ft_noise_model.c
  ${LIBFT_DIR}/core/ft_stats.c
)

set(MBEDTLS_3_6_SUBJECT_ALT_NAME_WRITER_LEFT_OUT_OF_PICO_SDK_2_2_LIST
  ${PICO_SDK_PATH}/lib/mbedtls/library/x509write.c
)

add_executable(sancho_pico
  ${SERVER_SOURCES}
  ${SERVER_SANCHO_SOURCES}
  ${SERVER_LIBFT_SOURCES}
  ${PORTAL_PAGE_C}
  ${HOLDERS_EMBEDDED_C}
  ${PAGE_C}
  ${MBEDTLS_3_6_SUBJECT_ALT_NAME_WRITER_LEFT_OUT_OF_PICO_SDK_2_2_LIST}
)
add_dependencies(sancho_pico sancho_version sancho_build_day)
target_include_directories(sancho_pico PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}
  ${CMAKE_CURRENT_BINARY_DIR}
  ${SANCHO_INCLUDE_DIRS}
  ${SANCHO_DIR}/app
  ${LIBFT_DIR}
  ${LIBFT_DIR}/core
  ${LIBFT_DIR}/science
)
target_compile_definitions(sancho_pico PRIVATE
  SC_THREAD_PICO=1
  SC_DATA_RING_BYTES=${DATA_RING_OF_THREE_WAITING_6_CM_LINES_BYTES}
  FT_HOLDER_COUNT_MAX=${EMBEDDED_HOLDER_COUNT}
  SC_SAY_TEXT_ON_THE_STACK_BYTES_LONGER_IS_CUT=1024
  PICO_STACK_SIZE=0x800
  PICO_USE_STACK_GUARDS=1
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
  ${CMAKE_CURRENT_SOURCE_DIR}/ram_limits.ld
)
set_target_properties(sancho_pico PROPERTIES
  LINK_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/ram_limits.ld)
pico_enable_stdio_uart(sancho_pico 0)
pico_enable_stdio_usb(sancho_pico 0)
pico_add_extra_outputs(sancho_pico)
add_custom_command(TARGET sancho_pico POST_BUILD
  COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/check_image_budget.py
    $<TARGET_FILE_DIR:sancho_pico>/sancho_pico.bin ${PAGE_C}
    --slot ${OTA_SLOT_BYTES} --firmware-max ${FIRMWARE_MAX_BYTES}
    --page-soft ${PAGE_SOFT_LIMIT_GZIPPED_BYTES}
    --page-hard ${PAGE_HARD_LIMIT_GZIPPED_BYTES}
    --report ${FLASH_BUDGET_REPORT}
  VERBATIM
)

set_source_files_properties(${SERVER_SOURCES} ${SERVER_SANCHO_SOURCES}
  ${SERVER_LIBFT_SOURCES}
  PROPERTIES COMPILE_OPTIONS "-Wall;-Wextra"
)
