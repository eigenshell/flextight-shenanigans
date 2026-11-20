/* SPDX-License-Identifier: GPL-2.0-or-later */
/* sc_ledger: the line format (pinned), the 256-line bound, stats once,
 * loading, and one store per change. */
#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "sc_ledger.h"
#include "test/ftest.h"

/* the 1st of November 2026, 00:00 UTC, in seconds since 1970 */
#define SOME_TIME 1793491200
#define MORE_LINES 300

static sc_ledger g_ledger;
/* what the last store got, and how many stores there were */
static char g_stored[SC_LEDGER_LINES * SC_LEDGER_LINE_MAX + 1];
static size_t g_stored_length;
static uint32_t g_stores;

/* true: keep_store refuses (a full disk) */
static bool g_is_store_failing;

static int32_t keep_store(void* context, const char* text, size_t length) {
  (void)context;
  if(g_is_store_failing) return -1;
  CHECK(length < sizeof g_stored);
  /* length is the text's own: every byte before the NUL, no more */
  CHECK(strlen(text) == length);
  memcpy(g_stored, text, length);
  g_stored[length] = 0;
  g_stored_length = length;
  g_stores++;
  return 0;
}

/* the spec's example task: share w03, offset -1180, no sweep */
static sc_ledger_task make_share(uint32_t id) {
  sc_ledger_task task;
  memset(&task, 0, sizeof task);
  task.id = id;
  task.time_seconds = SOME_TIME;
  task.strip = "webtest";
  task.name = "w03";
  task.kind = "share";
  task.has_window = true;
  task.x_um = 1200;
  task.y_um = 38500;
  task.w_um = 24600;
  task.h_um = 37000;
  task.ppi = 3200;
  task.bin = 1;
  task.has_offset = true;
  task.offset = -1180;
  task.lines = 4661;
  task.duration_ms = 812345;
  task.result = "done";
  return task;
}

static void test_format(void) {
  sc_ledger_init(&g_ledger, keep_store, NULL);
  g_stores = 0;
  sc_ledger_task share = make_share(7);
  CHECK(sc_ledger_add_task(&g_ledger, &share) == 0);
  CHECK(g_stores == 1);
  CHECK(strcmp(g_stored,
               "task id=7 time=1793491200 strip=webtest kind=share name=w03 "
               "x=1200 y=38500 w=24600 h=37000 ppi=3200 bin=1 offset=-1180 "
               "lines=4661 ms=812345 result=done\n") == 0);

  /* a sweep that never got its answer: no offset, a reason; a '"' in
   * it becomes '\'' */
  sc_ledger_task swept = make_share(8);
  swept.name = "w04";
  swept.has_offset = false;
  swept.sweep[0] = -500;
  swept.sweep[1] = 0;
  swept.sweep[2] = 500;
  swept.sweep_count = 3;
  swept.lines = 0;
  swept.duration_ms = 61000;
  swept.result = "failed";
  swept.reason = "no \"focus\" answer";
  CHECK(sc_ledger_add_task(&g_ledger, &swept) == 0);

  /* a preview: no window keys */
  sc_ledger_task preview;
  memset(&preview, 0, sizeof preview);
  preview.id = 9;
  preview.time_seconds = SOME_TIME;
  preview.strip = "webtest";
  preview.name = "preview";
  preview.kind = "preview";
  preview.lines = 4795;
  preview.duration_ms = 95000;
  preview.result = "done";
  CHECK(sc_ledger_add_task(&g_ledger, &preview) == 0);

  CHECK(sc_ledger_add_job(&g_ledger, "webtest", 2, 6, "interrupted") == 0);
  CHECK(g_stores == 4);
  CHECK(strcmp(g_stored,
               "task id=7 time=1793491200 strip=webtest kind=share name=w03 "
               "x=1200 y=38500 w=24600 h=37000 ppi=3200 bin=1 offset=-1180 "
               "lines=4661 ms=812345 result=done\n"
               "task id=8 time=1793491200 strip=webtest kind=share name=w04 "
               "x=1200 y=38500 w=24600 h=37000 ppi=3200 bin=1 "
               "sweep=-500,0,500 lines=0 ms=61000 result=failed "
               "reason=\"no 'focus' answer\"\n"
               "task id=9 time=1793491200 strip=webtest kind=preview "
               "name=preview lines=4795 ms=95000 result=done\n"
               "job strip=webtest done=2 of=6 result=interrupted\n") == 0);
  static char text[SC_LEDGER_LINES * SC_LEDGER_LINE_MAX];
  size_t length = sc_ledger_text(&g_ledger, text, sizeof text);
  CHECK(length == g_stored_length && strcmp(text, g_stored) == 0);
  /* cut short: whole lines only, and the length it needs */
  char small[40];
  CHECK(sc_ledger_text(&g_ledger, small, sizeof small) == g_stored_length);
  CHECK(small[0] == 0);
  sc_ledger_destroy(&g_ledger);
}

