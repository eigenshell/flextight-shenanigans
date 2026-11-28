/* SPDX-License-Identifier: GPL-2.0-or-later */
/* sc_data.h. The ring is one byte array: the records back to back from
 * head, a record that reaches the array's end goes on at its start. */
#include "sc_data.h"

#include <string.h>

#include "ft_endian.h"
#include "io_scsi.h"

/* the head's fields */
#define HEAD_TYPE 0
#define HEAD_INDEX 1
#define HEAD_LENGTH 5

static size_t wrap(size_t offset) { return offset % SC_DATA_RING_BYTES; }

/* n bytes from source into the ring at offset (wrapping) */
static void copy_in(sc_data* data, size_t offset, const uint8_t* source,
                    size_t n) {
  if(n == 0) return;
  size_t at = wrap(offset);
  size_t first = SC_DATA_RING_BYTES - at < n ? SC_DATA_RING_BYTES - at : n;
  memcpy(data->bytes + at, source, first);
  memcpy(data->bytes, source + first, n - first);
}

/* n bytes of the ring at offset (wrapping) into out */
static void copy_out(const sc_data* data, size_t offset, uint8_t* out,
                     size_t n) {
  size_t at = wrap(offset);
  size_t first = SC_DATA_RING_BYTES - at < n ? SC_DATA_RING_BYTES - at : n;
  memcpy(out, data->bytes + at, first);
  memcpy(out + first, data->bytes, n - first);
}

/* the whole size of the record at offset, its head included */
static size_t record_bytes(const sc_data* data, size_t offset) {
  uint8_t head[SC_DATA_HEAD_BYTES];
  copy_out(data, offset, head, sizeof head);
  return SC_DATA_HEAD_BYTES + ft_read_little_endian32(head + HEAD_LENGTH);
}

/* no records, nothing scanning, the lookup at the start (lock held) */
static void empty(sc_data* data) {
  data->first = data->next;
  data->head = 0;
  data->used = 0;
  data->seek_index = data->next;
  data->seek_offset = 0;
}

/* the clock's now (lock held) */
static uint32_t now(const sc_data* data) {
  if(data->now_ms == NULL) return io_now_ms();
  return data->now_ms(data->watch_context);
}

/* read progress: the reader timeout starts again (lock held) */
static void touch(sc_data* data) { data->progress_ms = now(data); }

/* nothing read or acked for the timeout (lock held) */
static bool is_reader_gone(const sc_data* data) {
  return now(data) - data->progress_ms >= SC_DATA_READER_TIMEOUT_MS;
}

/* the readers waiting, and the hook (lock held) */
static void wake(sc_data* data) {
  sc_lock_wake(&data->lock);
  if(data->wake != NULL) data->wake(data->wake_context);
}

void sc_data_set_wake(sc_data* data, sc_wake_function* function,
                      void* context) {
  sc_lock_take(&data->lock);
  data->wake = function;
  data->wake_context = context;
  sc_lock_give(&data->lock);
}

void sc_data_init(sc_data* data) {
  sc_lock_init(&data->lock);
  data->wake = NULL;
  data->wake_context = NULL;
  data->task = 0;
  data->next = 0;
  data->is_failed = false;
  data->is_unread = false;
  data->is_scanning = false;
  data->reader = 0;
  data->now_ms = NULL;
  data->unread = NULL;
  data->watch_context = NULL;
  data->progress_ms = 0;
  empty(data);
}

void sc_data_watch(sc_data* data, sc_data_clock_function* now_ms,
                   sc_data_unread_function* unread, void* context) {
  sc_lock_take(&data->lock);
  data->now_ms = now_ms;
  data->unread = unread;
  data->watch_context = context;
  touch(data);
  sc_lock_give(&data->lock);
}

void sc_data_destroy(sc_data* data) { sc_lock_destroy(&data->lock); }

static bool is_aborted(volatile int* abort) { return abort != NULL && *abort; }

static void fail_locked(sc_data* data, const char* text);

