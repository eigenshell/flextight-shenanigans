/* SPDX-License-Identifier: GPL-2.0-or-later */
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
#include "ft_holder.h"
#include "ft_label.h"
#include "sc_ledger.h"
#include "sc_queue.h"
#include "test/ftest.h"
#include "test/holders_from_repo.h"

#define LEDGER_BOOT_ID 0x5eed
#define FAKE_WINDOW_LINES 100
#define FAKE_PREVIEW_LINES 4795
#define TRACE_MAX 8192
#define THREAD_PATIENCE_MS 5000

static char g_trace[TRACE_MAX];
static uint32_t g_now_ms;
static sc_window_outcome g_next_window_outcome = SC_WINDOW_SCANNED;
static void (*g_run_once_during_next_scan)(void);
static sc_queue g_queue;
static sc_ledger g_ledger;
static char g_ledger_text[SC_LEDGER_TASKS * 96];
static uint32_t g_target_id;
static bool g_use_real_clock;
static uint64_t read_status_revision(void);

static void trace(const char* format, ...) {
  size_t length = strlen(g_trace);
  va_list arguments;
  va_start(arguments, format);
  vsnprintf(g_trace + length, sizeof g_trace - length, format, arguments);
  va_end(arguments);
}

static void expect_trace_then_clear(const char* want) {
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

static bool g_is_scan_blocking;
static bool g_scan_begun;
static pthread_mutex_t g_scan_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_scan_changed = PTHREAD_COND_INITIALIZER;

static sc_window_outcome scan_until_aborted(const sc_task_context* task) {
  uint64_t revision = read_status_revision();
  pthread_mutex_lock(&g_scan_mutex);
  g_scan_begun = true;
  pthread_cond_broadcast(&g_scan_changed);
  pthread_mutex_unlock(&g_scan_mutex);
  uint32_t start_ms = real_now_ms();
  while(sc_atomic_flag_is_set(task->abort_flag_or_null) == false &&
        real_now_ms() - start_ms < THREAD_PATIENCE_MS) {
    revision = sc_queue_wait_for_change(&g_queue, revision, 100);
  }
  CHECK(sc_atomic_flag_is_set(task->abort_flag_or_null));
  return SC_WINDOW_FAILED;
}

static void run_during_scan(void) {
  void (*hook)(void) = g_run_once_during_next_scan;
  g_run_once_during_next_scan = NULL;
  if(hook != NULL) hook();
}

static bool g_is_calibration_reused_per_scan[16];
static int32_t g_exposure_x100_per_scan[16];
static uint32_t g_window_scan_count;
static double g_film_steps_of_the_last_scan;
static char g_holder_of_the_last_scan[FT_HOLDER_ID_MAX];
static sc_window_outcome g_next_preview_outcome = SC_WINDOW_SCANNED;

static sc_window_outcome scan_window(void* context, const sc_window* window,
                                     int64_t keep_lines, uint32_t hold_ms,
                                     const sc_task_context* task,
                                     sc_scan_result* result) {
  (void)context;
  if(g_window_scan_count < sizeof g_is_calibration_reused_per_scan /
                             sizeof g_is_calibration_reused_per_scan[0]) {
    g_exposure_x100_per_scan[g_window_scan_count] =
      window->exposure_x100_or_0_for_stock;
    g_is_calibration_reused_per_scan[g_window_scan_count++] =
      task->is_calibration_reused;
  }
  CHECK(keep_lines == SC_WINDOW_ALL_LINES);
  CHECK(hold_ms == SC_QUEUE_SCAN_HOLD_MS);
  CHECK(task->lamp_level_or_keep == 255);
  g_film_steps_of_the_last_scan = task->lens->film_steps;
  snprintf(g_holder_of_the_last_scan, sizeof g_holder_of_the_last_scan, "%s",
           task->holder_id);
  trace("scan x=%" PRId32 " y=%" PRId32 " w=%" PRId32 " h=%" PRId32
        " ppi=%" PRId32 " bin=%" PRId32 " offset=%" PRId64 "\n",
        window->x_um, window->y_um, window->w_um, window->h_um, window->ppi,
        window->bin, window->focus_offset);
  if(g_is_scan_blocking) return scan_until_aborted(task);
  run_during_scan();
  if(sc_atomic_flag_is_set(task->abort_flag_or_null)) {
    return SC_WINDOW_FAILED;
  }
  sc_window_outcome outcome = g_next_window_outcome;
  g_next_window_outcome = SC_WINDOW_SCANNED;
  if(outcome == SC_WINDOW_SCANNED) result->kept_lines = FAKE_WINDOW_LINES;
  return outcome;
}

static sc_task_context g_single_pass_context;
static char g_single_pass_strip[SC_TASK_NAME_MAX];

static sc_window_outcome read_focus_and_hold(
  void* context, const sc_window* window, int32_t focus_y_um, uint32_t hold_ms,
  const sc_task_context* task, sc_scan_result* result) {
  g_single_pass_context = *task;
  snprintf(g_single_pass_strip, sizeof g_single_pass_strip, "%s",
           task->strip_label_or_null);
  trace("focus held at %" PRId32 ": ", focus_y_um);
  return scan_window(context, window, SC_WINDOW_ALL_LINES, hold_ms, task,
                     result);
}

static sc_window_outcome scan_preview(void* context, int64_t keep_lines,
                                      uint32_t hold_ms,
                                      const sc_task_context* task,
                                      sc_scan_result* result) {
  (void)context;
  (void)keep_lines;
  (void)hold_ms;
  snprintf(g_holder_of_the_last_scan, sizeof g_holder_of_the_last_scan, "%s",
           task->holder_id);
  trace("scan preview\n");
  sc_window_outcome outcome = g_next_preview_outcome;
  g_next_preview_outcome = SC_WINDOW_SCANNED;
  if(outcome == SC_WINDOW_SCANNED) result->kept_lines = FAKE_PREVIEW_LINES;
  return outcome;
}

static uint32_t g_parks_left_to_fail;

static int32_t park(void* context, const sc_message_target* message) {
  (void)context;
  (void)message;
  if(g_parks_left_to_fail > 0) {
    g_parks_left_to_fail--;
    trace("park failed\n");
    return -1;
  }
  trace("park\n");
  return 0;
}

static uint32_t g_opens_left_to_fail;

static int32_t open_output(void* context, uint32_t id, const sc_task* task,
                           uint32_t crop, sc_scan_sinks* sinks) {
  (void)context;
  (void)task;
  (void)sinks;
  if(g_opens_left_to_fail > 0) {
    g_opens_left_to_fail--;
    trace("open %" PRIu32 " crop %" PRIu32 " failed\n", id, crop);
    return -1;
  }
  trace("open %" PRIu32 " crop %" PRIu32 "\n", id, crop);
  return 0;
}

static void (*g_run_once_during_next_close)(void);
static uint32_t g_closes_left_that_drop_the_page_fell_behind;

static sc_output_kept close_output(void* context, uint32_t id,
                                   const sc_task* task, uint32_t crop,
                                   const sc_scan_result* result, bool keep) {
  (void)context;
  (void)task;
  (void)result;
  trace("close %" PRIu32 " crop %" PRIu32 " %s\n", id, crop,
        keep ? "keep" : "drop");
  void (*hook)(void) = g_run_once_during_next_close;
  g_run_once_during_next_close = NULL;
  if(hook != NULL) hook();
  if(g_closes_left_that_drop_the_page_fell_behind == 0) return SC_OUTPUT_KEPT;
  g_closes_left_that_drop_the_page_fell_behind--;
  return SC_OUTPUT_DROPPED_THE_PAGE_FELL_BEHIND;
}

static bool g_does_discard_call_back;
static uint32_t g_changes_told;
static uint32_t g_ledger_records_at_last_change;

static uint32_t count_ledger_records(void) {
  sc_ledger_record records[SC_LEDGER_TASKS];
  return sc_ledger_read(&g_ledger, records);
}

static void discard_output(void* context, uint32_t id) {
  (void)context;
  trace("discard %" PRIu32 "\n", id);
  if(g_does_discard_call_back) {
    trace("discard sees job=%d ledger=%" PRIu32 "\n",
          sc_queue_has_job(&g_queue), count_ledger_records());
  }
}

static void count_change_calling_back(void* context) {
  (void)context;
  static sc_task_status tasks[SC_QUEUE_SLOTS];
  sc_queue_snapshot(&g_queue, tasks, NULL);
  g_changes_told++;
  g_ledger_records_at_last_change = count_ledger_records();
}

static void report_progress(void* context, uint32_t id,
                            const ft_progress* event) {
  (void)context;
  if(event->type == FT_PROGRESS_FOCUS) {
    trace("focus %" PRIu32 " crop %" PRId64 " at %" PRId64 "\n", id,
          event->step, event->focus_offset_steps);
  }
}

static const char* find_scan_label_s0_to_s9(uint32_t hash) {
  static const char* const LABELS[] = {"s0", "s1", "s2", "s3", "s4",
                                       "s5", "s6", "s7", "s8", "s9"};
  for(uint32_t index = 0; index < sizeof LABELS / sizeof LABELS[0]; index++) {
    if(ft_hash_label(LABELS[index], strlen(LABELS[index])) == hash) {
      return LABELS[index];
    }
  }
  return "?";
}

static const char* write_ledger_oldest_first(void) {
  sc_ledger_record records[SC_LEDGER_TASKS];
  uint32_t count = sc_ledger_read(&g_ledger, records);
  g_ledger_text[0] = 0;
  for(uint32_t index = 0; index < count; index++) {
    const sc_ledger_record* record = &records[index];
    size_t length = strlen(g_ledger_text);
    CHECK(record->boot_id == LEDGER_BOOT_ID);
    snprintf(g_ledger_text + length, sizeof g_ledger_text - length,
             "%u %s %s frame=%u %s%s%s%s\n", (unsigned)record->task_id,
             find_scan_label_s0_to_s9(record->strip_label_hash),
             sc_task_kind_word((sc_task_kind)record->task_kind),
             (unsigned)record->first_frame_or_0,
             sc_task_state_word((sc_task_state)record->end_state),
             record->end_reason != SC_END_NONE ? " " : "",
             sc_end_reason_word((sc_end_reason)record->end_reason),
             (record->flags & SC_LEDGER_FLAG_ENDED_WHOLE) != 0 ? " whole" : "");
  }
  return g_ledger_text;
}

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
  config.scanner.read_focus_and_hold = read_focus_and_hold;
  config.scanner.park = park;
  config.ledger = &g_ledger;
  config.monotonic_ms_or_null = read_test_clock;
  sc_ledger_init(&g_ledger, LEDGER_BOOT_ID);
  sc_queue_init(&g_queue, &config);
  g_trace[0] = 0;
  g_now_ms = 1000;
  g_next_window_outcome = SC_WINDOW_SCANNED;
  g_next_preview_outcome = SC_WINDOW_SCANNED;
  g_holder_of_the_last_scan[0] = 0;
  g_run_once_during_next_scan = NULL;
  g_parks_left_to_fail = 0;
  g_opens_left_to_fail = 0;
  g_run_once_during_next_close = NULL;
  g_closes_left_that_drop_the_page_fell_behind = 0;
}

