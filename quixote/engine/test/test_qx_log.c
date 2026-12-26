/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdlib.h>
#include <string.h>

#include "qx_json.h"
#include "qx_log.h"
#include "test/ftest.h"

#define GOLDEN_BYTES 175
#define HEADER_BYTES 8
#define BYTES_MAX 4096

#define GOLDEN_HEX                                                           \
  "76646c6f6700010a020701ccf6b1baaa34010a666f6375732e63726f7001056672616d65" \
  "01066f6666736574010973686172706e65737303050003010203100f00008203850404f4" \
  "6e2c280ccac43f010c666f6375732e63686f73656e030404020102110780050102820361" \
  "020702a08db2baaa34010d6672616d652e6465636964656401056672616d650102746f01" \
  "026f6b030500030102030109636f6e6669726d656410081301030282050402"

#define GOLDEN_JSON_LINES                                                     \
  "{\"id\":\"1.1\",\"t\":1798103137100,\"topic\":\"focus.crop\",\"frame\":2," \
  "\"offset\":-259,\"sharpness\":0.162416}\n"                                 \
  "{\"id\":\"1.2\",\"t\":1798103137420,\"topic\":\"focus.chosen\","           \
  "\"frame\":2,\"offset\":-49,\"cause\":[\"1.1\"]}\n"                         \
  "{\"id\":\"2.1\",\"t\":1798103139990,\"topic\":\"frame.decided\","          \
  "\"frame\":2,\"to\":\"confirmed\",\"ok\":true,\"cause\":[\"1.2\"]}\n"

#define HEADER_HEX "76646c6f6700010a"
#define BLOCK_ONE_HEX "02020100"
#define TOPIC_A_WORD_HEX "010161"
#define KIND_A_WITH_NO_FIELDS_HEX "03020000"
#define CUT_OFF_END_JSON "{\"end\":\"cut_off\"}\n"
#define MALFORMED_END_JSON "{\"end\":\"malformed\"}\n"

static size_t from_hex(const char* hex, uint8_t* bytes) {
  size_t count = 0;
  for(; hex[0] != 0 && hex[1] != 0; hex += 2) {
    char pair[3] = {hex[0], hex[1], 0};
    bytes[count++] = (uint8_t)strtoul(pair, NULL, 16);
  }
  return count;
}

typedef struct log_run {
  int32_t status;
  ft_err error;
  qx_out out;
} log_run;

static log_run run_read(const uint8_t* bytes, size_t length) {
  log_run run = {0, {""}, {NULL, 0, 0}};
  run.status = qx_log_read(bytes, length, &run.out, &run.error);
  return run;
}

static log_run run_index(const uint8_t* bytes, size_t length) {
  log_run run = {0, {""}, {NULL, 0, 0}};
  run.status = qx_log_index(bytes, length, &run.out, &run.error);
  return run;
}

static bool says(const log_run* run, const char* want) {
  return run->status == 0 &&
         run->out.length == strlen(want) &&
         (run->out.length == 0 ||
          memcmp(run->out.bytes, want, run->out.length) == 0);
}

static bool reads_as(const char* hex, const char* want) {
  uint8_t bytes[BYTES_MAX];
  size_t length = from_hex(hex, bytes);
  log_run run = run_read(bytes, length);
  bool same = says(&run, want);
  if(same == false)
    fprintf(stderr, "read gave %.*s\n", (int)run.out.length,
            run.out.bytes ? (const char*)run.out.bytes : "");
  qx_out_free(&run.out);
  return same;
}

static bool indexes_as(const char* hex, const char* want) {
  uint8_t bytes[BYTES_MAX];
  size_t length = from_hex(hex, bytes);
  log_run run = run_index(bytes, length);
  bool same = says(&run, want);
  if(same == false)
    fprintf(stderr, "index gave %.*s\n", (int)run.out.length,
            run.out.bytes ? (const char*)run.out.bytes : "");
  qx_out_free(&run.out);
  return same;
}

static qx_json* parse_out(const log_run* run) {
  ft_err error;
  return qx_json_parse((const char*)run->out.bytes, run->out.length, &error);
}

static void test_the_reference_log_reads_as_its_json_lines(void) {
  uint8_t bytes[BYTES_MAX];
  size_t length = from_hex(GOLDEN_HEX, bytes);
  CHECK(length == GOLDEN_BYTES);
  log_run run = run_read(bytes, length);
  CHECK(says(&run, GOLDEN_JSON_LINES));
  CHECK(run.out.bytes[run.out.length] == 0);
  qx_out_free(&run.out);
}

typedef struct golden_boundary {
  size_t at;
  size_t lines;
} golden_boundary;

static const golden_boundary GOLDEN_BOUNDARIES[] = {
  {8, 0},   {17, 0},  {29, 0},  {36, 0},  {44, 0},  {55, 0},  {62, 0},
  {79, 1},  {93, 1},  {99, 1},  {108, 2}, {117, 2}, {132, 2}, {139, 2},
  {143, 2}, {147, 2}, {154, 2}, {165, 2}, {175, 3},
};