int32_t sc_data_begin(sc_data* data, uint32_t task, volatile int* abort) {
  sc_lock_take(&data->lock);
  /* another task's records the page still saves: they go first */
  while(data->task != task &&
        data->task != 0 &&
        data->used > 0 &&
        data->is_failed == false) {
    if(is_aborted(abort)) {
      sc_lock_give(&data->lock);
      return -1;
    }
    /* no one saves them: they go, the gate opens */
    if(is_reader_gone(data)) {
      fail_locked(data, SC_DATA_NO_READER);
      data->is_unread = true;
      break;
    }
    sc_lock_wait(&data->lock, SC_DATA_WAIT_MS);
  }
  if(data->task != task) {
    data->task = task;
    data->next = 0;
    data->is_failed = false;
    data->is_unread = false;
    empty(data);
    touch(data);
  }
  data->is_scanning = true;
  memset(&data->stalls, 0, sizeof data->stalls);
  wake(data);
  sc_lock_give(&data->lock);
  return 0;
}

sc_data_stalls sc_data_get_stalls(sc_data* data) {
  sc_lock_take(&data->lock);
  sc_data_stalls stalls = data->stalls;
  sc_lock_give(&data->lock);
  return stalls;
}

/* one wait of the scanner ended (lock held) */
static void count_stall(sc_data* data, uint32_t record, uint32_t ms) {
  sc_data_stalls* s = &data->stalls;
  s->count++;
  s->total_ms += ms;
  if(ms > s->longest_ms) s->longest_ms = ms;
  if(ms < SC_DATA_STALL_KEEP_MS || s->kept_count == SC_DATA_STALLS_KEPT) return;
  s->kept[s->kept_count].record = record;
  s->kept[s->kept_count].ms = ms;
  s->kept_count++;
}

void sc_data_close(sc_data* data, uint32_t task) {
  sc_lock_take(&data->lock);
  if(data->task == task) data->is_scanning = false;
  sc_lock_give(&data->lock);
}

/* the record appended (lock held, room checked): its index */
static uint32_t append(sc_data* data, sc_data_type type, const uint8_t* bytes,
                       uint32_t length) {
  uint8_t head[SC_DATA_HEAD_BYTES];
  uint32_t index = data->next++;
  head[HEAD_TYPE] = (uint8_t)type;
  ft_write_little_endian32(head + HEAD_INDEX, index);
  ft_write_little_endian32(head + HEAD_LENGTH, length);
  /* from empty: the reader's time starts now */
  if(data->used == 0) touch(data);
  size_t tail = data->head + data->used;
  copy_in(data, tail, head, sizeof head);
  copy_in(data, tail + sizeof head, bytes, length);
  data->used += sizeof head + length;
  wake(data);
  return index;
}

int64_t sc_data_push(sc_data* data, uint32_t task, sc_data_type type,
                     const uint8_t* bytes, uint32_t length,
                     volatile int* abort) {
  if(length > SC_DATA_PAYLOAD_MAX) return -1;
  size_t needed = SC_DATA_HEAD_BYTES + (size_t)length;
  sc_lock_take(&data->lock);
  bool is_waiting = false;
  uint32_t waited_from = 0;
  for(;;) {
    if(data->task != task || data->is_failed || is_aborted(abort)) {
      sc_lock_give(&data->lock);
      return -1;
    }
    if(SC_DATA_RING_BYTES - data->used >= needed) break;
    if(is_reader_gone(data)) {
      /* no one reads: the task fails, its caller stops it */
      fail_locked(data, SC_DATA_NO_READER);
      data->is_unread = true;
      sc_data_unread_function* unread = data->unread;
      void* context = data->watch_context;
      sc_lock_give(&data->lock);
      if(unread != NULL) unread(context, task);
      return -1;
    }
    /* full: the scanner waits for the page */
    if(is_waiting == false) {
      is_waiting = true;
      waited_from = now(data);
    }
    sc_lock_wait(&data->lock, SC_DATA_WAIT_MS);
  }
  /* unsigned: right across the clock's wrap */
  if(is_waiting) count_stall(data, data->next, now(data) - waited_from);
  uint32_t index = append(data, type, bytes, length);
  sc_lock_give(&data->lock);
  return index;
}

int64_t sc_data_next_index(sc_data* data, uint32_t task) {
  sc_lock_take(&data->lock);
  int64_t next =
    data->task == task && data->is_failed == false ? (int64_t)data->next : -1;
  sc_lock_give(&data->lock);
  return next;
}

/* every record dropped, then one ERROR of text (lock held) */
static void fail_locked(sc_data* data, const char* text) {
  empty(data);
  size_t length = strlen(text);
  if(length > SC_DATA_PAYLOAD_MAX) length = SC_DATA_PAYLOAD_MAX;
  /* safe: length is at most SC_DATA_PAYLOAD_MAX */
  append(data, SC_DATA_ERROR, (const uint8_t*)text, (uint32_t)length);
  data->is_failed = true;
}