static void finish_queue(void) {
  sc_queue_destroy(&g_queue);
  sc_ledger_destroy(&g_ledger);
}

static sc_task make_offset_task(const char* strip, const char* name,
                                sc_task_then then) {
  sc_task task;
  memset(&task, 0, sizeof task);
  snprintf(task.strip_label, sizeof task.strip_label, "%s", strip);
  snprintf(task.name, sizeof task.name, "%s", name);
  task.kind = SC_TASK_SCAN;
  task.window.x_um = 1200;
  task.window.y_um = 38500;
  task.window.w_um = 24600;
  task.window.h_um = 37000;
  task.window.ppi = 3200;
  task.window.bin = 1;
  task.focus.form = SC_FOCUS_OFFSET;
  task.focus.offset_from_curve_steps = -1180;
  snprintf(task.frames, sizeof task.frames, "3,4");
  snprintf(task.holder, sizeof task.holder, "24x217");
  task.then = then;
  return task;
}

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
  task.focus.offset_from_curve_steps = 0;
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
  char reason[SC_REASON_TEXT_BYTES];
  CHECK(sc_queue_add(&g_queue, task, &id, reason) == SC_ADD_QUEUED);
  return id;
}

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
#define CROP_SCAN(offset) \
  "scan x=1600 y=21500 w=24400 h=1000 ppi=1729 bin=1 offset=" offset "\n"
#define WINDOW_SCAN(offset) \
  "scan x=10 y=2000 w=31980 h=192000 ppi=1729 bin=1 offset=" offset "\n"

static void test_tasks_run_in_id_order_and_snapshot_echoes_frames(void) {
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
  expect_trace_then_clear("open 1 crop 0\n" OFFSET_SCAN
                          "close 1 crop 0 keep\n"
                          "open 2 crop 0\n" OFFSET_SCAN
                          "close 2 crop 0 keep\n"
                          "open 3 crop 0\n" OFFSET_SCAN
                          "close 3 crop 0 keep\n");
  expect_state(3, SC_TASK_DONE, "");
  CHECK(sc_queue_has_job(&g_queue) == false);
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

static void test_delete_drops_a_queued_task_and_clear_drops_all_queued(void) {
  start_queue();
  sc_task task = make_offset_task("s1", "w01", SC_THEN_WAIT);
  add(&task);
  task = make_offset_task("s1", "w02", SC_THEN_WAIT);
  uint32_t second = add(&task);
  CHECK(sc_queue_delete(&g_queue, second) == SC_DELETE_DROPPED);
  CHECK(sc_queue_delete(&g_queue, second) == SC_DELETE_NO_SUCH_TASK);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_HOLDING);
  expect_trace_then_clear("open 1 crop 0\n" OFFSET_SCAN
                          "close 1 crop 0 keep\n");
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

static void test_hooks_run_after_the_lock_and_may_call_the_queue(void) {
  start_queue();
  g_queue.config.changed = count_change_calling_back;
  g_changes_told = 0;
  g_does_discard_call_back = true;
  sc_task task = make_offset_task("s1", "w01", SC_THEN_WAIT);
  g_target_id = add(&task);
  CHECK(g_changes_told == 1);
  task = make_offset_task("s1", "w02", SC_THEN_WAIT);
  add(&task);
  g_run_once_during_next_scan = delete_target;
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_PARKED);
  expect_trace_then_clear("open 1 crop 0\n" OFFSET_SCAN
                          "close 1 crop 0 drop\n"
                          "discard 1\n"
                          "discard sees job=1 ledger=0\n"
                          "park\n");
  CHECK(g_ledger_records_at_last_change == 1);
  g_does_discard_call_back = false;
  finish_queue();
}

static void test_delete_while_scanning_stops_discards_and_parks(void) {
  start_queue();
  sc_task task = make_offset_task("s1", "w01", SC_THEN_WAIT);
  g_target_id = add(&task);
  task = make_offset_task("s1", "w02", SC_THEN_WAIT);
  add(&task);
  g_run_once_during_next_scan = delete_target;
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_PARKED);
  expect_state(1, SC_TASK_STOPPED, "deleted");
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  expect_trace_then_clear("open 1 crop 0\n" OFFSET_SCAN
                          "close 1 crop 0 drop\n"
                          "discard 1\n"
                          "park\n"
                          "open 2 crop 0\n" OFFSET_SCAN
                          "close 2 crop 0 keep\n");
  expect_state(2, SC_TASK_DONE, "");
  CHECK(strcmp(write_ledger_oldest_first(),
               "1 s1 scan frame=3 stopped deleted\n"
               "2 s1 scan frame=3 done whole\n") == 0);
  finish_queue();
}

static void test_unsafe_or_malformed_task_is_refused_before_motion(void) {
  start_queue();
  char reason[SC_REASON_TEXT_BYTES];
  uint32_t id = SC_NO_TASK;
  sc_task task = make_offset_task("s1", "w01", SC_THEN_WAIT);
  task.focus.offset_from_curve_steps = 100000;
  CHECK(sc_queue_add(&g_queue, &task, &id, reason) == SC_ADD_UNSAFE_WINDOW);
  CHECK(id == SC_NO_TASK);
  CHECK(strcmp(reason,
               "CCD/lens 561681/965344 outside the safe range (CCD "
               "56674..476000, lens 217000..1018000, lens - CCD >= "
               "150000)") == 0);
  static const int64_t SWEEP[] = {-500, 0, 500};
  task = make_sweep_task("w02", SWEEP, 3);
  task.focus.crop_x_um = 0;
  task.focus.crop_w_um = 31900;
  task.window.ppi = 6300;
  task.window.bin = 0;
  CHECK(sc_queue_add(&g_queue, &task, &id, reason) == SC_ADD_UNSAFE_WINDOW);
  CHECK(strcmp(reason, "window: runs off the CCD at this scale") == 0);
  task = make_offset_task("s1", "w 01", SC_THEN_WAIT);
  CHECK(sc_queue_add(&g_queue, &task, &id, reason) == SC_ADD_MALFORMED_FIELD);
  CHECK(strcmp(reason, "bad name") == 0);
  task = make_offset_task(".s1", "w01", SC_THEN_WAIT);
  CHECK(sc_queue_add(&g_queue, &task, &id, reason) == SC_ADD_MALFORMED_FIELD);
  CHECK(strcmp(reason, "bad strip") == 0);
  task = make_offset_task("s1", "p", SC_THEN_WAIT);
  task.kind = SC_TASK_PREVIEW;
  CHECK(sc_queue_add(&g_queue, &task, &id, reason) == SC_ADD_MALFORMED_FIELD);
  CHECK(strcmp(reason, "bad focus") == 0);
  task = make_sweep_task("w03", SWEEP, 3);
  task.focus.sweep_count = SC_FOCUS_CROPS_MAX + 1;
  CHECK(sc_queue_add(&g_queue, &task, &id, reason) == SC_ADD_MALFORMED_FIELD);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_IDLE);
  expect_trace_then_clear("");
  CHECK(sc_queue_has_job(&g_queue) == false);
  finish_queue();
}

#define REFUSALS_PER_QUEUE 2000

typedef struct refusing_queue {
  sc_queue queue;
  sc_task task;
  const char* want;
} refusing_queue;

static void add_the_unsafe_task_again_and_again(void* argument) {
  refusing_queue* refusing = argument;
  for(uint32_t index = 0; index < REFUSALS_PER_QUEUE; index++) {
    char reason[SC_REASON_TEXT_BYTES];
    uint32_t id = SC_NO_TASK;
    CHECK(sc_queue_add(&refusing->queue, &refusing->task, &id, reason) ==
          SC_ADD_UNSAFE_WINDOW);
    CHECK(strcmp(reason, refusing->want) == 0);
  }
}

static void start_refusing_queue(refusing_queue* refusing, const sc_task* task,
                                 const char* want) {
  sc_queue_config config;
  memset(&config, 0, sizeof config);
  config.lens = &ft_lens_default;
  sc_queue_init(&refusing->queue, &config);
  refusing->task = *task;
  refusing->want = want;
}

static void test_two_queues_on_two_threads_each_keep_their_own_refusal(void) {
  static refusing_queue far_off_focus, crop_off_the_ccd;
  sc_task task = make_offset_task("s1", "w01", SC_THEN_WAIT);
  task.focus.offset_from_curve_steps = 100000;
  start_refusing_queue(&far_off_focus, &task,
                       "CCD/lens 561681/965344 outside the safe range (CCD "
                       "56674..476000, lens 217000..1018000, lens - CCD >= "
                       "150000)");
  static const int64_t SWEEP[] = {-500, 0, 500};
  task = make_sweep_task("w02", SWEEP, 3);
  task.focus.crop_x_um = 0;
  task.focus.crop_w_um = 31900;
  task.window.ppi = 6300;
  task.window.bin = 0;
  start_refusing_queue(&crop_off_the_ccd, &task,
                       "window: runs off the CCD at this scale");
  sc_thread thread;
  CHECK(sc_thread_start(&thread, add_the_unsafe_task_again_and_again,
                        &far_off_focus) == 0);
  add_the_unsafe_task_again_and_again(&crop_off_the_ccd);
  sc_thread_join(&thread);
  sc_queue_destroy(&far_off_focus.queue);
  sc_queue_destroy(&crop_off_the_ccd.queue);
}

