/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "sc_data.h"
#include "sc_thread.h"
#include "test/ftest.h"

#define WIDEST_LINE_BYTES 47622
#define LONGEST_WAIT_WITHOUT_A_LOOK_AT_THE_ABORT_MS 250

static sc_data g_data;
static uint8_t g_record[SC_DATA_RECORD_MAX];

static uint32_t le32(const uint8_t* b) {
  return (uint32_t)b[0] |
         (uint32_t)b[1] << 8 |
         (uint32_t)b[2] << 16 |
         (uint32_t)b[3] << 24;
}

static bool read_one_without_waiting(uint32_t task, uint32_t reader,
                                     uint32_t* cursor, uint8_t* type,
                                     uint32_t* index, uint32_t* length) {
  size_t bytes;
  if(sc_data_read(&g_data, task, reader, cursor, g_record, sizeof g_record,
                  &bytes, 0) != SC_DATA_GOT) {
    return false;
  }
  *type = g_record[0];
  *index = le32(g_record + 1);
  *length = le32(g_record + 5);
  CHECK(bytes == SC_DATA_HEAD_BYTES + *length);
  return true;
}

static void test_record_is_type_index_length_little_endian_then_bytes(void) {
  sc_data_init(&g_data);
  CHECK(sc_data_begin(&g_data, 7, NULL) == 0);
  CHECK(sc_data_push(&g_data, 7, SC_DATA_HEADER, (const uint8_t*)"px=2\n", 5,
                     NULL) == 0);
  const uint8_t line[3] = {0xaa, 0xbb, 0xcc};
  CHECK(sc_data_push(&g_data, 7, SC_DATA_CAL, line, 3, NULL) == 1);
  uint32_t reader = sc_data_attach(&g_data, 7, 0);
  uint32_t cursor = 0;
  size_t bytes;
  CHECK(sc_data_read(&g_data, 7, reader, &cursor, g_record, sizeof g_record,
                     &bytes, 0) == SC_DATA_GOT);
  const uint8_t header[] = {1, 0, 0,   0,   0,   5,   0,
                            0, 0, 'p', 'x', '=', '2', '\n'};
  CHECK(bytes == sizeof header && memcmp(g_record, header, bytes) == 0);
  CHECK(sc_data_read(&g_data, 7, reader, &cursor, g_record, sizeof g_record,
                     &bytes, 0) == SC_DATA_GOT);
  const uint8_t cal[] = {2, 1, 0, 0, 0, 3, 0, 0, 0, 0xaa, 0xbb, 0xcc};
  CHECK(bytes == sizeof cal && memcmp(g_record, cal, bytes) == 0);
  CHECK(cursor == 2);
  CHECK(sc_data_read(&g_data, 7, reader, &cursor, g_record, sizeof g_record,
                     &bytes, 0) == SC_DATA_NOTHING);
  CHECK(sc_data_read(&g_data, 8, reader, &cursor, g_record, sizeof g_record,
                     &bytes, 0) == SC_DATA_ELSEWHERE);
  sc_data_close(&g_data, 7);
  sc_data_destroy(&g_data);
}

static void test_image_and_end_records_are_types_4_and_5_on_the_wire(void) {
  CHECK(SC_DATA_HEAD_BYTES == 9);
  CHECK(SC_DATA_IMAGE == 4);
  CHECK(SC_DATA_END == 5);
}

static void test_long_record_is_read_by_parts_until_dropped_or_replaced(void) {
  enum { PART = 8192 };
  static uint8_t line[WIDEST_LINE_BYTES];
  static uint8_t whole[SC_DATA_HEAD_BYTES + WIDEST_LINE_BYTES];
  static uint8_t part[PART];
  for(uint32_t i = 0; i < WIDEST_LINE_BYTES; i++) line[i] = (uint8_t)(i % 251);
  sc_data_init(&g_data);
  CHECK(sc_data_begin(&g_data, 4, NULL) == 0);
  CHECK(sc_data_push(&g_data, 4, SC_DATA_IMAGE, line, WIDEST_LINE_BYTES,
                     NULL) == 0);
  uint32_t reader = sc_data_attach(&g_data, 4, 0);
  uint32_t cursor = 0;
  size_t bytes;
  CHECK(sc_data_read(&g_data, 4, reader, &cursor, part, PART, &bytes, 0) ==
        SC_DATA_GOT);
  CHECK(bytes == SC_DATA_HEAD_BYTES + WIDEST_LINE_BYTES && cursor == 1);
  memcpy(whole, part, PART);
  for(size_t at = PART; at < bytes; at += PART) {
    size_t n = bytes - at < PART ? bytes - at : PART;
    CHECK(sc_data_read_part(&g_data, 4, reader, 0, at, whole + at, n));
  }
  const uint8_t head[] = {4, 0, 0, 0, 0, 0x06, 0xba, 0, 0};
  CHECK(memcmp(whole, head, sizeof head) == 0);
  CHECK(memcmp(whole + SC_DATA_HEAD_BYTES, line, WIDEST_LINE_BYTES) == 0);
  CHECK(!sc_data_read_part(&g_data, 4, reader, 0, bytes - 1, part, 2));
  CHECK(!sc_data_read_part(&g_data, 4, reader, 1, 0, part, 1));
  uint32_t newer = sc_data_attach(&g_data, 4, 0);
  CHECK(!sc_data_read_part(&g_data, 4, reader, 0, 0, part, 1));
  CHECK(sc_data_read_part(&g_data, 4, newer, 0, 0, part, 1));
  sc_data_fail(&g_data, 4, "stopped");
  CHECK(!sc_data_read_part(&g_data, 4, newer, 0, 0, part, 1));
  sc_data_close(&g_data, 4);
  sc_data_destroy(&g_data);
}

