/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <string.h>

#include "ft_upload.h"
#include "test/ftest.h"

static const unsigned char flexcolor_traced_chunk_cdb[10] = {
  0x3b, 0x01, 0, 0, 0, 0, 0x00, 0x10, 0x0a, 0};
static const unsigned char flexcolor_traced_trail_cdb[10] = {
  0x3b, 0x01, 0, 0, 0, 0, 0x00, 0x00, 0x0a, 0};
static const unsigned char want_hdr0[10] = {0x01, 0x30, 0, 0, 0, 0, 0, 0, 0, 0};
static const unsigned char want_hdr15[10] = {0x01, 0x3f, 0, 0, 0,
                                             0,    0,    0, 0, 0};
static const unsigned char want_trail[10] = {0x00, 0x30, 0x01, 0x00, 0x0e,
                                             0,    0,    0,    0,    0};

static unsigned char code[FT_UPLOAD_CHUNK_BYTES];
static unsigned char buf[FT_UPLOAD_CHUNK_BYTES + 10];

static void test_chunks_and_trailer_match_flexcolor_traces(void) {
  unsigned char cdb[10];
  ft_err e;
  int i;
  for(i = 0; i < FT_UPLOAD_CHUNK_BYTES; i++)
    code[i] = (unsigned char)(i * 7 + 3);

  CHECK(ft_build_upload_chunk(0, code, cdb, buf, sizeof buf, &e) == 4106);
  CHECK(memcmp(cdb, flexcolor_traced_chunk_cdb, 10) == 0);
  CHECK(memcmp(buf, want_hdr0, 10) == 0);
  CHECK(memcmp(buf + 10, code, FT_UPLOAD_CHUNK_BYTES) == 0);

  CHECK(ft_build_upload_chunk(15, code, cdb, buf, sizeof buf, &e) == 4106);
  CHECK(memcmp(cdb, flexcolor_traced_chunk_cdb, 10) == 0);
  CHECK(memcmp(buf, want_hdr15, 10) == 0);

  CHECK(ft_build_upload_chunk(16, code, cdb, buf, sizeof buf, &e) == -1);
  CHECK(ft_build_upload_chunk(-1, code, cdb, buf, sizeof buf, &e) == -1);
  CHECK(ft_build_upload_chunk(0, code, cdb, buf, 4105, &e) == -1);
  CHECK(strlen(e.message) > 0);

  CHECK(ft_build_upload_run_trailer(cdb, buf, sizeof buf, &e) == 10);
  CHECK(memcmp(cdb, flexcolor_traced_trail_cdb, 10) == 0);
  CHECK(memcmp(buf, want_trail, 10) == 0);
  CHECK(ft_build_upload_run_trailer(cdb, buf, 9, &e) == -1);
}

static void test_loader_is_scsi_loader_at_inquiry_product_byte_16(void) {
  memset(buf, ' ', 36);
  memcpy(buf + 8, "Imacon  SCSI Loader     L302", 28);
  CHECK(ft_is_loader(buf, 36) == 1);
  memcpy(buf + 16, "FleXTight II    M333", 20);
  CHECK(ft_is_loader(buf, 36) == 0);
  CHECK(ft_is_loader(buf, 20) == 0);
}

static void test_restart_packets_match_what_the_emulated_scanner_took(void) {
  static const unsigned char want_forget_cdb[10] = {0x3b, 0x01, 0,    0,    0,
                                                    0,    0x00, 0x00, 0x0b, 0};
  static const unsigned char want_forget[11] = {0x01, 0x21, 0x00, 0x00, 0x79, 0,
                                                0,    0,    0,    0,    0};
  static const unsigned char want_restart_cdb[10] = {0x3b, 0x01, 0,    0,    0,
                                                     0,    0x00, 0x00, 0x0a, 0};
  static const unsigned char want_restart[10] = {0x00, 0xf0, 0x00, 0xff, 0xf0,
                                                 0,    0,    0,    0,    0};
  unsigned char cdb[10];
  ft_err e;
  memset(buf, 0xee, sizeof buf);
  CHECK(ft_build_forget_the_loaders_last_opcode(cdb, buf, sizeof buf, &e) ==
        11);
  CHECK(memcmp(cdb, want_forget_cdb, 10) == 0);
  CHECK(memcmp(buf, want_forget, 11) == 0);
  CHECK(ft_build_forget_the_loaders_last_opcode(cdb, buf, 10, &e) == -1);
  memset(buf, 0xee, sizeof buf);
  CHECK(ft_build_restart_into_the_loader(cdb, buf, sizeof buf, &e) == 10);
  CHECK(memcmp(cdb, want_restart_cdb, 10) == 0);
  CHECK(memcmp(buf, want_restart, 10) == 0);
  CHECK(ft_build_restart_into_the_loader(cdb, buf, 9, &e) == -1);
}