static void expect_refusal(const sc_task* task, const char* want) {
  char reason[SC_REASON_TEXT_BYTES];
  uint32_t id = SC_NO_TASK;
  CHECK(sc_queue_add(&g_queue, task, &id, reason) == SC_ADD_MALFORMED_FIELD);
  CHECK(id == SC_NO_TASK);
  if(strcmp(reason, want) != 0) {
    fprintf(stderr, "reason: \"%s\", want \"%s\"\n", reason, want);
  }
  CHECK(strcmp(reason, want) == 0);
}

static void test_frames_allow_digits_commas_and_spaces_only(void) {
  start_queue();
  sc_task task = make_offset_task("s1", "w01", SC_THEN_WAIT);
  snprintf(task.frames, sizeof task.frames, "1,\"2");
  expect_refusal(&task, "bad frames");
  snprintf(task.frames, sizeof task.frames, "3\\4");
  expect_refusal(&task, "bad frames");
  task = make_offset_task("s1", "w01", SC_THEN_WAIT);
  snprintf(task.frames, sizeof task.frames, "3, 4");
  uint32_t id = add(&task);
  CHECK(id == 1);
  static sc_task_status tasks[SC_QUEUE_SLOTS];
  CHECK(sc_queue_snapshot(&g_queue, tasks, NULL) == 1);
  CHECK(strcmp(tasks[0].frames, "3, 4") == 0);
  expect_trace_then_clear("");
  finish_queue();
}

static void test_failed_scan_fails_the_task_and_the_next_runs(void) {
  start_queue();
  sc_task task = make_offset_task("s1", "w01", SC_THEN_WAIT);
  add(&task);
  task = make_offset_task("s1", "w02", SC_THEN_WAIT);
  add(&task);
  g_next_window_outcome = SC_WINDOW_FAILED;
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  expect_trace_then_clear("open 1 crop 0\n" OFFSET_SCAN
                          "close 1 crop 0 drop\n"
                          "open 2 crop 0\n" OFFSET_SCAN
                          "close 2 crop 0 keep\n");
  expect_state(1, SC_TASK_FAILED, "scan failed");
  expect_state(2, SC_TASK_DONE, "");
  finish_queue();
}

static void test_failed_task_frees_its_name(void) {
  start_queue();
  sc_task task = make_offset_task("s1", "w01", SC_THEN_WAIT);
  add(&task);
  g_next_window_outcome = SC_WINDOW_FAILED;
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  expect_state(1, SC_TASK_FAILED, "scan failed");
  CHECK(add(&task) == 2);
  finish_queue();
}

static void test_output_that_does_not_open_fails_the_task(void) {
  start_queue();
  sc_task task = make_offset_task("s1", "w01", SC_THEN_WAIT);
  add(&task);
  g_opens_left_to_fail = 1;
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  expect_trace_then_clear("open 1 crop 0 failed\n");
  expect_state(1, SC_TASK_FAILED, "could not save");
  CHECK(strcmp(write_ledger_oldest_first(),
               "1 s1 scan frame=3 failed could not save\n") == 0);
  finish_queue();
}

static void test_refused_scan_fails_the_task_refused(void) {
  start_queue();
  sc_task task = make_offset_task("s1", "w01", SC_THEN_WAIT);
  add(&task);
  g_next_window_outcome = SC_WINDOW_REFUSED;
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  expect_state(1, SC_TASK_FAILED, "the scanner refused the scan");
  finish_queue();
}

static sc_task make_preview_task(const char* name, const char* holder) {
  sc_task task = make_offset_task("s1", name, SC_THEN_WAIT);
  task.kind = SC_TASK_PREVIEW;
  memset(&task.focus, 0, sizeof task.focus);
  snprintf(task.holder, sizeof task.holder, "%s", holder);
  return task;
}

static void test_the_task_names_its_holder_to_the_scanner(void) {
  start_queue();
  sc_task task = make_offset_task("s1", "w01", SC_THEN_WAIT);
  snprintf(task.holder, sizeof task.holder, "3x6x6");
  add(&task);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  CHECK(strcmp(g_holder_of_the_last_scan, "3x6x6") == 0);
  sc_task preview = make_preview_task("p", "auto");
  add(&preview);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  CHECK(strcmp(g_holder_of_the_last_scan, "auto") == 0);
  finish_queue();
}

static void test_a_holder_is_needed_and_auto_only_for_a_preview(void) {
  start_queue();
  char reason[SC_REASON_TEXT_BYTES];
  uint32_t id = SC_NO_TASK;
  sc_task task = make_offset_task("s1", "w01", SC_THEN_WAIT);
  task.holder[0] = 0;
  CHECK(sc_queue_add(&g_queue, &task, &id, reason) == SC_ADD_MALFORMED_FIELD);
  CHECK(strcmp(reason, "bad holder") == 0);
  snprintf(task.holder, sizeof task.holder, "auto");
  CHECK(sc_queue_add(&g_queue, &task, &id, reason) == SC_ADD_MALFORMED_FIELD);
  CHECK(strcmp(reason, "bad holder") == 0);
  memset(task.holder, 'a', sizeof task.holder);
  CHECK(sc_queue_add(&g_queue, &task, &id, reason) == SC_ADD_MALFORMED_FIELD);
  CHECK(strcmp(reason, "bad holder") == 0);
  sc_task preview = make_preview_task("p", "auto");
  CHECK(sc_queue_add(&g_queue, &preview, &id, reason) == SC_ADD_QUEUED);
  finish_queue();
}

static void test_a_window_past_the_holder_end_is_refused_when_added(void) {
  start_queue();
  char reason[SC_REASON_TEXT_BYTES];
  uint32_t id = SC_NO_TASK;
  sc_task task = make_offset_task("s1", "w01", SC_THEN_WAIT);
  task.window.y_um = 150000;
  task.window.h_um = 39000;
  snprintf(task.holder, sizeof task.holder, "3x6x6");
  CHECK(sc_queue_add(&g_queue, &task, &id, reason) == SC_ADD_UNSAFE_WINDOW);
  CHECK(strcmp(reason,
               "window: lines 18898..23811 past the holder end (23748 lines "
               "at 3200 ppi)") == 0);
  snprintf(task.holder, sizeof task.holder, "24x217");
  CHECK(sc_queue_add(&g_queue, &task, &id, reason) == SC_ADD_QUEUED);
  finish_queue();
}

static void test_a_scan_on_an_unknown_holder_is_queued_and_fails_its_holder(
  void) {
  start_queue();
  sc_task task = make_offset_task("s1", "w01", SC_THEN_WAIT);
  snprintf(task.holder, sizeof task.holder, "nope");
  task.window.w_um = 60000;
  add(&task);
  g_next_window_outcome = SC_WINDOW_INVALID_HOLDER;
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  expect_state(1, SC_TASK_FAILED, "invalid holder definition");
  finish_queue();
}

static void test_an_invalid_holder_fails_the_task_invalid_holder_definition(
  void) {
  start_queue();
  sc_task task = make_offset_task("s1", "w01", SC_THEN_WAIT);
  add(&task);
  g_next_window_outcome = SC_WINDOW_INVALID_HOLDER;
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  expect_state(1, SC_TASK_FAILED, "invalid holder definition");
  sc_task preview = make_preview_task("p", "3x6x6");
  add(&preview);
  g_next_preview_outcome = SC_WINDOW_INVALID_HOLDER;
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  expect_state(2, SC_TASK_FAILED, "invalid holder definition");
  CHECK(strcmp(sc_end_reason_word(SC_END_INVALID_HOLDER_DEFINITION),
               "invalid holder definition") == 0);
  finish_queue();
}

static void test_a_holder_refusal_parks_even_when_then_is_wait(void) {
  start_queue();
  sc_task preview = make_preview_task("p", "auto");
  add(&preview);
  g_next_preview_outcome = SC_WINDOW_UNRECOGNIZED_HOLDER;
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  expect_state(1, SC_TASK_FAILED, "unrecognized holder");
  expect_trace_then_clear(
    "open 1 crop 0\nscan preview\nclose 1 crop 0 drop\npark\n");
  CHECK(sc_queue_step(&g_queue) == SC_STEP_IDLE);
  sc_task task = make_offset_task("s1", "w01", SC_THEN_WAIT);
  add(&task);
  g_next_window_outcome = SC_WINDOW_INVALID_HOLDER;
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  expect_state(2, SC_TASK_FAILED, "invalid holder definition");
  expect_trace_then_clear("open 2 crop 0\n" OFFSET_SCAN
                          "close 2 crop 0 drop\npark\n");
  CHECK(sc_queue_step(&g_queue) == SC_STEP_IDLE);
  CHECK(strcmp(sc_end_reason_word(SC_END_UNRECOGNIZED_HOLDER),
               "unrecognized holder") == 0);
  finish_queue();
}

static void test_a_failed_barcode_pass_parks_even_when_then_is_wait(void) {
  start_queue();
  sc_task preview = make_preview_task("p", "auto");
  add(&preview);
  g_next_preview_outcome = SC_WINDOW_BARCODE_PASS_FAILED;
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  expect_state(1, SC_TASK_FAILED, "scan failed");
  expect_trace_then_clear(
    "open 1 crop 0\nscan preview\nclose 1 crop 0 drop\npark\n");
  CHECK(sc_queue_step(&g_queue) == SC_STEP_IDLE);
  sc_task task = make_offset_task("s1", "w01", SC_THEN_WAIT);
  add(&task);
  g_next_window_outcome = SC_WINDOW_FAILED;
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  expect_state(2, SC_TASK_FAILED, "scan failed");
  CHECK(sc_queue_step(&g_queue) == SC_STEP_HOLDING);
  finish_queue();
}