static void test_stats(void) {
  sc_ledger_init(&g_ledger, keep_store, NULL);
  g_stores = 0;
  sc_ledger_task share = make_share(7);
  CHECK(sc_ledger_add_task(&g_ledger, &share) == 0);
  CHECK(sc_ledger_add_stats(&g_ledger, 7, "sharp=0.0412 sweep=0.1,0.3,0.2") ==
        SC_STATS_ADDED);
  CHECK(g_stores == 2);
  CHECK(strcmp(g_stored,
               "task id=7 time=1793491200 strip=webtest kind=share name=w03 "
               "x=1200 y=38500 w=24600 h=37000 ppi=3200 bin=1 offset=-1180 "
               "lines=4661 ms=812345 result=done "
               "stats=\"sharp=0.0412 sweep=0.1,0.3,0.2\"\n") == 0);
  /* once only */
  CHECK(sc_ledger_add_stats(&g_ledger, 7, "sharp=1") == SC_STATS_ALREADY);
  /* an id below the newest task id without a line: gone, or never ran */
  CHECK(sc_ledger_add_stats(&g_ledger, 3, "sharp=1") == SC_STATS_UNKNOWN);
  CHECK(sc_ledger_add_stats(&g_ledger, 7, "") == SC_STATS_BAD);
  CHECK(sc_ledger_add_stats(&g_ledger, 7, "a\"b") == SC_STATS_BAD);
  CHECK(sc_ledger_add_stats(&g_ledger, 7, "a\nb") == SC_STATS_BAD);
  CHECK(g_stores == 2);
  sc_ledger_destroy(&g_ledger);
}

static void test_bound(void) {
  sc_ledger_init(&g_ledger, keep_store, NULL);
  for(uint32_t id = 1; id <= MORE_LINES; id++) {
    sc_ledger_task share = make_share(id);
    CHECK(sc_ledger_add_task(&g_ledger, &share) == 0);
  }
  /* the last 256: ids 45..300 */
  CHECK(strncmp(g_stored, "task id=45 ", strlen("task id=45 ")) == 0);
  uint32_t lines = 0;
  for(size_t index = 0; index < g_stored_length; index++) {
    if(g_stored[index] == '\n') lines++;
  }
  CHECK(lines == SC_LEDGER_LINES);
  /* the oldest kept line still takes stats, a dropped one does not */
  CHECK(sc_ledger_add_stats(&g_ledger, 45, "x=1") == SC_STATS_ADDED);
  CHECK(sc_ledger_add_stats(&g_ledger, 44, "x=1") == SC_STATS_UNKNOWN);

  /* loading the stored text gives the same ledger, without a store */
  static char stored[SC_LEDGER_LINES * SC_LEDGER_LINE_MAX];
  memcpy(stored, g_stored, g_stored_length + 1);
  size_t stored_length = g_stored_length;
  sc_ledger_destroy(&g_ledger);
  sc_ledger_init(&g_ledger, keep_store, NULL);
  g_stores = 0;
  CHECK(sc_ledger_load(&g_ledger, stored, stored_length) == SC_LEDGER_LINES);
  CHECK(g_stores == 0);
  static char text[SC_LEDGER_LINES * SC_LEDGER_LINE_MAX];
  CHECK(sc_ledger_text(&g_ledger, text, sizeof text) == stored_length);
  CHECK(strcmp(text, stored) == 0);
  /* a last line without its '\n' is dropped */
  CHECK(sc_ledger_load(&g_ledger, "job strip=a done=0 of=1 result=x\njob",
                       strlen("job strip=a done=0 of=1 result=x\njob")) == 1);
  sc_ledger_destroy(&g_ledger);
}

/* the newest task id, from a loaded ledger and from added lines */
static void test_last_task_id(void) {
  static const char TEXT[] =
    "task id=41 time=1793491200 strip=webtest kind=preview name=preview "
    "lines=4795 ms=95000 result=done\n"
    "job strip=webtest done=1 of=2 result=interrupted\n"
    "task id=9 time=1793491200 strip=other kind=preview name=preview "
    "lines=4795 ms=95000 result=done\n";
  sc_ledger_init(&g_ledger, keep_store, NULL);
  CHECK(sc_ledger_last_task_id(&g_ledger) == 0);
  CHECK(sc_ledger_load(&g_ledger, TEXT, strlen(TEXT)) == 3);
  CHECK(sc_ledger_last_task_id(&g_ledger) == 41);
  sc_ledger_task share = make_share(42);
  CHECK(sc_ledger_add_task(&g_ledger, &share) == 0);
  CHECK(sc_ledger_last_task_id(&g_ledger) == 42);
  /* it never goes down, even when the line itself is dropped */
  for(uint32_t index = 0; index < SC_LEDGER_LINES; index++) {
    CHECK(sc_ledger_add_job(&g_ledger, "webtest", 0, 1, "interrupted") == 0);
  }
  CHECK(sc_ledger_last_task_id(&g_ledger) == 42);
  sc_ledger_destroy(&g_ledger);
}

