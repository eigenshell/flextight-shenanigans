/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_QUEUE_H
#define SC_QUEUE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ft_focus.h"
#include "ft_holder.h"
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
#define SC_FOCUS_CROPS_IN_ALL_MAX 12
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
  char holder[FT_HOLDER_ID_MAX];
  sc_task_then then;
  bool is_single_pass;
  uint32_t client_keeps_calibrations_from_task_or_0;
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
  SC_STEP_QUEUED_CALL,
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
typedef sc_window_outcome sc_focus_reader(void* context,
                                          const sc_window* window,
                                          int32_t focus_y_um, uint32_t hold_ms,
                                          const sc_task_context* task,
                                          sc_scan_result* result);
typedef int32_t sc_parker(void* context, const sc_message_target* message);
typedef struct sc_queue_scanner {
  void* context;
  sc_window_scanner* scan_window;
  sc_preview_scanner* scan_preview;
  sc_focus_reader* read_focus_and_hold;
  sc_parker* park;
} sc_queue_scanner;

typedef int32_t sc_output_open(void* context, uint32_t id, const sc_task* task,
                               uint32_t crop, sc_scan_sinks* sinks);
typedef enum {
  SC_OUTPUT_KEPT,
  SC_OUTPUT_DROPPED_THE_PAGE_FELL_BEHIND
} sc_output_kept;
typedef sc_output_kept sc_output_close(void* context, uint32_t id,
                                       const sc_task* task, uint32_t crop,
                                       const sc_scan_result* result, bool keep);
typedef void sc_output_discard(void* context, uint32_t id);
typedef void sc_task_progress(void* context, uint32_t id,
                              const ft_progress* event);
typedef struct sc_queue_outputs {
  void* context;
  sc_output_open* open;
  sc_output_close* close;
  sc_output_discard* discard;
  sc_task_progress* progress;
} sc_queue_outputs;

typedef void sc_queued_call(void* context);

typedef struct sc_queue_config {
  void (*changed)(void* context);
  void* changed_context;
  const ft_lens* lens;
  int32_t lamp;
  uint32_t first_hold_ms;
  sc_queue_outputs outputs;
  sc_queue_scanner scanner;
  sc_ledger* ledger;
  sc_clock_function* monotonic_ms_or_null;
  void* clock_context;
  sc_message_target message;
} sc_queue_config;

typedef enum { SC_PHASE_NONE, SC_PHASE_SWEEP, SC_PHASE_WINDOW } sc_task_phase;

typedef struct sc_queue_slot {
  bool is_used;
  uint32_t id;
  sc_task task;
  sc_task_state state;
  sc_end_reason reason;
  sc_task_phase phase;
  uint32_t crops_done;
  bool is_window_whole;
  bool is_delete_asked;
  bool has_run;
  bool is_parked_whatever_then;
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
  int64_t pending_sweep_offsets[SC_FOCUS_CROPS_MAX];
  uint32_t pending_sweep_count;
  int64_t window_focus_offset;
  uint32_t waiting_since_ms;
  uint32_t next_id;
  uint64_t revision;
  uint64_t ended_count;
  sc_atomic_flag abort;
  bool is_end_job_asked;
  bool is_change_untold;
  uint32_t next_job_first_id;
  sc_queue_strip strips[SC_QUEUE_STRIPS];
  bool is_holding;
  bool is_holding_for_a_single_pass;
  uint32_t hold_since_ms;
  bool needs_park;
  bool is_park_failed;
  uint32_t park_tried_ms;
  bool is_thread_running, is_stop_asked;
  sc_thread thread;
  sc_queued_call* posted_call;
  void* posted_call_context;
  ft_lens lens_for_the_next_task;
  ft_lens lens_of_the_running_task;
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

void sc_queue_change_lens(sc_queue* queue, const ft_lens* lens);

bool sc_queue_post_call(sc_queue* queue, sc_queued_call* function,
                        void* context);

sc_step_result sc_queue_step(sc_queue* queue);

int32_t sc_queue_start(sc_queue* queue);

int32_t sc_queue_stop(sc_queue* queue);

#endif
