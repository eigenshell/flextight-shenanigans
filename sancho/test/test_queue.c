/* SPDX-License-Identifier: GPL-2.0-or-later */
/* sc_queue with a scripted scanner and scripted outputs: every call
 * goes into one trace, compared with the pinned text. The clock is a
 * variable (no real 30 s waits); sc_queue_step runs in this thread,
 * except in test_thread (the executor thread, the real clock). */
#define _POSIX_C_SOURCE 200112L
#include <inttypes.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "ft_focus.h"
#include "sc_ledger.h"
#include "sc_queue.h"
#include "test/ftest.h"

/* the run's boot id the ledger gets */
#define SOME_BOOT 0x5eed
/* the image lines the fake scanner reports for a window, a preview */
#define FAKE_WINDOW_LINES 100
#define FAKE_PREVIEW_LINES 4795
#define TRACE_MAX 8192
/* test_thread gives the executor this long, real time */
#define THREAD_PATIENCE_MS 5000

static char g_trace[TRACE_MAX];
static uint32_t g_now_ms;
/* the next window scan's answer (then back to SC_WINDOW_SCANNED) */
static sc_window_outcome g_next_outcome = SC_WINDOW_SCANNED;
/* run inside the next scan, as another thread would (then cleared) */
static void (*g_during_scan)(void);
static sc_queue g_queue;
static sc_ledger g_ledger;
/* the ledger as ledger_text writes it */
static char g_ledger_text[SC_LEDGER_TASKS * 96];
/* the task test_abort_running and test_end_job act on */
static uint32_t g_target_id;
static bool g_use_real_clock;
/* test_thread: the checks the callbacks made on the executor thread, and
 * the first that failed (NULL: none). Written only by the executor,
 * read by main after sc_queue_stop joined it (CHECK's counter is not
 * thread-safe) */
static uint32_t g_thread_checks;
static const char* g_thread_failure;

/* A check inside a callback: CHECK on the main thread; while the
 * executor thread runs (test_thread), recorded for main to CHECK */
#define CHECK_CALLBACK(condition)                            \
  do {                                                       \
    if(g_use_real_clock) {                                   \
      g_thread_checks++;                                     \
      if((condition) == false && g_thread_failure == NULL) { \
        g_thread_failure = #condition;                       \
      }                                                      \
    } else {                                                 \
      CHECK(condition);                                      \
    }                                                        \
  } while(0)

static uint64_t read_status_revision(void);

static void trace(const char* format, ...) {
  size_t length = strlen(g_trace);
  va_list arguments;
  va_start(arguments, format);
  vsnprintf(g_trace + length, sizeof g_trace - length, format, arguments);
  va_end(arguments);
}

/* the trace equals want; then it starts again */
static void expect_trace(const char* want) {
  if(strcmp(g_trace, want) != 0) {
    fprintf(stderr, "trace:\n%s--- want:\n%s---\n", g_trace, want);
  }
  CHECK(strcmp(g_trace, want) == 0);
  g_trace[0] = 0;
}

static uint32_t real_now_ms(void) {
  struct timespec now;
  clock_gettime(CLOCK_MONOTONIC, &now);
  return (uint32_t)(now.tv_sec * 1000 + now.tv_nsec / 1000000);
}

static uint32_t read_test_clock(void* context) {
  (void)context;
  if(g_use_real_clock) return real_now_ms();
  return g_now_ms;
}

/* test_stop_scanning: the scan tells main it has begun (g_scan_begun,
 * under g_scan_mutex), then waits for the queue to change (the stop)
 * and fails, as an aborted scan does. It never reads *task->abort:
 * main writes that through sc_queue_stop meanwhile */
static bool g_is_scan_blocking;
static bool g_scan_begun;
static pthread_mutex_t g_scan_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_scan_changed = PTHREAD_COND_INITIALIZER;

static sc_window_outcome block_scan(void) {
  uint64_t revision = read_status_revision();
  pthread_mutex_lock(&g_scan_mutex);
  g_scan_begun = true;
  pthread_cond_broadcast(&g_scan_changed);
  pthread_mutex_unlock(&g_scan_mutex);
  sc_queue_wait_for_change(&g_queue, revision, THREAD_PATIENCE_MS);
  return SC_WINDOW_FAILED;
}

static void run_during_scan(void) {
  void (*hook)(void) = g_during_scan;
  g_during_scan = NULL;
  if(hook != NULL) hook();
}

/* each window scan's calibration reuse, in order (g_reused_count of
 * them): a focus search calibrates once (spec 2026-11-25 Part B) */
static bool g_reused[16];
static uint32_t g_reused_count;

static sc_window_outcome scan_window(void* context, const sc_window* window,
                                     int64_t keep_lines, uint32_t hold_ms,
                                     const sc_task_context* task,
                                     sc_scan_result* result) {
  (void)context;
  if(g_reused_count < sizeof g_reused / sizeof g_reused[0]) {
    g_reused[g_reused_count++] = task->is_calibration_reused;
  }
  /* the queue never caps a window: the whole window */
  CHECK_CALLBACK(keep_lines == 0);
  CHECK_CALLBACK(hold_ms == SC_QUEUE_SCAN_HOLD_MS);
  CHECK_CALLBACK(task->lamp == 255);
  trace("scan x=%" PRId32 " y=%" PRId32 " w=%" PRId32 " h=%" PRId32
        " ppi=%" PRId32 " bin=%" PRId32 " offset=%" PRId64 "\n",
        window->x_um, window->y_um, window->w_um, window->h_um, window->ppi,
        window->bin, window->focus_offset);
  if(g_is_scan_blocking) return block_scan();
  run_during_scan();
  if(*task->abort != 0) return SC_WINDOW_FAILED;
  sc_window_outcome outcome = g_next_outcome;
  g_next_outcome = SC_WINDOW_SCANNED;
  if(outcome == SC_WINDOW_SCANNED) result->kept_lines = FAKE_WINDOW_LINES;
  return outcome;
}

static sc_window_outcome scan_preview(void* context, int64_t keep_lines,
                                      uint32_t hold_ms,
                                      const sc_task_context* task,
                                      sc_scan_result* result) {
  (void)context;
  (void)keep_lines;
  (void)hold_ms;
  (void)task;
  trace("scan preview\n");
  result->kept_lines = FAKE_PREVIEW_LINES;
  return SC_WINDOW_SCANNED;
}

/* the next parks that fail (then they succeed again) */
static uint32_t g_park_failures;