/* stats for a task whose line is not written yet (it still runs): held,
 * attached when the line comes, once */
static void test_pending_stats(void) {
  sc_ledger_init(&g_ledger, keep_store, NULL);
  g_stores = 0;
  sc_ledger_task share = make_share(7);
  CHECK(sc_ledger_add_task(&g_ledger, &share) == 0);
  CHECK(sc_ledger_add_stats(&g_ledger, 8, "sharp=0.0412") == SC_STATS_PENDING);
  CHECK(sc_ledger_add_stats(&g_ledger, 8, "sharp=1") == SC_STATS_ALREADY);
  /* nothing stored for a held one */
  CHECK(g_stores == 1);
  share = make_share(8);
  CHECK(sc_ledger_add_task(&g_ledger, &share) == 0);
  CHECK(g_stores == 2);
  CHECK(strcmp(g_stored,
               "task id=7 time=1793491200 strip=webtest kind=share name=w03 "
               "x=1200 y=38500 w=24600 h=37000 ppi=3200 bin=1 offset=-1180 "
               "lines=4661 ms=812345 result=done\n"
               "task id=8 time=1793491200 strip=webtest kind=share name=w03 "
               "x=1200 y=38500 w=24600 h=37000 ppi=3200 bin=1 offset=-1180 "
               "lines=4661 ms=812345 result=done stats=\"sharp=0.0412\"\n") ==
        0);
  CHECK(sc_ledger_add_stats(&g_ledger, 8, "sharp=1") == SC_STATS_ALREADY);
  /* SC_LEDGER_PENDING_MAX held at most: the oldest goes */
  for(uint32_t id = 10; id <= 10 + SC_LEDGER_PENDING_MAX; id++) {
    CHECK(sc_ledger_add_stats(&g_ledger, id, "x=1") == SC_STATS_PENDING);
  }
  share = make_share(10);
  CHECK(sc_ledger_add_task(&g_ledger, &share) == 0);
  CHECK(strstr(g_stored, "result=done\n") != NULL);
  CHECK(strstr(g_stored, "stats=\"x=1\"") == NULL);
  share = make_share(11);
  CHECK(sc_ledger_add_task(&g_ledger, &share) == 0);
  CHECK(strstr(g_stored,
               "task id=11 time=1793491200 strip=webtest "
               "kind=share name=w03 x=1200 y=38500 w=24600 h=37000 "
               "ppi=3200 bin=1 offset=-1180 lines=4661 ms=812345 "
               "result=done stats=\"x=1\"\n") != NULL);
  /* 9 is below the newest id (11) and has no line: unknown */
  CHECK(sc_ledger_add_stats(&g_ledger, 9, "x=1") == SC_STATS_UNKNOWN);
  sc_ledger_destroy(&g_ledger);
}

/* a line of exactly SC_LEDGER_LINE_MAX - 1 characters: "job strip=full
 * done=0 of=1 result=" and a result of 'r's */
static void make_longest_job_line(char line[SC_LEDGER_LINE_MAX],
                                  char result[SC_LEDGER_LINE_MAX]) {
  static const char PREFIX[] = "job strip=full done=0 of=1 result=";
  size_t result_length = SC_LEDGER_LINE_MAX - 1 - (sizeof PREFIX - 1);
  memset(result, 'r', result_length);
  result[result_length] = 0;
  memcpy(line, PREFIX, sizeof PREFIX - 1);
  memcpy(line + sizeof PREFIX - 1, result, result_length + 1);
  CHECK(strlen(line) == SC_LEDGER_LINE_MAX - 1);
}

/* SC_LEDGER_LINES lines of the longest length fill the text exactly: the
 * store gets all of it, with the length of what it got */
