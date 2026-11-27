/* SPDX-License-Identifier: GPL-2.0-or-later */
/* What ft prints: the scanner candidates and Sancho's messages. */
#include <stdio.h>

#include "cli_internal.h"
#include "io_host.h"

/* Like FlexColor's FindDevices: sc_find_and_open_scanner (sancho.h)
 * opens every Imacon /dev/sgN (or --device) and keeps the one whose
 * INQUIRY names Imacon; this prints what each candidate answered. */
void cli_print_inquiry_answer(uint32_t candidate_index,
                              const uint8_t* inquiry_response,
                              int32_t inquiry_length) {
  char path[IO_PATH_MAX + 1];
  if(io_candidate_path((int)candidate_index, path, sizeof path) == 0)
    path[0] = 0;
  if(inquiry_length < 0)
    printf("%s: no INQUIRY answer, skipping\n", path);
  else
    printf("%s: %.8s %.16s %.4s\n", path, inquiry_response + 8,
           inquiry_response + 16, inquiry_response + 32);
}

/* Sancho's messages (sancho.h), where ft always printed them; stdout
 * is flushed so a pipe (ftwebd) sees each line as it happens */
void cli_print_message(sc_message_stream stream, const char* text) {
  if(stream == SC_MESSAGE_ERROR) {
    fputs(text, stderr);
  } else {
    fputs(text, stdout);
    fflush(stdout);
  }
}