static void
test_a_refused_preview_after_the_barcode_pass_parks_even_when_then_is_wait(
  void) {
  start_queue();
  sc_task preview = make_preview_task("p", "auto");
  preview.then = SC_THEN_WAIT;
  add(&preview);
  g_next_preview_outcome = SC_WINDOW_REFUSED_AFTER_BARCODE_PASS;
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  expect_state(1, SC_TASK_FAILED, "the scanner refused the scan");
  expect_trace_then_clear(
    "open 1 crop 0\nscan preview\nclose 1 crop 0 drop\npark\n");
  CHECK(sc_queue_step(&g_queue) == SC_STEP_IDLE);
  preview = make_preview_task("p", "24x217");
  preview.then = SC_THEN_WAIT;
  add(&preview);
  g_next_preview_outcome = SC_WINDOW_REFUSED;
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  expect_state(2, SC_TASK_FAILED, "the scanner refused the scan");
  CHECK(sc_queue_step(&g_queue) == SC_STEP_HOLDING);
  finish_queue();
}

static void test_a_dropped_output_fails_the_task_page_fell_behind(void) {
  start_queue();
  sc_task task = make_offset_task("s1", "w01", SC_THEN_WAIT);
  add(&task);
  task = make_offset_task("s1", "w02", SC_THEN_WAIT);
  add(&task);
  g_closes_left_that_drop_the_page_fell_behind = 1;
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  expect_trace_then_clear("open 1 crop 0\n" OFFSET_SCAN
                          "close 1 crop 0 keep\n"
                          "open 2 crop 0\n" OFFSET_SCAN
                          "close 2 crop 0 keep\n");
  expect_state(1, SC_TASK_FAILED, "this computer fell behind the scanner");
  expect_state(2, SC_TASK_DONE, "");
  CHECK(
    strcmp(write_ledger_oldest_first(),
           "1 s1 scan frame=3 failed this computer fell behind the scanner\n"
           "2 s1 scan frame=3 done whole\n") == 0);
  finish_queue();

  start_queue();
  static const int64_t SWEEP[] = {-500, 0, 500};
  task = make_sweep_task("w01", SWEEP, 3);
  uint32_t id = add(&task);
  g_closes_left_that_drop_the_page_fell_behind = 1;
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  expect_trace_then_clear(
    "focus 1 crop 1 at -500\n"
    "open 1 crop 1\n" CROP_SCAN("-500") "close 1 crop 1 keep\n");
  expect_state(id, SC_TASK_FAILED, "this computer fell behind the scanner");
  CHECK(strcmp(
          write_ledger_oldest_first(),
          "1 s1 scan frame=3 failed this computer fell behind the scanner\n") ==
        0);
  finish_queue();
}

static void test_a_scan_failing_after_its_output_dropped_fails_page_fell_behind(
  void) {
  start_queue();
  sc_task task = make_offset_task("s1", "w01", SC_THEN_WAIT);
  add(&task);
  g_next_window_outcome = SC_WINDOW_FAILED;
  g_closes_left_that_drop_the_page_fell_behind = 1;
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  expect_trace_then_clear("open 1 crop 0\n" OFFSET_SCAN
                          "close 1 crop 0 drop\n");
  expect_state(1, SC_TASK_FAILED, "this computer fell behind the scanner");
  CHECK(strcmp(
          write_ledger_oldest_first(),
          "1 s1 scan frame=3 failed this computer fell behind the scanner\n") ==
        0);
  finish_queue();
}

static void test_a_dropped_output_of_a_deleted_task_still_stops_it(void) {
  start_queue();
  sc_task task = make_offset_task("s1", "w01", SC_THEN_WAIT);
  g_target_id = add(&task);
  g_run_once_during_next_scan = delete_target;
  g_closes_left_that_drop_the_page_fell_behind = 1;
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_PARKED);
  expect_state(g_target_id, SC_TASK_STOPPED, "deleted");
  finish_queue();
}

static void test_outputs_without_progress_or_discard_still_run(void) {
  start_queue();
  g_queue.config.outputs.progress = NULL;
  g_queue.config.outputs.discard = NULL;
  static const int64_t SWEEP[] = {-500};
  sc_task task = make_sweep_task("w01", SWEEP, 1);
  uint32_t id = add(&task);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  CHECK(sc_queue_delete(&g_queue, id) == SC_DELETE_STOPPING);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_PARKED);
  expect_trace_then_clear(
    "open 1 crop 1\n" CROP_SCAN("-500") "close 1 crop 1 keep\npark\n");
  expect_state(id, SC_TASK_STOPPED, "deleted");
  finish_queue();
}

static void test_stop_without_a_thread_answers_0(void) {
  start_queue();
  CHECK(sc_queue_stop(&g_queue) == 0);
  expect_trace_then_clear("");
  finish_queue();
}

static void test_full_queue_reuses_the_oldest_ended_slot(void) {
  start_queue();
  char name[SC_TASK_NAME_MAX];
  char reason[SC_REASON_TEXT_BYTES];
  uint32_t id = SC_NO_TASK;
  for(uint32_t index = 0; index < SC_QUEUE_SLOTS; index++) {
    snprintf(name, sizeof name, "t%02" PRIu32, index);
    sc_task task = make_offset_task("s1", name, SC_THEN_WAIT);
    add(&task);
  }
  sc_task task = make_offset_task("s1", "t32", SC_THEN_WAIT);
  CHECK(sc_queue_add(&g_queue, &task, &id, reason) == SC_ADD_FULL);
  CHECK(strcmp(reason, "queue full") == 0);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  CHECK(sc_queue_add(&g_queue, &task, &id, reason) == SC_ADD_QUEUED);
  CHECK(id == SC_QUEUE_SLOTS + 1);
  static sc_task_status tasks[SC_QUEUE_SLOTS];
  CHECK(sc_queue_snapshot(&g_queue, tasks, NULL) == SC_QUEUE_SLOTS);
  CHECK(tasks[0].id == 2);
  task = make_offset_task("s1", "t05", SC_THEN_WAIT);
  CHECK(sc_queue_add(&g_queue, &task, &id, reason) == SC_ADD_NAME_EXISTS);
  CHECK(strcmp(reason, "name exists") == 0);
  finish_queue();
}

static void test_task_name_is_unique_within_its_strip_only(void) {
  start_queue();
  char reason[SC_REASON_TEXT_BYTES];
  uint32_t id = SC_NO_TASK;
  sc_task task = make_offset_task("s1", "a", SC_THEN_WAIT);
  CHECK(sc_queue_add(&g_queue, &task, &id, reason) == SC_ADD_QUEUED);
  CHECK(sc_queue_add(&g_queue, &task, &id, reason) == SC_ADD_NAME_EXISTS);
  sc_task other_strip = make_offset_task("s2", "a", SC_THEN_WAIT);
  CHECK(sc_queue_add(&g_queue, &other_strip, &id, reason) == SC_ADD_QUEUED);
  finish_queue();
}

static void test_then_home_parks_at_once_then_wait_holds_30_s(void) {
  start_queue();
  sc_task task = make_offset_task("s1", "w01", SC_THEN_HOME);
  add(&task);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_IDLE);
  expect_trace_then_clear("open 1 crop 0\n" OFFSET_SCAN
                          "close 1 crop 0 keep\n"
                          "park\n");
  task = make_offset_task("s1", "w02", SC_THEN_WAIT);
  add(&task);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  g_now_ms += SC_QUEUE_HOLD_MS - 1;
  CHECK(sc_queue_step(&g_queue) == SC_STEP_HOLDING);
  g_now_ms += 1;
  CHECK(sc_queue_step(&g_queue) == SC_STEP_PARKED);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_IDLE);
  expect_trace_then_clear("open 2 crop 0\n" OFFSET_SCAN
                          "close 2 crop 0 keep\n"
                          "park\n");
  task = make_offset_task("s1", "w03", SC_THEN_WAIT);
  add(&task);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  g_now_ms += SC_QUEUE_HOLD_MS - 1;
  task = make_offset_task("s1", "w04", SC_THEN_HOME);
  add(&task);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  expect_trace_then_clear("open 3 crop 0\n" OFFSET_SCAN
                          "close 3 crop 0 keep\n"
                          "open 4 crop 0\n" OFFSET_SCAN
                          "close 4 crop 0 keep\n"
                          "park\n");
  task = make_offset_task("s1", "preview", SC_THEN_HOME);
  task.kind = SC_TASK_PREVIEW;
  task.focus.form = SC_FOCUS_NONE;
  task.frames[0] = 0;
  add(&task);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  expect_trace_then_clear(
    "open 5 crop 0\nscan preview\nclose 5 crop 0 keep\npark\n");
  CHECK(strcmp(write_ledger_oldest_first(),
               "2 s1 scan frame=3 done whole\n"
               "3 s1 scan frame=3 done whole\n"
               "4 s1 scan frame=3 done whole\n"
               "5 s1 preview frame=0 done whole\n") == 0);
  finish_queue();
}

static void test_hold_ends_on_time_across_the_clock_wrap(void) {
  start_queue();
  g_now_ms = UINT32_MAX - 10;
  sc_task task = make_offset_task("s1", "w01", SC_THEN_WAIT);
  add(&task);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  g_now_ms += SC_QUEUE_HOLD_MS - 1;
  CHECK(sc_queue_step(&g_queue) == SC_STEP_HOLDING);
  g_now_ms += 1;
  CHECK(sc_queue_step(&g_queue) == SC_STEP_PARKED);
  finish_queue();
}

static void test_task_window_focus_offset_gives_way_to_its_focus(void) {
  start_queue();
  sc_task task = make_offset_task("s1", "w01", SC_THEN_WAIT);
  task.window.focus_offset = 777;
  add(&task);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  expect_trace_then_clear("open 1 crop 0\n" OFFSET_SCAN
                          "close 1 crop 0 keep\n");
  finish_queue();
}

