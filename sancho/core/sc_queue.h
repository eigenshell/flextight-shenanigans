/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_QUEUE_H
#define SC_QUEUE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ft_focus.h"
#include "ft_progress.h"
#include "sancho.h"
#include "sc_ledger.h"
#include "sc_run.h"
#include "sc_task.h"
#include "sc_thread.h"
#include "sc_window.h"

#define SC_QUEUE_SLOTS 32
#define SC_QUEUE_STRIPS 8
#define SC_QUEUE_HOLD_MS 30000
#define SC_FOCUS_ANSWER_MS 30000
#define SC_FOCUS_CROPS_MAX 8
#define SC_QUEUE_SCAN_HOLD_MS 3000
#define SC_QUEUE_PARK_RETRY_MS 5000
#define SC_QUEUE_EXECUTOR_RECHECK_MS 250
#define SC_TASK_FRAMES_TEXT_BYTES 64
#define SC_REASON_TEXT_BYTES 256
#define SC_NO_TASK 0
#define SC_QUEUE_WINDOW_CROP 0

typedef enum { SC_THEN_WAIT, SC_THEN_HOME } sc_task_then;

typedef enum { SC_FOCUS_NONE, SC_FOCUS_OFFSET, SC_FOCUS_SWEEP } sc_focus_form;

typedef struct sc_focus {
  sc_focus_form form;
  int64_t offset_from_curve_steps;
  int64_t sweep[SC_FOCUS_CROPS_MAX];
  uint32_t sweep_count;
  int32_t crop_x_um, crop_y_um, crop_w_um, crop_h_um;
} sc_focus;

typedef struct sc_task {
  char strip_label[SC_TASK_NAME_MAX];
  sc_task_kind kind;
  char name[SC_TASK_NAME_MAX];
  sc_window window;
  sc_focus focus;
  char frames[SC_TASK_FRAMES_TEXT_BYTES];
  sc_task_then then;
} sc_task;

typedef struct sc_task_status {
  uint32_t id;
  char strip_label[SC_TASK_NAME_MAX];
  char name[SC_TASK_NAME_MAX];
  char frames[SC_TASK_FRAMES_TEXT_BYTES];
  sc_task_kind kind;
  sc_task_state state;
  char reason[SC_REASON_TEXT_BYTES];
  uint32_t crops_done;
} sc_task_status;

typedef struct sc_queue_status {
  uint64_t revision;
  bool is_park_failed;
} sc_queue_status;

typedef enum {
  SC_ADD_QUEUED,
  SC_ADD_MALFORMED_FIELD,
  SC_ADD_UNSAFE_WINDOW,
  SC_ADD_NAME_EXISTS,
  SC_ADD_FULL
} sc_add_result;

typedef enum {
  SC_ANSWER_ACCEPTED,
  SC_ANSWER_NO_SUCH_TASK,
  SC_ANSWER_NOT_WAITING,
  SC_ANSWER_MALFORMED,
  SC_ANSWER_TOO_MANY_CROPS,
  SC_ANSWER_UNSAFE_OFFSET
} sc_answer_result;

typedef enum {
  SC_DELETE_DROPPED,
  SC_DELETE_STOPPING,
  SC_DELETE_NO_SUCH_TASK
} sc_delete_result;

typedef enum {
  SC_STEP_IDLE,
  SC_STEP_RAN,
  SC_STEP_WAITING,
  SC_STEP_HOLDING,
  SC_STEP_PARKED,
  SC_STEP_ENDED_JOB,
  SC_STEP_JOB,
  SC_STEP_PARK_FAILED
} sc_step_result;

typedef uint32_t sc_clock_function(void* context);

typedef sc_window_outcome sc_window_scanner(
  void* context, const sc_window* window, int64_t keep_lines, uint32_t hold_ms,
  const sc_task_context* task, sc_scan_result* result);
typedef sc_window_outcome sc_preview_scanner(void* context, int64_t keep_lines,
                                             uint32_t hold_ms,
                                             const sc_task_context* task,
                                             sc_scan_result* result);
typedef int32_t sc_parker(void* context, sc_message_function* message);
typedef struct sc_queue_scanner {
  void* context;
  sc_window_scanner* scan_window_or_null;
  sc_preview_scanner* scan_preview_or_null;
  sc_parker* park_or_null;
} sc_queue_scanner;

typedef int32_t sc_output_open(void* context, uint32_t id, const sc_task* task,
                               uint32_t crop, sc_scan_sinks* sinks);
typedef void sc_output_close(void* context, uint32_t id, const sc_task* task,
                             uint32_t crop, const sc_scan_result* result,
                             bool keep);
/* An aborted task (deleted while running or waiting, a job ended, or
 * the queue stopped): delete every output it wrote. Called with the
 * queue's lock held: it must not call any sc_queue_* function (the lock
 * does not nest: that deadlocks), and must not block for long (every
 * HTTP request waits for the lock meanwhile). */