static int32_t park(void* context, sc_message_function* message) {
  (void)context;
  (void)message;
  if(g_park_failures > 0) {
    g_park_failures--;
    trace("park failed\n");
    return -1;
  }
  trace("park\n");
  return 0;
}

static int32_t open_output(void* context, uint32_t id, const sc_task* task,
                           uint32_t crop, sc_scan_sinks* sinks) {
  (void)context;
  (void)task;
  (void)sinks;
  trace("open %" PRIu32 " crop %" PRIu32 "\n", id, crop);
  return 0;
}

/* run inside the next close, after its scan returned (then cleared) */
static void (*g_during_close)(void);

static void close_output(void* context, uint32_t id, const sc_task* task,
                         uint32_t crop, const sc_scan_result* result,
                         bool keep) {
  (void)context;
  (void)task;
  (void)result;
  trace("close %" PRIu32 " crop %" PRIu32 " %s\n", id, crop,
        keep ? "keep" : "drop");
  void (*hook)(void) = g_during_close;
  g_during_close = NULL;
  if(hook != NULL) hook();
}

static void discard_output(void* context, uint32_t id, const sc_task* task) {
  (void)context;
  (void)task;
  trace("discard %" PRIu32 "\n", id);
}

static void report_progress(void* context, uint32_t id,
                            const ft_progress* event) {
  (void)context;
  if(event->type == FT_PROGRESS_FOCUS) {
    trace("focus %" PRIu32 " crop %" PRId64 " at %" PRId64 "\n", id,
          event->step, event->offset);
  }
}

/* The scan label behind a record's hash: s0..s9, else "?". */
static const char* label_of(uint32_t hash) {
  static const char* const LABELS[] = {"s0", "s1", "s2", "s3", "s4",
                                       "s5", "s6", "s7", "s8", "s9"};
  for(uint32_t index = 0; index < sizeof LABELS / sizeof LABELS[0]; index++) {
    if(sc_ledger_hash_label(LABELS[index]) == hash) return LABELS[index];
  }
  return "?";
}

/* The ledger's records, oldest first, one line each: "<id> <scan>
 * <kind> frame=<n> <result> [<reason>] [whole]", every record of run
 * SOME_BOOT. */
static const char* ledger_text(void) {
  sc_ledger_record records[SC_LEDGER_TASKS];
  uint32_t count = sc_ledger_read(&g_ledger, records);
  g_ledger_text[0] = 0;
  for(uint32_t index = 0; index < count; index++) {
    const sc_ledger_record* record = &records[index];
    size_t length = strlen(g_ledger_text);
    CHECK(record->boot == SOME_BOOT);
    snprintf(g_ledger_text + length, sizeof g_ledger_text - length,
             "%u %s %s frame=%u %s%s%s%s\n", (unsigned)record->id,
             label_of(record->scan_hash),
             sc_task_kind_word((sc_task_kind)record->kind),
             (unsigned)record->frame,
             sc_task_state_word((sc_task_state)record->result),
             record->reason != SC_END_NONE ? " " : "",
             sc_end_reason_word((sc_end_reason)record->reason),
             (record->flags & SC_LEDGER_WHOLE) != 0 ? " whole" : "");
  }
  return g_ledger_text;
}

/* a fresh queue on the scripted scanner, its ledger empty */
static void start_queue(void) {
  sc_queue_config config;
  memset(&config, 0, sizeof config);
  config.lens = &ft_lens_default;
  config.lamp = 255;
  config.outputs.open = open_output;
  config.outputs.close = close_output;
  config.outputs.discard = discard_output;
  config.outputs.progress = report_progress;
  config.scanner.scan_window = scan_window;
  config.scanner.scan_preview = scan_preview;
  config.scanner.park = park;
  config.ledger = &g_ledger;
  config.now_ms = read_test_clock;
  sc_ledger_init(&g_ledger, SOME_BOOT);
  sc_queue_init(&g_queue, &config);
  g_trace[0] = 0;
  g_now_ms = 1000;
  g_next_outcome = SC_WINDOW_SCANNED;
  g_during_scan = NULL;
  g_park_failures = 0;
  g_during_close = NULL;
}

static void finish_queue(void) {
  sc_queue_destroy(&g_queue);
  sc_ledger_destroy(&g_ledger);
}

/* the spec's example window, at offset -1180 */
static sc_task make_offset_task(const char* strip, const char* name,
                                sc_task_then then) {
  sc_task task;
  memset(&task, 0, sizeof task);
  snprintf(task.strip, sizeof task.strip, "%s", strip);
  snprintf(task.name, sizeof task.name, "%s", name);
  task.kind = SC_TASK_SHARE;
  task.window.x_um = 1200;
  task.window.y_um = 38500;
  task.window.w_um = 24600;
  task.window.h_um = 37000;
  task.window.ppi = 3200;
  task.window.bin = 1;
  task.focus.form = SC_FOCUS_OFFSET;
  task.focus.offset = -1180;
  snprintf(task.frames, sizeof task.frames, "3,4");
  task.then = then;
  return task;
}

/* ft's share job's window (test_window.c), with a sweep on its first
 * band */
static sc_task make_sweep_task(const char* name, const int64_t* offsets,
                               uint32_t count) {
  sc_task task = make_offset_task("s1", name, SC_THEN_WAIT);
  task.window.x_um = 10;
  task.window.y_um = 2000;
  task.window.w_um = 31980;
  task.window.h_um = 192000;
  task.window.ppi = 1729;
  task.window.bin = 1;
  task.focus.form = SC_FOCUS_SWEEP;
  task.focus.offset = 0;
  memcpy(task.focus.sweep, offsets, count * sizeof offsets[0]);
  task.focus.sweep_count = count;
  task.focus.crop_x_um = 1600;
  task.focus.crop_y_um = 21500;
  task.focus.crop_w_um = 24400;
  task.focus.crop_h_um = 1000;
  return task;
}

static uint32_t add(const sc_task* task) {
  uint32_t id = SC_NO_TASK;
  char reason[SC_REASON_MAX];
  CHECK(sc_queue_add(&g_queue, task, &id, reason) == SC_ADD_QUEUED);
  return id;
}

/* the state and reason of task id in the snapshot */
static void expect_state(uint32_t id, sc_task_state state, const char* reason) {
  static sc_task_status tasks[SC_QUEUE_SLOTS];
  uint32_t count = sc_queue_snapshot(&g_queue, tasks, NULL);
  bool is_found = false;
  for(uint32_t index = 0; index < count; index++) {
    if(tasks[index].id != id) continue;
    is_found = true;
    CHECK(tasks[index].state == state);
    CHECK(strcmp(tasks[index].reason, reason) == 0);
  }
  CHECK(is_found);
}

