/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "sc_data.h"

#include <string.h>

#include "ft_endian.h"
#include "io_scsi.h"

#define HEAD_TYPE_OFFSET 0
#define HEAD_INDEX_OFFSET 1
#define HEAD_LENGTH_OFFSET 5

static size_t wrap(const sc_data* data, size_t offset) {
  return offset % data->ring_bytes_before_the_tail;
}

static void copy_in(sc_data* data, size_t offset, const uint8_t* source,
                    size_t n) {
  if(n == 0) return;
  size_t at = wrap(data, offset);
  size_t left = data->ring_bytes_before_the_tail - at;
  size_t first = left < n ? left : n;
  memcpy(data->bytes + at, source, first);
  memcpy(data->bytes, source + first, n - first);
}

static void copy_out(const sc_data* data, size_t offset, uint8_t* out,
                     size_t n) {
  size_t at = wrap(data, offset);
  size_t left = data->ring_bytes_before_the_tail - at;
  size_t first = left < n ? left : n;
  memcpy(out, data->bytes + at, first);
  memcpy(out + first, data->bytes, n - first);
}

static size_t get_record_bytes(const sc_data* data, size_t offset) {
  uint8_t head[SC_DATA_HEAD_BYTES];
  copy_out(data, offset, head, sizeof head);
  return SC_DATA_HEAD_BYTES +
         ft_read_little_endian32(head + HEAD_LENGTH_OFFSET);
}

static size_t get_offset_of_the_lent_tails(const sc_data* data) {
  size_t offset = SC_DATA_RING_BYTES;
  for(uint32_t index = 0; index < data->lent_count; index++)
    offset -= data->lent_bytes[index];
  return offset;
}

static void take_back_what_is_not_lent_when_empty_locked(sc_data* data) {
  if(data->used_bytes == 0)
    data->ring_bytes_before_the_tail = get_offset_of_the_lent_tails(data);
}

static void forget_records_locked(sc_data* data) {
  data->first_index = data->next_index;
  data->head_offset = 0;
  data->used_bytes = 0;
  data->seek_index = data->next_index;
  data->seek_offset = 0;
  take_back_what_is_not_lent_when_empty_locked(data);
}

static uint32_t read_clock_locked(const sc_data* data) {
  if(data->now_ms == NULL) return io_monotonic_ms();
  return data->now_ms(data->watch_context);
}

static void restart_reader_timeout_locked(sc_data* data) {
  data->last_progress_ms = read_clock_locked(data);
}

static uint32_t ms_elapsed_across_clock_wrap(uint32_t now_ms,
                                             uint32_t then_ms) {
  return now_ms - then_ms;
}

static bool is_reader_gone_locked(const sc_data* data) {
  return ms_elapsed_across_clock_wrap(read_clock_locked(data),
                                      data->last_progress_ms) >=
         SC_DATA_READER_TIMEOUT_MS;
}

static void wake_readers_locked(sc_data* data) {
  sc_lock_wake(&data->lock);
  data->is_wake_untold = true;
}

static void give_lock_then_wake(sc_data* data) {
  bool is_woken = data->is_wake_untold;
  data->is_wake_untold = false;
  sc_signal_only_wake_function* wake = data->wake;
  void* context = data->wake_context;
  sc_lock_give(&data->lock);
  if(is_woken && wake != NULL) wake(context);
}

void sc_data_set_wake(sc_data* data, sc_signal_only_wake_function* function,
                      void* context) {
  sc_lock_take(&data->lock);
  data->wake = function;
  data->wake_context = context;
  give_lock_then_wake(data);
}

void sc_data_init(sc_data* data) {
  sc_lock_init(&data->lock, "data ring", SC_LOCK_MAY_NEST_UNDER_SCANNER);
  data->wake = NULL;
  data->wake_context = NULL;
  data->task = SC_DATA_NO_TASK;
  data->next_index = 0;
  data->is_failed = false;
  data->is_unread = false;
  data->is_scanning = false;
  data->is_wake_untold = false;
  data->newest_reader = 0;
  data->now_ms = NULL;
  data->unread = NULL;
  data->watch_context = NULL;
  data->last_progress_ms = 0;
  data->lent_count = 0;
  forget_records_locked(data);
}

void sc_data_watch(sc_data* data, sc_data_clock_function* now_ms,
                   sc_data_unread_function* unread, void* context) {
  sc_lock_take(&data->lock);
  data->now_ms = now_ms;
  data->unread = unread;
  data->watch_context = context;
  restart_reader_timeout_locked(data);
  give_lock_then_wake(data);
}