static void test_sweep_crops_then_answered_offset_scans_the_window(void) {
  start_queue();
  static const int64_t SWEEP[] = {-500, 0, 500};
  sc_task task = make_sweep_task("w01", SWEEP, 3);
  uint32_t id = add(&task);
  g_window_scan_count = 0;
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  CHECK(g_window_scan_count == 3);
  CHECK(g_is_calibration_reused_per_scan[0] == false &&
        g_is_calibration_reused_per_scan[1] &&
        g_is_calibration_reused_per_scan[2]);
  expect_trace_then_clear("focus 1 crop 1 at -500\nopen 1 crop 1\n" CROP_SCAN(
    "-500") "close 1 crop 1 keep\n"
            "focus 1 crop 2 at 0\nopen 1 crop 2\n" CROP_SCAN(
              "0") "close 1 crop 2 keep\n"
                   "focus 1 crop 3 at 500\nopen 1 crop 3\n" CROP_SCAN(
                     "500") "close 1 crop 3 keep\n");
  expect_state(id, SC_TASK_WAITING, "");
  CHECK(sc_queue_step(&g_queue) == SC_STEP_WAITING);
  g_now_ms += 5000;
  sc_focus answer;
  memset(&answer, 0, sizeof answer);
  answer.form = SC_FOCUS_OFFSET;
  answer.offset_from_curve_steps = 0;
  char reason[SC_REASON_TEXT_BYTES];
  CHECK(sc_queue_answer_focus(&g_queue, id, &answer, reason) ==
        SC_ANSWER_ACCEPTED);
  CHECK(sc_queue_answer_focus(&g_queue, id, &answer, reason) ==
        SC_ANSWER_NOT_WAITING);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  expect_trace_then_clear(
    "open 1 crop 0\n" WINDOW_SCAN("0") "close 1 crop 0 keep\n");
  CHECK(g_window_scan_count == 4 &&
        g_is_calibration_reused_per_scan[3] == false);
  expect_state(id, SC_TASK_DONE, "");
  CHECK(strcmp(write_ledger_oldest_first(), "1 s1 scan frame=3 done whole\n") ==
        0);
  finish_queue();
}

static void test_a_new_lens_waits_for_the_running_task_to_end(void) {
  start_queue();
  ft_lens film_moved = ft_lens_default;
  film_moved.film_steps = 1470601.0;
  static const int64_t SWEEP[] = {0};
  sc_task sweep = make_sweep_task("w01", SWEEP, 1);
  uint32_t id = add(&sweep);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  CHECK(g_film_steps_of_the_last_scan == 1468601.0);
  sc_queue_change_lens(&g_queue, &film_moved);
  sc_focus answer;
  memset(&answer, 0, sizeof answer);
  answer.form = SC_FOCUS_OFFSET;
  char reason[SC_REASON_TEXT_BYTES];
  CHECK(sc_queue_answer_focus(&g_queue, id, &answer, reason) ==
        SC_ANSWER_ACCEPTED);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  expect_state(id, SC_TASK_DONE, "");
  CHECK(g_film_steps_of_the_last_scan == 1468601.0);
  sc_task next = make_offset_task("s1", "w02", SC_THEN_WAIT);
  add(&next);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  CHECK(g_film_steps_of_the_last_scan == 1470601.0);
  finish_queue();
}

static void test_an_answer_is_checked_on_the_curve_its_task_started_on(void) {
  start_queue();
  ft_lens off_every_motor_range = ft_lens_default;
  off_every_motor_range.film_steps += 1000000.0;
  static const int64_t SWEEP[] = {0};
  sc_task sweep = make_sweep_task("w01", SWEEP, 1);
  uint32_t id = add(&sweep);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  sc_queue_change_lens(&g_queue, &off_every_motor_range);
  sc_focus answer;
  memset(&answer, 0, sizeof answer);
  answer.form = SC_FOCUS_OFFSET;
  char reason[SC_REASON_TEXT_BYTES];
  CHECK(sc_queue_answer_focus(&g_queue, id, &answer, reason) ==
        SC_ANSWER_ACCEPTED);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  expect_state(id, SC_TASK_DONE, "");
  uint32_t refused_id = SC_NO_TASK;
  sc_task next = make_offset_task("s1", "w02", SC_THEN_WAIT);
  CHECK(sc_queue_add(&g_queue, &next, &refused_id, reason) ==
        SC_ADD_UNSAFE_WINDOW);
  finish_queue();
}

static void test_focus_crops_of_an_hdr_window_scan_at_stock_exposure(void) {
  start_queue();
  static const int64_t SWEEP[] = {-500, 0, 500};
  sc_task task = make_sweep_task("w01", SWEEP, 3);
  task.window.x_um = 1;
  task.window.w_um = 31500;
  task.window.ppi = 1729;
  task.window.bin = 1;
  task.window.exposure_x100_or_0_for_stock = 181;
  task.focus.crop_x_um = 4000;
  task.focus.crop_w_um = 24000;
  uint32_t id = add(&task);
  g_window_scan_count = 0;
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  CHECK(g_window_scan_count == 3);
  for(uint32_t crop = 0; crop < 3; crop++) {
    CHECK(g_exposure_x100_per_scan[crop] == 0);
  }
  sc_focus answer;
  memset(&answer, 0, sizeof answer);
  answer.form = SC_FOCUS_OFFSET;
  char reason[SC_REASON_TEXT_BYTES];
  CHECK(sc_queue_answer_focus(&g_queue, id, &answer, reason) ==
        SC_ANSWER_ACCEPTED);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  CHECK(g_window_scan_count == 4 && g_exposure_x100_per_scan[3] == 181);
  expect_state(id, SC_TASK_DONE, "");
  finish_queue();
}

static void test_snapshot_counts_the_crops_done(void) {
  start_queue();
  static const int64_t SWEEP[] = {-500, 0, 500};
  sc_task task = make_sweep_task("w01", SWEEP, 3);
  add(&task);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  static sc_task_status tasks[SC_QUEUE_SLOTS];
  CHECK(sc_queue_snapshot(&g_queue, tasks, NULL) == 1);
  CHECK(tasks[0].crops_done == 3);
  finish_queue();
}

static void test_status_after_reads_the_next_task_by_id(void) {
  start_queue();
  sc_task task = make_offset_task("s1", "w01", SC_THEN_WAIT);
  add(&task);
  task = make_offset_task("s1", "w02", SC_THEN_WAIT);
  add(&task);
  task = make_offset_task("s1", "w03", SC_THEN_WAIT);
  add(&task);
  sc_task_status status;
  sc_queue_status queue_status;
  CHECK(sc_queue_status_after(&g_queue, 1, &status, &queue_status));
  CHECK(status.id == 2 && strcmp(status.name, "w02") == 0);
  CHECK(queue_status.revision == read_status_revision());
  CHECK(sc_queue_status_after(&g_queue, 3, &status, NULL) == false);
  CHECK(sc_queue_status_after(&g_queue, 0, NULL, NULL));
  finish_queue();
}

static void test_answered_sweep_scans_more_crops_on_the_same_band(void) {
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
  char reason[SC_REASON_TEXT_BYTES];
  CHECK(sc_queue_answer_focus(&g_queue, id, &answer, reason) ==
        SC_ANSWER_ACCEPTED);
  g_window_scan_count = 0;
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  CHECK(g_window_scan_count == 2 &&
        g_is_calibration_reused_per_scan[0] &&
        g_is_calibration_reused_per_scan[1]);
  expect_trace_then_clear("focus 1 crop 4 at 1000\nopen 1 crop 4\n" CROP_SCAN(
    "1000") "close 1 crop 4 keep\n"
            "focus 1 crop 5 at 1500\nopen 1 crop 5\n" CROP_SCAN(
              "1500") "close 1 crop 5 keep\n");
  expect_state(id, SC_TASK_WAITING, "");
  answer.form = SC_FOCUS_OFFSET;
  answer.offset_from_curve_steps = 1000;
  CHECK(sc_queue_answer_focus(&g_queue, id, &answer, reason) ==
        SC_ANSWER_ACCEPTED);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  expect_trace_then_clear(
    "open 1 crop 0\n" WINDOW_SCAN("1000") "close 1 crop 0 keep\n");
  finish_queue();
}

static void test_answer_past_12_crops_in_all_is_refused(void) {
  start_queue();
  static const int64_t SWEEP[] = {-1000, -500, 0, 500, 1000};
  sc_task task = make_sweep_task("w01", SWEEP, 5);
  uint32_t id = add(&task);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  sc_focus answer;
  memset(&answer, 0, sizeof answer);
  answer.form = SC_FOCUS_SWEEP;
  for(int32_t crop = 0; crop < SC_FOCUS_CROPS_MAX; crop++) {
    answer.sweep[crop] = 1500 + 500 * crop;
  }
  answer.sweep_count = SC_FOCUS_CROPS_IN_ALL_MAX - 5 + 1;
  char reason[SC_REASON_TEXT_BYTES];
  CHECK(sc_queue_answer_focus(&g_queue, id, &answer, reason) ==
        SC_ANSWER_TOO_MANY_CROPS);
  answer.sweep_count = SC_FOCUS_CROPS_IN_ALL_MAX - 5;
  CHECK(sc_queue_answer_focus(&g_queue, id, &answer, reason) ==
        SC_ANSWER_ACCEPTED);
  answer.sweep_count = 0;
  CHECK(sc_queue_answer_focus(&g_queue, id, &answer, reason) ==
        SC_ANSWER_NOT_WAITING);
  finish_queue();
}

static void test_waiting_task_holds_the_queue_then_fails_no_answer(void) {
  start_queue();
  static const int64_t SWEEP[] = {-500, 0, 500};
  sc_task task = make_sweep_task("w01", SWEEP, 3);
  uint32_t id = add(&task);
  task = make_offset_task("s1", "w02", SC_THEN_WAIT);
  add(&task);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  g_trace[0] = 0;
  g_now_ms += SC_FOCUS_ANSWER_MS - 1;
  CHECK(sc_queue_step(&g_queue) == SC_STEP_WAITING);
  g_now_ms += 1;
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  expect_state(id, SC_TASK_FAILED, "focus was not found in time");
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  expect_trace_then_clear("open 2 crop 0\n" OFFSET_SCAN
                          "close 2 crop 0 keep\n");
  finish_queue();
}

