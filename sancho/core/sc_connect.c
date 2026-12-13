/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "ft_upload.h"
#include "sancho.h"
#include "sc_internal.h"

uint8_t sc_kept_inquiry[SC_KEPT_INQUIRY_LENGTH];
int32_t sc_kept_inquiry_length;

static char kept_scanner_id[SC_SCANNER_ID_LENGTH];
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

static void write_kept_scanner_id(const char scanner_id[SC_SCANNER_ID_LENGTH]) {
  uint32_t writes =
    __atomic_load_n(&kept_scanner_id_writes_begun_and_ended, __ATOMIC_RELAXED);
  __atomic_store_n(&kept_scanner_id_writes_begun_and_ended, writes + 1,
                   __ATOMIC_RELAXED);
  __atomic_thread_fence(__ATOMIC_RELEASE);
  for(uint32_t i = 0; i < SC_SCANNER_ID_LENGTH; i++) {
    __atomic_store_n(&kept_scanner_id[i], scanner_id[i], __ATOMIC_RELAXED);
  }
  __atomic_store_n(&kept_scanner_id_writes_begun_and_ended, writes + 2,
                   __ATOMIC_RELEASE);
}

static void forget_the_scanner_id(void) {
  static const char no_scanner_id[SC_SCANNER_ID_LENGTH] = {0};
  write_kept_scanner_id(no_scanner_id);
}

static bool is_scanner_id_character(uint8_t byte) {
  return (byte >= '0' && byte <= '9') ||
         (byte >= 'A' && byte <= 'Z') ||
         (byte >= 'a' && byte <= 'z');
}

void sc_keep_scanner_id_from_flash(
  const uint8_t flash_bytes[SC_SCANNER_ID_LENGTH]) {
  char scanner_id[SC_SCANNER_ID_LENGTH];
  for(uint32_t i = 0; i < SC_SCANNER_ID_LENGTH; i++) {
    if(is_scanner_id_character(flash_bytes[i]) == false) {
      forget_the_scanner_id();
      return;
    }
    scanner_id[i] = (char)flash_bytes[i];
  }
  write_kept_scanner_id(scanner_id);
}

static bool copy_kept_scanner_id_if_unchanged(
  char scanner_id_out[SC_SCANNER_ID_LENGTH]) {
  uint32_t writes_before =
    __atomic_load_n(&kept_scanner_id_writes_begun_and_ended, __ATOMIC_ACQUIRE);
  for(uint32_t i = 0; i < SC_SCANNER_ID_LENGTH; i++) {
    scanner_id_out[i] = __atomic_load_n(&kept_scanner_id[i], __ATOMIC_RELAXED);
  }
  __atomic_thread_fence(__ATOMIC_ACQUIRE);
  uint32_t writes_after =
    __atomic_load_n(&kept_scanner_id_writes_begun_and_ended, __ATOMIC_RELAXED);
  return is_scanner_id_being_written(writes_before) == false &&
         writes_before == writes_after;
}

bool sc_copy_kept_scanner_id(char scanner_id_out[SC_SCANNER_ID_LENGTH + 1]) {
  bool is_copied = false;
  for(uint32_t attempt = 0;
      attempt < SCANNER_ID_COPY_ATTEMPTS_BEFORE_SAYING_UNKNOWN &&
      is_copied == false;
      attempt++) {
    is_copied = copy_kept_scanner_id_if_unchanged(scanner_id_out);
  }
  if(is_copied == false) scanner_id_out[0] = '\0';
  scanner_id_out[SC_SCANNER_ID_LENGTH] = '\0';
  return scanner_id_out[0] != '\0';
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
