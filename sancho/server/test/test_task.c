/* SPDX-License-Identifier: GPL-2.0-or-later */
/* task.c's whole-file writes: the bytes land, and a file written with a
 * mode has that mode from its first byte (the temp file is made with it,
 * a stale wider one included), whatever the umask. */
#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "task.h"
#include "test/ftest.h"

static char g_dir[] = "/tmp/test_task_XXXXXX";

static unsigned mode_of(const char* path) {
  struct stat st;
  if(stat(path, &st) != 0) return 0xffff;
  return (unsigned)(st.st_mode & 0777);
}

static int has_text(const char* path, const char* text) {
  char got[64] = "";
  FILE* f = fopen(path, "rb");
  if(f == NULL) return 0;
  size_t n = fread(got, 1, sizeof got - 1, f);
  fclose(f);
  got[n] = 0;
  return strcmp(got, text) == 0;
}

static void test_mode(void) {
  char path[64], tmp[80];
  snprintf(path, sizeof path, "%s/target.txt", g_dir);
  snprintf(tmp, sizeof tmp, "%s.tmp", path);
  umask(022);
  /* no mode: the umask's (0644) */
  CHECK(task_sync_file(path, "a\n", 2) == 0);
  CHECK(has_text(path, "a\n") && mode_of(path) == 0644);
  /* 0600 over a 0644 file, and over a stale 0666 temp file */
  FILE* stale = fopen(tmp, "wb");
  CHECK(stale != NULL);
  fclose(stale);
  CHECK(chmod(tmp, 0666) == 0);
  CHECK(task_sync_file_mode(path, "b\n", 2, 0600) == 0);
  CHECK(has_text(path, "b\n") && mode_of(path) == 0600);
  CHECK(access(tmp, F_OK) != 0);
  /* with no umask at all, still 0600 */
  umask(0);
  CHECK(task_sync_file_mode(path, "c\n", 2, 0600) == 0);
  CHECK(has_text(path, "c\n") && mode_of(path) == 0600);
  umask(022);
  /* a folder that is not there: -1 */
  CHECK(task_sync_file_mode("/nonexistent/x/target.txt", "d", 1, 0600) == -1);
  remove(path);
}

int main(void) {
  CHECK(mkdtemp(g_dir) != NULL);
  test_mode();
  rmdir(g_dir);
  return TEST_DONE();
}
