/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_DATA_H
#define SC_DATA_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "sc_thread.h"

#ifndef SC_DATA_RING_BYTES
#define SC_DATA_RING_BYTES ((size_t)128 * 1024)
#endif
#define SC_DATA_HEAD_BYTES 9
#define SC_DATA_PAYLOAD_MAX 60000
#define SC_DATA_RECORD_MAX (SC_DATA_HEAD_BYTES + SC_DATA_PAYLOAD_MAX)
#define SC_DATA_ABORT_POLL_MS 250
/* a task whose records nobody reads or acks this long fails ("no
 * reader"): a push waiting for room, or the next task waiting for its
 * records, gives up. Longer than the page's retries (about 9 min) */
#define SC_DATA_READER_TIMEOUT_MS ((uint32_t)11 * 60 * 1000)
#define SC_DATA_NO_READER "no reader"
#define SC_DATA_NO_TASK 0

typedef enum {
  SC_DATA_HEADER = 1,
  SC_DATA_CAL = 2,
  SC_DATA_FAUL = 3,
  SC_DATA_IMAGE = 4,
  SC_DATA_END = 5,
  SC_DATA_ERROR = 6
} sc_data_type;

typedef enum {
  SC_DATA_GOT,
  SC_DATA_NOTHING,
  SC_DATA_ELSEWHERE,
  SC_DATA_REPLACED
} sc_data_read_result;

typedef uint32_t sc_data_clock_function(void* context);

typedef void sc_data_unread_function(void* context,
                                     uint32_t task_to_stop_as_its_stop_would);

#define SC_DATA_STALLS_KEPT 16
#define SC_DATA_STALL_KEEP_MS 100

typedef struct sc_data_stall {
  uint32_t record;
  uint32_t ms;
} sc_data_stall;

typedef struct sc_data_stalls {
  uint32_t count;
  uint32_t total_ms;
  uint32_t longest_ms;
  uint32_t kept_count;
  sc_data_stall kept[SC_DATA_STALLS_KEPT];
} sc_data_stalls;

/* Called with the lock held, from any thread, at every change a reader
 * waits on. */
#ifndef SC_WAKE_FUNCTION
#define SC_WAKE_FUNCTION
typedef void sc_signal_only_wake_function(void* context);
#endif

typedef struct sc_data {
  sc_lock lock;
  uint32_t task;
  uint32_t first_index, next_index;
  size_t head_offset, used_bytes;
  bool is_failed;
  bool is_unread;
  bool is_scanning;
  uint32_t newest_reader;
  uint32_t seek_index;
  size_t seek_offset;
  uint32_t last_progress_ms;
  sc_data_clock_function* now_ms;
  sc_data_unread_function* unread;
  void* watch_context;
  sc_data_stalls stalls;
  uint8_t bytes[SC_DATA_RING_BYTES];
  sc_signal_only_wake_function* wake;
  void* wake_context;
} sc_data;

sc_data_stalls sc_data_get_stalls(sc_data* data);

void sc_data_init(sc_data* data);

void sc_data_watch(sc_data* data,
                   sc_data_clock_function* now_ms_or_null_for_monotonic,
                   sc_data_unread_function* unread_or_null,
                   void* context_for_both);

void sc_data_destroy(sc_data* data);

void sc_data_set_wake(sc_data* data, sc_signal_only_wake_function* wake,
                      void* context);

int32_t sc_data_begin(sc_data* data, uint32_t task, volatile int* abort);

void sc_data_close(sc_data* data, uint32_t task);

int64_t sc_data_push(sc_data* data, uint32_t task, sc_data_type type,
                     const uint8_t* bytes, uint32_t length,
                     volatile int* abort);

/* task leaves no data: every record dropped, then one ERROR of text
 * (cut to fit); a task failed for want of a reader keeps its
 * SC_DATA_NO_READER. Never waits (the ring is empty then): safe under the
 * queue's lock. Nothing when the ring is not task's. */
void sc_data_fail(sc_data* data, uint32_t task, const char* text);

/* The index the next record of task will take, or -1 when the ring is
 * not task's. Only the one pusher (the executor) may rely on it. */
int64_t sc_data_next_index(sc_data* data, uint32_t task);

bool sc_data_ack(sc_data* data, uint32_t task, uint32_t free_below_record);

void sc_data_drop(sc_data* data);

uint32_t sc_data_attach(sc_data* data, uint32_t task, uint32_t from_record);

sc_data_read_result sc_data_read(sc_data* data, uint32_t task, uint32_t reader,
                                 uint32_t* cursor, uint8_t* out,
                                 size_t out_capacity, size_t* record_bytes,
                                 uint32_t wait_ms);

bool sc_data_read_part(sc_data* data, uint32_t task, uint32_t reader,
                       uint32_t record_index, size_t at, uint8_t* out,
                       size_t n);

#endif
