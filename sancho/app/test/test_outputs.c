/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _POSIX_C_SOURCE 200809L
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "ft_faulty_list.h"
#include "io_scsi.h"
#include "sc_internal.h"
#include "sc_outputs.h"
#include "sc_thread.h"
#include "test/ftest.h"

#define FAKE_LOG_LINES_MAX 8
#define FAKE_LOG_LINE_BYTES 256
#define TASK_ID 1
#define CROP 1
#define LINE_BYTES 60000
#define LINES_THAT_FIT_THE_EMPTY_RING 2
#define CLOCK_READS_WHILE_A_PUSH_BEGINS_TO_WAIT 3
#define CLOCK_READS_OF_ONE_MORE_WAIT 2
#define REAL_MS_TO_SEE_THE_PUSH_MOVE_AT_MOST 5000
#define REAL_MS_PER_LOOK 1
#define NS_PER_MS 1000000L
#define IMAGE_WAIT_THE_SCANNER_STILL_TAKES_MS 999
#define IMAGE_WAIT_THAT_FAILS_THE_SCAN_MS 1001
#define CALIBRATION_WAIT_THE_SCANNER_STILL_TAKES_MS 1999
#define CALIBRATION_WAIT_THAT_FAILS_THE_SCAN_MS 2001
#define END_RECORD_WAIT_THE_SCANNER_STILL_TAKES_MS 1999
#define END_RECORD_WAIT_THAT_FAILS_THE_SCAN_MS 2001
#define FAUL_BYTES_THAT_FILL_THE_RING_AFTER_THE_LINES                  \
  (SC_DATA_RING_BYTES -                                                \
   LINES_THAT_FIT_THE_EMPTY_RING * (SC_DATA_HEAD_BYTES + LINE_BYTES) - \
   SC_DATA_HEAD_BYTES)

static char g_fake_log[FAKE_LOG_LINES_MAX][FAKE_LOG_LINE_BYTES];
static int g_fake_log_count;
static sc_events g_events;
static sc_atomic_flag g_abort;
static uint32_t g_fake_now_ms;
static uint32_t g_clock_reads;

static void fake_log(void* context, const char* line_without_newline) {
  (void)context;
  if(g_fake_log_count < FAKE_LOG_LINES_MAX) {
    snprintf(g_fake_log[g_fake_log_count], FAKE_LOG_LINE_BYTES, "%s",
             line_without_newline);
  }
  g_fake_log_count++;
}

static uint32_t g_status_appends;

static void count_status_appends(void* context, char* out, size_t capacity) {
  (void)context;
  g_status_appends++;
  snprintf(out, capacity, "heap free 20768, https 4 in use");
}

static void wake_nobody(void* context) { (void)context; }

static const sc_platform g_fake_platform = {
  .log = fake_log, .wake = wake_nobody, .append_status = count_status_appends};

static void start_outputs(void) {
  sc_outputs_config config;
  memset(&config, 0, sizeof config);
  sc_events_init(&g_events, 1);
  sc_atomic_flag_clear(&g_abort);
  config.running_scan_abort_flag = &g_abort;
  config.progress_line_events = &g_events;
  config.platform = &g_fake_platform;
  sc_outputs_init(&config);
  g_fake_log_count = 0;
}

static void test_scanner_message_goes_to_the_platform_log(void) {
  start_outputs();
  sc_message_target target = sc_outputs_message_target();
  target.function(target.context, SC_MESSAGE_ERROR, "no scanner answered\n");
  CHECK(g_fake_log_count == 1);
  CHECK(strcmp(g_fake_log[0], "no scanner answered") == 0);
}

static void test_a_message_of_several_lines_logs_each_line(void) {
  start_outputs();
  sc_message_target target = sc_outputs_message_target();
  target.function(target.context, SC_MESSAGE_OUT, "one\ntwo\n");
  CHECK(g_fake_log_count == 2);
  CHECK(strcmp(g_fake_log[0], "one") == 0);
  CHECK(strcmp(g_fake_log[1], "two") == 0);
}

static uint32_t read_fake_clock(void* context) {
  (void)context;
  __atomic_add_fetch(&g_clock_reads, 1, __ATOMIC_SEQ_CST);
  return __atomic_load_n(&g_fake_now_ms, __ATOMIC_SEQ_CST);
}