static void test_a_log_cut_at_any_byte_reads_up_to_its_last_whole_line(void) {
  uint8_t bytes[BYTES_MAX];
  size_t length = from_hex(GOLDEN_HEX, bytes);
  for(size_t cut = HEADER_BYTES; cut <= length; cut++) {
    golden_boundary last = GOLDEN_BOUNDARIES[0];
    size_t lines_end = 0;
    for(size_t i = 0; i < sizeof GOLDEN_BOUNDARIES / sizeof *GOLDEN_BOUNDARIES;
        i++)
      if(GOLDEN_BOUNDARIES[i].at <= cut) last = GOLDEN_BOUNDARIES[i];
    log_run read = run_read(bytes, cut);
    size_t end_bytes = last.at == cut ? 0 : strlen(CUT_OFF_END_JSON);
    CHECK(read.status == 0);
    CHECK(read.out.length >= end_bytes);
    read.out.length -= end_bytes;
    CHECK(end_bytes == 0 || memcmp(read.out.bytes + read.out.length,
                                   CUT_OFF_END_JSON, end_bytes) == 0);
    for(size_t i = 0; i < read.out.length; i++)
      lines_end += read.out.bytes[i] == '\n';
    CHECK(lines_end == last.lines);
    CHECK(read.out.length == 0 || read.out.bytes[read.out.length - 1] == '\n');
    CHECK(read.out.length <= strlen(GOLDEN_JSON_LINES));
    CHECK(read.out.length == 0 ||
          memcmp(read.out.bytes, GOLDEN_JSON_LINES, read.out.length) == 0);
    log_run index = run_index(bytes, cut);
    CHECK(index.status == 0);
    qx_json* parsed = parse_out(&index);
    CHECK(parsed != NULL);
    CHECK(qx_json_get(parsed, "whole_bytes")->number == (double)last.at);
    CHECK(qx_json_get(parsed, "lines")->number == (double)last.lines);
    CHECK(qx_json_string_is(qx_json_get(parsed, "end"),
                            last.at == cut ? "whole" : "cut_off"));
    qx_json_free(parsed);
    qx_out_free(&read.out);
    qx_out_free(&index.out);
  }
}

static void test_the_index_names_the_latest_line_of_each_frame(void) {
  uint8_t bytes[BYTES_MAX];
  size_t length = from_hex(GOLDEN_HEX, bytes);
  CHECK(indexes_as(
    GOLDEN_HEX,
    "{\"whole_bytes\":175,\"last_block\":2,\"lines\":3,\"topics\":{"
    "\"focus.crop\":\"1.1\",\"focus.chosen\":\"1.2\","
    "\"frame.decided\":\"2.1\"},\"frames\":{\"2\":{\"focus.crop\":\"1.1\","
    "\"focus.chosen\":\"1.2\",\"frame.decided\":\"2.1\"}},"
    "\"end\":\"whole\"}"));
  log_run run = run_index(bytes, length);
  qx_json* parsed = parse_out(&run);
  CHECK(parsed != NULL);
  CHECK(qx_json_get(parsed, "whole_bytes")->number == 175);
  CHECK(qx_json_get(parsed, "last_block")->number == 2);
  CHECK(qx_json_get(qx_json_get(parsed, "frames"), "2")->count == 3);
  qx_json_free(parsed);
  qx_out_free(&run.out);
}

static void test_a_record_of_an_unknown_kind_is_skipped(void) {
  uint8_t bytes[BYTES_MAX];
  uint8_t with_unknown[BYTES_MAX];
  size_t length = from_hex(GOLDEN_HEX, bytes);
  const uint8_t unknown[] = {0x0f, 0x02, 0xaa, 0xbb};
  memcpy(with_unknown, bytes, HEADER_BYTES);
  memcpy(with_unknown + HEADER_BYTES, unknown, sizeof unknown);
  memcpy(with_unknown + HEADER_BYTES + sizeof unknown, bytes + HEADER_BYTES,
         length - HEADER_BYTES);
  log_run run = run_read(with_unknown, length + sizeof unknown);
  CHECK(says(&run, GOLDEN_JSON_LINES));
  qx_out_free(&run.out);
  run = run_index(with_unknown, length + sizeof unknown);
  qx_json* parsed = parse_out(&run);
  CHECK(qx_json_get(parsed, "whole_bytes")->number == 179);
  qx_json_free(parsed);
  qx_out_free(&run.out);
}

static bool is_refused_saying(const uint8_t* bytes, size_t length,
                              const char* message) {
  log_run read = run_read(bytes, length);
  log_run index = run_index(bytes, length);
  bool refused = read.status == -1 &&
                 index.status == -1 &&
                 strcmp(read.error.message, message) == 0 &&
                 strcmp(index.error.message, message) == 0;
  qx_out_free(&read.out);
  qx_out_free(&index.out);
  return refused;
}