#define OFFSET_SCAN \
  "scan x=1200 y=38500 w=24600 h=37000 ppi=3200 bin=1 offset=-1180\n"

static void test_order(void) {
  start_queue();
  sc_task task = make_offset_task("s1", "w01", SC_THEN_WAIT);
  uint32_t first = add(&task);
  task = make_offset_task("s1", "w02", SC_THEN_WAIT);
  uint32_t second = add(&task);
  task = make_offset_task("s1", "w03", SC_THEN_WAIT);
  uint32_t third = add(&task);
  CHECK(first == 1 && second == 2 && third == 3);
  CHECK(sc_queue_has_job(&g_queue));
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  expect_trace("open 1 crop 0\n" OFFSET_SCAN
               "close 1 crop 0 keep\n"
               "open 2 crop 0\n" OFFSET_SCAN
               "close 2 crop 0 keep\n"
               "open 3 crop 0\n" OFFSET_SCAN "close 3 crop 0 keep\n");
  expect_state(3, SC_TASK_DONE, "");
  CHECK(sc_queue_has_job(&g_queue) == false);
  /* the snapshot in id order, with frames echoed */
  static sc_task_status tasks[SC_QUEUE_SLOTS];
  sc_queue_status status;
  CHECK(sc_queue_snapshot(&g_queue, tasks, &status) == 3);
  CHECK(status.is_park_failed == false);
  uint64_t revision = status.revision;
  CHECK(tasks[0].id == 1 && tasks[2].id == 3);
  CHECK(strcmp(tasks[1].name, "w02") == 0);
  CHECK(strcmp(tasks[1].frames, "3,4") == 0);
  CHECK(sc_queue_wait_for_change(&g_queue, revision, 0) == revision);
  CHECK(sc_queue_wait_for_change(&g_queue, revision - 1, 0) == revision);
  finish_queue();
}

static void test_delete_queued(void) {
  start_queue();
  sc_task task = make_offset_task("s1", "w01", SC_THEN_WAIT);
  add(&task);
  task = make_offset_task("s1", "w02", SC_THEN_WAIT);
  uint32_t second = add(&task);
  CHECK(sc_queue_delete(&g_queue, second) == SC_DELETE_DROPPED);
  CHECK(sc_queue_delete(&g_queue, second) == SC_DELETE_UNKNOWN);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_HOLDING);
  expect_trace("open 1 crop 0\n" OFFSET_SCAN "close 1 crop 0 keep\n");
  /* clear queued */
  task = make_offset_task("s1", "w03", SC_THEN_WAIT);
  add(&task);
  task = make_offset_task("s1", "w04", SC_THEN_WAIT);
  add(&task);
  CHECK(sc_queue_clear_queued(&g_queue) == 2);
  CHECK(sc_queue_has_job(&g_queue) == false);
  static sc_task_status tasks[SC_QUEUE_SLOTS];
  CHECK(sc_queue_snapshot(&g_queue, tasks, NULL) == 1);
  finish_queue();
}

static void delete_target(void) {
  CHECK(sc_queue_delete(&g_queue, g_target_id) == SC_DELETE_STOPPING);
}

static void test_abort_running(void) {
  start_queue();
  sc_task task = make_offset_task("s1", "w01", SC_THEN_WAIT);
  g_target_id = add(&task);
  task = make_offset_task("s1", "w02", SC_THEN_WAIT);
  add(&task);
  g_during_scan = delete_target;
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_PARKED);
  expect_state(1, SC_TASK_STOPPED, "deleted");
  /* the next task goes on */
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  expect_trace("open 1 crop 0\n" OFFSET_SCAN
               "close 1 crop 0 drop\n"
               "discard 1\n"
               "park\n"
               "open 2 crop 0\n" OFFSET_SCAN "close 2 crop 0 keep\n");
  expect_state(2, SC_TASK_DONE, "");
  CHECK(strcmp(ledger_text(),
               "1 s1 share frame=3 stopped deleted\n"
               "2 s1 share frame=3 done whole\n") == 0);
  finish_queue();
}

static void test_refused_before_motion(void) {
  start_queue();
  char reason[SC_REASON_MAX];
  uint32_t id = SC_NO_TASK;
  sc_task task = make_offset_task("s1", "w01", SC_THEN_WAIT);
  task.focus.offset = 100000;
  CHECK(sc_queue_add(&g_queue, &task, &id, reason) == SC_ADD_UNSAFE);
  CHECK(id == SC_NO_TASK);
  CHECK(strcmp(reason,
               "CCD/lens 561681/965344 outside the safe range (CCD "
               "56674..466453, lens 217000..1010000, lens - CCD >= "
               "150000)") == 0);
  /* a sweep crop off the CCD */
  static const int64_t SWEEP[] = {-500, 0, 500};
  task = make_sweep_task("w02", SWEEP, 3);
  task.focus.crop_x_um = 0;
  task.focus.crop_w_um = 31900;
  task.window.ppi = 6300;
  task.window.bin = 0;
  CHECK(sc_queue_add(&g_queue, &task, &id, reason) == SC_ADD_UNSAFE);
  CHECK(strcmp(reason, "window: runs off the CCD at this scale") == 0);
  /* malformed fields */
  task = make_offset_task("s1", "w 01", SC_THEN_WAIT);
  CHECK(sc_queue_add(&g_queue, &task, &id, reason) == SC_ADD_BAD);
  CHECK(strcmp(reason, "bad name") == 0);
  task = make_offset_task(".s1", "w01", SC_THEN_WAIT);
  CHECK(sc_queue_add(&g_queue, &task, &id, reason) == SC_ADD_BAD);
  CHECK(strcmp(reason, "bad strip") == 0);
  task = make_offset_task("s1", "p", SC_THEN_WAIT);
  task.kind = SC_TASK_PREVIEW;
  CHECK(sc_queue_add(&g_queue, &task, &id, reason) == SC_ADD_BAD);
  CHECK(strcmp(reason, "bad focus") == 0);
  task = make_sweep_task("w03", SWEEP, 3);
  task.focus.sweep_count = SC_FOCUS_CROPS_MAX + 1;
  CHECK(sc_queue_add(&g_queue, &task, &id, reason) == SC_ADD_BAD);
  /* nothing reached the scanner, nothing is queued */
  CHECK(sc_queue_step(&g_queue) == SC_STEP_IDLE);
  expect_trace("");
  CHECK(sc_queue_has_job(&g_queue) == false);
  finish_queue();
}