void sc_data_destroy(sc_data* data) { sc_lock_destroy(&data->lock); }

static bool is_aborted(sc_atomic_flag* abort) {
  return abort != NULL && sc_atomic_flag_is_set(abort);
}

static void fail_locked(sc_data* data, const char* text);

int64_t sc_data_begin(sc_data* data, uint32_t task, sc_atomic_flag* abort) {
  sc_lock_take(&data->lock);
  while(data->task != task &&
        data->task != SC_DATA_NO_TASK &&
        data->used_bytes > 0 &&
        data->is_failed == false) {
    if(is_aborted(abort)) {
      give_lock_then_wake(data);
      return -1;
    }
    if(is_reader_gone_locked(data)) {
      fail_locked(data, SC_DATA_NO_READER);
      data->is_unread = true;
      break;
    }
    sc_lock_wait(&data->lock, SC_DATA_ABORT_POLL_MS);
  }
  if(data->task != task) {
    data->task = task;
    data->next_index = 0;
    data->is_failed = false;
    data->is_unread = false;
    forget_records_locked(data);
    restart_reader_timeout_locked(data);
  }
  data->is_scanning = true;
  memset(&data->stalls, 0, sizeof data->stalls);
  wake_readers_locked(data);
  int64_t next = data->next_index;
  give_lock_then_wake(data);
  return next;
}

sc_data_stalls sc_data_get_stalls(sc_data* data) {
  sc_lock_take(&data->lock);
  sc_data_stalls stalls = data->stalls;
  give_lock_then_wake(data);
  return stalls;
}

static void count_stall_locked(sc_data* data, uint32_t record,
                               uint32_t waited_ms) {
  sc_data_stalls* stalls = &data->stalls;
  stalls->count++;
  stalls->total_ms += waited_ms;
  if(waited_ms > stalls->longest_ms) stalls->longest_ms = waited_ms;
  if(waited_ms < SC_DATA_STALL_KEEP_MS ||
     stalls->kept_count == SC_DATA_STALLS_KEPT) {
    return;
  }
  stalls->kept[stalls->kept_count].record = record;
  stalls->kept[stalls->kept_count].ms = waited_ms;
  stalls->kept_count++;
}

void sc_data_close(sc_data* data, uint32_t task) {
  sc_lock_take(&data->lock);
  if(data->task == task) data->is_scanning = false;
  give_lock_then_wake(data);
}

static uint32_t append_locked(sc_data* data, sc_data_type type,
                              const uint8_t* bytes, uint32_t length) {
  uint8_t head[SC_DATA_HEAD_BYTES];
  uint32_t index = data->next_index++;
  head[HEAD_TYPE_OFFSET] = (uint8_t)type;
  ft_write_little_endian32(head + HEAD_INDEX_OFFSET, index);
  ft_write_little_endian32(head + HEAD_LENGTH_OFFSET, length);
  if(data->used_bytes == 0) restart_reader_timeout_locked(data);
  size_t tail = data->head_offset + data->used_bytes;
  copy_in(data, tail, head, sizeof head);
  copy_in(data, tail + sizeof head, bytes, length);
  data->used_bytes += sizeof head + length;
  wake_readers_locked(data);
  return index;
}

int64_t sc_data_push(sc_data* data, uint32_t task, sc_data_type type,
                     const uint8_t* bytes, uint32_t length,
                     sc_atomic_flag* abort) {
  return sc_data_push_or_give_up(data, task, type, bytes, length, abort,
                                 UINT32_MAX);
}

int64_t sc_data_push_or_give_up(sc_data* data, uint32_t task, sc_data_type type,
                                const uint8_t* bytes, uint32_t length,
                                sc_atomic_flag* abort,
                                uint32_t give_up_after_waiting_ms) {
  if(length > SC_DATA_PAYLOAD_MAX) return -1;
  size_t needed = SC_DATA_HEAD_BYTES + (size_t)length;
  sc_lock_take(&data->lock);
  bool is_waiting = false;
  uint32_t waited_from = 0;
  for(;;) {
    if(data->task != task || data->is_failed || is_aborted(abort)) {
      give_lock_then_wake(data);
      return -1;
    }
    if(data->ring_bytes_before_the_tail - data->used_bytes >= needed) break;
    if(is_reader_gone_locked(data)) {
      fail_locked(data, SC_DATA_NO_READER);
      data->is_unread = true;
      sc_data_unread_function* unread = data->unread;
      void* context = data->watch_context;
      give_lock_then_wake(data);
      if(unread != NULL) unread(context, task);
      return -1;
    }
    if(is_waiting == false) {
      is_waiting = true;
      waited_from = read_clock_locked(data);
    }
    uint32_t waited_ms =
      ms_elapsed_across_clock_wrap(read_clock_locked(data), waited_from);
    if(waited_ms >= give_up_after_waiting_ms) {
      count_stall_locked(data, data->next_index, waited_ms);
      give_lock_then_wake(data);
      return SC_DATA_PUSH_GAVE_UP;
    }
    uint32_t left_ms = give_up_after_waiting_ms - waited_ms;
    sc_lock_wait(&data->lock, left_ms < SC_DATA_ABORT_POLL_MS
                                ? left_ms
                                : SC_DATA_ABORT_POLL_MS);
  }
  if(is_waiting) {
    count_stall_locked(
      data, data->next_index,
      ms_elapsed_across_clock_wrap(read_clock_locked(data), waited_from));
  }
  uint32_t index = append_locked(data, type, bytes, length);
  give_lock_then_wake(data);
  return index;
}