static void test_what_is_no_log_is_refused(void) {
  uint8_t bytes[BYTES_MAX];
  size_t length = from_hex(GOLDEN_HEX, bytes);
  CHECK(is_refused_saying(bytes, 0, "not a scan log"));
  CHECK(is_refused_saying(bytes, 7, "not a scan log"));
  CHECK(is_refused_saying((const uint8_t*)"not a log at all", 16,
                          "not a scan log"));
  bytes[6] = 2;
  CHECK(
    is_refused_saying(bytes, length, "this log was made by a newer version"));
  bytes[6] = 0;
  CHECK(is_refused_saying(bytes, length, "not a scan log"));
  bytes[6] = 1;
  bytes[7] = 0x0d;
  CHECK(is_refused_saying(bytes, length, "not a scan log"));
}

static void test_a_log_with_only_its_start_has_nothing_to_read(void) {
  CHECK(reads_as(HEADER_HEX, ""));
  CHECK(indexes_as(HEADER_HEX,
                   "{\"whole_bytes\":8,\"last_block\":0,\"lines\":0,"
                   "\"topics\":{},\"frames\":{},"
                   "\"end\":\"whole\"}"));
}

static void test_text_is_escaped(void) {
  const char* log = HEADER_HEX BLOCK_ONE_HEX TOPIC_A_WORD_HEX
    "03030001"
    "00"
    "100b00000607"
    "6122620a3c63"
    "3e";
  uint8_t bytes[BYTES_MAX];
  size_t length = from_hex(log, bytes);
  log_run run = run_read(bytes, length);
  CHECK(run.status == 0);
  qx_json* parsed = parse_out(&run);
  CHECK(parsed != NULL);
  const qx_json* word = qx_json_get(parsed, "a");
  CHECK(word != NULL && word->type == QX_JSON_STRING);
  CHECK(word->string_length == 7);
  CHECK(memcmp(word->string, "a\"b\n<c>", 7) == 0);
  CHECK(strstr((const char*)run.out.bytes, "\"a\\\"b\\") != NULL);
  CHECK(strstr((const char*)run.out.bytes, "<c>\"") != NULL);
  qx_json_free(parsed);
  qx_out_free(&run.out);
}

#define FILE_LOG_HEX       \
  HEADER_HEX BLOCK_ONE_HEX \
    "01"                   \
    "01"                   \
    "61"                   \
    "01"                   \
    "04"                   \
    "66696c65"             \
    "03"                   \
    "03"                   \
    "00"                   \
    "01"                   \
    "01"                   \
    "10"                   \
    "09"                   \
    "00"                   \
    "00"                   \
    "06"                   \
    "05"                   \
    "782e646e67"           \
    "10"                   \
    "05"                   \
    "00"                   \
    "00"                   \
    "06"                   \
    "01"                   \
    "79"                   \
    "10"                   \
    "09"                   \
    "00"                   \
    "00"                   \
    "06"                   \
    "05"                   \
    "782e646e67"

#define FRAMES_LOG_HEX     \
  HEADER_HEX BLOCK_ONE_HEX \
    "01"                   \
    "01"                   \
    "61"                   \
    "01"                   \
    "05"                   \
    "6672616d65"           \
    "01"                   \
    "06"                   \
    "6672616d6573"         \
    "03"                   \
    "04"                   \
    "00"                   \
    "02"                   \
    "01"                   \
    "02"                   \
    "10"                   \
    "07"                   \
    "00"                   \
    "00"                   \
    "85"                   \
    "07"                   \
    "02"                   \
    "83"                   \
    "84"                   \
    "10"                   \
    "09"                   \
    "00"                   \
    "00"                   \
    "80"                   \
    "07"                   \
    "03"                   \
    "85"                   \
    "03"                   \
    "02"                   \
    "83"

static void test_frames_come_from_frame_and_frames_in_number_order(void) {
  CHECK(indexes_as(FRAMES_LOG_HEX,
                   "{\"whole_bytes\":56,\"last_block\":1,\"lines\":2,"
                   "\"topics\":{\"a\":\"1.2\"},"
                   "\"frames\":{\"0\":{\"a\":\"1.2\"},\"1\":{\"a\":\"1.2\"},"
                   "\"3\":{\"a\":\"1.2\"},"
                   "\"4\":{\"a\":\"1.1\"},\"5\":{\"a\":\"1.2\"}},"
                   "\"end\":\"whole\"}"));
}

#define LINE_ONE_HEX "10020000"
#define LINE_THREE_HEX "1003000083"
#define A_THEN_ONE_LINE_HEX                                           \
  HEADER_HEX BLOCK_ONE_HEX TOPIC_A_WORD_HEX KIND_A_WITH_NO_FIELDS_HEX \
    LINE_ONE_HEX
#define LINE_ONE_JSON "{\"id\":\"1.1\",\"t\":0,\"topic\":\"a\"}\n"

static void test_causes_name_lines_of_this_block_and_of_others(void) {
  CHECK(reads_as(A_THEN_ONE_LINE_HEX "10030001"
                                     "02",
                 LINE_ONE_JSON "{\"id\":\"1.2\",\"t\":0,\"topic\":\"a\","
                               "\"cause\":[\"1.1\"]}\n"));
  CHECK(reads_as(A_THEN_ONE_LINE_HEX "02020200"
                                     "010161"
                                     "03020000"
                                     "10040001"
                                     "0301",
                 LINE_ONE_JSON "{\"id\":\"2.1\",\"t\":0,\"topic\":\"a\","
                               "\"cause\":[\"1.1\"]}\n"));
}

