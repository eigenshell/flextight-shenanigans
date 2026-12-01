/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fmt.h"

#define HEAD_HEX_CHARS (2 * FT_HEAD_CAPTURE_BYTES)

static int g_checks = 0;

static void check(int cond, const char* what) {
  g_checks++;
  if(!cond) {
    fprintf(stderr, "FAIL: %s (check #%d)\n", what, g_checks);
    exit(1);
  }
}

static int quoted_field_or_minus_one(const char* rec, const char* name,
                                     char* out, size_t out_capacity_with_nul) {
  char key[64];
  const char* q;
  size_t len;
  sprintf(key, "\"%s\":\"", name);
  q = strstr(rec, key);
  if(!q) return -1;
  q += strlen(key);
  {
    const char* e = strchr(q, '"');
    if(!e) return -1;
    len = (size_t)(e - q);
    if(len + 1 > out_capacity_with_nul) return -1;
    memcpy(out, q, len);
    out[len] = '\0';
    return (int)len;
  }
}

static int numeric_field_or_minus_one(const char* rec, const char* name,
                                      char* out, size_t out_capacity_with_nul) {
  char key[64];
  const char* q;
  const char* e;
  size_t len;
  sprintf(key, "\"%s\":", name);
  q = strstr(rec, key);
  if(!q) return -1;
  q += strlen(key);
  e = q;
  while(*e >= '0' && *e <= '9') e++;
  len = (size_t)(e - q);
  if(len + 1 > out_capacity_with_nul) return -1;
  memcpy(out, q, len);
  out[len] = '\0';
  return (int)len;
}

static int decode_hex_or_minus_one(const char* s, unsigned char* out,
                                   int maxout) {
  int n = 0;
  while(s[0] && s[1]) {
    int hi, lo;
    if(n >= maxout) return -1;
    hi = s[0] >= 'a' ? s[0] - 'a' + 10 : s[0] - '0';
    lo = s[1] >= 'a' ? s[1] - 'a' + 10 : s[1] - '0';
    if(hi < 0 || hi > 15 || lo < 0 || lo > 15) return -1;
    out[n++] = (unsigned char)((hi << 4) | lo);
    s += 2;
  }
  if(s[0] != '\0') return -1;
  return n;
}

static void check_one_object_of_eleven_fields_without_spaces(const char* rec) {
  int braces = 0, commas = 0, i, inq = 0;
  for(i = 0; rec[i]; i++) {
    if(rec[i] == '"') inq = !inq;
    if(inq) continue;
    if(rec[i] == '{')
      braces++;
    else if(rec[i] == '}')
      braces--;
    else if(rec[i] == ',')
      commas++;
    else if(rec[i] == ' ')
      check(0, "no spaces in record");
  }
  check(braces == 0, "balanced braces");
  check(commas == 10, "11 top-level fields (10 commas)");
  check(rec[0] == '{' && rec[strlen(rec) - 1] == '}', "single JSON object");
}

static char buf[600];

static void test_empty_buffers_on_failure_give_exact_record(void) {
  static const char* expect =
    "{\"h\":\"0x12\",\"pid\":0,\"seq\":0,\"t\":0,\"code\":"
    "\"0x2a002c\",\"in_len\":0,\"in_head\":\"\","
    "\"ok\":0,\"err\":0,\"out_len\":0,\"out_head\":\"\"}";
  int r = ft_fmt_ioctl_record(buf, sizeof buf, 0x12, 0, 0, 0, 0x2a002c, 0,
                              (const unsigned char*)"", 0, 0, 0, 0,
                              (const unsigned char*)"", 0);
  check(r == (int)strlen(expect), "record length matches expected");
  check(strcmp(buf, expect) == 0, "exact record string (empty buffers, ok=0)");
  check_one_object_of_eleven_fields_without_spaces(buf);
}

static void test_four_byte_buffers_round_trip_through_hex(void) {
  static const unsigned char cdb[4] = {0x12, 0x00, 0x00, 0x24};
  char val[HEAD_HEX_CHARS + 1], num[24];
  unsigned char dec[80];
  int n;
  int r = ft_fmt_ioctl_record(buf, sizeof buf, 0x12, 0, 0, 0, 0x2a002c, 4, cdb,
                              4, 1, 0, 36, cdb, 4);
  check(r > 0, "record written");
  check_one_object_of_eleven_fields_without_spaces(buf);
  n = numeric_field_or_minus_one(buf, "seq", num, sizeof num);
  check(n == 1 && strcmp(num, "0") == 0, "seq is 0");
  n = numeric_field_or_minus_one(buf, "t", num, sizeof num);
  check(n == 1 && strcmp(num, "0") == 0, "t is 0");
  n = quoted_field_or_minus_one(buf, "in_head", val, sizeof val);
  check(n == 8 && strcmp(val, "12000024") == 0, "in_head is 12000024");
  n = numeric_field_or_minus_one(buf, "in_len", num, sizeof num);
  check(n == 1 && strcmp(num, "4") == 0, "in_len is 4");
  n = quoted_field_or_minus_one(buf, "out_head", val, sizeof val);
  check(n == 8 && strcmp(val, "12000024") == 0, "out_head is 12000024");
  n = decode_hex_or_minus_one(val, dec, sizeof dec);
  check(n == 4 && memcmp(dec, cdb, 4) == 0, "out_head decodes to input bytes");
  n = quoted_field_or_minus_one(buf, "code", val, sizeof val);
  check(n == 8 && strcmp(val, "0x2a002c") == 0, "code is 0x2a002c");
}