static void push_lines_filled_with_their_index(uint32_t task, uint32_t from,
                                               uint32_t count,
                                               uint32_t length) {
  static uint8_t line[SC_DATA_PAYLOAD_MAX];
  for(uint32_t k = from; k < from + count; k++) {
    memset(line, (int)(k & 0xff), length);
    CHECK(sc_data_push(&g_data, task, SC_DATA_IMAGE, line, length, NULL) ==
          (int64_t)k);
  }
}

static bool is_line(uint32_t index, uint32_t length) {
  for(uint32_t i = 0; i < length; i++) {
    if(g_record[SC_DATA_HEAD_BYTES + i] != (uint8_t)(index & 0xff)) {
      return false;
    }
  }
  return true;
}

static void test_reconnect_after_ack_resumes_without_loss_or_duplicate(void) {
  sc_data_init(&g_data);
  CHECK(sc_data_begin(&g_data, 1, NULL) == 0);
  push_lines_filled_with_their_index(1, 0, 10, 1000);
  uint32_t reader = sc_data_attach(&g_data, 1, 0);
  uint32_t cursor = 0, index, length;
  uint8_t type;
  for(int i = 0; i < 6; i++) {
    CHECK(read_one_without_waiting(1, reader, &cursor, &type, &index, &length));
  }
  CHECK(sc_data_ack(&g_data, 1, 4));
  CHECK(g_data.first_index == 4);
  uint32_t again = sc_data_attach(&g_data, 1, 4);
  CHECK(sc_data_read(&g_data, 1, reader, &cursor, g_record, sizeof g_record,
                     (size_t[]){0}, 0) == SC_DATA_REPLACED);
  cursor = 4;
  uint32_t want = 4;
  while(read_one_without_waiting(1, again, &cursor, &type, &index, &length)) {
    CHECK(type == SC_DATA_IMAGE && index == want && length == 1000);
    CHECK(is_line(index, 1000));
    want++;
  }
  CHECK(want == 10);
  uint32_t third = sc_data_attach(&g_data, 1, 0);
  cursor = 0;
  CHECK(read_one_without_waiting(1, third, &cursor, &type, &index, &length) &&
        index == 4);
  CHECK(sc_data_ack(&g_data, 1, UINT32_MAX));
  CHECK(g_data.used_bytes == 0 && g_data.first_index == 10);
  CHECK(sc_data_ack(&g_data, 2, 1) == false);
  sc_data_close(&g_data, 1);
  sc_data_destroy(&g_data);
}

static void test_widest_lines_wrap_the_ring_whole_two_at_a_time(void) {
  sc_data_init(&g_data);
  CHECK(sc_data_begin(&g_data, 1, NULL) == 0);
  uint32_t reader = sc_data_attach(&g_data, 1, 0);
  uint32_t cursor = 0, index, length, next = 0;
  uint8_t type;
  const uint32_t held =
    SC_DATA_RING_BYTES / (SC_DATA_HEAD_BYTES + WIDEST_LINE_BYTES);
  CHECK(held == 2);
  for(int round = 0; round < 40; round++) {
    push_lines_filled_with_their_index(1, next, held, WIDEST_LINE_BYTES);
    next += held;
    for(uint32_t i = 0; i < held; i++) {
      CHECK(
        read_one_without_waiting(1, reader, &cursor, &type, &index, &length));
      CHECK(index == cursor - 1 && is_line(index, WIDEST_LINE_BYTES));
    }
    CHECK(sc_data_ack(&g_data, 1, cursor));
  }
  CHECK(g_data.used_bytes == 0);
  sc_data_close(&g_data, 1);
  sc_data_destroy(&g_data);
}

static sc_atomic_flag g_abort;
static uint32_t g_pushed;
static sc_atomic_flag g_push_failed;
static bool g_is_a_pusher_running;
static uint32_t g_waits_begun;
static uint32_t g_longest_wait_ms;

static uint32_t read_shared(const uint32_t* value) {
  return __atomic_load_n(value, __ATOMIC_SEQ_CST);
}

static void write_shared(uint32_t* value, uint32_t new_value) {
  __atomic_store_n(value, new_value, __ATOMIC_SEQ_CST);
}

void __real_sc_lock_wait(sc_lock* held_lock, uint32_t timeout_ms_or_earlier);
void __wrap_sc_lock_wait(sc_lock* held_lock, uint32_t timeout_ms_or_earlier);