static void test_a_cause_that_names_no_line_ends_the_log(void) {
  CHECK(reads_as(A_THEN_ONE_LINE_HEX "10030001"
                                     "04",
                 LINE_ONE_JSON MALFORMED_END_JSON));
  CHECK(reads_as(A_THEN_ONE_LINE_HEX "10030001"
                                     "00",
                 LINE_ONE_JSON MALFORMED_END_JSON));
  CHECK(
    reads_as(HEADER_HEX BLOCK_ONE_HEX TOPIC_A_WORD_HEX KIND_A_WITH_NO_FIELDS_HEX
             "10030001"
             "02",
             MALFORMED_END_JSON));
  CHECK(reads_as(A_THEN_ONE_LINE_HEX "10040001"
                                     "0300",
                 LINE_ONE_JSON MALFORMED_END_JSON));
}

static void test_the_log_ends_at_the_first_record_that_is_not_right(void) {
  CHECK(reads_as(A_THEN_ONE_LINE_HEX "11020000" LINE_ONE_HEX,
                 LINE_ONE_JSON MALFORMED_END_JSON));
  CHECK(indexes_as(A_THEN_ONE_LINE_HEX "11020000" LINE_ONE_HEX,
                   "{\"whole_bytes\":23,\"last_block\":1,\"lines\":1,"
                   "\"topics\":{\"a\":\"1.1\"},\"frames\":{},"
                   "\"end\":\"malformed\"}"));
  CHECK(reads_as(HEADER_HEX "1002"
                            "0000",
                 MALFORMED_END_JSON));
  CHECK(reads_as(HEADER_HEX BLOCK_ONE_HEX "ffffffffffffffffffff01",
                 MALFORMED_END_JSON));
  CHECK(
    reads_as(HEADER_HEX BLOCK_ONE_HEX "01ffffffffff0f61", CUT_OFF_END_JSON));
  CHECK(reads_as(HEADER_HEX BLOCK_ONE_HEX "0201"
                                          "01",
                 MALFORMED_END_JSON));
  CHECK(reads_as(A_THEN_ONE_LINE_HEX "1003000000",
                 LINE_ONE_JSON MALFORMED_END_JSON));
}

static void test_a_field_named_like_the_line_reads_with_an_underscore(void) {
  const char* names[] = {"id", "t", "topic", "cause"};
  const char* hex_names[] = {"6964", "74", "746f706963", "6361757365"};
  for(size_t i = 0; i < sizeof names / sizeof *names; i++) {
    char hex[512];
    char want[256];
    snprintf(hex, sizeof hex,
             "%s%s%s01%02zx%s0303000101" LINE_THREE_HEX LINE_THREE_HEX,
             HEADER_HEX, BLOCK_ONE_HEX, TOPIC_A_WORD_HEX, strlen(names[i]),
             hex_names[i]);
    snprintf(want, sizeof want,
             "{\"id\":\"1.1\",\"t\":0,\"topic\":\"a\",\"_%s\":3}\n"
             "{\"id\":\"1.2\",\"t\":0,\"topic\":\"a\",\"_%s\":3}\n",
             names[i], names[i]);
    CHECK(reads_as(hex, want));
  }
}

#define VALUE_LOG_HEX                       \
  HEADER_HEX BLOCK_ONE_HEX TOPIC_A_WORD_HEX \
    "010176"                                \
    "0303000101"

static bool value_reads_as(const char* value_hex, const char* want_json) {
  char hex[1024];
  char want[1024];
  snprintf(hex, sizeof hex, "%s10%02zx0000%s", VALUE_LOG_HEX,
           2 + strlen(value_hex) / 2, value_hex);
  snprintf(want, sizeof want,
           "{\"id\":\"1.1\",\"t\":0,\"topic\":\"a\",\"v\":%s}\n",
           want_json != NULL ? want_json : "");
  return reads_as(hex, want_json != NULL ? want : MALFORMED_END_JSON);
}

static void test_every_kind_of_value_reads_as_json(void) {
  CHECK(value_reads_as("00", "null"));
  CHECK(value_reads_as("01", "false"));
  CHECK(value_reads_as("02", "true"));
  CHECK(value_reads_as("0300", "0"));
  CHECK(value_reads_as("0301", "-1"));
  CHECK(value_reads_as("0302", "1"));
  CHECK(value_reads_as("80", "0"));
  CHECK(value_reads_as("ff", "127"));
  CHECK(value_reads_as("040000000000000840", "3"));
  CHECK(value_reads_as("04000000000000f87f", "null"));
  CHECK(value_reads_as("04000000000000f07f", "null"));
  CHECK(
    value_reads_as("05"
                   "00",
                   "\"a\""));
  CHECK(
    value_reads_as("06"
                   "02"
                   "6869",
                   "\"hi\""));
  CHECK(
    value_reads_as("06"
                   "00",
                   "\"\""));
  CHECK(
    value_reads_as("06"
                   "02"
                   "c3a9",
                   "\"\xc3\xa9\""));
  CHECK(
    value_reads_as("07"
                   "02"
                   "83"
                   "00",
                   "[3,null]"));
  CHECK(
    value_reads_as("08"
                   "01"
                   "00"
                   "83",
                   "{\"a\":3}"));
  CHECK(
    value_reads_as("07"
                   "00",
                   "[]"));
  CHECK(
    value_reads_as("08"
                   "00",
                   "{}"));
}