static void test_restart_is_known_from_m333_to_l302_only(void) {
  memset(buf, ' ', 36);
  memcpy(buf + 8, "Imacon  FlexTight II    M333", 28);
  CHECK(ft_is_microcode_whose_restart_is_known(buf, 36));
  CHECK(ft_is_microcode_whose_restart_is_known(buf, 35) == false);
  CHECK(ft_is_loader_whose_restart_is_known(buf, 36) == false);
  memcpy(buf + 32, "M334", 4);
  CHECK(ft_is_microcode_whose_restart_is_known(buf, 36) == false);
  memcpy(buf + 8, "Imacon  SCSI Loader     L302", 28);
  CHECK(ft_is_loader_whose_restart_is_known(buf, 36));
  CHECK(ft_is_loader_whose_restart_is_known(buf, 35) == false);
  CHECK(ft_is_microcode_whose_restart_is_known(buf, 36) == false);
  memcpy(buf + 32, "L303", 4);
  CHECK(ft_is_loader_whose_restart_is_known(buf, 36) == false);
}

static char p[2][FT_UPLOAD_PATH_BYTES];

static void test_microcode_given_alone_else_beside_program_then_current(void) {
  CHECK(strcmp(FT_MICROCODE_FILE, "MICROCOD.3XX") == 0);
  CHECK(ft_find_microcode_paths("D:\\fw\\m.3xx", "C:\\web\\ft.exe", p) == 1);
  CHECK(strcmp(p[0], "D:\\fw\\m.3xx") == 0);
  CHECK(ft_find_microcode_paths("", "C:\\web\\ft.exe", p) == 0);
  CHECK(ft_find_microcode_paths("C:\\web\\ft.exe", NULL, p) == 1);
  CHECK(ft_find_microcode_paths(NULL, "c:\\flextight_shenanigans\\web\\ft.exe",
                                p) == 2);
  CHECK(strcmp(p[0], "c:\\flextight_shenanigans\\web\\MICROCOD.3XX") == 0);
  CHECK(strcmp(p[1], "MICROCOD.3XX") == 0);
  CHECK(ft_find_microcode_paths(NULL, "/opt/ft/bin/ft", p) == 2);
  CHECK(strcmp(p[0], "/opt/ft/bin/MICROCOD.3XX") == 0);
  CHECK(ft_find_microcode_paths(NULL, "C:\\a/b\\ft.exe", p) == 2);
  CHECK(strcmp(p[0], "C:\\a/b\\MICROCOD.3XX") == 0);
  CHECK(ft_find_microcode_paths(NULL, "ft.exe", p) == 1);
  CHECK(strcmp(p[0], "MICROCOD.3XX") == 0);
  CHECK(ft_find_microcode_paths(NULL, NULL, p) == 1);
  CHECK(strcmp(p[0], "MICROCOD.3XX") == 0);
  CHECK(ft_find_microcode_paths(NULL, "", p) == 1);
}

static char long_path[FT_UPLOAD_PATH_BYTES + 8];

static void test_too_long_given_path_is_left_out_never_replaced(void) {
  memset(long_path, 'a', sizeof long_path - 1);
  long_path[sizeof long_path - 1] = 0;
  CHECK(ft_find_microcode_paths(long_path, NULL, p) == 0);
}

static void test_given_path_of_519_characters_fits(void) {
  long_path[FT_UPLOAD_PATH_BYTES - 1] = 0;
  CHECK(ft_find_microcode_paths(long_path, NULL, p) == 1);
}

static void test_program_directory_plus_name_of_520_is_left_out(void) {
  long_path[FT_UPLOAD_PATH_BYTES - 13] = '\\';
  CHECK(ft_find_microcode_paths(NULL, long_path, p) == 1);
  CHECK(strcmp(p[0], "MICROCOD.3XX") == 0);
}

static void test_program_directory_plus_name_of_519_fits(void) {
  long_path[FT_UPLOAD_PATH_BYTES - 13] = 'a';
  long_path[FT_UPLOAD_PATH_BYTES - 14] = '\\';
  CHECK(ft_find_microcode_paths(NULL, long_path, p) == 2);
  CHECK(strlen(p[0]) == FT_UPLOAD_PATH_BYTES - 1);
}

int main(void) {
  test_chunks_and_trailer_match_flexcolor_traces();
  test_loader_is_scsi_loader_at_inquiry_product_byte_16();
  test_restart_packets_match_what_the_emulated_scanner_took();
  test_restart_is_known_from_m333_to_l302_only();
  test_microcode_given_alone_else_beside_program_then_current();
  test_too_long_given_path_is_left_out_never_replaced();
  test_given_path_of_519_characters_fits();
  test_program_directory_plus_name_of_520_is_left_out();
  test_program_directory_plus_name_of_519_fits();
  return TEST_DONE();
}