static void test_unsafe_answer_keeps_the_task_waiting(void) {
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
  answer.offset_from_curve_steps = 100000;
  char reason[SC_REASON_TEXT_BYTES];
  CHECK(sc_queue_answer_focus(&g_queue, id, &answer, reason) ==
        SC_ANSWER_UNSAFE_OFFSET);
  CHECK(strcmp(reason,
               "CCD/lens 478336/719301 outside the safe range (CCD "
               "56674..476000, lens 217000..1018000, lens - CCD >= "
               "150000)") == 0);
  expect_state(id, SC_TASK_WAITING, "");
  answer.offset_from_curve_steps = 0;
  CHECK(sc_queue_answer_focus(&g_queue, queued, &answer, reason) ==
        SC_ANSWER_NOT_WAITING);
  CHECK(sc_queue_answer_focus(&g_queue, 99, &answer, reason) ==
        SC_ANSWER_NO_SUCH_TASK);
  answer.form = SC_FOCUS_NONE;
  CHECK(sc_queue_answer_focus(&g_queue, id, &answer, reason) ==
        SC_ANSWER_MALFORMED);
  g_trace[0] = 0;
  CHECK(sc_queue_delete(&g_queue, id) == SC_DELETE_STOPPING);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_PARKED);
  expect_trace_then_clear("discard 1\npark\n");
  expect_state(id, SC_TASK_STOPPED, "deleted");
  finish_queue();
}

static void end_job_now(void) { sc_queue_end_job(&g_queue); }

static void test_end_job_stops_running_and_queued_and_frees_names(void) {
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
  g_run_once_during_next_scan = end_job_now;
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_ENDED_JOB);
  expect_trace_then_clear("open 1 crop 0\n" OFFSET_SCAN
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
  CHECK(strcmp(write_ledger_oldest_first(),
               "1 s1 scan frame=3 done whole\n"
               "2 s1 scan frame=3 stopped job ended\n") == 0);
  task = make_offset_task("s1", "w02", SC_THEN_WAIT);
  add(&task);
  finish_queue();
}

static void test_task_added_after_end_job_belongs_to_next_job(void) {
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
  expect_trace_then_clear("park\n");
  expect_state(old, SC_TASK_STOPPED, "job ended");
  expect_state(later, SC_TASK_QUEUED, "");
  expect_state(other, SC_TASK_QUEUED, "");
  CHECK(strcmp(write_ledger_oldest_first(), "") == 0);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  expect_trace_then_clear("open 3 crop 0\n" OFFSET_SCAN
                          "close 3 crop 0 keep\npark\n");
  expect_state(later, SC_TASK_DONE, "");
  sc_queue_end_job(&g_queue);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_ENDED_JOB);
  expect_trace_then_clear("park\n");
  expect_state(other, SC_TASK_STOPPED, "job ended");
  CHECK(strcmp(write_ledger_oldest_first(), "3 s1 scan frame=3 done whole\n") ==
        0);
  finish_queue();
}

static void test_only_tasks_that_ran_get_a_ledger_record(void) {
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
  CHECK(strcmp(write_ledger_oldest_first(),
               "1 s1 scan frame=3 done whole\n"
               "2 s1 scan frame=3 done whole\n") == 0);
  finish_queue();
}

static void test_ledger_frame_past_16_bits_is_0(void) {
  start_queue();
  sc_task task = make_offset_task("s1", "w01", SC_THEN_WAIT);
  snprintf(task.frames, sizeof task.frames, "70000, 2");
  add(&task);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  CHECK(strcmp(write_ledger_oldest_first(), "1 s1 scan frame=0 done whole\n") ==
        0);
  finish_queue();
}

static void test_ninth_strip_in_a_job_is_refused(void) {
  start_queue();
  char strip[SC_TASK_NAME_MAX];
  for(uint32_t index = 0; index < SC_QUEUE_STRIPS; index++) {
    snprintf(strip, sizeof strip, "s%" PRIu32, index);
    sc_task task = make_offset_task(strip, "w01", SC_THEN_WAIT);
    add(&task);
  }
  sc_task task = make_offset_task("s8", "w01", SC_THEN_WAIT);
  char reason[SC_REASON_TEXT_BYTES];
  uint32_t id = SC_NO_TASK;
  CHECK(sc_queue_add(&g_queue, &task, &id, reason) == SC_ADD_FULL);
  CHECK(id == SC_NO_TASK);
  CHECK(strcmp(reason, "too many strips") == 0);
  task = make_offset_task("s7", "w02", SC_THEN_WAIT);
  add(&task);
  CHECK(sc_queue_clear_queued(&g_queue) == SC_QUEUE_STRIPS + 1);
  task = make_offset_task("s8", "w01", SC_THEN_WAIT);
  add(&task);
  finish_queue();
}

static void test_deleting_an_ended_task_keeps_its_strip_in_the_job(void) {
  start_queue();
  char strip[SC_TASK_NAME_MAX];
  for(uint32_t index = 0; index < SC_QUEUE_STRIPS; index++) {
    snprintf(strip, sizeof strip, "s%" PRIu32, index);
    sc_task task = make_offset_task(strip, "w01", SC_THEN_WAIT);
    add(&task);
  }
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  expect_state(1, SC_TASK_DONE, "");
  CHECK(sc_queue_delete(&g_queue, 1) == SC_DELETE_DROPPED);
  sc_task task = make_offset_task("s8", "w01", SC_THEN_WAIT);
  char reason[SC_REASON_TEXT_BYTES];
  uint32_t id = SC_NO_TASK;
  CHECK(sc_queue_add(&g_queue, &task, &id, reason) == SC_ADD_FULL);
  CHECK(strcmp(reason, "too many strips") == 0);
  finish_queue();
}

static sc_queue_status read_status(void) {
  static sc_task_status tasks[SC_QUEUE_SLOTS];
  sc_queue_status status;
  sc_queue_snapshot(&g_queue, tasks, &status);
  return status;
}

static void test_failed_park_is_retried_after_5_s(void) {
  start_queue();
  sc_task task = make_offset_task("s1", "w01", SC_THEN_HOME);
  add(&task);
  uint64_t before = read_status().revision;
  g_parks_left_to_fail = 1;
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  expect_trace_then_clear("open 1 crop 0\n" OFFSET_SCAN
                          "close 1 crop 0 keep\n"
                          "park failed\n");
  sc_queue_status status = read_status();
  CHECK(status.is_park_failed);
  CHECK(status.revision > before);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_PARK_FAILED);
  g_now_ms += SC_QUEUE_PARK_RETRY_MS - 1;
  CHECK(sc_queue_step(&g_queue) == SC_STEP_PARK_FAILED);
  expect_trace_then_clear("");
  g_now_ms += 1;
  before = read_status().revision;
  CHECK(sc_queue_step(&g_queue) == SC_STEP_PARKED);
  expect_trace_then_clear("park\n");
  status = read_status();
  CHECK(status.is_park_failed == false);
  CHECK(status.revision > before);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_IDLE);
  expect_trace_then_clear("");
  finish_queue();
}

static void test_queued_task_waits_while_park_keeps_failing(void) {
  start_queue();
  sc_task task = make_offset_task("s1", "w01", SC_THEN_HOME);
  add(&task);
  g_parks_left_to_fail = 3;
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  task = make_offset_task("s1", "w02", SC_THEN_HOME);
  uint32_t second = add(&task);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_PARK_FAILED);
  g_now_ms += SC_QUEUE_PARK_RETRY_MS;
  CHECK(sc_queue_step(&g_queue) == SC_STEP_PARK_FAILED);
  g_now_ms += SC_QUEUE_PARK_RETRY_MS;
  CHECK(sc_queue_step(&g_queue) == SC_STEP_PARK_FAILED);
  expect_trace_then_clear("open 1 crop 0\n" OFFSET_SCAN
                          "close 1 crop 0 keep\n"
                          "park failed\npark failed\npark failed\n");
  expect_state(second, SC_TASK_QUEUED, "");
  CHECK(read_status().is_park_failed);
  g_now_ms += SC_QUEUE_PARK_RETRY_MS;
  CHECK(sc_queue_step(&g_queue) == SC_STEP_PARKED);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  expect_trace_then_clear("park\nopen 2 crop 0\n" OFFSET_SCAN
                          "close 2 crop 0 keep\n"
                          "park\n");
  expect_state(second, SC_TASK_DONE, "");
  CHECK(read_status().is_park_failed == false);
  finish_queue();
}

static uint64_t read_status_revision(void) { return read_status().revision; }

static bool wait_until_task_is_in_state(uint32_t id, sc_task_state state) {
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

static void test_stop_ends_a_waiting_task_stopped_and_restarts(void) {
  start_queue();
  g_use_real_clock = true;
  static const int64_t SWEEP[] = {-500};
  sc_task task = make_sweep_task("w01", SWEEP, 1);
  uint32_t id = add(&task);
  CHECK(sc_queue_start(&g_queue) == 0);
  CHECK(sc_queue_start(&g_queue) == -1);
  CHECK(wait_until_task_is_in_state(id, SC_TASK_WAITING));
  CHECK(sc_queue_stop(&g_queue) == 0);
  expect_trace_then_clear("focus 1 crop 1 at -500\nopen 1 crop 1\n" CROP_SCAN(
    "-500") "close 1 crop 1 keep\n"
            "discard 1\npark\n");
  expect_state(id, SC_TASK_STOPPED, "the scan server stopped");
  CHECK(strcmp(write_ledger_oldest_first(),
               "1 s1 scan frame=3 stopped the scan server stopped\n") == 0);
  CHECK(sc_queue_start(&g_queue) == 0);
  CHECK(sc_queue_stop(&g_queue) == 0);
  g_use_real_clock = false;
  finish_queue();
}

static void test_stop_during_scan_ends_it_stopped_and_answers_park(void) {
  start_queue();
  g_use_real_clock = true;
  g_is_scan_blocking = true;
  g_scan_begun = false;
  sc_task task = make_offset_task("s1", "w01", SC_THEN_WAIT);
  uint32_t id = add(&task);
  task = make_offset_task("s1", "w02", SC_THEN_WAIT);
  uint32_t queued = add(&task);
  g_parks_left_to_fail = 1;
  CHECK(sc_queue_start(&g_queue) == 0);
  pthread_mutex_lock(&g_scan_mutex);
  while(g_scan_begun == false) {
    pthread_cond_wait(&g_scan_changed, &g_scan_mutex);
  }
  pthread_mutex_unlock(&g_scan_mutex);
  CHECK(sc_queue_stop(&g_queue) == -1);
  g_is_scan_blocking = false;
  expect_trace_then_clear("open 1 crop 0\n" OFFSET_SCAN
                          "close 1 crop 0 drop\n"
                          "discard 1\npark failed\n");
  expect_state(id, SC_TASK_STOPPED, "the scan server stopped");
  expect_state(queued, SC_TASK_QUEUED, "");
  CHECK(read_status().is_park_failed);
  g_use_real_clock = false;
  finish_queue();
}

static void test_delete_after_the_window_scan_leaves_it_done(void) {
  start_queue();
  sc_task task = make_offset_task("s1", "w01", SC_THEN_WAIT);
  g_target_id = add(&task);
  g_run_once_during_next_close = delete_target;
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_HOLDING);
  expect_trace_then_clear("open 1 crop 0\n" OFFSET_SCAN
                          "close 1 crop 0 keep\n");
  expect_state(g_target_id, SC_TASK_DONE, "");
  CHECK(strcmp(write_ledger_oldest_first(), "1 s1 scan frame=3 done whole\n") ==
        0);
  task = make_offset_task("s1", "w02", SC_THEN_WAIT);
  add(&task);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  expect_trace_then_clear("open 2 crop 0\n" OFFSET_SCAN
                          "close 2 crop 0 keep\n");
  finish_queue();
}