static void test_heads_past_64_bytes_are_truncated_lengths_are_not(void) {
  unsigned char big[100];
  char val[HEAD_HEX_CHARS + 1], num[24];
  unsigned char dec[80];
  int n, r;
  int i;
  for(i = 0; i < 100; i++) big[i] = (unsigned char)i;
  r = ft_fmt_ioctl_record(buf, sizeof buf, 0xAA, 0, 0x123, 9999, 0x2a002c, 100,
                          big, 100, 1, 0, 100, big, 100);
  check(r > 0, "record written (big buffers)");
  check_one_object_of_eleven_fields_without_spaces(buf);
  n = numeric_field_or_minus_one(buf, "seq", num, sizeof num);
  check(n == 3 && strcmp(num, "291") == 0, "seq reports true value 291");
  n = numeric_field_or_minus_one(buf, "t", num, sizeof num);
  check(n == 4 && strcmp(num, "9999") == 0, "t reports true value 9999");
  n = numeric_field_or_minus_one(buf, "in_len", num, sizeof num);
  check(n == 3 && strcmp(num, "100") == 0, "in_len reports true length 100");
  n = quoted_field_or_minus_one(buf, "in_head", val, sizeof val);
  check(n == HEAD_HEX_CHARS, "in_head truncated to 64 bytes (128 hex chars)");
  n = decode_hex_or_minus_one(val, dec, sizeof dec);
  check(n == 64 && memcmp(dec, big, 64) == 0,
        "in_head decodes to first 64 bytes");
  n = quoted_field_or_minus_one(buf, "out_head", val, sizeof val);
  check(n == HEAD_HEX_CHARS, "out_head truncated to 64 bytes");
  n = decode_hex_or_minus_one(val, dec, sizeof dec);
  check(n == 64 && memcmp(dec, big, 64) == 0,
        "out_head decodes to first 64 bytes");
}

static void test_every_record_carries_its_pid_and_the_error_of_a_failed_call(
  void) {
  static const unsigned char cdb[1] = {0xDF};
  char num[24];
  int n;
  int r = ft_fmt_ioctl_record(buf, sizeof buf, 0x1c, 4242, 7, 0, 0x190012, 1,
                              cdb, 1, 0, 997, 0, cdb, 0);
  check(r > 0, "record written (failed call)");
  check_one_object_of_eleven_fields_without_spaces(buf);
  n = numeric_field_or_minus_one(buf, "pid", num, sizeof num);
  check(n == 4 && strcmp(num, "4242") == 0, "pid is 4242");
  n = numeric_field_or_minus_one(buf, "err", num, sizeof num);
  check(n == 3 && strcmp(num, "997") == 0, "err is 997");
  n = numeric_field_or_minus_one(buf, "ok", num, sizeof num);
  check(n == 1 && strcmp(num, "0") == 0, "ok is 0");
}

static void test_largest_record_fits_the_hook_line_buffer(void) {
  unsigned char big[64];
  int r;
  memset(big, 0xff, sizeof big);
  r = ft_fmt_ioctl_record(buf, sizeof buf, 0xfffffffful, 0xfffffffful,
                          0xfffffffful, 0xfffffffful, 0xfffffffful, 0xffffffffu,
                          big, sizeof big, 0, 0xfffffffful, 0xffffffffu, big,
                          sizeof big);
  check(r > 0 && r + 2 <= 522, "largest record fits the hook's 522-byte line");
}

static void test_capacity_of_8_returns_minus_one(void) {
  static const unsigned char cdb[4] = {0x12, 0x00, 0x00, 0x24};
  int r = ft_fmt_ioctl_record(buf, 8, 0x12, 0, 0, 0, 0x2a002c, 4, cdb, 4, 1, 0,
                              4, cdb, 4);
  check(r == -1, "returns -1 when cap is 8");
}

static void test_capacity_of_length_plus_one_is_enough(void) {
  static const unsigned char cdb[1] = {0xD0};
  int r;
  int len = ft_fmt_ioctl_record(buf, sizeof buf, 0x1, 0, 0, 0, 0xD0, 1, cdb, 1,
                                1, 0, 1, cdb, 1);
  r = ft_fmt_ioctl_record(buf, (size_t)len + 1, 0x1, 0, 0, 0, 0xD0, 1, cdb, 1,
                          1, 0, 1, cdb, 1);
  check(r == len, "cap == len+1 accepted");
  r = ft_fmt_ioctl_record(buf, (size_t)len, 0x1, 0, 0, 0, 0xD0, 1, cdb, 1, 1, 0,
                          1, cdb, 1);
  check(r == -1, "cap == len rejected");
}

int main(void) {
  test_empty_buffers_on_failure_give_exact_record();
  test_four_byte_buffers_round_trip_through_hex();
  test_heads_past_64_bytes_are_truncated_lengths_are_not();
  test_every_record_carries_its_pid_and_the_error_of_a_failed_call();
  test_largest_record_fits_the_hook_line_buffer();
  test_capacity_of_8_returns_minus_one();
  test_capacity_of_length_plus_one_is_enough();
  printf("PASS (%d checks)\n", g_checks);
  return 0;
}
