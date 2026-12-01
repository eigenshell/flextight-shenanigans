/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdio.h>

#include "cli_internal.h"
#include "io_host.h"

void cli_print_inquiry_answer(uint32_t candidate_index,
                              const uint8_t* inquiry_response,
                              int32_t inquiry_length) {
  char path[IO_PATH_MAX + 1];
  if(io_candidate_path((int32_t)candidate_index, path, sizeof path) == false)
    path[0] = 0;
  if(inquiry_length < 0)
    printf("%s: no INQUIRY answer, skipping\n", path);
  else
    printf("%s: %.8s %.16s %.4s\n", path, inquiry_response + 8,
           inquiry_response + 16, inquiry_response + 32);
}

static void print_now_for_a_reading_pipe(const char* text) {
  fputs(text, stdout);
  fflush(stdout);
}

void cli_print_message(void* context, sc_message_stream stream,
                       const char* text) {
  (void)context;
  if(stream == SC_MESSAGE_ERROR) {
    fputs(text, stderr);
  } else {
    print_now_for_a_reading_pipe(text);
  }
}

const sc_message_target g_cli_messages = {cli_print_message, NULL};
