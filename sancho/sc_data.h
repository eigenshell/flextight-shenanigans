/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_DATA_H
#define SC_DATA_H

/* The scan data of one task on its way to the page: a fixed ring of
 * records in RAM, never a file. The executor pushes each record as the
 * scanner gives it (sc_data_push); when the ring is full the push waits
 * for the page's ack, so the executor stops reading and the scanner
 * pauses. The page reads the records (sc_data_read) and acks them
 * (sc_data_ack), which frees them. Records not acked stay, so a page
 * that reconnects asks again from where it got to. One task owns the
 * ring at a time. No heap: the caller holds the struct (static storage).
 *
 * The wire, one record, little-endian, as stored here and as sent:
 *
 *   [u8 type][u32 index][u32 length][length bytes]
 *
 * index counts every record of the task from 0, one monotonic number
 * over all its scans (crop 0 the window, 1..8 the focus crops), so a
 * reconnect at from=n is exact. One scan's records, in order:
 *
 *   1 HEADER  text, "key=value\n" lines: crop, preset, ppi, px (pixels
 *             per line), x, lines (image lines expected), y, bin,
 *             blklen (bytes per line, px x 6), cal_lines (250), ccd,
 *             optic, lamp, image_base (the index of this scan's first
 *             IMAGE record)
 *   3 FAUL    the Faul Pixs table as the scanner sent it (the bytes
 *             the .raw.faul had); empty when its read failed
 *   2 CAL     one calibration line each, 250 (200 dark, 50 white)
 *   4 IMAGE   one image line each; its line number in the scan is
 *             index - image_base
 *   5 END     text "crop=K kept=N wanted=M": the scan is whole
 *
 * so HEADER is at i, FAUL at i + 1, CAL at i + 2 .. i + 251 and image
 * line 0 at image_base = i + 252. A scan that fails, or a task that is
 * stopped, drops every record not yet acked and sends
 *
 *   6 ERROR   text, the reason: the task leaves no data; the page
 *             deletes what it wrote of it
 *
 * Thread-safe: one lock, a leaf (nothing is called while it is held). */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "sc_thread.h"

/* the ring's bytes. The widest line: bin 1, 32 mm at 6300 ppi, 7937 px
 * x 6 = 47622 B (2 records fit); bin 2, 32 mm at 3150 ppi, 3969 px x 6
 * = 23814 B (5 fit). A full ring pauses the scanner (it waits, never
 * aborts), so two lines in flight do; the Pico has no room for more
 * (the Pico port, Part A). Fixed at build time; never grows. The Pico's
 * server firmware sets 96 KiB: two of the widest lines still fit, and
 * its TLS sessions take the rest (Part D). */
#ifndef SC_DATA_RING_BYTES
#define SC_DATA_RING_BYTES ((size_t)128 * 1024)
#endif
/* a record's head: type, index, length */
#define SC_DATA_HEAD_BYTES 9
/* a record's payload at its longest: a line of one ReadExt
 * (sc_window.c's MAX_LINE_BYTES) */
#define SC_DATA_PAYLOAD_MAX 60000
/* a whole record at its longest, the head included */
#define SC_DATA_RECORD_MAX (SC_DATA_HEAD_BYTES + SC_DATA_PAYLOAD_MAX)
/* a waiting push looks at the abort flag at least this often */
#define SC_DATA_WAIT_MS 250
/* a task whose records nobody reads or acks this long fails ("no
 * reader"): a push waiting for room, or the next task waiting for its
 * records, gives up. Longer than the page's retries (about 9 min) */
#define SC_DATA_READER_TIMEOUT_MS ((uint32_t)11 * 60 * 1000)
/* the ERROR of a task nobody read */
#define SC_DATA_NO_READER "no reader"

/* A record's type (the wire's u8). */
typedef enum {
  SC_DATA_HEADER = 1,
  SC_DATA_CAL = 2,
  SC_DATA_FAUL = 3,
  SC_DATA_IMAGE = 4,
  SC_DATA_END = 5,
  SC_DATA_ERROR = 6
} sc_data_type;

/* What sc_data_read found. */
typedef enum {
  /* one record copied out; the cursor moved past it */
  SC_DATA_GOT,
  /* nothing at or after the cursor yet (waited up to wait_ms) */
  SC_DATA_NOTHING,
  /* the ring holds no records of this task (not begun, or another
   * task's since) */
  SC_DATA_ELSEWHERE,
  /* a newer reader of the task took over (sc_data_attach) */
  SC_DATA_REPLACED
} sc_data_read_result;

/* ms from a monotonic clock (io_now_ms); differences wrap safely */
typedef uint32_t sc_data_clock_function(void* context);

/* The push of task gave up for want of a reader (no lock held): the
 * caller stops the task as its Stop would. */
typedef void sc_data_unread_function(void* context, uint32_t task);

/* the longest waits sc_data_stalls keeps, in order */
#define SC_DATA_STALLS_KEPT 16
/* a wait shorter than this isn't kept one by one (it is counted) */
#define SC_DATA_STALL_KEEP_MS 100

/* One wait of the scanner on a full ring: the record it waited to push
 * and for how long. */
typedef struct sc_data_stall {
  uint32_t record;
  uint32_t ms;
} sc_data_stall;

/* The scanner's waits on a full ring during one scan: every wait
 * counted, the first SC_DATA_STALLS_KEPT of at least
 * SC_DATA_STALL_KEEP_MS kept, for the log. */