static void set_fake_clock(uint32_t now_ms) {
  __atomic_store_n(&g_fake_now_ms, now_ms, __ATOMIC_SEQ_CST);
}

static uint32_t count_clock_reads(void) {
  return __atomic_load_n(&g_clock_reads, __ATOMIC_SEQ_CST);
}

static void sleep_one_look(void) {
  struct timespec pause = {0, REAL_MS_PER_LOOK * NS_PER_MS};
  nanosleep(&pause, NULL);
}

typedef struct line_pusher {
  sc_scan_sinks sinks;
  bool is_calibration;
  sc_atomic_flag has_returned;
  uint8_t line[LINE_BYTES];
} line_pusher;

static void push_one_line(line_pusher* pusher) {
  sc_line_sink* sink = pusher->is_calibration ? pusher->sinks.calibration_line
                                              : pusher->sinks.image_line;
  sink(pusher->sinks.context, pusher->line, sizeof pusher->line);
}

static void push_one_line_then_say_so(void* argument) {
  line_pusher* pusher = argument;
  push_one_line(pusher);
  sc_atomic_flag_set(&pusher->has_returned);
}

static bool has_returned_within_the_wait(sc_atomic_flag* has_returned) {
  for(uint32_t waited_ms = 0; waited_ms < REAL_MS_TO_SEE_THE_PUSH_MOVE_AT_MOST;
      waited_ms += REAL_MS_PER_LOOK) {
    if(sc_atomic_flag_is_set(has_returned)) return true;
    sleep_one_look();
  }
  return sc_atomic_flag_is_set(has_returned);
}

static bool is_clock_read(uint32_t reads) {
  for(uint32_t waited_ms = 0; waited_ms < REAL_MS_TO_SEE_THE_PUSH_MOVE_AT_MOST;
      waited_ms += REAL_MS_PER_LOOK) {
    if(count_clock_reads() >= reads) return true;
    sleep_one_look();
  }
  return false;
}

static uint32_t set_clock_and_wake_the_waiting_push(uint32_t now_ms) {
  sc_lock* ring_lock = &sc_outputs_data_ring()->lock;
  sc_lock_take(ring_lock);
  uint32_t reads_before = count_clock_reads();
  set_fake_clock(now_ms);
  sc_lock_wake(ring_lock);
  sc_lock_give(ring_lock);
  return reads_before;
}

static bool is_logged_starting(const char* text) {
  int kept = g_fake_log_count < FAKE_LOG_LINES_MAX ? g_fake_log_count
                                                   : FAKE_LOG_LINES_MAX;
  for(int index = 0; index < kept; index++) {
    if(strncmp(g_fake_log[index], text, strlen(text)) == 0) return true;
  }
  return false;
}

static void open_a_crop_scan(line_pusher* pusher) {
  sc_task task;
  memset(&task, 0, sizeof task);
  task.kind = SC_TASK_SCAN;
  sc_queue_outputs outputs = sc_outputs_for_queue();
  CHECK(outputs.open(outputs.context, TASK_ID, &task, CROP, &pusher->sinks) ==
        0);
}

static sc_output_kept close_the_crop_scan(bool is_scanned) {
  sc_queue_outputs outputs = sc_outputs_for_queue();
  sc_scan_result result;
  memset(&result, 0, sizeof result);
  return outputs.close(outputs.context, TASK_ID, NULL, CROP, &result,
                       is_scanned);
}