void __wrap_sc_lock_wait(sc_lock* held_lock, uint32_t timeout_ms_or_earlier) {
  if(g_is_a_pusher_running == false) return;
  g_waits_begun++;
  if(timeout_ms_or_earlier > g_longest_wait_ms)
    g_longest_wait_ms = timeout_ms_or_earlier;
  sc_lock_wake(held_lock);
  __real_sc_lock_wait(held_lock, UINT32_MAX);
}

static void push_widest_lines_until_aborted(void* argument) {
  static uint8_t line[WIDEST_LINE_BYTES];
  (void)argument;
  for(uint32_t k = 0; k < 20; k++) {
    if(sc_data_push(&g_data, 1, SC_DATA_IMAGE, line, sizeof line, &g_abort) <
       0) {
      sc_atomic_flag_set(&g_push_failed);
      break;
    }
    write_shared(&g_pushed, k + 1);
  }
  sc_lock_take(&g_data.lock);
  g_is_a_pusher_running = false;
  sc_lock_wake(&g_data.lock);
  sc_lock_give(&g_data.lock);
}

static void start_pusher(sc_thread* thread) {
  sc_atomic_flag_clear(&g_abort);
  write_shared(&g_pushed, 0);
  sc_atomic_flag_clear(&g_push_failed);
  g_is_a_pusher_running = true;
  CHECK(sc_thread_start(thread, push_widest_lines_until_aborted, NULL) == 0);
}

static void let_the_pusher_look_until_it_waits_or_ends(void) {
  sc_lock_take(&g_data.lock);
  uint32_t waits_before = g_waits_begun;
  sc_lock_wake(&g_data.lock);
  while(g_is_a_pusher_running && g_waits_begun == waits_before)
    __real_sc_lock_wait(&g_data.lock, UINT32_MAX);
  sc_lock_give(&g_data.lock);
}

static void join_the_pusher(sc_thread* thread) {
  let_the_pusher_look_until_it_waits_or_ends();
  CHECK(g_is_a_pusher_running == false);
  CHECK(g_longest_wait_ms <= LONGEST_WAIT_WITHOUT_A_LOOK_AT_THE_ABORT_MS);
  sc_thread_join(thread);
}

static void test_full_ring_holds_the_pusher_until_an_ack_or_abort(void) {
  sc_data_init(&g_data);
  CHECK(sc_data_begin(&g_data, 1, NULL) == 0);
  sc_thread thread;
  start_pusher(&thread);
  let_the_pusher_look_until_it_waits_or_ends();
  uint32_t held = read_shared(&g_pushed);
  CHECK(held == SC_DATA_RING_BYTES / (SC_DATA_HEAD_BYTES + WIDEST_LINE_BYTES));
  let_the_pusher_look_until_it_waits_or_ends();
  CHECK(read_shared(&g_pushed) == held);
  CHECK(sc_data_ack(&g_data, 1, 2));
  let_the_pusher_look_until_it_waits_or_ends();
  CHECK(read_shared(&g_pushed) == held + 2);
  sc_atomic_flag_set(&g_abort);
  join_the_pusher(&thread);
  CHECK(sc_atomic_flag_is_set(&g_push_failed));
  sc_data_close(&g_data, 1);
  sc_data_destroy(&g_data);
}

static uint32_t g_ticking_now_ms;

static uint32_t clock_moving_ten_ms_per_look(void* context) {
  (void)context;
  g_ticking_now_ms += 10;
  return g_ticking_now_ms;
}

static void test_full_ring_gives_up_after_the_wait_limit_and_counts_it(void) {
  enum { GIVE_UP_AFTER_MS = 40, IN_THE_RING = 2 };
  sc_data_init(&g_data);
  sc_data_watch(&g_data, clock_moving_ten_ms_per_look, NULL, NULL);
  CHECK(sc_data_begin(&g_data, 1, NULL) == 0);
  memset(g_record, 0, sizeof g_record);
  int64_t pushed = 0;
  while(SC_DATA_RING_BYTES -
          (size_t)pushed * (SC_DATA_HEAD_BYTES + WIDEST_LINE_BYTES) >=
        SC_DATA_HEAD_BYTES + WIDEST_LINE_BYTES) {
    CHECK(sc_data_push_or_give_up(&g_data, 1, SC_DATA_IMAGE, g_record,
                                  WIDEST_LINE_BYTES, NULL,
                                  GIVE_UP_AFTER_MS) == pushed);
    pushed++;
  }
  CHECK(pushed == IN_THE_RING);
  uint32_t stalls_before = sc_data_get_stalls(&g_data).count;
  CHECK(sc_data_push_or_give_up(&g_data, 1, SC_DATA_IMAGE, g_record,
                                WIDEST_LINE_BYTES, NULL,
                                GIVE_UP_AFTER_MS) == SC_DATA_PUSH_GAVE_UP);
  sc_data_stalls stalls = sc_data_get_stalls(&g_data);
  CHECK(stalls.count == stalls_before + 1);
  CHECK(stalls.longest_ms >= GIVE_UP_AFTER_MS);
  CHECK(sc_data_ack(&g_data, 1, 1));
  CHECK(sc_data_push_or_give_up(&g_data, 1, SC_DATA_IMAGE, g_record,
                                WIDEST_LINE_BYTES, NULL,
                                GIVE_UP_AFTER_MS) == pushed);
  sc_data_close(&g_data, 1);
  sc_data_destroy(&g_data);
}