static void test_a_value_that_is_not_right_ends_the_log(void) {
  CHECK(
    value_reads_as("05"
                   "05",
                   NULL));
  CHECK(value_reads_as("09", NULL));
  CHECK(
    value_reads_as("06"
                   "03"
                   "6869",
                   NULL));
  CHECK(
    value_reads_as("06"
                   "01"
                   "ff",
                   NULL));
  CHECK(
    value_reads_as("06"
                   "02"
                   "c0af",
                   NULL));
  CHECK(
    value_reads_as("06"
                   "03"
                   "eda080",
                   NULL));
  CHECK(
    value_reads_as("06"
                   "04"
                   "f4908080",
                   NULL));
  CHECK(
    value_reads_as("06"
                   "03"
                   "610062",
                   "\"a\\u0000b\""));
  CHECK(
    value_reads_as("07"
                   "ffffffff0f",
                   NULL));
  CHECK(
    value_reads_as("08"
                   "02"
                   "00"
                   "83",
                   NULL));
  CHECK(
    value_reads_as("08"
                   "01"
                   "05"
                   "83",
                   NULL));
  CHECK(
    value_reads_as("04"
                   "0000",
                   NULL));
  CHECK(
    value_reads_as("03"
                   "ffffffffffffffffffff",
                   NULL));
}

static void test_nesting_is_allowed_to_eight_deep(void) {
  CHECK(
    value_reads_as("0701"
                   "0701"
                   "0701"
                   "0701"
                   "0701"
                   "0701"
                   "0701"
                   "0701"
                   "00",
                   "[[[[[[[[null]]]]]]]]"));
  CHECK(
    value_reads_as("0701"
                   "0701"
                   "0701"
                   "0701"
                   "0701"
                   "0701"
                   "0701"
                   "0701"
                   "0701"
                   "00",
                   NULL));
  CHECK(
    value_reads_as("0801"
                   "00"
                   "0801"
                   "00"
                   "0801"
                   "00"
                   "0801"
                   "00"
                   "0801"
                   "00"
                   "0801"
                   "00"
                   "0801"
                   "00"
                   "0801"
                   "00"
                   "0801"
                   "00"
                   "00",
                   NULL));
}

static void test_the_index_of_any_log_parses(void) {
  const char* logs[] = {GOLDEN_HEX, FILE_LOG_HEX, FRAMES_LOG_HEX,
                        A_THEN_ONE_LINE_HEX};
  for(size_t i = 0; i < sizeof logs / sizeof *logs; i++) {
    uint8_t bytes[BYTES_MAX];
    size_t length = from_hex(logs[i], bytes);
    log_run run = run_index(bytes, length);
    qx_json* parsed = parse_out(&run);
    CHECK(parsed != NULL);
    qx_json_free(parsed);
    qx_out_free(&run.out);
  }
}

static void test_a_long_log_reads_every_line(void) {
  uint8_t* bytes = malloc(HEADER_BYTES + 4 + 3 + 4 + 4 * 20000);
  size_t length = from_hex(
    HEADER_HEX BLOCK_ONE_HEX TOPIC_A_WORD_HEX KIND_A_WITH_NO_FIELDS_HEX, bytes);
  for(size_t line = 0; line < 20000; line++)
    length += from_hex(LINE_ONE_HEX, bytes + length);
  log_run run = run_read(bytes, length);
  CHECK(run.status == 0);
  size_t lines = 0;
  for(size_t i = 0; i < run.out.length; i++) lines += run.out.bytes[i] == '\n';
  CHECK(lines == 20000);
  qx_out_free(&run.out);
  run = run_index(bytes, length);
  CHECK(strstr((const char*)run.out.bytes, "\"lines\":20000") != NULL);
  CHECK(strstr((const char*)run.out.bytes, "\"topics\":{\"a\":\"1.20000\"}") !=
        NULL);
  qx_out_free(&run.out);
  free(bytes);
}

static size_t put_varint(uint8_t* bytes, uint64_t value) {
  size_t count = 0;
  while(value >= 0x80) {
    bytes[count++] = (uint8_t)(value | 0x80);
    value >>= 7;
  }
  bytes[count++] = (uint8_t)value;
  return count;
}

static size_t put_record(uint8_t* bytes, uint8_t opcode, const uint8_t* payload,
                         size_t payload_length) {
  size_t count = 0;
  bytes[count++] = opcode;
  count += put_varint(bytes + count, payload_length);
  memcpy(bytes + count, payload, payload_length);
  return count + payload_length;
}

static size_t put_header_and_block(uint8_t* bytes, uint64_t start_ms) {
  uint8_t payload[16];
  size_t payload_length = 0;
  size_t length = from_hex(HEADER_HEX, bytes);
  payload[payload_length++] = 1;
  payload_length += put_varint(payload + payload_length, start_ms);
  return length + put_record(bytes + length, 2, payload, payload_length);
}

