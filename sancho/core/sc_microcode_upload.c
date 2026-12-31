/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "sc_microcode_upload.h"

#include <inttypes.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "ft_upload.h"
#include "io_scsi.h"
#include "sc_commands.h"
#include "sc_internal.h"
#include "sc_run.h"

#define CHUNK_OR_TRAILER_TIMEOUT_MS 10000
#define COMMIT_TIMEOUT_MS 60000
#define COMMIT_POLL_MS 200
#define COMMIT_FAILS_BEFORE_PROBE 10
#define MICROCODE_ANSWER_TIMEOUT_MS 30000
#define AWAIT_PROBE_MS 1000
#define NO_STATUS_SEEN_YET 0x10000
#define LOADER_D800_PAGE_LENGTH 0x42
#define INQUIRY_VENDOR_OFFSET 8
#define INQUIRY_PRODUCT_OFFSET 16
#define INQUIRY_VERSION_OFFSET 32
#define CHUNK_FIRST_SEGMENT_HIGH_BYTE 0x30
#define IDLE_POLLS_IN_A_ROW_BEFORE_A_RESTART 3
#define IDLE_POLL_MS 1000
#define IDLE_BEFORE_A_RESTART_TIMEOUT_MS 60000
#define FORGET_SETTLE_MS 100
#define QUIET_WHILE_THE_LOADER_SETS_UP_ITS_SCSI_CHIP_MS 3000
#define LOADER_ANSWER_TIMEOUT_MS 30000
#define LOADER_PROBE_MS 1000
#define LAST_OPCODE_READ_BYTES_EVEN_FOR_THE_16_BIT_DMA 2

bool sc_has_sent_scan_descriptor_since_the_microcode_started;
static void reopen_where_the_microcode_answers(io_scanner_handle* scanner,
                                               const sc_message_target* message,
                                               sc_inquiry_report* report) {
  if(*scanner != IO_NO_SCANNER) io_close_scanner(*scanner);
  *scanner =
    sc_find_and_open_scanner(SC_MICROCODE_ONLY, report, message).device_handle;
}

static int32_t await_microcode_on_this_or_another_candidate(
  io_scanner_handle* scanner, const sc_message_target* message,
  sc_inquiry_report* report) {
  uint32_t start_ms = io_monotonic_ms();
  memset(sc_kept_inquiry, 0, sizeof sc_kept_inquiry);
  int32_t response = -1;
  if(*scanner != IO_NO_SCANNER)
    response = sc_send_inquiry(*scanner, sc_kept_inquiry);
  sc_kept_inquiry_length = response < 0 ? 0 : response;

  if(response >= 0 &&
     memcmp(sc_kept_inquiry + INQUIRY_VENDOR_OFFSET, "Imacon", 6) == 0 &&
     ft_is_loader(sc_kept_inquiry, (size_t)response) == false) {
    sc_say(message, SC_MESSAGE_OUT, "microcode: %.16s %.4s\n",
           sc_kept_inquiry + INQUIRY_PRODUCT_OFFSET,
           sc_kept_inquiry + INQUIRY_VERSION_OFFSET);
    return 0;
  }
  sc_say(message, SC_MESSAGE_OUT,
         "the microcode does not answer on this handle yet; probing\n");
  for(;;) {
    reopen_where_the_microcode_answers(scanner, message, report);
    if(*scanner != IO_NO_SCANNER) return 0;
    if(io_monotonic_ms() - start_ms > MICROCODE_ANSWER_TIMEOUT_MS) break;
    io_sleep_ms(AWAIT_PROBE_MS);
  }
  return -1;
}