static void test_delete_during_sweep_stops_further_crops(void) {
  start_queue();
  static const int64_t SWEEP[] = {-500, 0, 500};
  sc_task task = make_sweep_task("w01", SWEEP, 3);
  g_target_id = add(&task);
  g_run_once_during_next_scan = delete_target;
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_PARKED);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_IDLE);
  expect_trace_then_clear("focus 1 crop 1 at -500\nopen 1 crop 1\n" CROP_SCAN(
    "-500") "close 1 crop 1 drop\n"
            "discard 1\npark\n");
  expect_state(g_target_id, SC_TASK_STOPPED, "deleted");
  CHECK(strcmp(write_ledger_oldest_first(),
               "1 s1 scan frame=3 stopped deleted\n") == 0);
  finish_queue();
}

static void test_end_job_stops_a_waiting_task(void) {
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
  expect_trace_then_clear("discard 1\npark\n");
  expect_state(id, SC_TASK_STOPPED, "job ended");
  CHECK(strcmp(write_ledger_oldest_first(),
               "1 s1 scan frame=3 stopped job ended\n") == 0);
  CHECK(sc_queue_has_job(&g_queue) == false);
  finish_queue();
}

static void test_a_failing_park_after_end_job_keeps_the_ended_tasks(void) {
  start_queue();
  static const int64_t SWEEP[] = {-500};
  sc_task task = make_sweep_task("w01", SWEEP, 1);
  uint32_t id = add(&task);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  g_trace[0] = 0;
  g_parks_left_to_fail = 1;
  sc_queue_end_job(&g_queue);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_ENDED_JOB);
  expect_trace_then_clear("discard 1\npark failed\n");
  expect_state(id, SC_TASK_STOPPED, "job ended");
  CHECK(strcmp(write_ledger_oldest_first(),
               "1 s1 scan frame=3 stopped job ended\n") == 0);
  CHECK(sc_queue_has_job(&g_queue) == false);
  CHECK(read_status().is_park_failed);
  finish_queue();
}

static void test_ids_start_at_1_every_run(void) {
  start_queue();
  sc_task task = make_offset_task("s1", "w01", SC_THEN_WAIT);
  CHECK(add(&task) == 1);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  finish_queue();
  start_queue();
  CHECK(strcmp(write_ledger_oldest_first(), "") == 0);
  task = make_offset_task("s2", "w01", SC_THEN_WAIT);
  snprintf(task.frames, sizeof task.frames, " 12, 13");
  CHECK(add(&task) == 1);
  g_next_window_outcome = SC_WINDOW_FAILED;
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  CHECK(strcmp(write_ledger_oldest_first(),
               "1 s2 scan frame=12 failed scan failed\n") == 0);
  finish_queue();
}

static void test_executor_thread_runs_a_task(void) {
  start_queue();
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
  CHECK(is_done);
  expect_trace_then_clear("open 1 crop 0\n" OFFSET_SCAN
                          "close 1 crop 0 keep\npark\n");
  g_use_real_clock = false;
  finish_queue();
}

static int g_call_runs;
static void add_context_to_call_runs(void* context) {
  g_call_runs += *(const int*)context;
}

static void test_posted_call_runs_before_queued_but_after_waiting_task(void) {
  static const int64_t SWEEP[] = {-500, 0, 500};
  static int one = 1;
  start_queue();
  g_call_runs = 0;
  CHECK(sc_queue_post_call(&g_queue, add_context_to_call_runs, &one));
  CHECK(sc_queue_post_call(&g_queue, add_context_to_call_runs, &one) == false);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_QUEUED_CALL && g_call_runs == 1);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_IDLE && g_call_runs == 1);
  sc_task task = make_sweep_task("w01", SWEEP, 3);
  uint32_t id = add(&task);
  CHECK(sc_queue_post_call(&g_queue, add_context_to_call_runs, &one));
  CHECK(sc_queue_step(&g_queue) == SC_STEP_QUEUED_CALL && g_call_runs == 2);
  expect_state(id, SC_TASK_QUEUED, "");
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  CHECK(sc_queue_post_call(&g_queue, add_context_to_call_runs, &one));
  CHECK(sc_queue_step(&g_queue) == SC_STEP_WAITING && g_call_runs == 2);
  CHECK(sc_queue_delete(&g_queue, id) == SC_DELETE_STOPPING);
  sc_step_result step = SC_STEP_IDLE;
  for(int k = 0; k < 4 && step != SC_STEP_QUEUED_CALL; k++) {
    step = sc_queue_step(&g_queue);
  }
  CHECK(step == SC_STEP_QUEUED_CALL && g_call_runs == 3);
  expect_state(id, SC_TASK_STOPPED, "deleted");
  finish_queue();
}

static sc_task make_single_pass_task(const char* name, sc_task_then then) {
  static const int64_t SWEEP[] = {300, -900, -2100};
  sc_task task = make_sweep_task(name, SWEEP, 3);
  task.is_single_pass = true;
  task.then = then;
  task.window.exposure_x100_or_0_for_stock = 170;
  return task;
}

static void answer_offset(uint32_t id, int64_t offset) {
  sc_focus answer;
  memset(&answer, 0, sizeof answer);
  answer.form = SC_FOCUS_OFFSET;
  answer.offset_from_curve_steps = offset;
  char reason[SC_REASON_TEXT_BYTES];
  CHECK(sc_queue_answer_focus(&g_queue, id, &answer, reason) ==
        SC_ANSWER_ACCEPTED);
}

static void run_single_pass_frame(uint32_t id) {
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  expect_state(id, SC_TASK_WAITING, "");
  answer_offset(id, -700);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  expect_state(id, SC_TASK_DONE, "");
}

static void test_a_single_pass_reads_focus_inside_the_frames_own_window(void) {
  start_queue();
  sc_task task = make_single_pass_task("w01", SC_THEN_WAIT);
  uint32_t id = add(&task);
  g_window_scan_count = 0;
  run_single_pass_frame(id);
#define SINGLE_PASS_WINDOW(offset) \
  "scan x=10 y=2000 w=31980 h=192000 ppi=1729 bin=1 offset=" offset "\n"
#define SINGLE_PASS_CROP(crop, offset)                                      \
  "focus 1 crop " crop " at " offset "\nopen 1 crop " crop                  \
  "\nfocus held at 22000: " SINGLE_PASS_WINDOW(offset) "close 1 crop " crop \
                                                       " keep\n"
  expect_trace_then_clear(
    SINGLE_PASS_CROP("1", "300") SINGLE_PASS_CROP("2", "-900")
      SINGLE_PASS_CROP("3", "-2100") "open 1 crop 0\n" SINGLE_PASS_WINDOW(
        "-700") "close 1 crop 0 keep\n");
  for(uint32_t scan = 0; scan < g_window_scan_count; scan++) {
    CHECK(g_exposure_x100_per_scan[scan] == 170);
    CHECK(g_is_calibration_reused_per_scan[scan] == false);
  }
  CHECK(sc_queue_step(&g_queue) == SC_STEP_HOLDING);
  finish_queue();
}

static void test_a_single_pass_strip_goes_home_once_after_its_last_frame(void) {
  start_queue();
  sc_task first = make_single_pass_task("w01", SC_THEN_WAIT);
  sc_task last = make_single_pass_task("w02", SC_THEN_HOME);
  uint32_t first_id = add(&first);
  last.client_keeps_calibrations_from_task_or_0 = first_id;
  uint32_t last_id = add(&last);
  run_single_pass_frame(first_id);
  CHECK(strstr(g_trace, "park") == NULL);
  CHECK(g_single_pass_context.is_single_pass);
  CHECK(g_single_pass_context.client_keeps_calibrations_from_task_or_0 == 0);
  run_single_pass_frame(last_id);
  CHECK(g_single_pass_context.task_id == last_id);
  CHECK(strcmp(g_single_pass_strip, "s1") == 0);
  CHECK(g_single_pass_context.client_keeps_calibrations_from_task_or_0 ==
        first_id);
  const char* park = strstr(g_trace, "park\n");
  CHECK(park != NULL && strcmp(park, "park\n") == 0);
  finish_queue();
}

static void test_a_held_single_pass_goes_home_after_the_hold(void) {
  start_queue();
  sc_task task = make_single_pass_task("w01", SC_THEN_WAIT);
  run_single_pass_frame(add(&task));
  g_trace[0] = 0;
  g_now_ms += SC_QUEUE_HOLD_MS - 1;
  CHECK(sc_queue_step(&g_queue) == SC_STEP_HOLDING);
  g_now_ms += 1;
  CHECK(sc_queue_step(&g_queue) == SC_STEP_PARKED);
  expect_trace_then_clear("park\n");
  finish_queue();
}