static size_t put_word_and_kind_with_one_field(uint8_t* bytes) {
  const uint8_t topic[] = {'a'};
  const uint8_t kind[] = {0, 1, 0};
  size_t length = put_record(bytes, 1, topic, sizeof topic);
  return length + put_record(bytes + length, 3, kind, sizeof kind);
}

static size_t put_line_with_delta(uint8_t* bytes, uint64_t zigzag_delta) {
  uint8_t payload[32];
  size_t payload_length = put_varint(payload, zigzag_delta);
  payload[payload_length++] = 0;
  payload[payload_length++] = 0;
  return put_record(bytes, 16, payload, payload_length);
}

static log_run read_time_case(uint64_t start_ms, uint64_t zigzag_delta) {
  uint8_t bytes[BYTES_MAX];
  size_t length = put_header_and_block(bytes, start_ms);
  length += put_word_and_kind_with_one_field(bytes + length);
  length += put_line_with_delta(bytes + length, zigzag_delta);
  return run_read(bytes, length);
}

#define TWO_TO_THE_53 9007199254740992ull

static void test_a_time_beyond_what_a_number_holds_ends_the_log(void) {
  const struct {
    uint64_t start_ms;
    uint64_t zigzag_delta;
    const char* want_time_text;
  } cases[] = {
    {TWO_TO_THE_53, 0, "\"t\":9007199254740992,"},
    {0, 1, "\"t\":-1,"},
    {TWO_TO_THE_53, 2, NULL},
    {TWO_TO_THE_53 + 1, 0, NULL},
    {0, 2 * (TWO_TO_THE_53 + 1), NULL},
    {0, 2 * (TWO_TO_THE_53 + 1) - 1, NULL},
    {TWO_TO_THE_53, UINT64_MAX - 1, NULL},
    {TWO_TO_THE_53, UINT64_MAX, NULL},
  };
  for(size_t i = 0; i < sizeof cases / sizeof *cases; i++) {
    log_run run = read_time_case(cases[i].start_ms, cases[i].zigzag_delta);
    CHECK(run.status == 0);
    if(cases[i].want_time_text == NULL)
      CHECK(says(&run, MALFORMED_END_JSON));
    else
      CHECK(strstr((const char*)run.out.bytes, cases[i].want_time_text) !=
            NULL);
    qx_out_free(&run.out);
  }
}

static void test_a_block_start_beyond_what_a_number_holds_ends_the_log(void) {
  uint8_t bytes[BYTES_MAX];
  size_t length = put_header_and_block(bytes, TWO_TO_THE_53);
  log_run run = run_index(bytes, length);
  CHECK(strstr((const char*)run.out.bytes, "\"last_block\":1,") != NULL);
  qx_out_free(&run.out);
  length = put_header_and_block(bytes, TWO_TO_THE_53 + 1);
  run = run_index(bytes, length);
  CHECK(strstr((const char*)run.out.bytes, "\"whole_bytes\":8,") != NULL);
  CHECK(strstr((const char*)run.out.bytes, "\"last_block\":0,") != NULL);
  CHECK(strstr((const char*)run.out.bytes, "\"end\":\"malformed\"") != NULL);
  qx_out_free(&run.out);
}

static void test_a_kind_with_bytes_left_over_ends_the_log(void) {
  CHECK(indexes_as(HEADER_HEX BLOCK_ONE_HEX TOPIC_A_WORD_HEX "0303000000",
                   "{\"whole_bytes\":15,\"last_block\":1,\"lines\":0,"
                   "\"topics\":{},\"frames\":{},"
                   "\"end\":\"malformed\"}"));
  CHECK(indexes_as(HEADER_HEX BLOCK_ONE_HEX TOPIC_A_WORD_HEX "03020000",
                   "{\"whole_bytes\":19,\"last_block\":1,\"lines\":0,"
                   "\"topics\":{},\"frames\":{},"
                   "\"end\":\"whole\"}"));
}

#define FRAMES_PREFIX_HEX                   \
  HEADER_HEX BLOCK_ONE_HEX TOPIC_A_WORD_HEX \
    "01056672616d65"                        \
    "01066672616d6573"                      \
    "030400020102"

static void test_a_frame_number_must_be_a_whole_number_of_zero_or_more(void) {
  CHECK(indexes_as(FRAMES_PREFIX_HEX "10170000"
                                     "040000000000000440"
                                     "0702"
                                     "04000000000000f83f"
                                     "83",
                   "{\"whole_bytes\":61,\"last_block\":1,\"lines\":1,"
                   "\"topics\":{\"a\":\"1.1\"},"
                   "\"frames\":{\"3\":{\"a\":\"1.1\"}},"
                   "\"end\":\"whole\"}"));
  CHECK(indexes_as(FRAMES_PREFIX_HEX "10080000"
                                     "0301"
                                     "0701"
                                     "0301",
                   "{\"whole_bytes\":46,\"last_block\":1,\"lines\":1,"
                   "\"topics\":{\"a\":\"1.1\"},\"frames\":{},"
                   "\"end\":\"whole\"}"));
}