static void check_failed_task_leaves_only_its_error(void) {
  uint32_t reader = sc_data_attach(&g_data, 1, 0);
  uint32_t cursor = 0, index, length;
  uint8_t type;
  CHECK(read_one_without_waiting(1, reader, &cursor, &type, &index, &length));
  CHECK(type == SC_DATA_ERROR && index == 3 && length == 7);
  CHECK(memcmp(g_record + SC_DATA_HEAD_BYTES, "stopped", 7) == 0);
  CHECK(read_one_without_waiting(1, reader, &cursor, &type, &index, &length) ==
        false);
  CHECK(sc_data_push(&g_data, 1, SC_DATA_IMAGE, NULL, 0, NULL) == -1);
}

static void check_next_task_waits_for_unacked_records_until_aborted(void) {
  sc_atomic_flag abort;
  sc_atomic_flag_set(&abort);
  CHECK(sc_data_begin(&g_data, 2, &abort) == 0);
  push_lines_filled_with_their_index(2, 0, 2, 100);
  sc_data_close(&g_data, 2);
  CHECK(sc_data_begin(&g_data, 3, &abort) == -1);
  CHECK(g_data.task == 2);
  CHECK(sc_data_ack(&g_data, 2, 2));
  sc_atomic_flag_clear(&abort);
  CHECK(sc_data_begin(&g_data, 3, &abort) == 0);
  CHECK(g_data.task == 3 && g_data.next_index == 0);
}

static void check_drop_leaves_a_scanning_ring_alone(void) {
  uint32_t cursor = 0;
  push_lines_filled_with_their_index(3, 0, 1, 100);
  sc_data_drop(&g_data);
  CHECK(g_data.task == 3 && g_data.used_bytes > 0);
  sc_data_close(&g_data, 3);
  sc_data_drop(&g_data);
  CHECK(g_data.task == SC_DATA_NO_TASK && g_data.used_bytes == 0);
  CHECK(sc_data_read(&g_data, 3, sc_data_attach(&g_data, 3, 0), &cursor,
                     g_record, sizeof g_record, (size_t[]){0},
                     0) == SC_DATA_ELSEWHERE);
}

static void test_failed_task_and_the_next_one(void) {
  sc_data_init(&g_data);
  CHECK(sc_data_begin(&g_data, 1, NULL) == 0);
  push_lines_filled_with_their_index(1, 0, 3, 100);
  sc_data_fail(&g_data, 1, "stopped");
  sc_data_close(&g_data, 1);
  check_failed_task_leaves_only_its_error();
  check_next_task_waits_for_unacked_records_until_aborted();
  check_drop_leaves_a_scanning_ring_alone();
  CHECK(sc_data_begin(&g_data, 4, NULL) == 0);
  CHECK(sc_data_push(&g_data, 4, SC_DATA_IMAGE, g_record,
                     SC_DATA_PAYLOAD_MAX + 1, NULL) == -1);
  sc_data_destroy(&g_data);
}

static void test_begin_hands_back_the_index_the_tasks_next_record_takes(void) {
  sc_data_init(&g_data);
  CHECK(sc_data_begin(&g_data, 5, NULL) == 0);
  push_lines_filled_with_their_index(5, 0, 2, 10);
  sc_data_close(&g_data, 5);
  CHECK(sc_data_begin(&g_data, 5, NULL) == 2);
  push_lines_filled_with_their_index(5, 2, 1, 10);
  sc_data_close(&g_data, 5);
  sc_data_destroy(&g_data);
}

static void test_two_pushers_each_get_their_own_records_index(void) {
  sc_data_init(&g_data);
  CHECK(sc_data_begin(&g_data, 6, NULL) == 0);
  const uint8_t first[] = {'a'};
  const uint8_t second[] = {'b'};
  int64_t first_index[3];
  int64_t second_index[3];
  for(uint32_t k = 0; k < 3; k++) {
    first_index[k] =
      sc_data_push(&g_data, 6, SC_DATA_IMAGE, first, sizeof first, NULL);
    second_index[k] =
      sc_data_push(&g_data, 6, SC_DATA_IMAGE, second, sizeof second, NULL);
  }
  uint32_t reader = sc_data_attach(&g_data, 6, 0);
  uint32_t cursor = 0;
  uint8_t type;
  uint32_t index, length;
  for(uint32_t k = 0; k < 3; k++) {
    CHECK(read_one_without_waiting(6, reader, &cursor, &type, &index, &length));
    CHECK(index == first_index[k] && g_record[SC_DATA_HEAD_BYTES] == 'a');
    CHECK(read_one_without_waiting(6, reader, &cursor, &type, &index, &length));
    CHECK(index == second_index[k] && g_record[SC_DATA_HEAD_BYTES] == 'b');
  }
  sc_data_close(&g_data, 6);
  sc_data_destroy(&g_data);
}

static uint32_t g_now_ms;
static uint32_t g_unread_task;