static void fail_after_the_page_lets_the_scanner_wait(
  bool is_calibration, uint32_t wait_the_scanner_still_takes_ms,
  uint32_t wait_that_fails_the_scan_ms, const char* failure_logged) {
  static line_pusher pusher;
  start_outputs();
  memset(&pusher, 0, sizeof pusher);
  pusher.is_calibration = is_calibration;
  set_fake_clock(0);
  sc_data_watch(sc_outputs_data_ring(), read_fake_clock, NULL, NULL);
  open_a_crop_scan(&pusher);
  for(int line = 0; line < LINES_THAT_FIT_THE_EMPTY_RING; line++) {
    push_one_line(&pusher);
  }
  uint32_t reads_before = count_clock_reads();
  sc_thread scanner;
  CHECK(sc_thread_start(&scanner, push_one_line_then_say_so, &pusher) == 0);
  CHECK(is_clock_read(reads_before + CLOCK_READS_WHILE_A_PUSH_BEGINS_TO_WAIT));
  reads_before =
    set_clock_and_wake_the_waiting_push(wait_the_scanner_still_takes_ms);
  CHECK(is_clock_read(reads_before + CLOCK_READS_OF_ONE_MORE_WAIT));
  CHECK(sc_atomic_flag_is_set(&pusher.has_returned) == false);
  set_clock_and_wake_the_waiting_push(wait_that_fails_the_scan_ms);
  bool has_failed_the_scan = has_returned_within_the_wait(&pusher.has_returned);
  CHECK(has_failed_the_scan);
  if(has_failed_the_scan == false) sc_atomic_flag_set(&g_abort);
  sc_thread_join(&scanner);
  CHECK(is_logged_starting(failure_logged));
  CHECK(sc_outputs_take_the_stall_status_wish());
  CHECK(sc_outputs_take_the_stall_status_wish() == false);
  CHECK(g_status_appends == 0);
  CHECK(sc_data_get_stalls(sc_outputs_data_ring()).longest_ms ==
        wait_that_fails_the_scan_ms);
  CHECK(close_the_crop_scan(true) == SC_OUTPUT_DROPPED_THE_PAGE_FELL_BEHIND);
}

static void test_the_line_being_read_lies_in_the_data_ring(void) {
  const sc_data* ring = sc_outputs_data_ring();
  const uint16_t widest_3x6x6_line_bytes = 47952;
  start_outputs();
  uint8_t* line = sc_borrow_line_or_null(widest_3x6x6_line_bytes);
  CHECK(line >= ring->bytes &&
        line + widest_3x6x6_line_bytes <= ring->bytes + SC_DATA_RING_BYTES);
  sc_give_back_line();
}

static void test_a_preview_works_in_the_rings_tail_and_gives_it_back(void) {
  const sc_data* ring = sc_outputs_data_ring();
  start_outputs();
  sc_queue_outputs outputs = sc_outputs_for_queue();
  sc_task task;
  sc_scan_sinks sinks;
  sc_scan_result result;
  memset(&task, 0, sizeof task);
  memset(&sinks, 0, sizeof sinks);
  memset(&result, 0, sizeof result);
  task.kind = SC_TASK_PREVIEW;
  CHECK(outputs.open(outputs.context, TASK_ID, &task, 0, &sinks) == 0);
  const uint8_t* memory = sinks.preview_memory_or_null;
  CHECK(memory >= ring->bytes && memory + sc_get_preview_memory_bytes() <=
                                   ring->bytes + SC_DATA_RING_BYTES);
  CHECK(ring->ring_bytes_before_the_tail <= (size_t)(memory - ring->bytes));
  uint8_t* line = sc_borrow_line_or_null(4000);
  CHECK(line != NULL && line + 4000 <= memory);
  sc_give_back_line();
  CHECK(outputs.close(outputs.context, TASK_ID, &task, 0, &result, false) ==
        SC_OUTPUT_KEPT);
  CHECK(ring->lent_count == 0);
}

static void test_a_page_that_falls_behind_fails_the_scan_everywhere(void) {
  fail_after_the_page_lets_the_scanner_wait(
    false, IMAGE_WAIT_THE_SCANNER_STILL_TAKES_MS,
    IMAGE_WAIT_THAT_FAILS_THE_SCAN_MS,
    "data: the page let the scanner wait 1000 ms at record 2: failing");
  fail_after_the_page_lets_the_scanner_wait(
    true, CALIBRATION_WAIT_THE_SCANNER_STILL_TAKES_MS,
    CALIBRATION_WAIT_THAT_FAILS_THE_SCAN_MS,
    "data: the page let the scanner wait 2000 ms at record 2: failing");
}

typedef struct scan_closer {
  sc_atomic_flag has_returned;
  sc_output_kept kept;
} scan_closer;

static void close_the_scanned_crop_then_say_so(void* argument) {
  scan_closer* closer = argument;
  closer->kept = close_the_crop_scan(true);
  sc_atomic_flag_set(&closer->has_returned);
}

