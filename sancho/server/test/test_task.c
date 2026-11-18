/* SPDX-License-Identifier: GPL-2.0-or-later */
/* task.c's whole-file writes: the bytes land, a stale temp file is
 * replaced, and a missing folder fails. */
#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "task.h"
#include "test/ftest.h"

static char g_dir[] = "/tmp/test_task_XXXXXX";

static int has_text(const char* path, const char* text) {
  char got[64] = "";
  FILE* f = fopen(path, "rb");
  if(f == NULL) return 0;
  size_t n = fread(got, 1, sizeof got - 1, f);
  fclose(f);
  got[n] = 0;
  return strcmp(got, text) == 0;
}

static void test_whole(void) {
  char path[64], tmp[80];
  snprintf(path, sizeof path, "%s/focusmap.txt", g_dir);
  snprintf(tmp, sizeof tmp, "%s.tmp", path);
  CHECK(task_sync_file(path, "a\n", 2) == 0);
  CHECK(has_text(path, "a\n"));
  /* over the old file, and over a stale temp file */
  FILE* stale = fopen(tmp, "wb");
  CHECK(stale != NULL);
  fputs("stale", stale);
  fclose(stale);
  CHECK(task_write_file(path, "b\n", 2) == 0);
  CHECK(has_text(path, "b\n"));
  CHECK(access(tmp, F_OK) != 0);
  /* a folder that is not there: -1 */
  CHECK(task_sync_file("/nonexistent/x/focusmap.txt", "d", 1) == -1);
  remove(path);
}

int main(void) {
  CHECK(mkdtemp(g_dir) != NULL);
  test_whole();
  rmdir(g_dir);
  return TEST_DONE();
}