/* add's answer and reason for task */
static void expect_refusal(const sc_task* task, const char* want) {
  char reason[SC_REASON_MAX];
  uint32_t id = SC_NO_TASK;
  CHECK(sc_queue_add(&g_queue, task, &id, reason) == SC_ADD_BAD);
  CHECK(id == SC_NO_TASK);
  if(strcmp(reason, want) != 0) {
    fprintf(stderr, "reason: \"%s\", want \"%s\"\n", reason, want);
  }
  CHECK(strcmp(reason, want) == 0);
}

static void test_frames(void) {
  start_queue();
  sc_task task = make_offset_task("s1", "w01", SC_THEN_WAIT);
  snprintf(task.frames, sizeof task.frames, "1,\"2");
  expect_refusal(&task, "bad frames");
  snprintf(task.frames, sizeof task.frames, "3\\4");
  expect_refusal(&task, "bad frames");
  /* accepted: frames with a space */
  task = make_offset_task("s1", "w01", SC_THEN_WAIT);
  snprintf(task.frames, sizeof task.frames, "3, 4");
  uint32_t id = add(&task);
  CHECK(id == 1);
  static sc_task_status tasks[SC_QUEUE_SLOTS];
  CHECK(sc_queue_snapshot(&g_queue, tasks, NULL) == 1);
  CHECK(strcmp(tasks[0].frames, "3, 4") == 0);
  expect_trace("");
  finish_queue();
}

static void test_failed_skipped(void) {
  start_queue();
  sc_task task = make_offset_task("s1", "w01", SC_THEN_WAIT);
  add(&task);
  task = make_offset_task("s1", "w02", SC_THEN_WAIT);
  add(&task);
  g_next_outcome = SC_WINDOW_FAILED;
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  expect_trace("open 1 crop 0\n" OFFSET_SCAN
               "close 1 crop 0 drop\n"
               "open 2 crop 0\n" OFFSET_SCAN "close 2 crop 0 keep\n");
  expect_state(1, SC_TASK_FAILED, "scan failed");
  expect_state(2, SC_TASK_DONE, "");
  finish_queue();
}

static void test_full(void) {
  start_queue();
  char name[SC_TASK_NAME_MAX];
  char reason[SC_REASON_MAX];
  uint32_t id = SC_NO_TASK;
  for(uint32_t index = 0; index < SC_QUEUE_SLOTS; index++) {
    snprintf(name, sizeof name, "t%02" PRIu32, index);
    sc_task task = make_offset_task("s1", name, SC_THEN_WAIT);
    add(&task);
  }
  sc_task task = make_offset_task("s1", "t32", SC_THEN_WAIT);
  CHECK(sc_queue_add(&g_queue, &task, &id, reason) == SC_ADD_FULL);
  CHECK(strcmp(reason, "queue full") == 0);
  /* t00 ends: its slot is the oldest ended one */
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  CHECK(sc_queue_add(&g_queue, &task, &id, reason) == SC_ADD_QUEUED);
  CHECK(id == SC_QUEUE_SLOTS + 1);
  static sc_task_status tasks[SC_QUEUE_SLOTS];
  CHECK(sc_queue_snapshot(&g_queue, tasks, NULL) == SC_QUEUE_SLOTS);
  CHECK(tasks[0].id == 2);
  /* a name the strip holds (queued, or done) */
  task = make_offset_task("s1", "t05", SC_THEN_WAIT);
  CHECK(sc_queue_add(&g_queue, &task, &id, reason) == SC_ADD_NAME_EXISTS);
  CHECK(strcmp(reason, "name exists") == 0);
  finish_queue();
}

static void test_then(void) {
  start_queue();
  /* home: park at once */
  sc_task task = make_offset_task("s1", "w01", SC_THEN_HOME);
  add(&task);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_IDLE);
  expect_trace("open 1 crop 0\n" OFFSET_SCAN
               "close 1 crop 0 keep\n"
               "park\n");
  /* wait: hold 30 s, then park */
  task = make_offset_task("s1", "w02", SC_THEN_WAIT);
  add(&task);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  g_now_ms += SC_QUEUE_HOLD_MS - 1;
  CHECK(sc_queue_step(&g_queue) == SC_STEP_HOLDING);
  g_now_ms += 1;
  CHECK(sc_queue_step(&g_queue) == SC_STEP_PARKED);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_IDLE);
  expect_trace("open 2 crop 0\n" OFFSET_SCAN
               "close 2 crop 0 keep\n"
               "park\n");
  /* a task within the hold runs without a park */
  task = make_offset_task("s1", "w03", SC_THEN_WAIT);
  add(&task);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  g_now_ms += SC_QUEUE_HOLD_MS - 1;
  task = make_offset_task("s1", "w04", SC_THEN_HOME);
  add(&task);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  expect_trace("open 3 crop 0\n" OFFSET_SCAN
               "close 3 crop 0 keep\n"
               "open 4 crop 0\n" OFFSET_SCAN
               "close 4 crop 0 keep\n"
               "park\n");
  /* a preview */
  task = make_offset_task("s1", "preview", SC_THEN_HOME);
  task.kind = SC_TASK_PREVIEW;
  task.focus.form = SC_FOCUS_NONE;
  task.frames[0] = 0;
  add(&task);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  expect_trace("open 5 crop 0\nscan preview\nclose 5 crop 0 keep\npark\n");
  /* the last 4 tasks that ended: the preview's frame 0 (its frames
   * text empty), task 1 pushed out */
  CHECK(strcmp(ledger_text(),
               "2 s1 share frame=3 done whole\n"
               "3 s1 share frame=3 done whole\n"
               "4 s1 share frame=3 done whole\n"
               "5 s1 preview frame=0 done whole\n") == 0);
  finish_queue();
}

#define CROP_SCAN(offset) \
  "scan x=1600 y=21500 w=24400 h=1000 ppi=1729 bin=1 offset=" offset "\n"
#define WINDOW_SCAN(offset) \
  "scan x=10 y=2000 w=31980 h=192000 ppi=1729 bin=1 offset=" offset "\n"