static int32_t wait_for_loader_idle_after_trailer(
  io_scanner_handle* scanner, uint32_t start_ms,
  const sc_message_target* message, sc_inquiry_report* report) {
  int32_t last = NO_STATUS_SEEN_YET;
  uint32_t fails = 0;
  for(;;) {
    int32_t status = sc_poll_scanner_ready(*scanner);
    if(status == 0x0000) return 0;
    if(status != last) {
      unsigned long elapsed_ms = (unsigned long)(io_monotonic_ms() - start_ms);
      if(status < 0) {
        sc_say(message, SC_MESSAGE_OUT, "  %5lu ms: poll %s\n", elapsed_ms,
               io_describe_last_failure(status));
      } else {
        sc_say(message, SC_MESSAGE_OUT, "  %5lu ms: %04" PRIx32 " %s\n",
               elapsed_ms, (uint32_t)status,
               sc_name_scanner_ready_status((uint32_t)status));
      }
      last = status;
    }
    if(status < 0) {
      fails++;
    } else {
      fails = 0;
    }
    if(fails >= COMMIT_FAILS_BEFORE_PROBE) {
      fails = 0;
      reopen_where_the_microcode_answers(scanner, message, report);
      if(*scanner == IO_NO_SCANNER) {
        sc_say(message, SC_MESSAGE_OUT, "  no microcode answering yet\n");
      }
      last = NO_STATUS_SEEN_YET;
    }
    if(io_monotonic_ms() - start_ms > COMMIT_TIMEOUT_MS) {
      sc_say(message, SC_MESSAGE_OUT, "timed out; upload may have failed\n");
      return -1;
    }
    io_sleep_ms(COMMIT_POLL_MS);
  }
}

static void read_loader_page_d800_before_chunks_as_flexcolor_does(
  io_scanner_handle loader, uint8_t page_out[LOADER_D800_PAGE_LENGTH],
  const sc_message_target* message) {
  static const uint8_t page_command[10] = {
    0x3c, 0, 0xd8, 0, 0, 0, 0, 0, LOADER_D800_PAGE_LENGTH, 0};
  int32_t response =
    io_send_command(loader, page_command, 10, IO_FROM_DEVICE, page_out,
                    LOADER_D800_PAGE_LENGTH, SC_COMMAND_TIMEOUT_MS);
  sc_say(message, SC_MESSAGE_OUT, "loader page d800 (0x42): %s\n",
         response < 0 ? io_describe_last_failure(response) : "ok");
  if(response >= SC_SCANNER_ID_FLASH_OFFSET + SC_SCANNER_ID_LENGTH) {
    sc_keep_scanner_id_read_once(page_out + SC_SCANNER_ID_FLASH_OFFSET);
  }
}

static int32_t send_chunks_or_fail_before_any_trailer(
  io_scanner_handle loader, const uint8_t* image, uint8_t* packet,
  size_t packet_size, const sc_message_target* message) {
  for(uint32_t i = 0; i < FT_UPLOAD_CHUNK_COUNT; i++) {
    const uint8_t* code = image + (size_t)i * FT_UPLOAD_CHUNK_BYTES;
    uint8_t command[10];
    ft_err error;
    int32_t length =
      ft_build_upload_chunk(i, code, command, packet, packet_size, &error);
    if(length < 0) {
      sc_say(message, SC_MESSAGE_ERROR, "%s\n", error.message);
      return -1;
    }
    int32_t response =
      io_send_command(loader, command, 10, IO_TO_DEVICE, packet,
                      (uint32_t)length, CHUNK_OR_TRAILER_TIMEOUT_MS);
    sc_say(message, SC_MESSAGE_OUT,
           "chunk %2" PRIu32 " (to %02" PRIx32 "00:0000): %s\n", i,
           CHUNK_FIRST_SEGMENT_HIGH_BYTE + i,
           response < 0 ? io_describe_last_failure(response) : "ok");
    if(response < 0) {
      sc_say(message, SC_MESSAGE_OUT,
             "upload aborted; power-cycle and retry\n");
      return -1;
    }
  }
  return 0;
}

