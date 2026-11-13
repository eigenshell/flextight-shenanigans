/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "ft_upload.h"
#include "sancho.h"
#include "sc_internal.h"

uint8_t g_inq[SC_KEPT_INQUIRY_LENGTH];
int32_t g_inq_n;

typedef enum {
  ANSWER_NONE,       /* no reply (yet) */
  ANSWER_NOT_IMACON, /* some other device */
  ANSWER_FIRMWARE,   /* Imacon, firmware running */
  ANSWER_LOADER      /* Imacon, boot loader */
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

/* ftio's words about a candidate it could not open: a problem the user
 * must see. context is the sc_message_function* to tell. */
static void say_open_failure(void* context, const char* text) {
  sc_message_function* message = *(sc_message_function**)context;
  sc_say(message, SC_MESSAGE_ERROR, "%s", text);
}

/* The kept scanner becomes the open one: g_io_scanner, g_inq, g_inq_n. */
static void make_current(const scanner_info* info) {
  g_io_scanner = info->device_handle;
  memcpy(g_inq, info->inquiry_response, sizeof g_inq);
  /* safe: an INQUIRY answer is at most 96 bytes */
  g_inq_n = (int32_t)info->inquiry_length;
}

scanner_info sc_find_and_open_scanner(sc_connect_mode mode,
                                      sc_inquiry_report* report,
                                      sc_message_function* message) {
  static const uint8_t inquiry_command[6] = {0x12, 0,    0,
                                             0,    0x60, 0};  // Who are you?
  scanner_info result;  // a place to hold the result of the inquiry
  memset(&result, 0, sizeof result);
  result.device_handle = IO_NO_SCANNER;  // set default to indicate no scanner
                                         // found

  scanner_info
    loader_found;  // in case we find a bootloader instead of a scanner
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
      response =
        io_send_command_to(candidate, inquiry_command, 6, IO_FROM_DEVICE,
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
          make_current(&result);
          return result;
        case ANSWER_LOADER:
          /* after an upload a loader is never kept: only the microcode
           * may answer now */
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
  if(loader_found.device_handle == IO_NO_SCANNER) {
    g_io_scanner = IO_NO_SCANNER;
  } else {
    make_current(&loader_found);
  }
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

int32_t sc_get_kept_inquiry(uint8_t response[SC_KEPT_INQUIRY_LENGTH]) {
  memcpy(response, g_inq, sizeof g_inq);
  return g_inq_n;
}