static void test_sweep_then_offset(void) {
  start_queue();
  static const int64_t SWEEP[] = {-500, 0, 500};
  sc_task task = make_sweep_task("w01", SWEEP, 3);
  uint32_t id = add(&task);
  g_reused_count = 0;
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  /* crop 1 calibrates, crops 2 and 3 reuse its calibration */
  CHECK(g_reused_count == 3);
  CHECK(g_reused[0] == false && g_reused[1] && g_reused[2]);
  expect_trace("focus 1 crop 1 at -500\nopen 1 crop 1\n" CROP_SCAN("-500")
               "close 1 crop 1 keep\n"
               "focus 1 crop 2 at 0\nopen 1 crop 2\n" CROP_SCAN("0")
               "close 1 crop 2 keep\n"
               "focus 1 crop 3 at 500\nopen 1 crop 3\n" CROP_SCAN("500")
               "close 1 crop 3 keep\n");
  expect_state(id, SC_TASK_WAITING, "");
  CHECK(sc_queue_step(&g_queue) == SC_STEP_WAITING);
  g_now_ms += 5000;
  sc_focus answer;
  memset(&answer, 0, sizeof answer);
  answer.form = SC_FOCUS_OFFSET;
  answer.offset = 0;
  char reason[SC_REASON_MAX];
  CHECK(sc_queue_answer_focus(&g_queue, id, &answer, reason) ==
        SC_ANSWER_ACCEPTED);
  CHECK(sc_queue_answer_focus(&g_queue, id, &answer, reason) ==
        SC_ANSWER_NOT_WAITING);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  expect_trace("open 1 crop 0\n" WINDOW_SCAN("0") "close 1 crop 0 keep\n");
  /* the window calibrates for itself */
  CHECK(g_reused_count == 4 && g_reused[3] == false);
  expect_state(id, SC_TASK_DONE, "");
  CHECK(strcmp(ledger_text(), "1 s1 share frame=3 done whole\n") == 0);
  finish_queue();
}

static void test_sweep_then_more(void) {
  start_queue();
  static const int64_t SWEEP[] = {-500, 0, 500};
  sc_task task = make_sweep_task("w01", SWEEP, 3);
  uint32_t id = add(&task);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  g_trace[0] = 0;
  sc_focus answer;
  memset(&answer, 0, sizeof answer);
  answer.form = SC_FOCUS_SWEEP;
  answer.sweep[0] = 1000;
  answer.sweep[1] = 1500;
  answer.sweep_count = 2;
  char reason[SC_REASON_MAX];
  CHECK(sc_queue_answer_focus(&g_queue, id, &answer, reason) ==
        SC_ANSWER_ACCEPTED);
  g_reused_count = 0;
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  /* crops asked after the wait reuse crop 1's calibration too */
  CHECK(g_reused_count == 2 && g_reused[0] && g_reused[1]);
  expect_trace("focus 1 crop 4 at 1000\nopen 1 crop 4\n" CROP_SCAN(
    "1000") "close 1 crop 4 keep\n"
            "focus 1 crop 5 at 1500\nopen 1 crop 5\n" CROP_SCAN(
              "1500") "close 1 crop 5 keep\n");
  expect_state(id, SC_TASK_WAITING, "");
  answer.form = SC_FOCUS_OFFSET;
  answer.offset = 1000;
  CHECK(sc_queue_answer_focus(&g_queue, id, &answer, reason) ==
        SC_ANSWER_ACCEPTED);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  expect_trace("open 1 crop 0\n" WINDOW_SCAN("1000") "close 1 crop 0 keep\n");
  finish_queue();
}

static void test_crop_cap(void) {
  start_queue();
  static const int64_t SWEEP[] = {-1000, -500, 0, 500, 1000};
  sc_task task = make_sweep_task("w01", SWEEP, 5);
  uint32_t id = add(&task);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  sc_focus answer;
  memset(&answer, 0, sizeof answer);
  answer.form = SC_FOCUS_SWEEP;
  answer.sweep[0] = 1500;
  answer.sweep[1] = 2000;
  answer.sweep[2] = 2500;
  answer.sweep[3] = 3000;
  answer.sweep_count = 4;
  char reason[SC_REASON_MAX];
  /* 5 + 4 > 8 */
  CHECK(sc_queue_answer_focus(&g_queue, id, &answer, reason) ==
        SC_ANSWER_TOO_MANY_CROPS);
  answer.sweep_count = 3;
  CHECK(sc_queue_answer_focus(&g_queue, id, &answer, reason) ==
        SC_ANSWER_ACCEPTED);
  answer.sweep_count = 0;
  CHECK(sc_queue_answer_focus(&g_queue, id, &answer, reason) ==
        SC_ANSWER_NOT_WAITING);
  finish_queue();
}

static void test_no_answer(void) {
  start_queue();
  static const int64_t SWEEP[] = {-500, 0, 500};
  sc_task task = make_sweep_task("w01", SWEEP, 3);
  uint32_t id = add(&task);
  task = make_offset_task("s1", "w02", SC_THEN_WAIT);
  add(&task);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  g_trace[0] = 0;
  /* the waiting task holds the queue */
  g_now_ms += SC_FOCUS_ANSWER_MS - 1;
  CHECK(sc_queue_step(&g_queue) == SC_STEP_WAITING);
  g_now_ms += 1;
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  expect_state(id, SC_TASK_FAILED, "no focus answer");
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  expect_trace("open 2 crop 0\n" OFFSET_SCAN "close 2 crop 0 keep\n");
  finish_queue();
}

static void test_unsafe_answer(void) {
  start_queue();
  static const int64_t SWEEP[] = {-500, 0, 500};
  sc_task task = make_sweep_task("w01", SWEEP, 3);
  uint32_t id = add(&task);
  task = make_offset_task("s1", "w02", SC_THEN_WAIT);
  uint32_t queued = add(&task);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  sc_focus answer;
  memset(&answer, 0, sizeof answer);
  answer.form = SC_FOCUS_OFFSET;
  answer.offset = 100000;
  char reason[SC_REASON_MAX];
  CHECK(sc_queue_answer_focus(&g_queue, id, &answer, reason) ==
        SC_ANSWER_UNSAFE);
  CHECK(strcmp(reason,
               "CCD/lens 478336/719301 outside the safe range (CCD "
               "56674..466453, lens 217000..1010000, lens - CCD >= "
               "150000)") == 0);
  expect_state(id, SC_TASK_WAITING, "");
  answer.offset = 0;
  CHECK(sc_queue_answer_focus(&g_queue, queued, &answer, reason) ==
        SC_ANSWER_NOT_WAITING);
  CHECK(sc_queue_answer_focus(&g_queue, 99, &answer, reason) ==
        SC_ANSWER_UNKNOWN);
  answer.form = SC_FOCUS_NONE;
  CHECK(sc_queue_answer_focus(&g_queue, id, &answer, reason) == SC_ANSWER_BAD);
  /* a waiting task deleted: stopped, discarded, parked */
  g_trace[0] = 0;
  CHECK(sc_queue_delete(&g_queue, id) == SC_DELETE_STOPPING);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_PARKED);
  expect_trace("discard 1\npark\n");
  expect_state(id, SC_TASK_STOPPED, "deleted");
  finish_queue();
}