static void advance_fake_clock_ms(uint32_t ms) {
  write_shared(&g_now_ms, read_shared(&g_now_ms) + ms);
}

static uint32_t fake_clock(void* context) {
  (void)context;
  return read_shared(&g_now_ms);
}

static void heard_unread(void* context, uint32_t task) {
  (void)context;
  write_shared(&g_unread_task, task);
}

static void watch_fake_clock_near_its_wrap(void) {
  write_shared(&g_now_ms, UINT32_MAX - 1000);
  write_shared(&g_unread_task, 0);
  sc_data_watch(&g_data, fake_clock, heard_unread, NULL);
}

static void start_pusher_on_a_full_ring(sc_thread* thread) {
  CHECK(sc_data_begin(&g_data, 1, NULL) == 0);
  start_pusher(thread);
  let_the_pusher_look_until_it_waits_or_ends();
  CHECK(read_shared(&g_pushed) ==
        SC_DATA_RING_BYTES / (SC_DATA_HEAD_BYTES + WIDEST_LINE_BYTES));
}

static void test_unread_task_fails_no_reader_and_keeps_that_reason(void) {
  sc_data_init(&g_data);
  watch_fake_clock_near_its_wrap();
  sc_thread thread;
  start_pusher_on_a_full_ring(&thread);
  uint32_t held = read_shared(&g_pushed);
  advance_fake_clock_ms(SC_DATA_READER_TIMEOUT_MS - 1);
  let_the_pusher_look_until_it_waits_or_ends();
  CHECK(read_shared(&g_pushed) == held &&
        sc_atomic_flag_is_set(&g_push_failed) == false &&
        read_shared(&g_unread_task) == 0);
  advance_fake_clock_ms(1);
  join_the_pusher(&thread);
  CHECK(sc_atomic_flag_is_set(&g_push_failed) &&
        read_shared(&g_pushed) == held);
  CHECK(read_shared(&g_unread_task) == 1);
  uint32_t reader = sc_data_attach(&g_data, 1, 0);
  uint32_t cursor = 0, index, length;
  uint8_t type;
  CHECK(read_one_without_waiting(1, reader, &cursor, &type, &index, &length));
  CHECK(type == SC_DATA_ERROR && index == held && length == 9);
  CHECK(memcmp(g_record + SC_DATA_HEAD_BYTES, SC_DATA_NO_READER, 9) == 0);
  sc_data_fail(&g_data, 1, "stopped");
  cursor = 0;
  CHECK(read_one_without_waiting(1, reader, &cursor, &type, &index, &length));
  CHECK(type == SC_DATA_ERROR && length == 9);
  CHECK(sc_data_push(&g_data, 1, SC_DATA_IMAGE, NULL, 0, NULL) == -1);
  sc_data_close(&g_data, 1);
  sc_data_destroy(&g_data);
}

static void test_ack_or_read_restarts_the_reader_timeout(void) {
  sc_data_init(&g_data);
  watch_fake_clock_near_its_wrap();
  sc_thread thread;
  start_pusher_on_a_full_ring(&thread);
  uint32_t held = read_shared(&g_pushed);
  advance_fake_clock_ms(SC_DATA_READER_TIMEOUT_MS - 1000);
  CHECK(sc_data_ack(&g_data, 1, 1));
  let_the_pusher_look_until_it_waits_or_ends();
  CHECK(read_shared(&g_pushed) == held + 1);
  advance_fake_clock_ms(SC_DATA_READER_TIMEOUT_MS - 1000);
  let_the_pusher_look_until_it_waits_or_ends();
  CHECK(read_shared(&g_pushed) == held + 1 &&
        sc_atomic_flag_is_set(&g_push_failed) == false);
  CHECK(read_shared(&g_unread_task) == 0);
  uint32_t reader = sc_data_attach(&g_data, 1, 0);
  uint32_t cursor = 0, index, length;
  uint8_t type;
  CHECK(read_one_without_waiting(1, reader, &cursor, &type, &index, &length));
  advance_fake_clock_ms(SC_DATA_READER_TIMEOUT_MS - 1000);
  let_the_pusher_look_until_it_waits_or_ends();
  CHECK(sc_atomic_flag_is_set(&g_push_failed) == false &&
        read_shared(&g_unread_task) == 0);
  advance_fake_clock_ms(1000);
  join_the_pusher(&thread);
  CHECK(sc_atomic_flag_is_set(&g_push_failed) &&
        read_shared(&g_unread_task) == 1);
  sc_data_close(&g_data, 1);
  sc_data_destroy(&g_data);
}