static void test_a_page_that_falls_behind_on_the_end_record_drops_the_output(
  void) {
  static line_pusher pusher;
  static uint8_t faulty_pixels[FAUL_BYTES_THAT_FILL_THE_RING_AFTER_THE_LINES];
  static scan_closer closer;
  start_outputs();
  memset(&pusher, 0, sizeof pusher);
  memset(&closer, 0, sizeof closer);
  set_fake_clock(0);
  sc_data_watch(sc_outputs_data_ring(), read_fake_clock, NULL, NULL);
  open_a_crop_scan(&pusher);
  for(int line = 0; line < LINES_THAT_FIT_THE_EMPTY_RING; line++) {
    push_one_line(&pusher);
  }
  pusher.sinks.faulty_pixels(pusher.sinks.context, faulty_pixels,
                             sizeof faulty_pixels);
  uint32_t reads_before = count_clock_reads();
  sc_thread scanner;
  CHECK(sc_thread_start(&scanner, close_the_scanned_crop_then_say_so,
                        &closer) == 0);
  CHECK(is_clock_read(reads_before + CLOCK_READS_WHILE_A_PUSH_BEGINS_TO_WAIT));
  reads_before = set_clock_and_wake_the_waiting_push(
    END_RECORD_WAIT_THE_SCANNER_STILL_TAKES_MS);
  CHECK(is_clock_read(reads_before + CLOCK_READS_OF_ONE_MORE_WAIT));
  CHECK(sc_atomic_flag_is_set(&closer.has_returned) == false);
  set_clock_and_wake_the_waiting_push(END_RECORD_WAIT_THAT_FAILS_THE_SCAN_MS);
  bool has_failed_the_scan = has_returned_within_the_wait(&closer.has_returned);
  CHECK(has_failed_the_scan);
  if(has_failed_the_scan == false) sc_atomic_flag_set(&g_abort);
  sc_thread_join(&scanner);
  CHECK(is_logged_starting(
    "data: the page let the scanner wait 2000 ms at record 3: failing"));
  CHECK(closer.kept == SC_OUTPUT_DROPPED_THE_PAGE_FELL_BEHIND);
}

static sc_output_kept close_after_a_line_that_fits_the_ring(bool is_scanned) {
  static line_pusher pusher;
  start_outputs();
  memset(&pusher, 0, sizeof pusher);
  open_a_crop_scan(&pusher);
  push_one_line(&pusher);
  return close_the_crop_scan(is_scanned);
}

static void test_close_keeps_the_output_while_the_page_keeps_up(void) {
  CHECK(close_after_a_line_that_fits_the_ring(true) == SC_OUTPUT_KEPT);
  CHECK(close_after_a_line_that_fits_the_ring(false) == SC_OUTPUT_KEPT);
}

static void test_a_preview_without_memory_in_the_ring_says_it_stopped(void) {
  start_outputs();
  sc_queue_outputs outputs = sc_outputs_for_queue();
  sc_task task;
  sc_scan_sinks sinks;
  memset(&task, 0, sizeof task);
  memset(&sinks, 0, sizeof sinks);
  task.kind = SC_TASK_PREVIEW;
  for(uint32_t lent = 0; lent < SC_DATA_TAILS_LENT_MAX; lent++)
    CHECK(sc_borrow_line_or_null(8) != NULL);
  CHECK(outputs.open(outputs.context, TASK_ID, &task, 0, &sinks) == -1);
  CHECK(sinks.preview_memory_or_null == NULL);
  CHECK(g_fake_log_count == 1 &&
        strstr(g_fake_log[0], "stopped before its scan") != NULL);
}

static const char SCANNERS_OWN_TABLE[] =
  "Faul Pixs\n100\t0\n125\t+999\n100\t0\n1885\t+999\n100\t0\n";
#define SCANNERS_OWN_TABLE_BYTES (sizeof SCANNERS_OWN_TABLE - 1)

static void store_faulty_pixels(const char* list) {
  ft_faulty_list stored;
  ft_err error;
  CHECK(ft_parse_faulty_list(list, strlen(list), &stored, &error) == 0);
  sc_outputs_change_faulty_pixels(&stored.added, stored.scanner_id_or_empty);
}