static void end_job_now(void) { sc_queue_end_job(&g_queue); }

static void test_end_job(void) {
  start_queue();
  sc_task task = make_offset_task("s1", "w01", SC_THEN_WAIT);
  uint32_t done = add(&task);
  task = make_offset_task("s1", "w02", SC_THEN_WAIT);
  uint32_t running = add(&task);
  task = make_offset_task("s1", "w03", SC_THEN_WAIT);
  uint32_t queued = add(&task);
  task = make_offset_task("s2", "w01", SC_THEN_WAIT);
  uint32_t other = add(&task);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  g_during_scan = end_job_now;
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_ENDED_JOB);
  expect_trace("open 1 crop 0\n" OFFSET_SCAN
               "close 1 crop 0 keep\n"
               "open 2 crop 0\n" OFFSET_SCAN
               "close 2 crop 0 drop\n"
               "discard 2\n"
               "park\n");
  expect_state(done, SC_TASK_DONE, "");
  expect_state(running, SC_TASK_STOPPED, "job ended");
  expect_state(queued, SC_TASK_STOPPED, "job ended");
  expect_state(other, SC_TASK_STOPPED, "job ended");
  CHECK(sc_queue_has_job(&g_queue) == false);
  /* the queued ones never ran: no record of their own */
  CHECK(strcmp(ledger_text(),
               "1 s1 share frame=3 done whole\n"
               "2 s1 share frame=3 stopped job ended\n") == 0);
  /* the strip's names are free again (stopped tasks hold none) */
  task = make_offset_task("s1", "w02", SC_THEN_WAIT);
  add(&task);
  finish_queue();
}

/* a task added after end-job was asked belongs to the next job: it is
 * not stopped, and runs */
static void test_add_after_end_job(void) {
  start_queue();
  sc_task task = make_offset_task("s1", "w01", SC_THEN_WAIT);
  add(&task);
  task = make_offset_task("s1", "w02", SC_THEN_WAIT);
  uint32_t old = add(&task);
  sc_queue_end_job(&g_queue);
  task = make_offset_task("s1", "w03", SC_THEN_HOME);
  uint32_t later = add(&task);
  task = make_offset_task("s3", "w01", SC_THEN_HOME);
  uint32_t other = add(&task);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_ENDED_JOB);
  expect_trace("park\n");
  expect_state(old, SC_TASK_STOPPED, "job ended");
  expect_state(later, SC_TASK_QUEUED, "");
  expect_state(other, SC_TASK_QUEUED, "");
  CHECK(strcmp(ledger_text(), "") == 0);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  expect_trace("open 3 crop 0\n" OFFSET_SCAN "close 3 crop 0 keep\npark\n");
  expect_state(later, SC_TASK_DONE, "");
  /* the next job: only the tasks added after the request */
  sc_queue_end_job(&g_queue);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_ENDED_JOB);
  expect_trace("park\n");
  expect_state(other, SC_TASK_STOPPED, "job ended");
  CHECK(strcmp(ledger_text(), "3 s1 share frame=3 done whole\n") == 0);
  finish_queue();
}

/* only tasks that ran get a record: an ended task deleted keeps its
 * record, a queued one dropped or stopped by the job's end has none */
static void test_ledger_tasks_that_ran(void) {
  start_queue();
  char name[SC_TASK_NAME_MAX];
  uint32_t ids[6];
  for(uint32_t index = 0; index < 6; index++) {
    snprintf(name, sizeof name, "w%02" PRIu32, index);
    sc_task task = make_offset_task("s1", name, SC_THEN_WAIT);
    ids[index] = add(&task);
  }
  sc_task task = make_offset_task("s2", "x01", SC_THEN_WAIT);
  uint32_t dropped = add(&task);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  CHECK(sc_queue_delete(&g_queue, ids[0]) == SC_DELETE_DROPPED);
  CHECK(sc_queue_delete(&g_queue, dropped) == SC_DELETE_DROPPED);
  sc_queue_end_job(&g_queue);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_ENDED_JOB);
  CHECK(strcmp(ledger_text(),
               "1 s1 share frame=3 done whole\n"
               "2 s1 share frame=3 done whole\n") == 0);
  finish_queue();
}

/* a job holds SC_QUEUE_STRIPS strips: a 9th is refused, not miscounted */
static void test_too_many_strips(void) {
  start_queue();
  char strip[SC_TASK_NAME_MAX];
  for(uint32_t index = 0; index < SC_QUEUE_STRIPS; index++) {
    snprintf(strip, sizeof strip, "s%" PRIu32, index);
    sc_task task = make_offset_task(strip, "w01", SC_THEN_WAIT);
    add(&task);
  }
  sc_task task = make_offset_task("s8", "w01", SC_THEN_WAIT);
  char reason[SC_REASON_MAX];
  uint32_t id = SC_NO_TASK;
  CHECK(sc_queue_add(&g_queue, &task, &id, reason) == SC_ADD_FULL);
  CHECK(id == SC_NO_TASK);
  CHECK(strcmp(reason, "too many strips") == 0);
  /* a strip the job has already is fine */
  task = make_offset_task("s7", "w02", SC_THEN_WAIT);
  add(&task);
  /* once the queue is empty, a new job takes new strips */
  CHECK(sc_queue_clear_queued(&g_queue) == SC_QUEUE_STRIPS + 1);
  task = make_offset_task("s8", "w01", SC_THEN_WAIT);
  add(&task);
  finish_queue();
}

/* the snapshot's queue status */
static sc_queue_status read_status(void) {
  static sc_task_status tasks[SC_QUEUE_SLOTS];
  sc_queue_status status;
  sc_queue_snapshot(&g_queue, tasks, &status);
  return status;
}

static void test_park_fails_once(void) {
  start_queue();
  sc_task task = make_offset_task("s1", "w01", SC_THEN_HOME);
  add(&task);
  uint64_t before = read_status().revision;
  g_park_failures = 1;
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  expect_trace("open 1 crop 0\n" OFFSET_SCAN
               "close 1 crop 0 keep\n"
               "park failed\n");
  sc_queue_status status = read_status();
  CHECK(status.is_park_failed);
  CHECK(status.revision > before);
  /* no new try before SC_QUEUE_PARK_RETRY_MS */
  CHECK(sc_queue_step(&g_queue) == SC_STEP_PARK_FAILED);
  g_now_ms += SC_QUEUE_PARK_RETRY_MS - 1;
  CHECK(sc_queue_step(&g_queue) == SC_STEP_PARK_FAILED);
  expect_trace("");
  g_now_ms += 1;
  before = read_status().revision;
  CHECK(sc_queue_step(&g_queue) == SC_STEP_PARKED);
  expect_trace("park\n");
  status = read_status();
  CHECK(status.is_park_failed == false);
  CHECK(status.revision > before);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_IDLE);
  expect_trace("");
  finish_queue();
}