static void test_next_task_takes_the_ring_once_nobody_reads_it(void) {
  sc_data_init(&g_data);
  watch_fake_clock_near_its_wrap();
  CHECK(sc_data_begin(&g_data, 2, NULL) == 0);
  push_lines_filled_with_their_index(2, 0, 2, 100);
  sc_data_close(&g_data, 2);
  sc_atomic_flag abort;
  sc_atomic_flag_set(&abort);
  advance_fake_clock_ms(SC_DATA_READER_TIMEOUT_MS - 1);
  CHECK(sc_data_begin(&g_data, 3, &abort) == -1);
  CHECK(g_data.task == 2 && g_data.used_bytes > 0);
  advance_fake_clock_ms(1);
  sc_atomic_flag_clear(&abort);
  CHECK(sc_data_begin(&g_data, 3, &abort) == 0);
  CHECK(g_data.task == 3 && g_data.next_index == 0 && g_data.used_bytes == 0);
  CHECK(g_data.is_failed == false && g_data.is_unread == false);
  CHECK(read_shared(&g_unread_task) == 0);
  push_lines_filled_with_their_index(3, 0, 1, 100);
  sc_data_close(&g_data, 3);
  sc_data_destroy(&g_data);
}

static void test_stalls_count_every_wait_across_the_clock_wrap(void) {
  sc_data_init(&g_data);
  watch_fake_clock_near_its_wrap();
  sc_thread thread;
  start_pusher_on_a_full_ring(&thread);
  uint32_t held = read_shared(&g_pushed);
  advance_fake_clock_ms(SC_DATA_STALL_KEEP_MS - 50);
  CHECK(sc_data_ack(&g_data, 1, 1));
  let_the_pusher_look_until_it_waits_or_ends();
  CHECK(read_shared(&g_pushed) == held + 1);
  advance_fake_clock_ms(1100);
  CHECK(sc_data_ack(&g_data, 1, 2));
  let_the_pusher_look_until_it_waits_or_ends();
  CHECK(read_shared(&g_pushed) == held + 2);
  sc_atomic_flag_set(&g_abort);
  join_the_pusher(&thread);
  sc_data_stalls stalls = sc_data_get_stalls(&g_data);
  CHECK(stalls.count == 2);
  CHECK(stalls.total_ms == SC_DATA_STALL_KEEP_MS - 50 + 1100);
  CHECK(stalls.longest_ms == 1100);
  CHECK(stalls.kept_count == 1);
  CHECK(stalls.kept[0].record == held + 1 && stalls.kept[0].ms == 1100);
  sc_data_close(&g_data, 1);
  sc_data_destroy(&g_data);
}

static uint32_t g_wakes;

static void count_wake(void* context) {
  (void)context;
  g_wakes++;
}

static void test_wake_is_told_of_push_ack_and_drop(void) {
  sc_data_init(&g_data);
  CHECK(sc_data_begin(&g_data, 1, NULL) == 0);
  sc_data_set_wake(&g_data, count_wake, NULL);
  g_wakes = 0;
  push_lines_filled_with_their_index(1, 0, 1, 10);
  CHECK(g_wakes == 1);
  CHECK(sc_data_ack(&g_data, 1, 1));
  CHECK(g_wakes == 2);
  sc_data_close(&g_data, 1);
  sc_data_drop(&g_data);
  CHECK(g_wakes == 3);
  sc_data_destroy(&g_data);
}

static void count_wake_reading_the_ring(void* context) {
  (void)context;
  CHECK(sc_data_get_stalls(&g_data).count == 0);
  g_wakes++;
}

static void test_wake_may_call_back_into_the_ring(void) {
  sc_data_init(&g_data);
  CHECK(sc_data_begin(&g_data, 1, NULL) == 0);
  sc_data_set_wake(&g_data, count_wake_reading_the_ring, NULL);
  g_wakes = 0;
  push_lines_filled_with_their_index(1, 0, 1, 10);
  CHECK(sc_data_ack(&g_data, 1, 1));
  sc_data_fail(&g_data, 1, "stopped");
  sc_data_close(&g_data, 1);
  sc_data_drop(&g_data);
  CHECK(g_wakes == 4);
  sc_data_destroy(&g_data);
}

static void push_lines_of_a_kib(uint32_t count) {
  static const uint8_t line[1024];
  for(uint32_t pushed = 0; pushed < count; pushed++) {
    CHECK(sc_data_push(&g_data, 1, SC_DATA_IMAGE, line, sizeof line, NULL) >=
          0);
  }
}

static void test_the_drain_is_urgent_while_a_reader_races_a_filling_ring(void) {
  const uint32_t record_bytes = SC_DATA_HEAD_BYTES + 1024;
  const uint32_t records_in_a_quarter =
    SC_DATA_URGENT_FILL_BYTES(SC_DATA_RING_BYTES) / record_bytes;
  sc_data_init(&g_data);
  watch_fake_clock_near_its_wrap();
  CHECK(sc_data_is_drain_urgent(&g_data) == false);
  CHECK(sc_data_begin(&g_data, 1, NULL) == 0);
  push_lines_of_a_kib(records_in_a_quarter);
  CHECK(sc_data_is_drain_urgent(&g_data) == false);
  push_lines_of_a_kib(2);
  CHECK(sc_data_is_drain_urgent(&g_data));
  advance_fake_clock_ms(SC_DATA_DRAINING_READER_MS);
  CHECK(sc_data_is_drain_urgent(&g_data) == false);
  CHECK(sc_data_ack(&g_data, 1, 1));
  CHECK(sc_data_is_drain_urgent(&g_data));
  CHECK(sc_data_ack(&g_data, 1, 3));
  CHECK(sc_data_is_drain_urgent(&g_data) == false);
  push_lines_of_a_kib(2);
  CHECK(sc_data_is_drain_urgent(&g_data));
  sc_data_close(&g_data, 1);
  CHECK(sc_data_is_drain_urgent(&g_data) == false);
  sc_data_destroy(&g_data);
}