static const char* faulty_record_of_a_crop(uint32_t task, uint32_t crop,
                                           const char* table_or_null,
                                           size_t table_bytes) {
  static uint8_t record[SC_DATA_HEAD_BYTES +
                        SCANNERS_OWN_TABLE_BYTES +
                        FT_FAULTY_TABLE_GROWS_AT_MOST_BYTES +
                        1];
  sc_queue_outputs outputs = sc_outputs_for_queue();
  sc_scan_sinks sinks;
  sc_task scan;
  sc_scan_result result;
  memset(&sinks, 0, sizeof sinks);
  memset(&scan, 0, sizeof scan);
  memset(&result, 0, sizeof result);
  memset(record, 0, sizeof record);
  scan.kind = SC_TASK_SCAN;
  CHECK(outputs.open(outputs.context, task, &scan, crop, &sinks) == 0);
  sinks.faulty_pixels(sinks.context, (const uint8_t*)table_or_null,
                      (uint32_t)table_bytes);
  sc_data* ring = sc_outputs_data_ring();
  uint32_t reader = sc_data_attach(ring, task, 0);
  uint32_t cursor = 0;
  size_t record_bytes = 0;
  CHECK(sc_data_read(ring, task, reader, &cursor, record, sizeof record - 1,
                     &record_bytes, 0) == SC_DATA_GOT);
  CHECK(record[0] == SC_DATA_FAUL);
  outputs.close(outputs.context, task, &scan, crop, &result, true);
  sc_data_ack(ring, task, UINT32_MAX);
  CHECK(ring->lent_count == 0);
  return (const char*)record + SC_DATA_HEAD_BYTES;
}

static void test_a_scan_sends_the_stored_faulty_pixels_with_the_scanners(void) {
  start_outputs();
  CHECK(strcmp(faulty_record_of_a_crop(1, CROP, SCANNERS_OWN_TABLE,
                                       SCANNERS_OWN_TABLE_BYTES),
               SCANNERS_OWN_TABLE) == 0);
  store_faulty_pixels("2710 g\n1885 g\n");
  CHECK(strcmp(faulty_record_of_a_crop(2, CROP, SCANNERS_OWN_TABLE,
                                       SCANNERS_OWN_TABLE_BYTES),
               "Faul Pixs\n100\t0\n125\t+999\n100\t0\n2710\t+999\tadded\n"
               "1885\t+999\n100\t0\n") == 0);
  CHECK(strcmp(faulty_record_of_a_crop(3, CROP, NULL, 0),
               "Faul Pixs\n100\t0\n100\t0\n2710\t+999\tadded\n"
               "1885\t+999\tadded\n100\t0\n") == 0);
  CHECK(is_logged_starting("faulty.txt") == false);
}

static void test_a_new_list_waits_for_the_next_task(void) {
  start_outputs();
  store_faulty_pixels("2710 g\n");
  CHECK(strstr(faulty_record_of_a_crop(1, 1, SCANNERS_OWN_TABLE,
                                       SCANNERS_OWN_TABLE_BYTES),
               "2710") != NULL);
  store_faulty_pixels("");
  CHECK(strstr(faulty_record_of_a_crop(1, 2, SCANNERS_OWN_TABLE,
                                       SCANNERS_OWN_TABLE_BYTES),
               "2710") != NULL);
  CHECK(strstr(faulty_record_of_a_crop(2, 1, SCANNERS_OWN_TABLE,
                                       SCANNERS_OWN_TABLE_BYTES),
               "2710") == NULL);
}

static void test_a_list_of_another_scanner_is_not_used(void) {
  start_outputs();
  store_faulty_pixels("2710 g\n# scanner ZZ00000001\n");
  CHECK(strstr(faulty_record_of_a_crop(1, 1, SCANNERS_OWN_TABLE,
                                       SCANNERS_OWN_TABLE_BYTES),
               "2710") != NULL);
  sc_keep_scanner_id_read_once((const uint8_t*)"AB12345678");
  CHECK(strcmp(faulty_record_of_a_crop(2, 1, SCANNERS_OWN_TABLE,
                                       SCANNERS_OWN_TABLE_BYTES),
               SCANNERS_OWN_TABLE) == 0);
  CHECK(
    is_logged_starting("faulty.txt: not used: it belongs to scanner "
                       "ZZ00000001, not to AB12345678"));
  sc_keep_scanner_id_read_once((const uint8_t*)"ZZ00000001");
  CHECK(strstr(faulty_record_of_a_crop(3, 1, SCANNERS_OWN_TABLE,
                                       SCANNERS_OWN_TABLE_BYTES),
               "2710") != NULL);
}