/* while a park fails, a queued task waits (it does not fail) */
static void test_park_keeps_failing(void) {
  start_queue();
  sc_task task = make_offset_task("s1", "w01", SC_THEN_HOME);
  add(&task);
  g_park_failures = 3;
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  task = make_offset_task("s1", "w02", SC_THEN_HOME);
  uint32_t second = add(&task);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_PARK_FAILED);
  g_now_ms += SC_QUEUE_PARK_RETRY_MS;
  CHECK(sc_queue_step(&g_queue) == SC_STEP_PARK_FAILED);
  g_now_ms += SC_QUEUE_PARK_RETRY_MS;
  CHECK(sc_queue_step(&g_queue) == SC_STEP_PARK_FAILED);
  expect_trace("open 1 crop 0\n" OFFSET_SCAN
               "close 1 crop 0 keep\n"
               "park failed\npark failed\npark failed\n");
  expect_state(second, SC_TASK_QUEUED, "");
  CHECK(read_status().is_park_failed);
  /* the next try is right before the task: it parks, then the task runs */
  g_now_ms += SC_QUEUE_PARK_RETRY_MS;
  CHECK(sc_queue_step(&g_queue) == SC_STEP_PARKED);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  expect_trace("park\nopen 2 crop 0\n" OFFSET_SCAN
               "close 2 crop 0 keep\n"
               "park\n");
  expect_state(second, SC_TASK_DONE, "");
  CHECK(read_status().is_park_failed == false);
  finish_queue();
}

static uint64_t read_status_revision(void) { return read_status().revision; }

/* the executor thread runs until the task is in state (THREAD_PATIENCE_MS
 * at most, real time); true: it got there */
static bool wait_for_state(uint32_t id, sc_task_state state) {
  uint32_t start_ms = real_now_ms();
  for(;;) {
    static sc_task_status tasks[SC_QUEUE_SLOTS];
    sc_queue_status status;
    uint32_t count = sc_queue_snapshot(&g_queue, tasks, &status);
    for(uint32_t index = 0; index < count; index++) {
      if(tasks[index].id == id && tasks[index].state == state) return true;
    }
    if(real_now_ms() - start_ms >= THREAD_PATIENCE_MS) return false;
    sc_queue_wait_for_change(&g_queue, status.revision, 100);
  }
}

/* the executor's callback checks, once it has been joined */
static void expect_thread_checks(void) {
  if(g_thread_failure != NULL) {
    fprintf(stderr, "executor thread: FAIL: %s\n", g_thread_failure);
  }
  CHECK(g_thread_failure == NULL);
}

/* stop with a task waiting for its focus answer: it ends stopped, its
 * outputs go, the scanner parks; a second start was refused */
static void test_stop_waiting(void) {
  start_queue();
  g_thread_checks = 0;
  g_thread_failure = NULL;
  g_use_real_clock = true;
  static const int64_t SWEEP[] = {-500};
  sc_task task = make_sweep_task("w01", SWEEP, 1);
  uint32_t id = add(&task);
  CHECK(sc_queue_start(&g_queue) == 0);
  CHECK(sc_queue_start(&g_queue) == -1);
  CHECK(wait_for_state(id, SC_TASK_WAITING));
  CHECK(sc_queue_stop(&g_queue) == 0);
  expect_thread_checks();
  expect_trace("focus 1 crop 1 at -500\nopen 1 crop 1\n" CROP_SCAN(
    "-500") "close 1 crop 1 keep\n"
            "discard 1\npark\n");
  expect_state(id, SC_TASK_STOPPED, "queue stopped");
  CHECK(strcmp(ledger_text(), "1 s1 share frame=3 stopped queue stopped\n") ==
        0);
  /* a stopped queue starts again */
  CHECK(sc_queue_start(&g_queue) == 0);
  CHECK(sc_queue_stop(&g_queue) == 0);
  g_use_real_clock = false;
  finish_queue();
}

/* stop during a scan: the scan is aborted, the task ends stopped (not
 * failed), its outputs go, the scanner parks, the next task stays
 * queued; a park that fails is stop's answer */
static void test_stop_scanning(void) {
  start_queue();
  g_thread_checks = 0;
  g_thread_failure = NULL;
  g_use_real_clock = true;
  g_is_scan_blocking = true;
  g_scan_begun = false;
  sc_task task = make_offset_task("s1", "w01", SC_THEN_WAIT);
  uint32_t id = add(&task);
  task = make_offset_task("s1", "w02", SC_THEN_WAIT);
  uint32_t queued = add(&task);
  g_park_failures = 1;
  CHECK(sc_queue_start(&g_queue) == 0);
  pthread_mutex_lock(&g_scan_mutex);
  while(g_scan_begun == false) {
    pthread_cond_wait(&g_scan_changed, &g_scan_mutex);
  }
  pthread_mutex_unlock(&g_scan_mutex);
  CHECK(sc_queue_stop(&g_queue) == -1);
  g_is_scan_blocking = false;
  expect_thread_checks();
  expect_trace("open 1 crop 0\n" OFFSET_SCAN
               "close 1 crop 0 drop\n"
               "discard 1\npark failed\n");
  expect_state(id, SC_TASK_STOPPED, "queue stopped");
  expect_state(queued, SC_TASK_QUEUED, "");
  CHECK(read_status().is_park_failed);
  g_use_real_clock = false;
  finish_queue();
}

/* a delete that comes after the window scan finished: delete says
 * STOPPING (abort asked), but the scan is done: the task stays done, its
 * outputs are kept, nothing is discarded or parked */
static void test_delete_after_scan(void) {
  start_queue();
  sc_task task = make_offset_task("s1", "w01", SC_THEN_WAIT);
  g_target_id = add(&task);
  g_during_close = delete_target;
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_HOLDING);
  expect_trace("open 1 crop 0\n" OFFSET_SCAN "close 1 crop 0 keep\n");
  expect_state(g_target_id, SC_TASK_DONE, "");
  CHECK(strcmp(ledger_text(), "1 s1 share frame=3 done whole\n") == 0);
  /* the next task scans unaborted */
  task = make_offset_task("s1", "w02", SC_THEN_WAIT);
  add(&task);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  expect_trace("open 2 crop 0\n" OFFSET_SCAN "close 2 crop 0 keep\n");
  finish_queue();
}

