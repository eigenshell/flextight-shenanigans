/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "ft_upload.h"
#include "sancho.h"
#include "sc_internal.h"

uint8_t sc_kept_inquiry[SC_KEPT_INQUIRY_LENGTH];
int32_t sc_kept_inquiry_length;

#define KEPT_SCANNER_ID_BYTES (SC_SCANNER_ID_LENGTH + 1)
#define READ_TWICE_FLAG_AT SC_SCANNER_ID_LENGTH

static char kept_scanner_id[KEPT_SCANNER_ID_BYTES];
static uint32_t kept_scanner_id_writes_begun_and_ended;

#define SCANNER_ID_COPY_ATTEMPTS_BEFORE_SAYING_UNKNOWN 64

typedef char
  inquiry_capacity_fits_int32_t[SC_KEPT_INQUIRY_LENGTH <= INT32_MAX ? 1 : -1];

typedef enum {
  ANSWER_NONE,
  ANSWER_NOT_IMACON,
  ANSWER_FIRMWARE,
  ANSWER_LOADER
} inquiry_answer;

static inquiry_answer classify_answer(int response,
                                      const uint8_t* response_buffer) {
  if(response < 0) {
    return ANSWER_NONE;
  } else if(memcmp(response_buffer + 8, "Imacon", 6) != 0) {
    return ANSWER_NOT_IMACON;
  } else if(ft_is_loader(response_buffer, (size_t)response)) {
    return ANSWER_LOADER;
  } else {
    return ANSWER_FIRMWARE;
  }
}

static void say_open_failure(void* message_target_pointer, const char* text) {
  const sc_message_target* message =
    *(const sc_message_target**)message_target_pointer;
  sc_say(message, SC_MESSAGE_ERROR, "%s", text);
}

static bool is_scanner_id_being_written(uint32_t writes_begun_and_ended) {
  return writes_begun_and_ended % 2 == 1;
}

static void write_kept_scanner_id(
  const char scanner_id[KEPT_SCANNER_ID_BYTES]) {
  uint32_t writes =
    __atomic_load_n(&kept_scanner_id_writes_begun_and_ended, __ATOMIC_RELAXED);
  __atomic_store_n(&kept_scanner_id_writes_begun_and_ended, writes + 1,
                   __ATOMIC_RELAXED);
  __atomic_thread_fence(__ATOMIC_RELEASE);
  for(uint32_t i = 0; i < KEPT_SCANNER_ID_BYTES; i++) {
    __atomic_store_n(&kept_scanner_id[i], scanner_id[i], __ATOMIC_RELAXED);
  }
  __atomic_store_n(&kept_scanner_id_writes_begun_and_ended, writes + 2,
                   __ATOMIC_RELEASE);
}

static void forget_the_scanner_id(void) {
  static const char no_scanner_id[KEPT_SCANNER_ID_BYTES] = {0};
  write_kept_scanner_id(no_scanner_id);
}

static bool is_scanner_id_character(uint8_t byte) {
  return (byte >= '0' && byte <= '9') ||
         (byte >= 'A' && byte <= 'Z') ||
         (byte >= 'a' && byte <= 'z');
}

static void keep_scanner_id(const uint8_t flash_bytes[SC_SCANNER_ID_LENGTH],
                            bool is_read_twice) {
  char scanner_id[KEPT_SCANNER_ID_BYTES];
  for(uint32_t i = 0; i < SC_SCANNER_ID_LENGTH; i++) {
    if(is_scanner_id_character(flash_bytes[i]) == false) {
      forget_the_scanner_id();
      return;
    }
    scanner_id[i] = (char)flash_bytes[i];
  }
  scanner_id[READ_TWICE_FLAG_AT] = is_read_twice;
  write_kept_scanner_id(scanner_id);
}

void sc_keep_scanner_id_read_once(
  const uint8_t flash_bytes[SC_SCANNER_ID_LENGTH]) {
  keep_scanner_id(flash_bytes, false);
}

void sc_keep_scanner_id_if_both_reads_agree(
  const uint8_t first_read[SC_SCANNER_ID_LENGTH],
  const uint8_t second_read[SC_SCANNER_ID_LENGTH]) {
  if(memcmp(first_read, second_read, SC_SCANNER_ID_LENGTH) == 0) {
    keep_scanner_id(first_read, true);
    return;
  }
  bool is_kept_id_read_twice =
    __atomic_load_n(&kept_scanner_id[READ_TWICE_FLAG_AT], __ATOMIC_RELAXED) !=
    0;
  if(is_kept_id_read_twice == false) forget_the_scanner_id();
}

static bool copy_kept_scanner_id_if_unchanged(
  char scanner_id_out[KEPT_SCANNER_ID_BYTES]) {
  uint32_t writes_before =
    __atomic_load_n(&kept_scanner_id_writes_begun_and_ended, __ATOMIC_ACQUIRE);
  for(uint32_t i = 0; i < KEPT_SCANNER_ID_BYTES; i++) {
    scanner_id_out[i] = __atomic_load_n(&kept_scanner_id[i], __ATOMIC_RELAXED);
  }
  __atomic_thread_fence(__ATOMIC_ACQUIRE);
  uint32_t writes_after =
    __atomic_load_n(&kept_scanner_id_writes_begun_and_ended, __ATOMIC_RELAXED);
  return is_scanner_id_being_written(writes_before) == false &&
         writes_before == writes_after;
}