typedef void sc_output_discard(void* context, uint32_t id, const sc_task* task);
typedef void sc_task_progress(void* context, uint32_t id,
                              const ft_progress* event);
typedef struct sc_queue_outputs {
  void* context;
  sc_output_open* open;
  sc_output_close* close;
  sc_output_discard* discard;
  sc_task_progress* progress;
} sc_queue_outputs;

typedef void sc_queue_job_function(void* context);

typedef struct sc_queue_config {
  /* told of each change (the revision moved), with the queue's lock
   * held: it may only signal (a byte down a pipe), never call back in;
   * NULL: no one */
  void (*changed)(void* context);
  void* changed_context;
  const ft_lens* lens;
  int32_t lamp;
  uint32_t first_hold_ms;
  sc_queue_outputs outputs;
  sc_queue_scanner scanner;
  /* where each ended task that ran gets its record; NULL: no ledger.
   * Added to with the queue's lock held (the ledger's own lock after
   * it) */
  sc_ledger* ledger;
  sc_clock_function* monotonic_ms_or_null;
  void* clock_context;
  sc_message_function* message;
} sc_queue_config;

typedef enum { SC_PHASE_NONE, SC_PHASE_SWEEP, SC_PHASE_WINDOW } sc_task_phase;

typedef struct sc_queue_slot {
  bool is_used;
  uint32_t id;
  sc_task task;
  sc_task_state state;
  sc_end_reason reason;
  sc_task_phase phase;
  int64_t pending_sweep_offsets[SC_FOCUS_CROPS_MAX];
  uint32_t pending_sweep_count;
  uint32_t crops_done;
  int64_t window_focus_offset;
  bool is_window_whole;
  uint32_t waiting_since_ms;
  bool is_delete_asked;
  bool has_run;
  uint64_t ended_order;
} sc_queue_slot;

typedef struct sc_queue_strip {
  bool is_used;
  char name[SC_TASK_NAME_MAX];
  uint32_t task_count;
} sc_queue_strip;

typedef struct sc_queue {
  sc_queue_config config;
  sc_queue_slot slots[SC_QUEUE_SLOTS];
  uint32_t next_id;
  uint64_t revision;
  uint64_t ended_count;
  /* the running scan's abort flag (sc_task_context.abort_flag_or_null). One
   * writer at a time, under the lock: set to 1 while a task runs (delete, end
   * of job, stop), cleared only by the executor before a task starts. The scan
   * reads it through *abort without the lock, by design: the same volatile-int
   * contract as ft's signal-set g_abort (C99, no stdatomic, cl builds it) */
  volatile int abort;
  bool is_end_job_asked;
  uint32_t next_job_first_id;
  sc_queue_strip strips[SC_QUEUE_STRIPS];
  bool is_holding;
  uint32_t hold_since_ms;
  bool needs_park;
  bool is_park_failed;
  uint32_t park_tried_ms;
  bool is_thread_running, is_stop_asked;
  sc_thread thread;
  sc_queue_job_function* posted_job;
  void* posted_job_context;
  sc_lock lock;
} sc_queue;

void sc_queue_init(sc_queue* queue, const sc_queue_config* config);

void sc_queue_destroy(sc_queue* stopped_queue);

sc_add_result sc_queue_add(sc_queue* queue, const sc_task* task, uint32_t* id,
                           char reason[SC_REASON_TEXT_BYTES]);

sc_answer_result sc_queue_answer_focus(sc_queue* queue, uint32_t id,
                                       const sc_focus* answer,
                                       char reason[SC_REASON_TEXT_BYTES]);

sc_delete_result sc_queue_delete(sc_queue* queue, uint32_t id);

uint32_t sc_queue_clear_queued(sc_queue* queue);

/* Ends the job (the controller gone, or a forced claim): the executor
 * aborts the running or waiting task and discards its outputs (its
 * ledger record added), stops every queued one, then parks. Finished
 * outputs stay. The job is the tasks added before this call: one added
 * after it, before the executor got to it, starts the next job and
 * stays queued. discard and the ledger run with the queue's lock held:
 * they must not call sc_queue_* themselves. */
void sc_queue_end_job(sc_queue* queue);

bool sc_queue_has_job(sc_queue* queue);

uint32_t sc_queue_snapshot(sc_queue* queue,
                           sc_task_status tasks[SC_QUEUE_SLOTS],
                           sc_queue_status* status_or_null);

bool sc_queue_status_after(sc_queue* queue, uint32_t after_id,
                           sc_task_status* task_or_null,
                           sc_queue_status* status_or_null);

uint64_t sc_queue_wait_for_change(sc_queue* queue, uint64_t since_revision,
                                  uint32_t timeout_ms);

bool sc_queue_post_job(sc_queue* queue, sc_queue_job_function* function,
                       void* context);

sc_step_result sc_queue_step(sc_queue* queue);

int32_t sc_queue_start(sc_queue* queue);

int32_t sc_queue_stop(sc_queue* queue);

#endif