static void test_a_failed_single_pass_goes_home_even_when_then_is_wait(void) {
  start_queue();
  sc_task task = make_single_pass_task("w01", SC_THEN_WAIT);
  uint32_t id = add(&task);
  g_next_window_outcome = SC_WINDOW_FAILED;
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  expect_state(id, SC_TASK_FAILED, "scan failed");
  CHECK(strstr(g_trace, "park\n") != NULL);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_IDLE);
  finish_queue();
}

static void test_a_single_pass_never_answered_goes_home(void) {
  start_queue();
  sc_task task = make_single_pass_task("w01", SC_THEN_WAIT);
  uint32_t id = add(&task);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  g_trace[0] = 0;
  g_now_ms += SC_FOCUS_ANSWER_MS;
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  expect_state(id, SC_TASK_FAILED, "focus was not found in time");
  expect_trace_then_clear("park\n");
  finish_queue();
}

static void test_a_single_pass_deleted_between_focus_and_scan_goes_home(void) {
  start_queue();
  sc_task task = make_single_pass_task("w01", SC_THEN_WAIT);
  uint32_t id = add(&task);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_RAN);
  g_trace[0] = 0;
  sc_queue_delete(&g_queue, id);
  sc_queue_step(&g_queue);
  expect_state(id, SC_TASK_STOPPED, "deleted");
  CHECK(strstr(g_trace, "park\n") != NULL);
  finish_queue();
}

static void test_a_posted_call_waits_until_a_single_pass_is_home(void) {
  static int one = 1;
  start_queue();
  g_call_runs = 0;
  sc_task task = make_single_pass_task("w01", SC_THEN_WAIT);
  run_single_pass_frame(add(&task));
  g_trace[0] = 0;
  CHECK(sc_queue_post_call(&g_queue, add_context_to_call_runs, &one));
  CHECK(sc_queue_step(&g_queue) == SC_STEP_PARKED && g_call_runs == 0);
  expect_trace_then_clear("park\n");
  CHECK(sc_queue_step(&g_queue) == SC_STEP_QUEUED_CALL && g_call_runs == 1);
  finish_queue();
}

static void test_a_single_pass_focus_place_outside_its_frame_is_refused(void) {
  start_queue();
  char reason[SC_REASON_TEXT_BYTES];
  uint32_t id = SC_NO_TASK;
  sc_task task = make_single_pass_task("w01", SC_THEN_WAIT);
  task.focus.crop_y_um = task.window.y_um + task.window.h_um;
  CHECK(sc_queue_add(&g_queue, &task, &id, reason) == SC_ADD_MALFORMED_FIELD);
  CHECK(strcmp(reason, "bad focus") == 0);
  finish_queue();
}

static void test_name_is_1_to_63_letters_digits_dot_dash_underscore(void) {
  char name[SC_TASK_NAME_MAX + 1];
  memset(name, 'a', SC_TASK_NAME_MAX - 1);
  name[SC_TASK_NAME_MAX - 1] = 0;
  CHECK(sc_is_name_ok(name));
  memset(name, 'a', SC_TASK_NAME_MAX);
  name[SC_TASK_NAME_MAX] = 0;
  CHECK(sc_is_name_ok(name) == false);
  CHECK(sc_is_name_ok("") == false);
  CHECK(sc_is_name_ok(".hidden") == false);
  CHECK(sc_is_name_ok("Strip_1.2-b"));
  CHECK(sc_is_name_ok("a/b") == false);
  CHECK(sc_is_name_ok("a b") == false);
}

static void test_state_words_and_which_states_are_ended(void) {
  CHECK(strcmp(sc_task_kind_word(SC_TASK_PREVIEW), "preview") == 0);
  CHECK(strcmp(sc_task_kind_word(SC_TASK_SCAN), "scan") == 0);
  CHECK(strcmp(sc_task_state_word(SC_TASK_QUEUED), "queued") == 0);
  CHECK(strcmp(sc_task_state_word(SC_TASK_RUNNING), "running") == 0);
  CHECK(strcmp(sc_task_state_word(SC_TASK_WAITING), "waiting") == 0);
  CHECK(strcmp(sc_task_state_word(SC_TASK_DONE), "done") == 0);
  CHECK(strcmp(sc_task_state_word(SC_TASK_FAILED), "failed") == 0);
  CHECK(strcmp(sc_task_state_word(SC_TASK_STOPPED), "stopped") == 0);
  CHECK(sc_task_is_ended(SC_TASK_QUEUED) == false);
  CHECK(sc_task_is_ended(SC_TASK_RUNNING) == false);
  CHECK(sc_task_is_ended(SC_TASK_WAITING) == false);
  CHECK(sc_task_is_ended(SC_TASK_DONE));
  CHECK(sc_task_is_ended(SC_TASK_FAILED));
  CHECK(sc_task_is_ended(SC_TASK_STOPPED));
}

#define CHECKS_PER_THREAD 100000

static void check_many_times(void* argument) {
  (void)argument;
  for(uint32_t index = 0; index < CHECKS_PER_THREAD; index++) CHECK(true);
}

static void test_checks_from_two_threads_are_all_counted(void) {
  int before = __atomic_load_n(&ft_checks, __ATOMIC_SEQ_CST);
  sc_thread thread;
  CHECK(sc_thread_start(&thread, check_many_times, NULL) == 0);
  check_many_times(NULL);
  sc_thread_join(&thread);
  int after = __atomic_load_n(&ft_checks, __ATOMIC_SEQ_CST);
  CHECK(after - before == 2 * CHECKS_PER_THREAD + 1);
}

static void test_kind_state_and_reason_fit_a_ledger_byte(void) {
  CHECK(SC_TASK_SCAN <= UINT8_MAX);
  CHECK(SC_TASK_STOPPED <= UINT8_MAX);
  CHECK(SC_END_UNRECOGNIZED_HOLDER <= UINT8_MAX);
}

int main(void) {
  load_repo_holders();
  test_name_is_1_to_63_letters_digits_dot_dash_underscore();
  test_state_words_and_which_states_are_ended();
  test_kind_state_and_reason_fit_a_ledger_byte();
  test_tasks_run_in_id_order_and_snapshot_echoes_frames();
  test_posted_call_runs_before_queued_but_after_waiting_task();
  test_a_single_pass_reads_focus_inside_the_frames_own_window();
  test_a_single_pass_strip_goes_home_once_after_its_last_frame();
  test_a_held_single_pass_goes_home_after_the_hold();
  test_a_failed_single_pass_goes_home_even_when_then_is_wait();
  test_a_single_pass_never_answered_goes_home();
  test_a_single_pass_deleted_between_focus_and_scan_goes_home();
  test_a_posted_call_waits_until_a_single_pass_is_home();
  test_a_single_pass_focus_place_outside_its_frame_is_refused();
  test_delete_drops_a_queued_task_and_clear_drops_all_queued();
  test_delete_while_scanning_stops_discards_and_parks();
  test_hooks_run_after_the_lock_and_may_call_the_queue();
  test_unsafe_or_malformed_task_is_refused_before_motion();
  test_two_queues_on_two_threads_each_keep_their_own_refusal();
  test_frames_allow_digits_commas_and_spaces_only();
  test_failed_scan_fails_the_task_and_the_next_runs();
  test_failed_task_frees_its_name();
  test_output_that_does_not_open_fails_the_task();
  test_refused_scan_fails_the_task_refused();
  test_the_task_names_its_holder_to_the_scanner();
  test_a_holder_is_needed_and_auto_only_for_a_preview();
  test_a_window_past_the_holder_end_is_refused_when_added();
  test_a_scan_on_an_unknown_holder_is_queued_and_fails_its_holder();
  test_an_invalid_holder_fails_the_task_invalid_holder_definition();
  test_a_holder_refusal_parks_even_when_then_is_wait();
  test_a_failed_barcode_pass_parks_even_when_then_is_wait();
  test_a_refused_preview_after_the_barcode_pass_parks_even_when_then_is_wait();
  test_a_dropped_output_fails_the_task_page_fell_behind();
  test_a_scan_failing_after_its_output_dropped_fails_page_fell_behind();
  test_a_dropped_output_of_a_deleted_task_still_stops_it();
  test_outputs_without_progress_or_discard_still_run();
  test_stop_without_a_thread_answers_0();
  test_full_queue_reuses_the_oldest_ended_slot();
  test_task_name_is_unique_within_its_strip_only();
  test_then_home_parks_at_once_then_wait_holds_30_s();
  test_hold_ends_on_time_across_the_clock_wrap();
  test_task_window_focus_offset_gives_way_to_its_focus();
  test_sweep_crops_then_answered_offset_scans_the_window();
  test_a_new_lens_waits_for_the_running_task_to_end();
  test_an_answer_is_checked_on_the_curve_its_task_started_on();
  test_focus_crops_of_an_hdr_window_scan_at_stock_exposure();
  test_snapshot_counts_the_crops_done();
  test_status_after_reads_the_next_task_by_id();
  test_answered_sweep_scans_more_crops_on_the_same_band();
  test_answer_past_12_crops_in_all_is_refused();
  test_waiting_task_holds_the_queue_then_fails_no_answer();
  test_unsafe_answer_keeps_the_task_waiting();
  test_end_job_stops_running_and_queued_and_frees_names();
  test_task_added_after_end_job_belongs_to_next_job();
  test_only_tasks_that_ran_get_a_ledger_record();
  test_ledger_frame_past_16_bits_is_0();
  test_ninth_strip_in_a_job_is_refused();
  test_deleting_an_ended_task_keeps_its_strip_in_the_job();
  test_ids_start_at_1_every_run();
  test_failed_park_is_retried_after_5_s();
  test_queued_task_waits_while_park_keeps_failing();
  test_delete_after_the_window_scan_leaves_it_done();
  test_delete_during_sweep_stops_further_crops();
  test_end_job_stops_a_waiting_task();
  test_a_failing_park_after_end_job_keeps_the_ended_tasks();
  test_stop_ends_a_waiting_task_stopped_and_restarts();
  test_stop_during_scan_ends_it_stopped_and_answers_park();
  test_executor_thread_runs_a_task();
  test_checks_from_two_threads_are_all_counted();
  return TEST_DONE();
}