typedef struct sc_data_stalls {
  uint32_t count;
  uint32_t total_ms;
  uint32_t longest_ms;
  uint32_t kept_count;
  sc_data_stall kept[SC_DATA_STALLS_KEPT];
} sc_data_stalls;

/* Called with the lock held at every change a reader waits on (from
 * any thread): it may only signal (a byte down a pipe, a flag), never
 * call back in. */
#ifndef SC_WAKE_FUNCTION
#define SC_WAKE_FUNCTION
typedef void sc_wake_function(void* context);
#endif

typedef struct sc_data {
  /* guards everything below */
  sc_lock lock;
  /* the task the records belong to; 0: none */
  uint32_t task;
  /* the oldest record kept, and the next one's index */
  uint32_t first, next;
  /* the oldest record's byte offset, and the bytes in use */
  size_t head, used;
  /* the task's data was dropped (ERROR sent): a next task may take the
   * ring at once */
  bool is_failed;
  /* the task failed for want of a reader: its ERROR stays (a later
   * sc_data_fail keeps it) */
  bool is_unread;
  /* a scan is pushing (sc_data_begin to sc_data_close): sc_data_drop
   * leaves the ring alone */
  bool is_scanning;
  /* counts the readers (sc_data_attach): only the newest reads */
  uint32_t reader;
  /* the last record looked up: its index and offset (a reader reads
   * in order, so the next lookup starts here) */
  uint32_t seek_index;
  size_t seek_offset;
  /* the last read progress: a record read, an ack, or the ring taken
   * or filled from empty (now_ms) */
  uint32_t progress_ms;
  /* the clock (NULL: io_now_ms), who hears of an unread task (NULL:
   * none), and their context (sc_data_watch) */
  sc_data_clock_function* now_ms;
  sc_data_unread_function* unread;
  void* watch_context;
  /* the scanner's waits on a full ring since the scan began */
  sc_data_stalls stalls;
  /* the records */
  uint8_t bytes[SC_DATA_RING_BYTES];
  /* told of each change a reader waits on (NULL: no one) */
  sc_wake_function* wake;
  void* wake_context;
} sc_data;

/* The waits of the scan since its sc_data_begin (for the log). */
sc_data_stalls sc_data_get_stalls(sc_data* data);

/* An empty ring. */
void sc_data_init(sc_data* data);

/* The clock the reader timeout runs on (NULL: io_now_ms) and who hears
 * of a push that gave up on it (NULL: none); context goes to both.
 * Before the ring is used. */
void sc_data_watch(sc_data* data, sc_data_clock_function* now_ms,
                   sc_data_unread_function* unread, void* context);

/* Frees what sc_data_init took. */
void sc_data_destroy(sc_data* data);

/* wake told of each record pushed, acked or dropped, from now on */
void sc_data_set_wake(sc_data* data, sc_wake_function* wake, void* context);

/* The executor, before each scan of task: the ring becomes task's. When
 * it holds another task's records the page has not acked, waits for
 * them to be acked (the page is still saving them), unless that task
 * failed. Nothing read or acked of them for SC_DATA_READER_TIMEOUT_MS:
 * that task fails (SC_DATA_NO_READER) and task goes on. 0, or -1 when
 * *abort was set meanwhile (NULL: never). */
int32_t sc_data_begin(sc_data* data, uint32_t task, volatile int* abort);

/* The executor, after each scan of task: the scan stopped pushing. */
void sc_data_close(sc_data* data, uint32_t task);

/* One record of task at the end of the ring, waiting while there is no
 * room (the page has not acked). Nothing read or acked for
 * SC_DATA_READER_TIMEOUT_MS meanwhile: task fails (SC_DATA_NO_READER),
 * the unread function hears of it. Returns its index, or -1: *abort
 * was set, the ring is no longer task's (dropped), task failed, or
 * length is over SC_DATA_PAYLOAD_MAX. */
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

/* Frees task's records with an index below record (past the newest:
 * all of them). true when the ring is task's. */
bool sc_data_ack(sc_data* data, uint32_t task, uint32_t record);

/* Empties the ring, unless a scan is pushing into it (the watchdog:
 * the controller is gone). */
void sc_data_drop(sc_data* data);

/* A new reader of task: older readers get SC_DATA_REPLACED from now on;
 * records below from are freed (the page has them). Returns the
 * reader's number for sc_data_read. */
uint32_t sc_data_attach(sc_data* data, uint32_t task, uint32_t from);

/* The record of task at *cursor (one below the oldest kept: the
 * oldest), waiting up to wait_ms for one: its bytes into *length, as
 * many as fit copied into out (capacity), the rest for
 * sc_data_read_part (its index is *cursor - 1 after). *cursor moves
 * past it. */
sc_data_read_result sc_data_read(sc_data* data, uint32_t task, uint32_t reader,
                                 uint32_t* cursor, uint8_t* out,
                                 size_t capacity, size_t* length,
                                 uint32_t wait_ms);

/* Bytes at .. at + n - 1 of task's record index (one sc_data_read gave
 * this reader) into out. false: nothing copied, the record is no longer
 * there (dropped, acked, the ring another task's) or a newer reader
 * took over, or the bytes are past its end. */
bool sc_data_read_part(sc_data* data, uint32_t task, uint32_t reader,
                       uint32_t index, size_t at, uint8_t* out, size_t n);

#endif