static bool copy_scanner_id_then_end_it(
  char scanner_id_out[KEPT_SCANNER_ID_BYTES], bool* is_read_twice_out) {
  bool is_copied = false;
  for(uint32_t attempt = 0;
      attempt < SCANNER_ID_COPY_ATTEMPTS_BEFORE_SAYING_UNKNOWN &&
      is_copied == false;
      attempt++) {
    is_copied = copy_kept_scanner_id_if_unchanged(scanner_id_out);
  }
  if(is_copied == false) scanner_id_out[0] = '\0';
  *is_read_twice_out = scanner_id_out[READ_TWICE_FLAG_AT] != 0;
  scanner_id_out[SC_SCANNER_ID_LENGTH] = '\0';
  return scanner_id_out[0] != '\0';
}

bool sc_copy_kept_scanner_id(char scanner_id_out[SC_SCANNER_ID_LENGTH + 1]) {
  bool is_read_twice;
  return copy_scanner_id_then_end_it(scanner_id_out, &is_read_twice);
}

bool sc_copy_scanner_id_read_twice(
  char scanner_id_or_empty_out[SC_SCANNER_ID_LENGTH + 1]) {
  bool is_read_twice;
  bool is_kept =
    copy_scanner_id_then_end_it(scanner_id_or_empty_out, &is_read_twice);
  if(is_kept && is_read_twice) return true;
  scanner_id_or_empty_out[0] = '\0';
  return false;
}

bool sc_is_another_scanner_connected(
  const char* owner_id_or_empty,
  char connected_id_out[SC_SCANNER_ID_LENGTH + 1]) {
  return sc_copy_kept_scanner_id(connected_id_out) &&
         owner_id_or_empty[0] != '\0' &&
         strcmp(owner_id_or_empty, connected_id_out) != 0;
}

static void keep_inquiry_of(const scanner_info* info) {
  memcpy(sc_kept_inquiry, info->inquiry_response, sizeof sc_kept_inquiry);
  uint32_t length_at_most_inquiry_capacity = info->inquiry_length;
  sc_kept_inquiry_length = (int32_t)length_at_most_inquiry_capacity;
}

scanner_info sc_find_and_open_scanner(sc_connect_mode mode,
                                      sc_inquiry_report* report,
                                      const sc_message_target* message) {
  static const uint8_t inquiry_command[6] = {0x12, 0, 0, 0, 0x60, 0};
  scanner_info result;
  memset(&result, 0, sizeof result);
  result.device_handle = IO_NO_SCANNER;

  scanner_info loader_found;
  memset(&loader_found, 0, sizeof loader_found);
  loader_found.device_handle = IO_NO_SCANNER;

  for(uint32_t i = 0; i < io_candidate_count(); i++) {
    io_scanner_handle candidate =
      io_open_candidate(i, say_open_failure, &message);

    if(candidate == IO_NO_SCANNER) {
      continue;
    }
    bool keep_candidate = false;
    bool done_asking = false;

    for(uint32_t attempt = 0; attempt < 8 && done_asking == false; attempt++) {
      uint8_t response_buffer[96];
      int response;
      memset(response_buffer, 0, sizeof response_buffer);
      response = io_send_command(candidate, inquiry_command, 6, IO_FROM_DEVICE,
                                 response_buffer, sizeof response_buffer, 3000);
      if(response >= 0 && report != NULL) {
        report(i, response_buffer, response);
      }

      switch(classify_answer(response, response_buffer)) {
        case ANSWER_NONE:
          break;
        case ANSWER_NOT_IMACON:
          done_asking = true;
          break;
        case ANSWER_FIRMWARE:
          sc_close_scanner(&loader_found);
          result.device_handle = candidate;
          memcpy(result.inquiry_response, response_buffer,
                 sizeof result.inquiry_response);
          result.inquiry_length = (uint32_t)response;
          result.is_loader = 0;
          keep_inquiry_of(&result);
          return result;
        case ANSWER_LOADER:
          if(mode == SC_PREFER_MICROCODE &&
             loader_found.device_handle == IO_NO_SCANNER) {
            loader_found.device_handle = candidate;
            memcpy(loader_found.inquiry_response, response_buffer,
                   sizeof loader_found.inquiry_response);
            loader_found.inquiry_length = (uint32_t)response;
            loader_found.is_loader = 1;
            keep_candidate = true;
          }
          done_asking = true;
          break;
      }
    }

    if(done_asking == false && report != NULL) {
      report(i, NULL, -1);
    }
    if(keep_candidate == false) {
      io_close_scanner(candidate);
    }
  }
  if(loader_found.device_handle != IO_NO_SCANNER) {
    keep_inquiry_of(&loader_found);
  }
  forget_the_scanner_id();
  return loader_found;
}

void sc_close_scanner(scanner_info* info) {
  if(info->device_handle == IO_NO_SCANNER) {
    return;
  } else {
    io_close_scanner(info->device_handle);
    info->device_handle = IO_NO_SCANNER;
  }
}

int32_t sc_copy_kept_inquiry(uint8_t response[SC_KEPT_INQUIRY_LENGTH]) {
  memcpy(response, sc_kept_inquiry, sizeof sc_kept_inquiry);
  return sc_kept_inquiry_length;
}