static void test_full_text(void) {
  static char line[SC_LEDGER_LINE_MAX];
  static char result[SC_LEDGER_LINE_MAX];
  make_longest_job_line(line, result);
  static char text[SC_LEDGER_LINES * SC_LEDGER_LINE_MAX + 1];
  size_t length = 0;
  for(uint32_t index = 0; index < SC_LEDGER_LINES; index++) {
    memcpy(text + length, line, SC_LEDGER_LINE_MAX - 1);
    text[length + SC_LEDGER_LINE_MAX - 1] = '\n';
    length += SC_LEDGER_LINE_MAX;
  }
  text[length] = 0;
  sc_ledger_init(&g_ledger, keep_store, NULL);
  g_stores = 0;
  CHECK(sc_ledger_load(&g_ledger, text, length) == SC_LEDGER_LINES);
  /* one more: the oldest goes, the text is as long as ever */
  CHECK(sc_ledger_add_job(&g_ledger, "full", 0, 1, result) == 0);
  CHECK(g_stores == 1);
  CHECK(g_stored_length == SC_LEDGER_LINES * SC_LEDGER_LINE_MAX);
  CHECK(strcmp(g_stored, text) == 0);
  sc_ledger_destroy(&g_ledger);
}

/* a store that fails is told back: -1, the flag, NOT_STORED; the lines
 * stay in memory and the next store that works writes them all */
static void test_store_failing(void) {
  sc_ledger_init(&g_ledger, keep_store, NULL);
  g_stores = 0;
  g_is_store_failing = true;
  sc_ledger_task task = make_share(7);
  CHECK(sc_ledger_add_task(&g_ledger, &task) == -1);
  CHECK(sc_ledger_is_store_failed(&g_ledger));
  CHECK(g_stores == 0);
  CHECK(sc_ledger_add_stats(&g_ledger, 7, "sharp=0.0412") ==
        SC_STATS_NOT_STORED);
  CHECK(sc_ledger_add_job(&g_ledger, "webtest", 2, 6, "interrupted") == -1);
  static char text[SC_LEDGER_LINES * SC_LEDGER_LINE_MAX + 1];
  sc_ledger_text(&g_ledger, text, sizeof text);
  CHECK(strncmp(text, "task id=7 ", strlen("task id=7 ")) == 0);
  CHECK(strstr(text, " stats=\"sharp=0.0412\"\n") != NULL);
  g_is_store_failing = false;
  task = make_share(8);
  CHECK(sc_ledger_add_task(&g_ledger, &task) == 0);
  CHECK(sc_ledger_is_store_failed(&g_ledger) == false);
  CHECK(g_stores == 1);
  CHECK(strcmp(g_stored, text) != 0);
  CHECK(strncmp(g_stored, text, strlen(text)) == 0);
  sc_ledger_destroy(&g_ledger);
}

/* a file the page wrote: one line, its reason quoted when it failed;
 * a file line moves no task id; a bad word is refused, nothing stored */
static void test_file(void) {
  sc_ledger_init(&g_ledger, keep_store, NULL);
  g_stores = 0;
  sc_ledger_file written;
  memset(&written, 0, sizeof written);
  written.task_id = 7;
  written.time_seconds = SOME_TIME;
  written.strip = "20261117_a";
  written.frame = 3;
  written.file = "20261117_a/03.dng";
  written.result = "written";
  written.bytes = 4194304;
  CHECK(sc_ledger_add_file(&g_ledger, &written) == 0);
  sc_ledger_file failed = written;
  failed.time_seconds = SOME_TIME + 1;
  failed.frame = 4;
  failed.file = "20261117_a/04.dng";
  failed.result = "failed";
  failed.bytes = 0;
  failed.reason = "output folder: 04.dng: disk \"full\"";
  CHECK(sc_ledger_add_file(&g_ledger, &failed) == 0);
  CHECK(g_stores == 2);
  CHECK(strcmp(g_stored,
               "file task=7 time=1793491200 strip=20261117_a frame=3 "
               "file=20261117_a/03.dng result=written bytes=4194304\n"
               "file task=7 time=1793491201 strip=20261117_a frame=4 "
               "file=20261117_a/04.dng result=failed bytes=0 "
               "reason=\"output folder: 04.dng: disk 'full'\"\n") == 0);
  CHECK(sc_ledger_last_task_id(&g_ledger) == 0);
  sc_ledger_file spaced = written;
  spaced.file = "a b.dng";
  CHECK(sc_ledger_add_file(&g_ledger, &spaced) == -1);
  spaced = written;
  spaced.result = "";
  CHECK(sc_ledger_add_file(&g_ledger, &spaced) == -1);
  spaced = written;
  spaced.strip = NULL;
  CHECK(sc_ledger_add_file(&g_ledger, &spaced) == -1);
  CHECK(g_stores == 2);
  sc_ledger_destroy(&g_ledger);
}

int main(void) {
  test_format();
  test_store_failing();
  test_stats();
  test_bound();
  test_full_text();
  test_last_task_id();
  test_pending_stats();
  test_file();
  return TEST_DONE();
}