static void push_text_record(const char* text) {
  CHECK(sc_data_push(&g_data, 1, SC_DATA_HEADER, (const uint8_t*)text,
                     (uint32_t)strlen(text), NULL) >= 0);
}

static void test_lines_read_into_the_lent_tail_arrive_whole(void) {
  sc_data_init(&g_data);
  CHECK(sc_data_begin(&g_data, 1, NULL) == 0);
  uint32_t reader = sc_data_attach(&g_data, 1, 0);
  uint32_t cursor = 0, index, length;
  uint8_t type;
  push_text_record("header");
  uint8_t* tail =
    sc_data_borrow_tail_or_null(&g_data, WIDEST_LINE_BYTES, NULL, 0);
  CHECK(tail != NULL);
  CHECK(tail >= g_data.bytes &&
        tail + WIDEST_LINE_BYTES <= g_data.bytes + SC_DATA_RING_BYTES);
  CHECK(read_one_without_waiting(1, reader, &cursor, &type, &index, &length));
  for(uint32_t next = 1; next < 60; next++) {
    memset(tail, (int)next, WIDEST_LINE_BYTES);
    CHECK(sc_data_push(&g_data, 1, SC_DATA_IMAGE, tail, WIDEST_LINE_BYTES,
                       NULL) == next);
    memset(tail, 0xee, WIDEST_LINE_BYTES);
    CHECK(read_one_without_waiting(1, reader, &cursor, &type, &index, &length));
    CHECK(index == next && length == WIDEST_LINE_BYTES);
    CHECK(g_record[SC_DATA_HEAD_BYTES] == (uint8_t)next &&
          memcmp(g_record + SC_DATA_HEAD_BYTES,
                 g_record + SC_DATA_HEAD_BYTES + 1,
                 WIDEST_LINE_BYTES - 1) == 0);
    CHECK(sc_data_ack(&g_data, 1, cursor));
  }
  CHECK(g_data.ring_bytes_before_the_tail < SC_DATA_RING_BYTES);
  sc_data_give_back_tail_lent_last(&g_data);
  CHECK(g_data.ring_bytes_before_the_tail == SC_DATA_RING_BYTES);
  sc_data_close(&g_data, 1);
  sc_data_destroy(&g_data);
}

static void test_a_second_tail_lies_below_the_first_and_goes_back_first(void) {
  sc_data_init(&g_data);
  CHECK(sc_data_begin(&g_data, 1, NULL) == 0);
  uint8_t* kept = sc_data_borrow_tail_or_null(&g_data, 11001, NULL, 0);
  CHECK(kept != NULL);
  memset(kept, 0xa5, 11001);
  uint32_t reader = sc_data_attach(&g_data, 1, 0);
  uint32_t cursor = 0, index, length;
  uint8_t type;
  for(uint32_t flood = 0; flood < 3; flood++) {
    uint8_t* line = sc_data_borrow_tail_or_null(&g_data, 4000, NULL, 0);
    CHECK(line != NULL && line + 4000 <= kept);
    CHECK(sc_data_borrow_tail_or_null(&g_data, 1, NULL, 0) == NULL);
    for(uint32_t at = 0; at < 200; at++) {
      memset(line, (int)at, 4000);
      CHECK(sc_data_push(&g_data, 1, SC_DATA_IMAGE, line, 4000, NULL) >= 0);
      CHECK(
        read_one_without_waiting(1, reader, &cursor, &type, &index, &length));
      CHECK(length == 4000 && g_record[SC_DATA_HEAD_BYTES] == (uint8_t)at);
      CHECK(memcmp(g_record + SC_DATA_HEAD_BYTES,
                   g_record + SC_DATA_HEAD_BYTES + 1, 3999) == 0);
      CHECK(sc_data_ack(&g_data, 1, cursor));
    }
    sc_data_give_back_tail_lent_last(&g_data);
  }
  for(uint32_t at = 0; at < 11001; at++) CHECK(kept[at] == 0xa5);
  sc_data_give_back_tail_lent_last(&g_data);
  CHECK(g_data.ring_bytes_before_the_tail == SC_DATA_RING_BYTES);
  sc_data_close(&g_data, 1);
  sc_data_destroy(&g_data);
}