sc_upload_result sc_upload_microcode(io_scanner_handle* scanner,
                                     const uint8_t* image, size_t length,
                                     uint8_t packet[SC_UPLOAD_PACKET_BYTES],
                                     const sc_message_target* message,
                                     sc_inquiry_report* report) {
  uint8_t inquiry_response[SC_INQUIRY_LENGTH];

  io_scanner_handle loader = *scanner;
  int32_t response = sc_send_inquiry(loader, inquiry_response);
  if(response < 0) {
    sc_say(message, SC_MESSAGE_OUT, "INQUIRY: %s; not uploading\n",
           io_describe_last_failure(response));
    return SC_UPLOAD_FAILED;
  }
  if(ft_is_loader(inquiry_response, (size_t)response) == false) {
    sc_say(message, SC_MESSAGE_ERROR,
           "upload: device is not the loader (product \"%.16s\"); "
           "refusing. Power-cycle first.\n",
           inquiry_response + INQUIRY_PRODUCT_OFFSET);
    return SC_UPLOAD_FAILED;
  }

  if(image == NULL ||
     length != (size_t)FT_UPLOAD_CHUNK_BYTES * FT_UPLOAD_CHUNK_COUNT) {
    return SC_UPLOAD_BAD_IMAGE_NOTHING_SENT;
  }

  read_loader_page_d800_before_chunks_as_flexcolor_does(loader, packet,
                                                        message);

  if(send_chunks_or_fail_before_any_trailer(
       loader, image, packet, SC_UPLOAD_PACKET_BYTES, message) != 0) {
    return SC_UPLOAD_FAILED;
  }

  uint8_t command[10];
  ft_err error;
  int32_t trailer_length = ft_build_upload_run_trailer(
    command, packet, SC_UPLOAD_PACKET_BYTES, &error);
  if(trailer_length < 0) {
    sc_say(message, SC_MESSAGE_ERROR, "%s\n", error.message);
    return SC_UPLOAD_FAILED;
  }
  response =
    io_send_command(loader, command, 10, IO_TO_DEVICE, packet,
                    (uint32_t)trailer_length, CHUNK_OR_TRAILER_TIMEOUT_MS);
  sc_say(message, SC_MESSAGE_OUT, "trailer: %s\n",
         response < 0 ? io_describe_last_failure(response) : "ok");
  sc_say(message, SC_MESSAGE_OUT,
         "waiting for firmware commit (poll until idle)\n");

  uint32_t start_ms = io_monotonic_ms();
  if(wait_for_loader_idle_after_trailer(scanner, start_ms, message, report) !=
     0) {
    return SC_UPLOAD_FAILED;
  }
  sc_say(message, SC_MESSAGE_OUT, "device idle after %lu ms\n",
         (unsigned long)(io_monotonic_ms() - start_ms));
  if(await_microcode_on_this_or_another_candidate(scanner, message, report) !=
     0)
    return SC_UPLOAD_NO_MICROCODE_ANSWER;
  sc_say(message, SC_MESSAGE_OUT,
         "upload complete. Don't upload again until a power cycle\n");
  sc_run_reset_session();
  return SC_UPLOAD_DONE;
}

static bool is_idle_poll_after_poll(io_scanner_handle scanner,
                                    const sc_message_target* message) {
  uint32_t start_ms = io_monotonic_ms();
  uint32_t idle_polls = 0;
  while(io_monotonic_ms() - start_ms <= IDLE_BEFORE_A_RESTART_TIMEOUT_MS) {
    int32_t status = sc_poll_scanner_ready(scanner);
    idle_polls = status == 0 ? idle_polls + 1 : 0;
    if(idle_polls == IDLE_POLLS_IN_A_ROW_BEFORE_A_RESTART) return true;
    io_sleep_ms(IDLE_POLL_MS);
  }
  sc_say(message, SC_MESSAGE_ERROR, "restart: the scanner is not idle\n");
  return false;
}

static bool is_the_known_microcode_running(io_scanner_handle scanner,
                                           const sc_message_target* message) {
  uint8_t inquiry[SC_INQUIRY_LENGTH];
  int32_t response = sc_send_inquiry(scanner, inquiry);
  if(response >= 0 &&
     ft_is_microcode_whose_restart_is_known(inquiry, (size_t)response))
    return true;
  sc_say(message, SC_MESSAGE_ERROR,
         "restart: not known for what answers now\n");
  return false;
}

