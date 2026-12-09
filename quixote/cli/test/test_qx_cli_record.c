/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <string.h>

#include "qx_cli_record.h"
#include "test/ftest.h"

static qx_cli_record record_of(uint8_t type, const char* body) {
  qx_cli_record record = {type, 7, (uint32_t)strlen(body),
                          (const uint8_t*)body};
  return record;
}

static void test_the_head_reads_little_endian(void) {
  const uint8_t bytes[] = {4, 0x01, 0x02, 0x00, 0x00, 3,
                           0, 0,    0,    'a',  'b',  'c'};
  qx_cli_record record;
  qx_cli_record_read_head(bytes, &record);
  CHECK(record.type == QX_CLI_RECORD_IMAGE);
  CHECK(record.index == 0x0201);
  CHECK(record.length == 3);
  CHECK(qx_cli_record_read_whole(bytes, sizeof bytes, &record));
  CHECK(memcmp(record.body, "abc", 3) == 0);
  CHECK(qx_cli_record_read_whole(bytes, sizeof bytes - 1, &record) == false);
  CHECK(qx_cli_record_read_whole(bytes, 5, &record) == false);
}

static void test_only_the_last_crops_end_or_an_error_ends_the_data(void) {
  qx_cli_record record =
    record_of(QX_CLI_RECORD_END, "crop=0 kept=10 wanted=10");
  CHECK(qx_cli_record_ends_task_data(&record));
  record = record_of(QX_CLI_RECORD_END, "crop=2 kept=10 wanted=10");
  CHECK(qx_cli_record_ends_task_data(&record) == false);
  record = record_of(QX_CLI_RECORD_END, "kept=10 wanted=10");
  CHECK(qx_cli_record_ends_task_data(&record));
  record = record_of(QX_CLI_RECORD_ERROR, "crop 0: the page fell behind");
  CHECK(qx_cli_record_ends_task_data(&record));
  record = record_of(QX_CLI_RECORD_IMAGE, "crop=0");
  CHECK(qx_cli_record_ends_task_data(&record) == false);
}

static void test_header_words_read_like_the_page(void) {
  const char* header =
    "px = 1000\nx=12\n  bits = 8 \nencoding=sqrt1\nbad line\nx = 40\n";
  size_t length = strlen(header);
  char value[QX_CLI_RECORD_WORD_BYTES];
  CHECK(qx_cli_record_header_word(header, length, "encoding", value));
  CHECK(strcmp(value, "sqrt1") == 0);
  CHECK(qx_cli_record_header_word(header, length, "bits", value));
  CHECK(strcmp(value, "8") == 0);
  CHECK(qx_cli_record_header_word(header, length, "crop", value) == false);
  CHECK(qx_cli_record_header_number_or_0(header, length, "px") == 1000);
  CHECK(qx_cli_record_header_number_or_0(header, length, "x") == 40);
  CHECK(qx_cli_record_header_number_or_0(header, length, "cal_from") == 0);
}

int main(void) {
  test_the_head_reads_little_endian();
  test_only_the_last_crops_end_or_an_error_ends_the_data();
  test_header_words_read_like_the_page();
  return TEST_DONE();
}