static void test_the_tail_waits_for_records_lying_in_it(void) {
  static uint8_t line[WIDEST_LINE_BYTES];
  sc_data_init(&g_data);
  sc_data_watch(&g_data, clock_moving_ten_ms_per_look, NULL, NULL);
  CHECK(sc_data_begin(&g_data, 1, NULL) == 0);
  while(SC_DATA_RING_BYTES - g_data.used_bytes >=
        sizeof line + SC_DATA_HEAD_BYTES)
    CHECK(sc_data_push(&g_data, 1, SC_DATA_IMAGE, line, sizeof line, NULL) >=
          0);
  uint32_t held = g_data.next_index;
  CHECK(sc_data_borrow_tail_or_null(&g_data, sizeof line, NULL, 20) == NULL);
  sc_atomic_flag_set(&g_abort);
  CHECK(sc_data_borrow_tail_or_null(&g_data, sizeof line, &g_abort,
                                    UINT32_MAX) == NULL);
  sc_atomic_flag_clear(&g_abort);
  CHECK(g_data.ring_bytes_before_the_tail == SC_DATA_RING_BYTES);
  CHECK(sc_data_ack(&g_data, 1, held));
  CHECK(sc_data_borrow_tail_or_null(&g_data, sizeof line, NULL, 0) != NULL);
  sc_data_give_back_tail_lent_last(&g_data);
  sc_data_close(&g_data, 1);
  sc_data_destroy(&g_data);
}

static void test_a_given_back_tail_joins_the_ring_once_it_is_empty(void) {
  sc_data_init(&g_data);
  CHECK(sc_data_begin(&g_data, 1, NULL) == 0);
  uint8_t* first = sc_data_borrow_tail_or_null(&g_data, 5000, NULL, 0);
  push_text_record("unread");
  sc_data_give_back_tail_lent_last(&g_data);
  CHECK(g_data.ring_bytes_before_the_tail == SC_DATA_RING_BYTES - 5000);
  uint8_t* second = sc_data_borrow_tail_or_null(&g_data, 4000, NULL, 0);
  CHECK(second >= first && second + 4000 <= first + 5000);
  sc_data_give_back_tail_lent_last(&g_data);
  CHECK(sc_data_ack(&g_data, 1, 1));
  CHECK(g_data.ring_bytes_before_the_tail == SC_DATA_RING_BYTES);
  CHECK(sc_data_borrow_tail_or_null(&g_data, 0, NULL, 0) == NULL);
  CHECK(sc_data_borrow_tail_or_null(&g_data, SC_DATA_RING_BYTES / 2, NULL, 0) ==
        NULL);
  sc_data_close(&g_data, 1);
  sc_data_destroy(&g_data);
}

static void test_records_are_unread_until_acked_failed_or_no_reader_is_left(
  void) {
  sc_data_init(&g_data);
  watch_fake_clock_near_its_wrap();
  CHECK(sc_data_has_unread_records(&g_data) == false);
  CHECK(sc_data_begin(&g_data, 1, NULL) == 0);
  CHECK(sc_data_push(&g_data, 1, SC_DATA_IMAGE, (const uint8_t*)"abc", 3,
                     NULL) == 0);
  CHECK(sc_data_has_unread_records(&g_data));
  CHECK(sc_data_ack(&g_data, 1, 1));
  CHECK(sc_data_has_unread_records(&g_data) == false);
  CHECK(sc_data_push(&g_data, 1, SC_DATA_END, (const uint8_t*)"abc", 3, NULL) ==
        1);
  advance_fake_clock_ms(SC_DATA_READER_TIMEOUT_MS - 1);
  CHECK(sc_data_has_unread_records(&g_data));
  advance_fake_clock_ms(1);
  CHECK(sc_data_has_unread_records(&g_data) == false);
  CHECK(sc_data_ack(&g_data, 1, 2));
  CHECK(sc_data_push(&g_data, 1, SC_DATA_IMAGE, (const uint8_t*)"abc", 3,
                     NULL) == 2);
  CHECK(sc_data_has_unread_records(&g_data));
  sc_data_fail(&g_data, 1, "stopped");
  CHECK(sc_data_has_unread_records(&g_data) == false);
  sc_data_destroy(&g_data);
}

int main(void) {
  test_lines_read_into_the_lent_tail_arrive_whole();
  test_a_second_tail_lies_below_the_first_and_goes_back_first();
  test_the_tail_waits_for_records_lying_in_it();
  test_a_given_back_tail_joins_the_ring_once_it_is_empty();
  test_wake_is_told_of_push_ack_and_drop();
  test_wake_may_call_back_into_the_ring();
  test_record_is_type_index_length_little_endian_then_bytes();
  test_image_and_end_records_are_types_4_and_5_on_the_wire();
  test_long_record_is_read_by_parts_until_dropped_or_replaced();
  test_reconnect_after_ack_resumes_without_loss_or_duplicate();
  test_widest_lines_wrap_the_ring_whole_two_at_a_time();
  test_full_ring_holds_the_pusher_until_an_ack_or_abort();
  test_full_ring_gives_up_after_the_wait_limit_and_counts_it();
  test_failed_task_and_the_next_one();
  test_begin_hands_back_the_index_the_tasks_next_record_takes();
  test_two_pushers_each_get_their_own_records_index();
  test_unread_task_fails_no_reader_and_keeps_that_reason();
  test_ack_or_read_restarts_the_reader_timeout();
  test_next_task_takes_the_ring_once_nobody_reads_it();
  test_stalls_count_every_wait_across_the_clock_wrap();
  test_the_drain_is_urgent_while_a_reader_races_a_filling_ring();
  test_records_are_unread_until_acked_failed_or_no_reader_is_left();
  return TEST_DONE();
}