static bool is_the_known_loader_in_the_mapped_flash(
  io_scanner_handle scanner, const sc_message_target* message) {
  static const sc_read_buffer_page inquiry_template = {
    FT_LOADER_INQUIRY_TEMPLATE_SEGMENT >> 8, FT_LOADER_INQUIRY_TEMPLATE_OFFSET,
    FT_LOADER_INQUIRY_TEMPLATE_BYTES, "loader inquiry"};
  uint8_t loader[FT_LOADER_INQUIRY_TEMPLATE_BYTES];
  int32_t response = sc_read_page(scanner, &inquiry_template, loader);
  if(response >= 0 &&
     ft_is_loader_whose_restart_is_known(loader, (size_t)response))
    return true;
  sc_say(message, SC_MESSAGE_ERROR,
         "restart: the known loader is not in the scanner's flash\n");
  return false;
}

static bool has_forgotten_the_opcode_that_replays_the_last_upload(
  io_scanner_handle scanner, const sc_message_target* message) {
  static const sc_read_buffer_page last_opcode = {
    FT_LOADER_VARIABLES_SEGMENT >> 8, FT_LOADER_LAST_OPCODE_OFFSET,
    LAST_OPCODE_READ_BYTES_EVEN_FOR_THE_16_BIT_DMA, "loader last opcode"};
  uint8_t command[10];
  uint8_t packet[FT_RESTART_PACKET_MAX_BYTES];
  uint8_t read_back[LAST_OPCODE_READ_BYTES_EVEN_FOR_THE_16_BIT_DMA];
  ft_err error;
  int32_t length = ft_build_forget_the_loaders_last_opcode(
    command, packet, sizeof packet, &error);
  if(length > 0 &&
     sc_write_and_let_the_main_loop_run_it(
       scanner, command, packet, (uint32_t)length, SC_COMMAND_TIMEOUT_MS,
       FORGET_SETTLE_MS) >= 0 &&
     sc_read_page(scanner, &last_opcode, read_back) ==
       (int32_t)sizeof read_back &&
     read_back[0] == 0)
    return true;
  sc_say(message, SC_MESSAGE_ERROR,
         "restart: the scanner did not take a write to its memory\n");
  return false;
}

static sc_restart_result wait_for_the_loader(io_scanner_handle scanner) {
  uint32_t start_ms = io_monotonic_ms();
  io_sleep_ms(QUIET_WHILE_THE_LOADER_SETS_UP_ITS_SCSI_CHIP_MS);
  while(io_monotonic_ms() - start_ms <= LOADER_ANSWER_TIMEOUT_MS) {
    uint8_t inquiry[SC_INQUIRY_LENGTH];
    int32_t response = sc_send_inquiry(scanner, inquiry);
    if(response >= 0 && ft_is_loader(inquiry, (size_t)response))
      return SC_RESTART_LOADER_ANSWERS;
    if(response >= 0) return SC_RESTART_MICROCODE_KEPT_RUNNING;
    io_sleep_ms(LOADER_PROBE_MS);
  }
  return SC_RESTART_NO_ANSWER;
}

sc_restart_result sc_restart_into_the_loader(io_scanner_handle scanner,
                                             const sc_message_target* message) {
  if(is_the_known_microcode_running(scanner, message) == false ||
     is_idle_poll_after_poll(scanner, message) == false ||
     is_the_known_loader_in_the_mapped_flash(scanner, message) == false ||
     has_forgotten_the_opcode_that_replays_the_last_upload(scanner, message) ==
       false)
    return SC_RESTART_REFUSED_AND_NOTHING_CHANGED;
  uint8_t command[10];
  uint8_t packet[FT_RESTART_PACKET_MAX_BYTES];
  ft_err error;
  int32_t length =
    ft_build_restart_into_the_loader(command, packet, sizeof packet, &error);
  if(length < 0) return SC_RESTART_REFUSED_AND_NOTHING_CHANGED;
  int32_t response =
    io_send_command(scanner, command, 10, IO_TO_DEVICE, packet,
                    (uint32_t)length, CHUNK_OR_TRAILER_TIMEOUT_MS);
  sc_say(message, SC_MESSAGE_OUT, "restart into the loader: %s\n",
         response < 0 ? io_describe_last_failure(response) : "ok");
  return wait_for_the_loader(scanner);
}