static bool are_records_clear_of_a_tail_from_locked(const sc_data* data,
                                                    size_t tail_offset) {
  return data->head_offset + data->used_bytes <= tail_offset;
}

uint8_t* sc_data_borrow_tail_or_null(sc_data* data, size_t bytes,
                                     sc_atomic_flag* abort,
                                     uint32_t give_up_after_waiting_ms) {
  size_t aligned = (bytes + SC_DATA_LENT_TAIL_ALIGNMENT - 1) /
                   SC_DATA_LENT_TAIL_ALIGNMENT *
                   SC_DATA_LENT_TAIL_ALIGNMENT;
  if(bytes == 0) return NULL;
  sc_lock_take(&data->lock);
  size_t lent_from = get_offset_of_the_lent_tails(data);
  if(data->lent_count == SC_DATA_TAILS_LENT_MAX ||
     aligned + SC_DATA_HEAD_BYTES + bytes > lent_from) {
    give_lock_then_wake(data);
    return NULL;
  }
  size_t tail_offset = lent_from - aligned;
  uint32_t waited_from = read_clock_locked(data);
  while(data->ring_bytes_before_the_tail > tail_offset &&
        are_records_clear_of_a_tail_from_locked(data, tail_offset) == false) {
    uint32_t waited_ms =
      ms_elapsed_across_clock_wrap(read_clock_locked(data), waited_from);
    if(is_aborted(abort) || waited_ms >= give_up_after_waiting_ms) {
      give_lock_then_wake(data);
      return NULL;
    }
    uint32_t left_ms = give_up_after_waiting_ms - waited_ms;
    sc_lock_wait(&data->lock, left_ms < SC_DATA_ABORT_POLL_MS
                                ? left_ms
                                : SC_DATA_ABORT_POLL_MS);
  }
  if(data->ring_bytes_before_the_tail > tail_offset)
    data->ring_bytes_before_the_tail = tail_offset;
  data->lent_bytes[data->lent_count] = aligned;
  data->lent_count++;
  uint8_t* tail = data->bytes + tail_offset;
  give_lock_then_wake(data);
  return tail;
}

void sc_data_give_back_tail_lent_last(sc_data* data) {
  sc_lock_take(&data->lock);
  if(data->lent_count > 0) data->lent_count--;
  take_back_what_is_not_lent_when_empty_locked(data);
  give_lock_then_wake(data);
}

static void fail_locked(sc_data* data, const char* text) {
  forget_records_locked(data);
  size_t length = strlen(text);
  if(length > SC_DATA_PAYLOAD_MAX) length = SC_DATA_PAYLOAD_MAX;
  size_t length_at_most_payload_max = length;
  append_locked(data, SC_DATA_ERROR, (const uint8_t*)text,
                (uint32_t)length_at_most_payload_max);
  data->is_failed = true;
}

void sc_data_fail(sc_data* data, uint32_t task, const char* text) {
  sc_lock_take(&data->lock);
  if(data->task == task && data->is_unread == false) fail_locked(data, text);
  give_lock_then_wake(data);
}

static void free_below_locked(sc_data* data, uint32_t record) {
  if(record > data->next_index) record = data->next_index;
  while(data->first_index < record) {
    size_t bytes = get_record_bytes(data, data->head_offset);
    data->head_offset = wrap(data, data->head_offset + bytes);
    data->used_bytes -= bytes;
    data->first_index++;
  }
  if(data->used_bytes == 0) {
    data->head_offset = 0;
    data->seek_index = data->first_index;
    data->seek_offset = 0;
    take_back_what_is_not_lent_when_empty_locked(data);
  } else if(data->seek_index < data->first_index) {
    data->seek_index = data->first_index;
    data->seek_offset = data->head_offset;
  }
  wake_readers_locked(data);
}

