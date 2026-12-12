/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "qx_cli_dust_choice.h"
#include "qx_json.h"
#include "test/ftest.h"

#define FRAMES_PAST_THE_CHOICE (QX_CLI_DUST_CHOICE_FRAMES_MAX + 6)
#define FRAME_ENTRY_BYTES 96

static qx_json* parse_scan_of_frames(const char* entry_format, int count) {
  size_t capacity = (size_t)count * FRAME_ENTRY_BYTES + 32;
  char* text = malloc(capacity);
  CHECK(text != NULL);
  size_t length = (size_t)snprintf(text, capacity, "{\"frames\":[");
  for(int n = 1; n <= count; n++) {
    length += (size_t)snprintf(text + length, capacity - length, "%s",
                               n > 1 ? "," : "");
    length +=
      (size_t)snprintf(text + length, capacity - length, entry_format, n);
  }
  snprintf(text + length, capacity - length, "]}");
  qx_json* scan = qx_json_parse(text, strlen(text), NULL);
  free(text);
  CHECK(scan != NULL);
  return scan;
}

static void test_frames_kept_on_but_not_rendered_stop_at_the_choice_max(void) {
  qx_json* scan = parse_scan_of_frames(
    "{\"n\":%d,\"raw\":{\"file\":\"r\"},\"dust\":false,\"out\":{\"dust\":true}"
    "}",
    FRAMES_PAST_THE_CHOICE);
  qx_cli_dust_choice chosen;
  memset(&chosen, 0, sizeof chosen);
  qx_cli_dust_choose_every_scanned_frame(scan, &chosen);
  CHECK(chosen.kept_on_count == QX_CLI_DUST_CHOICE_FRAMES_MAX);
  CHECK(chosen.rendered_count == 0);
  CHECK(chosen.kept_on[QX_CLI_DUST_CHOICE_FRAMES_MAX - 1] ==
        QX_CLI_DUST_CHOICE_FRAMES_MAX);
  qx_json_free(scan);
}

static void test_frames_rendered_stop_at_the_choice_max(void) {
  qx_json* scan = parse_scan_of_frames(
    "{\"n\":%d,\"raw\":{\"file\":\"r\"},\"dust\":true,\"out\":null}",
    FRAMES_PAST_THE_CHOICE);
  qx_cli_dust_choice chosen;
  memset(&chosen, 0, sizeof chosen);
  qx_cli_dust_choose_every_scanned_frame(scan, &chosen);
  CHECK(chosen.rendered_count == QX_CLI_DUST_CHOICE_FRAMES_MAX);
  CHECK(chosen.kept_on_count == 0);
  qx_json_free(scan);
}

static void test_frames_without_raw_are_left_out(void) {
  qx_json* scan = parse_scan_of_frames("{\"n\":%d,\"raw\":null,\"dust\":false}",
                                       FRAMES_PAST_THE_CHOICE);
  qx_cli_dust_choice chosen;
  memset(&chosen, 0, sizeof chosen);
  qx_cli_dust_choose_every_scanned_frame(scan, &chosen);
  CHECK(chosen.rendered_count == 0 && chosen.kept_on_count == 0);
  qx_json_free(scan);
}

int main(void) {
  test_frames_kept_on_but_not_rendered_stop_at_the_choice_max();
  test_frames_rendered_stop_at_the_choice_max();
  test_frames_without_raw_are_left_out();
  return TEST_DONE();
}