void sc_data_fail(sc_data* data, uint32_t task, const char* text) {
  sc_lock_take(&data->lock);
  /* not task's, or its "no reader" stays */
  if(data->task == task && data->is_unread == false) fail_locked(data, text);
  sc_lock_give(&data->lock);
}

/* frees the records below record (lock held) */
static void free_below(sc_data* data, uint32_t record) {
  if(record > data->next) record = data->next;
  while(data->first < record) {
    size_t bytes = record_bytes(data, data->head);
    data->head = wrap(data->head + bytes);
    data->used -= bytes;
    data->first++;
  }
  if(data->used == 0) {
    /* empty: the next record goes at the start */
    data->head = 0;
    data->seek_index = data->first;
    data->seek_offset = 0;
  } else if(data->seek_index < data->first) {
    data->seek_index = data->first;
    data->seek_offset = data->head;
  }
  wake(data);
}

bool sc_data_ack(sc_data* data, uint32_t task, uint32_t record) {
  sc_lock_take(&data->lock);
  bool is_own = data->task == task;
  if(is_own) {
    free_below(data, record);
    touch(data);
  }
  sc_lock_give(&data->lock);
  return is_own;
}

void sc_data_drop(sc_data* data) {
  sc_lock_take(&data->lock);
  if(data->is_scanning == false && data->task != 0) {
    data->task = 0;
    data->next = 0;
    data->is_failed = false;
    data->is_unread = false;
    empty(data);
    wake(data);
  }
  sc_lock_give(&data->lock);
}

uint32_t sc_data_attach(sc_data* data, uint32_t task, uint32_t from) {
  sc_lock_take(&data->lock);
  uint32_t reader = ++data->reader;
  if(data->task == task) free_below(data, from);
  wake(data);
  sc_lock_give(&data->lock);
  return reader;
}

/* the offset of record index, first <= index < next (lock held) */
static size_t find(sc_data* data, uint32_t index) {
  uint32_t at = data->first;
  size_t offset = data->head;
  if(data->seek_index >= data->first && data->seek_index <= index) {
    at = data->seek_index;
    offset = data->seek_offset;
  }
  for(; at < index; at++) offset = wrap(offset + record_bytes(data, offset));
  data->seek_index = index;
  data->seek_offset = offset;
  return offset;
}

sc_data_read_result sc_data_read(sc_data* data, uint32_t task, uint32_t reader,
                                 uint32_t* cursor, uint8_t* out,
                                 size_t capacity, size_t* length,
                                 uint32_t wait_ms) {
  *length = 0;
  sc_lock_take(&data->lock);
  bool has_waited = false;
  for(;;) {
    if(data->reader != reader) {
      sc_lock_give(&data->lock);
      return SC_DATA_REPLACED;
    }
    if(data->task == task) {
      if(*cursor < data->first) *cursor = data->first;
      if(*cursor < data->next) break;
    }
    if(has_waited || wait_ms == 0) {
      sc_data_read_result result =
        data->task == task ? SC_DATA_NOTHING : SC_DATA_ELSEWHERE;
      sc_lock_give(&data->lock);
      return result;
    }
    sc_lock_wait(&data->lock, wait_ms);
    has_waited = true;
  }
  size_t offset = find(data, *cursor);
  size_t bytes = record_bytes(data, offset);
  /* a record longer than out: its first part, the rest by parts */
  copy_out(data, offset, out, bytes < capacity ? bytes : capacity);
  *length = bytes;
  (*cursor)++;
  touch(data);
  sc_lock_give(&data->lock);
  return SC_DATA_GOT;
}

bool sc_data_read_part(sc_data* data, uint32_t task, uint32_t reader,
                       uint32_t index, size_t at, uint8_t* out, size_t n) {
  sc_lock_take(&data->lock);
  bool is_there = data->reader == reader &&
                  data->task == task &&
                  index >= data->first &&
                  index < data->next;
  if(is_there) {
    size_t offset = find(data, index);
    is_there =
      at <= record_bytes(data, offset) && n <= record_bytes(data, offset) - at;
    if(is_there) {
      copy_out(data, wrap(offset + at), out, n);
      touch(data);
    }
  }
  sc_lock_give(&data->lock);
  return is_there;
}
