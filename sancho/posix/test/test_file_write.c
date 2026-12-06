/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "file_write.h"
#include "test/ftest.h"

static char g_dir[] = "/tmp/test_file_write_XXXXXX";
static char g_path[64];
static char g_temp_path[80];

static int has_text(const char* path, const char* text) {
  char got[64] = "";
  FILE* f = fopen(path, "rb");
  if(f == NULL) return 0;
  size_t n = fread(got, 1, sizeof got - 1, f);
  fclose(f);
  got[n] = 0;
  return strcmp(got, text) == 0;
}

static void test_synced_file_has_the_bytes(void) {
  CHECK(file_write_whole_and_sync(g_path, "a\n", 2) == 0);
  CHECK(has_text(g_path, "a\n"));
}

static void test_write_replaces_the_old_file_and_a_stale_temp_file(void) {
  FILE* stale = fopen(g_temp_path, "wb");
  CHECK(stale != NULL);
  fputs("stale", stale);
  fclose(stale);
  CHECK(file_write_whole(g_path, "b\n", 2) == 0);
  CHECK(has_text(g_path, "b\n"));
  CHECK(access(g_temp_path, F_OK) != 0);
}

static void test_failed_write_leaves_the_old_file_as_it_was(void) {
  CHECK(mkdir(g_temp_path, 0700) == 0);
  CHECK(file_write_whole(g_path, "c\n", 2) == -1);
  CHECK(has_text(g_path, "b\n"));
  rmdir(g_temp_path);
}

static void test_a_private_file_is_readable_by_its_owner_only(void) {
  FILE* stale = fopen(g_temp_path, "wb");
  CHECK(stale != NULL);
  fclose(stale);
  CHECK(chmod(g_temp_path, 0644) == 0);
  CHECK(file_write_whole_and_sync_only_the_owner_reads(g_path, "e\n", 2) == 0);
  struct stat status;
  CHECK(stat(g_path, &status) == 0);
  CHECK((status.st_mode & 0777) == 0600);
  CHECK(has_text(g_path, "e\n"));
}

static void test_write_into_a_missing_folder_fails(void) {
  CHECK(file_write_whole_and_sync("/nonexistent/x/focusmap.txt", "d", 1) == -1);
}

int main(void) {
  CHECK(mkdtemp(g_dir) != NULL);
  snprintf(g_path, sizeof g_path, "%s/focusmap.txt", g_dir);
  snprintf(g_temp_path, sizeof g_temp_path, "%s.tmp", g_path);
  test_synced_file_has_the_bytes();
  test_write_replaces_the_old_file_and_a_stale_temp_file();
  test_failed_write_leaves_the_old_file_as_it_was();
  test_a_private_file_is_readable_by_its_owner_only();
  test_write_into_a_missing_folder_fails();
  remove(g_path);
  rmdir(g_dir);
  return TEST_DONE();
}
