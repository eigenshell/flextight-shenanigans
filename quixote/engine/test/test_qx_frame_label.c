/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <string.h>

#include "qx_frame_label.h"
#include "test/ftest.h"

static bool list_reads(const char* labels_json, const char* frames_json,
                       const char* want) {
  qx_json* labels = qx_json_parse(labels_json, strlen(labels_json), NULL);
  qx_json* frames = qx_json_parse(frames_json, strlen(frames_json), NULL);
  char text[64] = "";
  ft_text_buffer out = {text, sizeof text, 0};
  qx_frame_label_write_list(labels, frames, &out);
  qx_json_free(labels);
  qx_json_free(frames);
  if(strcmp(text, want) != 0) fprintf(stderr, "said \"%s\"\n", text);
  return strcmp(text, want) == 0;
}

static void test_a_frame_is_said_by_its_label(void) {
  CHECK(list_reads("{\"2\":5}", "[2]", "frame 5"));
  CHECK(list_reads("{\"2\":5,\"3\":\"B\"}", "[2,3]", "frames 5, B"));
}

static void test_a_frame_without_a_label_is_said_by_its_n(void) {
  CHECK(list_reads("{\"2\":5}", "[2,7]", "frames 5, 7"));
  CHECK(list_reads("null", "[1,2]", "frames 1, 2"));
  CHECK(list_reads("{}", "null", "frame "));
}

static void test_the_labels_of_a_scan(void) {
  static const char SCAN[] =
    "{\"frames\":[{\"n\":1,\"number\":4},{\"n\":2,\"number\":2}]}";
  qx_json* scan = qx_json_parse(SCAN, sizeof SCAN - 1, NULL);
  char text[64] = "";
  ft_text_buffer out = {text, sizeof text, 0};
  qx_frame_label_write_all(scan, &out);
  CHECK(strcmp(text, "{\"1\":4,\"2\":2}") == 0);
  qx_json_free(scan);
}

int main(void) {
  test_a_frame_is_said_by_its_label();
  test_a_frame_without_a_label_is_said_by_its_n();
  test_the_labels_of_a_scan();
  return TEST_DONE();
}