static void test_pixels_a_full_channel_leaves_out_are_logged(void) {
  char list[FT_DEFECT_MAP_ENTRIES_MAX * sizeof "3000 g\n"];
  size_t used = 0;
  for(int pixel = 0; pixel < FT_DEFECT_MAP_ENTRIES_MAX; pixel++) {
    used +=
      (size_t)snprintf(list + used, sizeof list - used, "%d g\n", 3000 + pixel);
  }
  start_outputs();
  store_faulty_pixels(list);
  faulty_record_of_a_crop(1, CROP, SCANNERS_OWN_TABLE,
                          SCANNERS_OWN_TABLE_BYTES);
  CHECK(is_logged_starting(
    "faulty.txt: 1 left out: a channel holds 64 with the scanner's own"));
}

static void test_the_scanners_pixels_past_a_full_channel_are_logged(void) {
  char table[16 + 70 * sizeof "3000\t+999\n"];
  size_t used = (size_t)snprintf(table, sizeof table, "Faul Pixs\n100\t0\n");
  for(int entry = 0; entry < 70; entry++) {
    used += (size_t)snprintf(table + used, sizeof table - used, "%d\t+999\n",
                             3000 + entry);
  }
  start_outputs();
  const char* record = faulty_record_of_a_crop(1, CROP, table, used);
  CHECK(strcmp(record, table) == 0);
  CHECK(is_logged_starting("Faul Pixs: 6 left out: a channel holds 64"));
  start_outputs();
  store_faulty_pixels("40 g\n");
  faulty_record_of_a_crop(2, CROP, table, used);
  CHECK(is_logged_starting("Faul Pixs: 6 left out: a channel holds 64"));
  start_outputs();
  faulty_record_of_a_crop(3, CROP, SCANNERS_OWN_TABLE,
                          SCANNERS_OWN_TABLE_BYTES);
  CHECK(is_logged_starting("Faul Pixs") == false);
}

static void test_a_scan_without_room_for_the_stored_pixels_fails(void) {
  start_outputs();
  store_faulty_pixels("2710 g\n");
  for(uint32_t lent = 0; lent < SC_DATA_TAILS_LENT_MAX; lent++) {
    CHECK(sc_borrow_line_or_null(8) != NULL);
  }
  static line_pusher pusher;
  memset(&pusher, 0, sizeof pusher);
  open_a_crop_scan(&pusher);
  pusher.sinks.faulty_pixels(pusher.sinks.context,
                             (const uint8_t*)SCANNERS_OWN_TABLE,
                             SCANNERS_OWN_TABLE_BYTES);
  CHECK(sc_atomic_flag_is_set(&g_abort));
  CHECK(sc_outputs_data_ring()->lent_count == SC_DATA_TAILS_LENT_MAX);
  CHECK(close_the_crop_scan(false) == SC_OUTPUT_DROPPED_THE_PAGE_FELL_BEHIND);
}

int main(void) {
  test_a_scan_sends_the_stored_faulty_pixels_with_the_scanners();
  test_a_new_list_waits_for_the_next_task();
  test_a_list_of_another_scanner_is_not_used();
  test_pixels_a_full_channel_leaves_out_are_logged();
  test_the_scanners_pixels_past_a_full_channel_are_logged();
  test_a_scan_without_room_for_the_stored_pixels_fails();
  test_a_preview_without_memory_in_the_ring_says_it_stopped();
  test_the_line_being_read_lies_in_the_data_ring();
  test_a_preview_works_in_the_rings_tail_and_gives_it_back();
  test_scanner_message_goes_to_the_platform_log();
  test_a_message_of_several_lines_logs_each_line();
  test_a_page_that_falls_behind_fails_the_scan_everywhere();
  test_a_page_that_falls_behind_on_the_end_record_drops_the_output();
  test_close_keeps_the_output_while_the_page_keeps_up();
  return TEST_DONE();
}
