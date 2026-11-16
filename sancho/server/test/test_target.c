/* SPDX-License-Identifier: GPL-2.0-or-later */
/* target.c's store of the probe's finding: only onto the connection that
 * was probed. A Save that lands during the Test (another url or user)
 * keeps its own untested resume. target.txt is imported as "default"
 * once, and the list then reads back. */
#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "target.h"
#include "test/ftest.h"

static char g_dir[] = "/tmp/test_target_XXXXXX";
static char g_path[64];
static char g_legacy[64];

static bool is_idle(void) { return false; }

static void write_text(const char* path, const char* text) {
  FILE* f = fopen(path, "wb");
  fputs(text, f);
  fclose(f);
}

static bool has_line(const char* path, const char* line) {
  char got[1024] = "";
  FILE* f = fopen(path, "rb");
  if(f == NULL) return false;
  size_t n = fread(got, 1, sizeof got - 1, f);
  fclose(f);
  got[n] = 0;
  return strstr(got, line) != NULL;
}

static void test_changed_during_the_test(void) {
  write_text(g_legacy, "url=http://10.0.0.2/dav\nuser=a\npassword=p\n");
  CHECK(target_init(g_path, g_legacy, is_idle, NULL) == 0);
  /* target.txt became the one "default" connection */
  CHECK(has_line(g_path, "conn=default\nname=default\n"));
  CHECK(has_line(g_path, "url=http://10.0.0.2/dav\n"));
  sc_target probed;
  CHECK(target_connection_get("default", &probed) == 0);
  /* a Save during the probe: another url (a stored list stands in) */
  write_text(g_path,
             "conn=default\nname=default\nurl=http://10.0.0.3/dav\n"
             "user=a\npassword=p\nresume=untested\n\n");
  CHECK(target_init(g_path, g_legacy, is_idle, NULL) == 0);
  CHECK(target_set_resume("default", &probed, SC_RESUME_CONTENT_RANGE) == -2);
  CHECK(has_line(g_path, "url=http://10.0.0.3/dav\n"));
  CHECK(has_line(g_path, "resume=untested\n"));
  sc_target now;
  CHECK(target_connection_get("default", &now) == 0);
  CHECK(now.resume == SC_RESUME_UNTESTED);
  /* another user too */
  sc_target other = now;
  snprintf(other.user, sizeof other.user, "b");
  CHECK(target_set_resume("default", &other, SC_RESUME_CONTENT_RANGE) == -2);
  /* the connection probed is the one saved: stored */
  CHECK(target_set_resume("default", &now, SC_RESUME_CONTENT_RANGE) == 0);
  CHECK(has_line(g_path, "resume=content-range\n"));
  /* an id that is gone: nothing stored */
  CHECK(target_set_resume("nope", &now, SC_RESUME_CONTENT_RANGE) == -2);
  /* the list as the route's GET returns it */
  sc_connections list;
  target_list(&list);
  CHECK(list.count == 1 && strcmp(list.items[0].id, "default") == 0);
  CHECK(strcmp(list.items[0].name, "default") == 0);
  CHECK(list.items[0].target.resume == SC_RESUME_CONTENT_RANGE);
  CHECK(target_connection_get("nope", &now) == -1);
}

static void test_an_empty_list(void) {
  write_text(g_path, "");
  CHECK(target_init(g_path, g_legacy, is_idle, NULL) == 0);
  sc_connections list;
  target_list(&list);
  CHECK(list.count == 0);
  /* an empty connections.txt blocks a re-import: the target.txt there
   * still says a url, and the list stays empty */
  sc_target copy;
  CHECK(target_connection_get("default", &copy) == -1);
}

int main(void) {
  CHECK(mkdtemp(g_dir) != NULL);
  snprintf(g_path, sizeof g_path, "%s/connections.txt", g_dir);
  snprintf(g_legacy, sizeof g_legacy, "%s/target.txt", g_dir);
  test_changed_during_the_test();
  test_an_empty_list();
  remove(g_path);
  remove(g_legacy);
  rmdir(g_dir);
  return TEST_DONE();
}