/* a delete during a sweep crop: no more crops, the outputs go, park */
static void test_delete_during_sweep(void) {
  start_queue();
  static const int64_t SWEEP[] = {-500, 0, 500};
  sc_task task = make_sweep_task("w01", SWEEP, 3);
  g_target_id = add(&task);
  g_during_scan = delete_target;
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_PARKED);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_IDLE);
  expect_trace("focus 1 crop 1 at -500\nopen 1 crop 1\n" CROP_SCAN(
    "-500") "close 1 crop 1 drop\n"
            "discard 1\npark\n");
  expect_state(g_target_id, SC_TASK_STOPPED, "deleted");
  CHECK(strcmp(ledger_text(), "1 s1 share frame=3 stopped deleted\n") == 0);
  finish_queue();
}

/* end-job while a task waits for its focus answer */
static void test_end_job_waiting(void) {
  start_queue();
  static const int64_t SWEEP[] = {-500};
  sc_task task = make_sweep_task("w01", SWEEP, 1);
  uint32_t id = add(&task);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  expect_state(id, SC_TASK_WAITING, "");
  g_trace[0] = 0;
  g_now_ms += 1000;
  sc_queue_end_job(&g_queue);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_ENDED_JOB);
  expect_trace("discard 1\npark\n");
  expect_state(id, SC_TASK_STOPPED, "job ended");
  CHECK(strcmp(ledger_text(), "1 s1 share frame=3 stopped job ended\n") == 0);
  CHECK(sc_queue_has_job(&g_queue) == false);
  finish_queue();
}

/* every run's ids start at 1: a queue made again (Sancho restarted)
 * gives 1 again; its ledger's records name the new run */
static void test_ids_per_run(void) {
  start_queue();
  sc_task task = make_offset_task("s1", "w01", SC_THEN_WAIT);
  CHECK(add(&task) == 1);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  finish_queue();
  start_queue();
  CHECK(strcmp(ledger_text(), "") == 0);
  task = make_offset_task("s2", "w01", SC_THEN_WAIT);
  snprintf(task.frames, sizeof task.frames, " 12, 13");
  CHECK(add(&task) == 1);
  g_next_outcome = SC_WINDOW_FAILED;
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  CHECK(strcmp(ledger_text(), "1 s2 share frame=12 failed scan failed\n") == 0);
  finish_queue();
}

static void test_thread(void) {
  start_queue();
  g_thread_checks = 0;
  g_thread_failure = NULL;
  g_use_real_clock = true;
  CHECK(sc_queue_start(&g_queue) == 0);
  sc_task task = make_offset_task("s1", "w01", SC_THEN_HOME);
  uint32_t id = add(&task);
  uint32_t start_ms = real_now_ms();
  uint64_t revision = 0;
  bool is_done = false;
  while(is_done == false && real_now_ms() - start_ms < THREAD_PATIENCE_MS) {
    revision = sc_queue_wait_for_change(&g_queue, revision, 1000);
    static sc_task_status tasks[SC_QUEUE_SLOTS];
    CHECK(sc_queue_snapshot(&g_queue, tasks, NULL) == 1);
    is_done = tasks[0].id == id && tasks[0].state == SC_TASK_DONE;
  }
  sc_queue_stop(&g_queue);
  /* the executor's checks, now that it has been joined: scan_window's
   * three ran */
  if(g_thread_failure != NULL) {
    fprintf(stderr, "executor thread: FAIL: %s\n", g_thread_failure);
  }
  CHECK(g_thread_failure == NULL);
  CHECK(g_thread_checks >= 3);
  CHECK(is_done);
  expect_trace("open 1 crop 0\n" OFFSET_SCAN "close 1 crop 0 keep\npark\n");
  g_use_real_clock = false;
  finish_queue();
}

/* the jobs' runs, by the count each adds */
static int g_job_runs;
static void count_job(void* context) { g_job_runs += *(const int*)context; }

/* a job: one pending at a time, run at the next step; ahead of a queued
 * task (a scan needs the scanner up), behind a task under way (a sweep
 * waiting for its answer) */
static void test_jobs(void) {
  static const int64_t SWEEP[] = {-500, 0, 500};
  static int one = 1;
  start_queue();
  g_job_runs = 0;
  CHECK(sc_queue_post_job(&g_queue, count_job, &one));
  CHECK(sc_queue_post_job(&g_queue, count_job, &one) == false);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_JOB && g_job_runs == 1);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_IDLE && g_job_runs == 1);
  sc_task task = make_sweep_task("w01", SWEEP, 3);
  uint32_t id = add(&task);
  CHECK(sc_queue_post_job(&g_queue, count_job, &one));
  CHECK(sc_queue_step(&g_queue) == SC_STEP_JOB && g_job_runs == 2);
  expect_state(id, SC_TASK_QUEUED, "");
  /* the sweep's crops, then it waits for the answer: a job waits too */
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  CHECK(sc_queue_post_job(&g_queue, count_job, &one));
  CHECK(sc_queue_step(&g_queue) == SC_STEP_WAITING && g_job_runs == 2);
  /* stopped (and parked): then the job */
  CHECK(sc_queue_delete(&g_queue, id) == SC_DELETE_STOPPING);
  sc_step_result step = SC_STEP_IDLE;
  for(int k = 0; k < 4 && step != SC_STEP_JOB; k++) {
    step = sc_queue_step(&g_queue);
  }
  CHECK(step == SC_STEP_JOB && g_job_runs == 3);
  expect_state(id, SC_TASK_STOPPED, "deleted");
  finish_queue();
}

int main(void) {
  test_order();
  test_jobs();
  test_delete_queued();
  test_abort_running();
  test_refused_before_motion();
  test_frames();
  test_failed_skipped();
  test_full();
  test_then();
  test_sweep_then_offset();
  test_sweep_then_more();
  test_crop_cap();
  test_no_answer();
  test_unsafe_answer();
  test_end_job();
  test_add_after_end_job();
  test_ledger_tasks_that_ran();
  test_too_many_strips();
  test_ids_per_run();
  test_park_fails_once();
  test_park_keeps_failing();
  test_delete_after_scan();
  test_delete_during_sweep();
  test_end_job_waiting();
  test_stop_waiting();
  test_stop_scanning();
  test_thread();
  return TEST_DONE();
}