static void test_the_index_says_how_the_log_ends(void) {
  const char* whole = "\"end\":\"whole\"";
  const char* cut_off = "\"end\":\"cut_off\"";
  const char* malformed = "\"end\":\"malformed\"";
  const struct {
    const char* hex;
    const char* end;
  } cases[] = {
    {HEADER_HEX, whole},
    {HEADER_HEX "0f02aabb", whole},
    {HEADER_HEX "0f03aabb", cut_off},
    {HEADER_HEX "0f", cut_off},
    {HEADER_HEX "ff", cut_off},
    {HEADER_HEX "0fff", cut_off},
    {HEADER_HEX "01ff0f", cut_off},
    {HEADER_HEX "ffffffffffffffffffff01", malformed},
    {HEADER_HEX "ffffffffffffffffff", cut_off},
    {HEADER_HEX "0fffffffffffffffffffff01", malformed},
    {HEADER_HEX "1002"
                "0000",
     malformed},
    {A_THEN_ONE_LINE_HEX "11020000", malformed},
    {A_THEN_ONE_LINE_HEX "1003000000", malformed},
    {A_THEN_ONE_LINE_HEX "100400", cut_off},
  };
  for(size_t i = 0; i < sizeof cases / sizeof *cases; i++) {
    uint8_t bytes[BYTES_MAX];
    size_t length = from_hex(cases[i].hex, bytes);
    log_run run = run_index(bytes, length);
    CHECK(run.status == 0);
    CHECK(strstr((const char*)run.out.bytes, cases[i].end) != NULL);
    qx_out_free(&run.out);
  }
}

static void test_a_long_word_is_refused_whatever_refers_to_it(void) {
  enum { WORD_BYTES = 20000, REFERENCES = 10000 };
  const uint8_t kind[] = {0, 1, 0};
  const uint8_t line[] = {0, 0, 5, 0};
  uint8_t* bytes = malloc(64 + WORD_BYTES + 6 * REFERENCES);
  uint8_t* word = malloc(WORD_BYTES);
  size_t length = put_header_and_block(bytes, 0);
  size_t whole_bytes = length;
  memset(word, 'w', WORD_BYTES);
  length += put_record(bytes + length, 1, word, WORD_BYTES);
  length += put_record(bytes + length, 3, kind, sizeof kind);
  for(size_t i = 0; i < REFERENCES; i++)
    length += put_record(bytes + length, 16, line, sizeof line);
  log_run read = run_read(bytes, length);
  CHECK(says(&read, MALFORMED_END_JSON));
  log_run index = run_index(bytes, length);
  char want[128];
  snprintf(want, sizeof want, "\"whole_bytes\":%zu,", whole_bytes);
  CHECK(strstr((const char*)index.out.bytes, "\"end\":\"malformed\"") != NULL);
  CHECK(strstr((const char*)index.out.bytes, want) != NULL);
  qx_out_free(&read.out);
  qx_out_free(&index.out);
  free(word);
  free(bytes);
}

static void test_a_word_of_sixty_four_bytes_is_fine_and_65_is_not(void) {
  uint8_t bytes[BYTES_MAX];
  uint8_t word[65];
  size_t length = put_header_and_block(bytes, 0);
  memset(word, 'w', sizeof word);
  length += put_record(bytes + length, 1, word, 64);
  log_run run = run_index(bytes, length);
  CHECK(strstr((const char*)run.out.bytes, "\"end\":\"whole\"") != NULL);
  qx_out_free(&run.out);
  length += put_record(bytes + length, 1, word, 65);
  run = run_index(bytes, length);
  CHECK(strstr((const char*)run.out.bytes, "\"end\":\"malformed\"") != NULL);
  qx_out_free(&run.out);
}

static void test_a_word_that_is_not_utf8_ends_the_log_where_it_stands(void) {
  CHECK(indexes_as(HEADER_HEX BLOCK_ONE_HEX "0102c328",
                   "{\"whole_bytes\":12,\"last_block\":1,\"lines\":0,"
                   "\"topics\":{},\"frames\":{},"
                   "\"end\":\"malformed\"}"));
}

static size_t put_log_with_wide_lines(uint8_t* bytes, size_t fields,
                                      size_t lines) {
  uint8_t word[64];
  uint8_t* payload = malloc(fields + 8);
  size_t length = put_header_and_block(bytes, 0);
  size_t payload_length = 0;
  memset(word, 'k', sizeof word);
  length += put_record(bytes + length, 1, word, sizeof word);
  payload[payload_length++] = 0;
  payload_length += put_varint(payload + payload_length, fields);
  memset(payload + payload_length, 0, fields);
  length += put_record(bytes + length, 3, payload, payload_length + fields);
  payload_length = 2;
  payload[0] = 0;
  payload[1] = 0;
  memset(payload + 2, 0, fields);
  for(size_t i = 0; i < lines; i++)
    length += put_record(bytes + length, 16, payload, 2 + fields);
  free(payload);
  return length;
}

