/* SPDX-License-Identifier: GPL-2.0-or-later */
/* sc_data: the wire's record bytes (pinned), a read from 0 gets every
 * record, a reconnect at from=n after an ack resumes with no loss and
 * no duplicate, records wrap the ring's end whole, a full ring holds
 * the pusher until an ack, an abort frees it, a failed task leaves only
 * its ERROR, the next task waits for the last one's records, a newer
 * reader replaces the older, and a task nobody reads or acks for
 * SC_DATA_READER_TIMEOUT_MS fails "no reader" (a blocked push, the
 * next task's gate), an ack inside the window starting it again. */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "sc_data.h"
#include "sc_thread.h"
#include "test/ftest.h"

static sc_data g_data;
static uint8_t g_record[SC_DATA_RECORD_MAX];

static uint32_t le32(const uint8_t* b) {
  return (uint32_t)b[0] |
         (uint32_t)b[1] << 8 |
         (uint32_t)b[2] << 16 |
         (uint32_t)b[3] << 24;
}

/* the record at *cursor, no wait: its type, index and length */
static bool read_one(uint32_t task, uint32_t reader, uint32_t* cursor,
                     uint8_t* type, uint32_t* index, uint32_t* length) {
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

static void test_wire(void) {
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
  /* pinned: [u8 type][u32 index][u32 length][bytes], little-endian */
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
  /* another task's reader: elsewhere */
  CHECK(sc_data_read(&g_data, 8, reader, &cursor, g_record, sizeof g_record,
                     &bytes, 0) == SC_DATA_ELSEWHERE);
  sc_data_close(&g_data, 7);
  sc_data_destroy(&g_data);
}

/* a record longer than the reader's out: its first part and its whole
 * length, the rest by parts (the data socket's way); a part past its end,
 * after a newer reader took over, or once the record was dropped: none */
static void test_parts(void) {
  enum { LINE = 47622, PART = 8192 };
  static uint8_t line[LINE], whole[SC_DATA_HEAD_BYTES + LINE];
  static uint8_t part[PART];
  for(uint32_t i = 0; i < LINE; i++) line[i] = (uint8_t)(i % 251);
  sc_data_init(&g_data);
  CHECK(sc_data_begin(&g_data, 4, NULL) == 0);
  CHECK(sc_data_push(&g_data, 4, SC_DATA_IMAGE, line, LINE, NULL) == 0);
  uint32_t reader = sc_data_attach(&g_data, 4, 0);
  uint32_t cursor = 0;
  size_t bytes;
  CHECK(sc_data_read(&g_data, 4, reader, &cursor, part, PART, &bytes, 0) ==
        SC_DATA_GOT);
  CHECK(bytes == SC_DATA_HEAD_BYTES + LINE && cursor == 1);
  memcpy(whole, part, PART);
  for(size_t at = PART; at < bytes; at += PART) {
    size_t n = bytes - at < PART ? bytes - at : PART;
    CHECK(sc_data_read_part(&g_data, 4, reader, 0, at, whole + at, n));
  }
  /* pinned: type 4 (IMAGE), index 0, length 47622, then the line */
  const uint8_t head[] = {4, 0, 0, 0, 0, 0x06, 0xba, 0, 0};
  CHECK(memcmp(whole, head, sizeof head) == 0);
  CHECK(memcmp(whole + SC_DATA_HEAD_BYTES, line, LINE) == 0);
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

/* lines of length bytes, line k filled with k */
static void push_lines(uint32_t task, uint32_t from, uint32_t count,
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

static void test_resume_without_loss(void) {
  sc_data_init(&g_data);
  CHECK(sc_data_begin(&g_data, 1, NULL) == 0);
  push_lines(1, 0, 10, 1000);
  /* the page read 0..5, acked below 4, then reloaded */
  uint32_t reader = sc_data_attach(&g_data, 1, 0);
  uint32_t cursor = 0, index, length;
  uint8_t type;
  for(int i = 0; i < 6; i++) {
    CHECK(read_one(1, reader, &cursor, &type, &index, &length));
  }
  CHECK(sc_data_ack(&g_data, 1, 4));
  CHECK(g_data.first == 4);
  /* back at from=4: 4..9, once each, in order */
  uint32_t again = sc_data_attach(&g_data, 1, 4);
  CHECK(sc_data_read(&g_data, 1, reader, &cursor, g_record, sizeof g_record,
                     (size_t[]){0}, 0) == SC_DATA_REPLACED);
  cursor = 4;
  uint32_t want = 4;
  while(read_one(1, again, &cursor, &type, &index, &length)) {
    CHECK(type == SC_DATA_IMAGE && index == want && length == 1000);
    CHECK(is_line(index, 1000));
    want++;
  }
  CHECK(want == 10);
  /* a from below the oldest kept starts at the oldest */
  uint32_t third = sc_data_attach(&g_data, 1, 0);
  cursor = 0;
  CHECK(read_one(1, third, &cursor, &type, &index, &length) && index == 4);
  /* an ack past the newest frees all */
  CHECK(sc_data_ack(&g_data, 1, UINT32_MAX));
  CHECK(g_data.used == 0 && g_data.first == 10);
  CHECK(sc_data_ack(&g_data, 2, 1) == false);
  sc_data_close(&g_data, 1);
  sc_data_destroy(&g_data);
}

static void test_wrap(void) {
  sc_data_init(&g_data);
  CHECK(sc_data_begin(&g_data, 1, NULL) == 0);
  uint32_t reader = sc_data_attach(&g_data, 1, 0);
  uint32_t cursor = 0, index, length, next = 0;
  uint8_t type;
  /* 47622 B lines (bin 1 at its widest), as many as the ring holds
   * (two), each round: many times round the ring */
  const uint32_t held = SC_DATA_RING_BYTES / (SC_DATA_HEAD_BYTES + 47622);
  CHECK(held == 2);
  for(int round = 0; round < 40; round++) {
    push_lines(1, next, held, 47622);
    next += held;
    for(uint32_t i = 0; i < held; i++) {
      CHECK(read_one(1, reader, &cursor, &type, &index, &length));
      CHECK(index == cursor - 1 && is_line(index, 47622));
    }
    CHECK(sc_data_ack(&g_data, 1, cursor));
  }
  CHECK(g_data.used == 0);
  sc_data_close(&g_data, 1);
  sc_data_destroy(&g_data);
}

/* the pusher of test_full: lines until the abort */
static volatile int g_abort;
static volatile uint32_t g_pushed;
static volatile bool g_push_failed;

static void pusher(void* argument) {
  static uint8_t line[47622];
  (void)argument;
  for(uint32_t k = 0; k < 20; k++) {
    if(sc_data_push(&g_data, 1, SC_DATA_IMAGE, line, sizeof line, &g_abort) <
       0) {
      g_push_failed = true;
      return;
    }
    g_pushed = k + 1;
  }
}

static void wait_ms(uint32_t ms) {
  sc_lock lock;
  sc_lock_init(&lock);
  sc_lock_take(&lock);
  sc_lock_wait(&lock, ms);
  sc_lock_give(&lock);
  sc_lock_destroy(&lock);
}

static void test_full(void) {
  sc_data_init(&g_data);
  CHECK(sc_data_begin(&g_data, 1, NULL) == 0);
  g_abort = 0;
  g_pushed = 0;
  g_push_failed = false;
  sc_thread thread;
  CHECK(sc_thread_start(&thread, pusher, NULL) == 0);
  wait_ms(300);
  /* 256 KiB holds 5 of these: the pusher waits for the page */
  uint32_t held = g_pushed;
  CHECK(held == SC_DATA_RING_BYTES / (SC_DATA_HEAD_BYTES + 47622));
  wait_ms(300);
  CHECK(g_pushed == held);
  /* an ack: it goes on */
  CHECK(sc_data_ack(&g_data, 1, 2));
  wait_ms(300);
  CHECK(g_pushed == held + 2);
  /* the abort frees it, the push fails */
  g_abort = 1;
  sc_thread_join(&thread);
  CHECK(g_push_failed);
  sc_data_close(&g_data, 1);
  sc_data_destroy(&g_data);
}

static void test_fail_and_next_task(void) {
  sc_data_init(&g_data);
  CHECK(sc_data_begin(&g_data, 1, NULL) == 0);
  push_lines(1, 0, 3, 100);
  sc_data_fail(&g_data, 1, "stopped");
  sc_data_close(&g_data, 1);
  /* only the ERROR is left, its index after the dropped ones */
  uint32_t reader = sc_data_attach(&g_data, 1, 0);
  uint32_t cursor = 0, index, length;
  uint8_t type;
  CHECK(read_one(1, reader, &cursor, &type, &index, &length));
  CHECK(type == SC_DATA_ERROR && index == 3 && length == 7);
  CHECK(memcmp(g_record + SC_DATA_HEAD_BYTES, "stopped", 7) == 0);
  CHECK(read_one(1, reader, &cursor, &type, &index, &length) == false);
  /* a failed task's push refused */
  CHECK(sc_data_push(&g_data, 1, SC_DATA_IMAGE, NULL, 0, NULL) == -1);
  /* the next task takes the ring at once: the failed one holds nothing */
  volatile int abort = 1;
  CHECK(sc_data_begin(&g_data, 2, &abort) == 0);
  push_lines(2, 0, 2, 100);
  sc_data_close(&g_data, 2);
  /* task 2 done, its records not acked: task 3 waits, until aborted */
  CHECK(sc_data_begin(&g_data, 3, &abort) == -1);
  CHECK(g_data.task == 2);
  CHECK(sc_data_ack(&g_data, 2, 2));
  abort = 0;
  CHECK(sc_data_begin(&g_data, 3, &abort) == 0);
  CHECK(g_data.task == 3 && g_data.next == 0);
  /* a drop leaves a scanning ring alone, an idle one goes */
  push_lines(3, 0, 1, 100);
  sc_data_drop(&g_data);
  CHECK(g_data.task == 3 && g_data.used > 0);
  sc_data_close(&g_data, 3);
  sc_data_drop(&g_data);
  CHECK(g_data.task == 0 && g_data.used == 0);
  CHECK(sc_data_read(&g_data, 3, sc_data_attach(&g_data, 3, 0), &cursor,
                     g_record, sizeof g_record, (size_t[]){0},
                     0) == SC_DATA_ELSEWHERE);
  /* too long a record is refused */
  CHECK(sc_data_begin(&g_data, 4, NULL) == 0);
  CHECK(sc_data_push(&g_data, 4, SC_DATA_IMAGE, g_record,
                     SC_DATA_PAYLOAD_MAX + 1, NULL) == -1);
  sc_data_destroy(&g_data);
}

/* the injected clock, started near the wrap (differences must hold) */
static volatile uint32_t g_now_ms;
static volatile uint32_t g_unread_task;

static uint32_t fake_clock(void* context) {
  (void)context;
  return g_now_ms;
}

static void heard_unread(void* context, uint32_t task) {
  (void)context;
  g_unread_task = task;
}

static void watch_fake(void) {
  g_now_ms = UINT32_MAX - 1000;
  g_unread_task = 0;
  sc_data_watch(&g_data, fake_clock, heard_unread, NULL);
}

/* the full ring's pusher, its first ack-less wait, as test_full */
static void start_full(sc_thread* thread) {
  CHECK(sc_data_begin(&g_data, 1, NULL) == 0);
  g_abort = 0;
  g_pushed = 0;
  g_push_failed = false;
  CHECK(sc_thread_start(thread, pusher, NULL) == 0);
  wait_ms(300);
  CHECK(g_pushed == SC_DATA_RING_BYTES / (SC_DATA_HEAD_BYTES + 47622));
}

static void test_no_reader(void) {
  sc_data_init(&g_data);
  watch_fake();
  sc_thread thread;
  start_full(&thread);
  uint32_t held = g_pushed;
  /* a ms short: it still waits */
  g_now_ms += SC_DATA_READER_TIMEOUT_MS - 1;
  wait_ms(300);
  CHECK(g_pushed == held && g_push_failed == false && g_unread_task == 0);
  /* the timeout: the push fails, the caller hears, only ERROR is left */
  g_now_ms += 1;
  sc_thread_join(&thread);
  CHECK(g_push_failed && g_pushed == held);
  CHECK(g_unread_task == 1);
  uint32_t reader = sc_data_attach(&g_data, 1, 0);
  uint32_t cursor = 0, index, length;
  uint8_t type;
  CHECK(read_one(1, reader, &cursor, &type, &index, &length));
  CHECK(type == SC_DATA_ERROR && index == held && length == 9);
  CHECK(memcmp(g_record + SC_DATA_HEAD_BYTES, SC_DATA_NO_READER, 9) == 0);
  /* the stop that follows keeps the reason */
  sc_data_fail(&g_data, 1, "stopped");
  cursor = 0;
  CHECK(read_one(1, reader, &cursor, &type, &index, &length));
  CHECK(type == SC_DATA_ERROR && length == 9);
  CHECK(sc_data_push(&g_data, 1, SC_DATA_IMAGE, NULL, 0, NULL) == -1);
  sc_data_close(&g_data, 1);
  sc_data_destroy(&g_data);
}

static void test_ack_restarts_the_timeout(void) {
  sc_data_init(&g_data);
  watch_fake();
  sc_thread thread;
  start_full(&thread);
  uint32_t held = g_pushed;
  /* an ack just inside the window: one more goes in, the wait again */
  g_now_ms += SC_DATA_READER_TIMEOUT_MS - 1000;
  CHECK(sc_data_ack(&g_data, 1, 1));
  wait_ms(300);
  CHECK(g_pushed == held + 1);
  /* past the first window, inside the new one: still waiting */
  g_now_ms += SC_DATA_READER_TIMEOUT_MS - 1000;
  wait_ms(300);
  CHECK(g_pushed == held + 1 && g_push_failed == false);
  CHECK(g_unread_task == 0);
  /* a read starts it again too */
  uint32_t reader = sc_data_attach(&g_data, 1, 0);
  uint32_t cursor = 0, index, length;
  uint8_t type;
  CHECK(read_one(1, reader, &cursor, &type, &index, &length));
  g_now_ms += SC_DATA_READER_TIMEOUT_MS - 1000;
  wait_ms(300);
  CHECK(g_push_failed == false && g_unread_task == 0);
  /* then the new window's end */
  g_now_ms += 1000;
  sc_thread_join(&thread);
  CHECK(g_push_failed && g_unread_task == 1);
  sc_data_close(&g_data, 1);
  sc_data_destroy(&g_data);
}

static void test_gate_opens_after_timeout(void) {
  sc_data_init(&g_data);
  watch_fake();
  CHECK(sc_data_begin(&g_data, 2, NULL) == 0);
  push_lines(2, 0, 2, 100);
  sc_data_close(&g_data, 2);
  /* inside the window, task 3 waits for task 2's records */
  volatile int abort = 1;
  g_now_ms += SC_DATA_READER_TIMEOUT_MS - 1;
  CHECK(sc_data_begin(&g_data, 3, &abort) == -1);
  CHECK(g_data.task == 2 && g_data.used > 0);
  /* none read or acked for the timeout: task 3 takes the ring */
  g_now_ms += 1;
  abort = 0;
  CHECK(sc_data_begin(&g_data, 3, &abort) == 0);
  CHECK(g_data.task == 3 && g_data.next == 0 && g_data.used == 0);
  CHECK(g_data.is_failed == false && g_data.is_unread == false);
  /* the gate tells no one: task 2 had ended */
  CHECK(g_unread_task == 0);
  push_lines(3, 0, 1, 100);
  sc_data_close(&g_data, 3);
  sc_data_destroy(&g_data);
}

int main(void) {
  test_wire();
  test_parts();
  test_resume_without_loss();
  test_wrap();
  test_full();
  test_fail_and_next_task();
  test_no_reader();
  test_ack_restarts_the_timeout();
  test_gate_opens_after_timeout();
  return TEST_DONE();
}