bool sc_data_ack(sc_data* data, uint32_t task, uint32_t free_below_record) {
  sc_lock_take(&data->lock);
  bool is_own = data->task == task;
  if(is_own) {
    free_below_locked(data, free_below_record);
    restart_reader_timeout_locked(data);
  }
  give_lock_then_wake(data);
  return is_own;
}

bool sc_data_is_drain_urgent(sc_data* data) {
  sc_lock_take(&data->lock);
  bool is_draining = ms_elapsed_across_clock_wrap(read_clock_locked(data),
                                                  data->last_progress_ms) <
                     SC_DATA_DRAINING_READER_MS;
  bool is_urgent = data->is_scanning &&
                   data->used_bytes > SC_DATA_URGENT_FILL_BYTES(
                                        data->ring_bytes_before_the_tail) &&
                   is_draining;
  sc_lock_give(&data->lock);
  return is_urgent;
}

bool sc_data_has_unread_records(sc_data* data) {
  sc_lock_take(&data->lock);
  bool has_unread = data->used_bytes > 0 &&
                    data->is_failed == false &&
                    is_reader_gone_locked(data) == false;
  sc_lock_give(&data->lock);
  return has_unread;
}

void sc_data_drop(sc_data* data) {
  sc_lock_take(&data->lock);
  if(data->is_scanning == false && data->task != SC_DATA_NO_TASK) {
    data->task = SC_DATA_NO_TASK;
    data->next_index = 0;
    data->is_failed = false;
    data->is_unread = false;
    forget_records_locked(data);
    wake_readers_locked(data);
  }
  give_lock_then_wake(data);
}

uint32_t sc_data_attach(sc_data* data, uint32_t task, uint32_t from_record) {
  sc_lock_take(&data->lock);
  uint32_t reader = ++data->newest_reader;
  if(data->task == task) free_below_locked(data, from_record);
  wake_readers_locked(data);
  give_lock_then_wake(data);
  return reader;
}

static size_t find_offset_locked(sc_data* data, uint32_t index) {
  uint32_t at = data->first_index;
  size_t offset = data->head_offset;
  if(data->seek_index >= data->first_index && data->seek_index <= index) {
    at = data->seek_index;
    offset = data->seek_offset;
  }
  for(; at < index; at++)
    offset = wrap(data, offset + get_record_bytes(data, offset));
  data->seek_index = index;
  data->seek_offset = offset;
  return offset;
}

sc_data_read_result sc_data_read(sc_data* data, uint32_t task, uint32_t reader,
                                 uint32_t* cursor, uint8_t* out,
                                 size_t out_capacity, size_t* record_bytes,
                                 uint32_t wait_ms) {
  *record_bytes = 0;
  sc_lock_take(&data->lock);
  bool has_waited = false;
  for(;;) {
    if(data->newest_reader != reader) {
      give_lock_then_wake(data);
      return SC_DATA_REPLACED;
    }
    if(data->task == task) {
      if(*cursor < data->first_index) *cursor = data->first_index;
      if(*cursor < data->next_index) break;
    }
    if(has_waited || wait_ms == 0) {
      sc_data_read_result result =
        data->task == task ? SC_DATA_NOTHING : SC_DATA_ELSEWHERE;
      give_lock_then_wake(data);
      return result;
    }
    sc_lock_wait(&data->lock, wait_ms);
    has_waited = true;
  }
  size_t offset = find_offset_locked(data, *cursor);
  size_t bytes = get_record_bytes(data, offset);
  copy_out(data, offset, out, bytes < out_capacity ? bytes : out_capacity);
  *record_bytes = bytes;
  (*cursor)++;
  restart_reader_timeout_locked(data);
  give_lock_then_wake(data);
  return SC_DATA_GOT;
}

bool sc_data_read_part(sc_data* data, uint32_t task, uint32_t reader,
                       uint32_t record_index, size_t at, uint8_t* out,
                       size_t n) {
  sc_lock_take(&data->lock);
  bool is_there = data->newest_reader == reader &&
                  data->task == task &&
                  record_index >= data->first_index &&
                  record_index < data->next_index;
  if(is_there) {
    size_t offset = find_offset_locked(data, record_index);
    is_there = at <= get_record_bytes(data, offset) &&
               n <= get_record_bytes(data, offset) - at;
    if(is_there) {
      copy_out(data, wrap(data, offset + at), out, n);
      restart_reader_timeout_locked(data);
    }
  }
  give_lock_then_wake(data);
  return is_there;
}