static void
test_a_log_that_would_read_as_over_32_mib_is_refused_but_has_an_index(void) {
  enum { FIELDS = 60000, LINES = 8, FEWER_LINES = 7 };
  uint8_t* bytes = malloc(100 + (size_t)(FIELDS + 8) * (LINES + 1));
  size_t length = put_log_with_wide_lines(bytes, FIELDS, LINES);
  log_run read = run_read(bytes, length);
  CHECK(read.status == -1);
  CHECK(strcmp(read.error.message, "this log holds too much to read") == 0);
  log_run index = run_index(bytes, length);
  CHECK(index.status == 0);
  CHECK(strstr((const char*)index.out.bytes, "\"lines\":8,") != NULL);
  CHECK(strstr((const char*)index.out.bytes, "\"end\":\"whole\"") != NULL);
  qx_out_free(&read.out);
  qx_out_free(&index.out);
  length = put_log_with_wide_lines(bytes, FIELDS, FEWER_LINES);
  read = run_read(bytes, length);
  CHECK(read.status == 0);
  CHECK(read.out.length > FEWER_LINES * FIELDS * 72);
  qx_out_free(&read.out);
  index = run_index(bytes, length);
  CHECK(index.status == 0);
  qx_out_free(&index.out);
  free(bytes);
}

static void test_a_log_of_a_hundred_thousand_ordinary_lines_reads(void) {
  enum { LINES = 100000, LINE_ROOM_BYTES = 128, TEXT_VALUE = 6 };
  static const char TEXT[] =
    "frame 7: 6x6, 3460 ppi, focus -49 half steps from the frame before: "
    "scanned and saved";
  const char* words[] = {"message", "source", "text", "frame"};
  const uint8_t kind[] = {0, 3, 1, 3, 2};
  uint8_t* bytes = malloc(BYTES_MAX + (size_t)LINES * LINE_ROOM_BYTES);
  size_t length = put_header_and_block(bytes, 1798103137100);
  size_t lines = 0;
  for(size_t i = 0; i < sizeof words / sizeof *words; i++)
    length +=
      put_record(bytes + length, 1, (const uint8_t*)words[i], strlen(words[i]));
  length += put_record(bytes + length, 3, kind, sizeof kind);
  for(size_t i = 0; i < LINES; i++) {
    const uint8_t start_of_first_line[] = {74, 0, 5, 1, 0x87, TEXT_VALUE};
    const uint8_t start_of_line[] = {74, 1, 2, 5, 1, 0x87, TEXT_VALUE};
    uint8_t payload[LINE_ROOM_BYTES];
    size_t count = i == 0 ? sizeof start_of_first_line : sizeof start_of_line;
    memcpy(payload, i == 0 ? start_of_first_line : start_of_line, count);
    count += put_varint(payload + count, strlen(TEXT));
    memcpy(payload + count, TEXT, strlen(TEXT));
    length += put_record(bytes + length, 16, payload, count + strlen(TEXT));
  }
  log_run run = run_read(bytes, length);
  CHECK(run.status == 0);
  for(size_t i = 0; i < run.out.length; i++) lines += run.out.bytes[i] == '\n';
  CHECK(lines == LINES);
  CHECK(run.out.length > (size_t)LINES * 190);
  qx_out_free(&run.out);
  run = run_index(bytes, length);
  CHECK(run.status == 0);
  CHECK(strstr((const char*)run.out.bytes, "\"end\":\"whole\"") != NULL);
  qx_out_free(&run.out);
  free(bytes);
}

int main(void) {
  test_the_reference_log_reads_as_its_json_lines();
  test_a_log_cut_at_any_byte_reads_up_to_its_last_whole_line();
  test_the_index_names_the_latest_line_of_each_frame();
  test_a_record_of_an_unknown_kind_is_skipped();
  test_what_is_no_log_is_refused();
  test_a_log_with_only_its_start_has_nothing_to_read();
  test_text_is_escaped();
  test_frames_come_from_frame_and_frames_in_number_order();
  test_causes_name_lines_of_this_block_and_of_others();
  test_a_cause_that_names_no_line_ends_the_log();
  test_the_log_ends_at_the_first_record_that_is_not_right();
  test_a_field_named_like_the_line_reads_with_an_underscore();
  test_every_kind_of_value_reads_as_json();
  test_a_value_that_is_not_right_ends_the_log();
  test_nesting_is_allowed_to_eight_deep();
  test_the_index_of_any_log_parses();
  test_a_long_log_reads_every_line();
  test_a_time_beyond_what_a_number_holds_ends_the_log();
  test_a_block_start_beyond_what_a_number_holds_ends_the_log();
  test_a_kind_with_bytes_left_over_ends_the_log();
  test_a_frame_number_must_be_a_whole_number_of_zero_or_more();
  test_the_index_says_how_the_log_ends();
  test_a_long_word_is_refused_whatever_refers_to_it();
  test_a_word_of_sixty_four_bytes_is_fine_and_65_is_not();
  test_a_word_that_is_not_utf8_ends_the_log_where_it_stands();
  test_a_log_that_would_read_as_over_32_mib_is_refused_but_has_an_index();
  test_a_log_of_a_hundred_thousand_ordinary_lines_reads();
  return TEST_DONE();
}
