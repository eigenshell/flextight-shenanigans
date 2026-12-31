/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "sc_queue.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "ft_label.h"
#include "io_scsi.h"
#include "sc_internal.h"

#define FIRST_SWEEP_CROP 1

static void drop_trailing_newline(char* text) {
  size_t length = strlen(text);
  if(length > 0 && text[length - 1] == '\n') text[length - 1] = 0;
}

static void keep_refusal(void* reason, sc_message_stream stream,
                         const char* text) {
  if(stream != SC_MESSAGE_ERROR) return;
  snprintf(reason, SC_REASON_TEXT_BYTES, "%s", text);
  drop_trailing_newline(reason);
}

static uint32_t read_clock(const sc_queue* queue) {
  if(queue->config.monotonic_ms_or_null == NULL) return io_monotonic_ms();
  return queue->config.monotonic_ms_or_null(queue->config.clock_context);
}

static void say_reason(char reason[SC_REASON_TEXT_BYTES], const char* text) {
  snprintf(reason, SC_REASON_TEXT_BYTES, "%s", text);
}

static bool is_frames_ok(const char frames[SC_TASK_FRAMES_TEXT_BYTES]) {
  if(memchr(frames, 0, SC_TASK_FRAMES_TEXT_BYTES) == NULL) return false;
  for(const char* at = frames; *at != 0; at++) {
    bool is_digit = *at >= '0' && *at <= '9';
    if(is_digit == false && *at != ',' && *at != ' ') return false;
  }
  return true;
}

static sc_window window_at_offset(const sc_task* task, int64_t offset) {
  sc_window window = task->window;
  window.focus_offset = offset;
  return window;
}

static sc_window crop_at_stock_exposure_at_offset(const sc_task* task,
                                                  int64_t offset) {
  sc_window window = task->window;
  window.x_um = task->focus.crop_x_um;
  window.y_um = task->focus.crop_y_um;
  window.w_um = task->focus.crop_w_um;
  window.h_um = task->focus.crop_h_um;
  window.focus_offset = offset;
  window.exposure_x100_or_0_for_stock = 0;
  return window;
}

static sc_window sweep_window_at_offset(const sc_task* task, int64_t offset) {
  return task->is_single_pass ? window_at_offset(task, offset)
                              : crop_at_stock_exposure_at_offset(task, offset);
}

static int64_t get_focus_y_um(const sc_focus* focus) {
  return (int64_t)focus->crop_y_um + focus->crop_h_um / 2;
}

static bool is_focus_place_ok(const sc_task* task) {
  int64_t into_the_window_um = get_focus_y_um(&task->focus) - task->window.y_um;
  return into_the_window_um >= 0 && into_the_window_um < task->window.h_um;
}

static bool is_holder_ok(const sc_task* task) {
  const char* holder = task->holder;
  if(memchr(holder, 0, sizeof task->holder) == NULL || holder[0] == 0) {
    return false;
  }
  return task->kind == SC_TASK_PREVIEW || strcmp(holder, FT_HOLDER_AUTO) != 0;
}

static bool is_window_safe_on(const ft_lens* lens, const sc_task* task,
                              const sc_window* window,
                              char reason[SC_REASON_TEXT_BYTES]) {
  sc_window_fields fields;
  sc_message_target refusal = {keep_refusal, reason};
  reason[0] = 0;
  const ft_holder* holder = ft_find_holder(task->holder);
  if(holder == NULL) return true;
  const ft_lens* own = sc_get_lens_of_the_connected_scanner(lens, NULL);
  if(sc_plan_window(window, own, holder, &fields, &refusal) == 0) {
    reason[0] = 0;
    return true;
  }
  return false;
}

static sc_add_result check_fields(const sc_task* task,
                                  char reason[SC_REASON_TEXT_BYTES]) {
  const char* bad = NULL;
  if(sc_is_name_ok(task->strip_label) == false) bad = "bad strip";
  if(bad == NULL && sc_is_name_ok(task->name) == false) bad = "bad name";
  if(bad == NULL && is_frames_ok(task->frames) == false) bad = "bad frames";
  if(bad == NULL && is_holder_ok(task) == false) bad = "bad holder";
  if(bad == NULL && task->then != SC_THEN_WAIT && task->then != SC_THEN_HOME) {
    bad = "bad then";
  }
  if(bad == NULL &&
     task->kind != SC_TASK_PREVIEW &&
     task->kind != SC_TASK_SCAN) {
    bad = "bad kind";
  }
  if(bad == NULL) {
    const sc_focus* focus = &task->focus;
    bool is_sweep_ok =
      focus->form == SC_FOCUS_SWEEP &&
      focus->sweep_count >= 1 &&
      focus->sweep_count <= SC_FOCUS_CROPS_MAX &&
      (task->is_single_pass == false || is_focus_place_ok(task));
    switch(task->kind) {
      case SC_TASK_PREVIEW:
        if(focus->form != SC_FOCUS_NONE) bad = "bad focus";
        break;
      case SC_TASK_SCAN:
        if(focus->form != SC_FOCUS_OFFSET && is_sweep_ok == false) {
          bad = "bad focus";
        }
        break;
    }
  }
  if(bad == NULL) return SC_ADD_QUEUED;
  say_reason(reason, bad);
  return SC_ADD_MALFORMED_FIELD;
}

static bool is_task_safe_on(const ft_lens* lens, const sc_task* task,
                            char reason[SC_REASON_TEXT_BYTES]) {
  if(task->kind == SC_TASK_PREVIEW) return true;
  const sc_focus* focus = &task->focus;
  if(focus->form == SC_FOCUS_OFFSET) {
    sc_window window = window_at_offset(task, focus->offset_from_curve_steps);
    return is_window_safe_on(lens, task, &window, reason);
  }
  sc_window window = window_at_offset(task, 0);
  if(is_window_safe_on(lens, task, &window, reason) == false) return false;
  for(uint32_t index = 0; index < focus->sweep_count; index++) {
    sc_window crop = sweep_window_at_offset(task, focus->sweep[index]);
    if(is_window_safe_on(lens, task, &crop, reason) == false) return false;
  }
  return true;
}

static sc_queue_slot* find_slot_locked(sc_queue* queue, uint32_t id) {
  for(uint32_t index = 0; index < SC_QUEUE_SLOTS; index++) {
    sc_queue_slot* slot = &queue->slots[index];
    if(slot->is_used && slot->id == id) return slot;
  }
  return NULL;
}

static sc_queue_slot* find_oldest_unended_locked(sc_queue* queue) {
  sc_queue_slot* head = NULL;
  for(uint32_t index = 0; index < SC_QUEUE_SLOTS; index++) {
    sc_queue_slot* slot = &queue->slots[index];
    if(slot->is_used == false || sc_task_is_ended(slot->state)) continue;
    if(head == NULL || slot->id < head->id) head = slot;
  }
  return head;
}

static sc_queue_slot* find_free_or_oldest_ended_slot_locked(sc_queue* queue) {
  sc_queue_slot* oldest = NULL;
  for(uint32_t index = 0; index < SC_QUEUE_SLOTS; index++) {
    sc_queue_slot* slot = &queue->slots[index];
    if(slot->is_used == false) return slot;
    if(sc_task_is_ended(slot->state) &&
       (oldest == NULL || slot->ended_order < oldest->ended_order)) {
      oldest = slot;
    }
  }
  return oldest;
}

static void note_change_locked(sc_queue* queue) {
  queue->revision++;
  queue->is_change_untold = true;
  sc_lock_wake(&queue->lock);
}

typedef struct untold_hooks {
  uint32_t discard_ids[SC_QUEUE_SLOTS];
  uint32_t discard_count;
  sc_ledger_record records[SC_QUEUE_SLOTS];
  uint32_t record_count;
} untold_hooks;

static void clear_hooks(untold_hooks* hooks) {
  hooks->discard_count = 0;
  hooks->record_count = 0;
}

static void note_discard_locked(untold_hooks* hooks,
                                const sc_queue_slot* slot) {
  hooks->discard_ids[hooks->discard_count] = slot->id;
  hooks->discard_count++;
}

static void give_lock_then_tell(sc_queue* queue,
                                const untold_hooks* hooks_or_null) {
  bool is_changed = queue->is_change_untold;
  queue->is_change_untold = false;
  sc_lock_give(&queue->lock);
  const sc_queue_config* config = &queue->config;
  if(hooks_or_null != NULL) {
    for(uint32_t index = 0; index < hooks_or_null->discard_count; index++) {
      config->outputs.discard(config->outputs.context,
                              hooks_or_null->discard_ids[index]);
    }
    for(uint32_t index = 0; index < hooks_or_null->record_count; index++) {
      sc_ledger_add(config->ledger, &hooks_or_null->records[index]);
    }
  }
  if(is_changed && config->changed != NULL) {
    config->changed(config->changed_context);
  }
}

static bool has_job_locked(const sc_queue* queue) {
  for(uint32_t index = 0; index < SC_QUEUE_SLOTS; index++) {
    const sc_queue_slot* slot = &queue->slots[index];
    if(slot->is_used && sc_task_is_ended(slot->state) == false) return true;
  }
  return false;
}

static void forget_job_if_empty_locked(sc_queue* queue) {
  if(has_job_locked(queue)) return;
  memset(queue->strips, 0, sizeof queue->strips);
}

static sc_queue_strip* find_strip_locked(sc_queue* queue, const char* strip) {
  for(uint32_t index = 0; index < SC_QUEUE_STRIPS; index++) {
    sc_queue_strip* entry = &queue->strips[index];
    if(entry->is_used && strcmp(entry->name, strip) == 0) return entry;
  }
  return NULL;
}

static sc_queue_strip* find_or_take_strip_locked(sc_queue* queue,
                                                 const char* strip) {
  sc_queue_strip* entry = find_strip_locked(queue, strip);
  if(entry != NULL) return entry;
  for(uint32_t index = 0; index < SC_QUEUE_STRIPS; index++) {
    entry = &queue->strips[index];
    if(entry->is_used) continue;
    memset(entry, 0, sizeof *entry);
    entry->is_used = true;
    snprintf(entry->name, sizeof entry->name, "%s", strip);
    return entry;
  }
  return NULL;
}

static void drop_from_strip_locked(sc_queue* queue, const sc_queue_slot* slot) {
  sc_queue_strip* entry = find_strip_locked(queue, slot->task.strip_label);
  if(entry == NULL || entry->task_count == 0) return;
  entry->task_count--;
  if(entry->task_count == 0) entry->is_used = false;
}

static void end_slot_locked(sc_queue* queue, sc_queue_slot* slot,
                            sc_task_state state, sc_end_reason reason) {
  slot->state = state;
  slot->reason = reason;
  slot->phase = SC_PHASE_NONE;
  queue->ended_count++;
  slot->ended_order = queue->ended_count;
  note_change_locked(queue);
}

static uint16_t get_first_frame_or_0(
  const char frames[SC_TASK_FRAMES_TEXT_BYTES]) {
  const char* at = frames;
  while(*at == ' ' || *at == ',') at++;
  uint32_t frame = 0;
  for(; *at >= '0' && *at <= '9'; at++) {
    uint32_t digit_0_to_9 = (uint32_t)(*at - '0');
    frame = frame * 10 + digit_0_to_9;
    if(frame > UINT16_MAX) return 0;
  }
  uint32_t frame_at_most_uint16_max = frame;
  return (uint16_t)frame_at_most_uint16_max;
}

static void note_ledger_record_locked(const sc_queue* queue,
                                      const sc_queue_slot* slot,
                                      untold_hooks* hooks) {
  if(queue->config.ledger == NULL || slot->has_run == false) return;
  sc_ledger_record* record = &hooks->records[hooks->record_count];
  hooks->record_count++;
  memset(record, 0, sizeof *record);
  record->strip_label_hash =
    ft_hash_label(slot->task.strip_label, strlen(slot->task.strip_label));
  record->task_id = slot->id;
  record->first_frame_or_0 = get_first_frame_or_0(slot->task.frames);
  record->task_kind = (uint8_t)slot->task.kind;
  record->end_state = (uint8_t)slot->state;
  record->end_reason = (uint8_t)slot->reason;
  record->flags = slot->is_window_whole ? SC_LEDGER_FLAG_ENDED_WHOLE : 0;
}

static bool is_park_due_locked(const sc_queue* queue) {
  if(queue->is_park_failed == false) return true;
  return read_clock(queue) - queue->park_tried_ms >= SC_QUEUE_PARK_RETRY_MS;
}

static int32_t park(sc_queue* queue) {
  sc_lock_take(&queue->lock);
  queue->is_holding = false;
  bool is_due = is_park_due_locked(queue);
  give_lock_then_tell(queue, NULL);
  if(is_due == false) return -1;
  const sc_queue_scanner* scanner = &queue->config.scanner;
  int32_t parked = scanner->park(scanner->context, &queue->config.message);
  sc_lock_take(&queue->lock);
  queue->park_tried_ms = read_clock(queue);
  bool is_failed = parked != 0;
  queue->needs_park = is_failed;
  if(queue->is_park_failed != is_failed) {
    queue->is_park_failed = is_failed;
    note_change_locked(queue);
  }
  give_lock_then_tell(queue, NULL);
  return parked == 0 ? 0 : -1;
}

static sc_step_result unlock_then_park(sc_queue* queue,
                                       const untold_hooks* hooks_or_null) {
  give_lock_then_tell(queue, hooks_or_null);
  return park(queue) == 0 ? SC_STEP_PARKED : SC_STEP_PARK_FAILED;
}

void sc_queue_init(sc_queue* queue, const sc_queue_config* config) {
  memset(queue, 0, sizeof *queue);
  queue->config = *config;
  queue->next_id = 1;
  queue->lens_for_the_next_task = *config->lens;
  queue->lens_of_the_running_task = *config->lens;
  sc_lock_init(&queue->lock, "queue", SC_LOCK_MAY_NEST_UNDER_SCANNER);
}

void sc_queue_destroy(sc_queue* queue) { sc_lock_destroy(&queue->lock); }

sc_add_result sc_queue_add(sc_queue* queue, const sc_task* task, uint32_t* id,
                           char reason[SC_REASON_TEXT_BYTES]) {
  reason[0] = 0;
  *id = SC_NO_TASK;
  sc_add_result answer = check_fields(task, reason);
  if(answer != SC_ADD_QUEUED) return answer;
  sc_lock_take(&queue->lock);
  if(is_task_safe_on(&queue->lens_for_the_next_task, task, reason) == false) {
    give_lock_then_tell(queue, NULL);
    return SC_ADD_UNSAFE_WINDOW;
  }
  for(uint32_t index = 0; index < SC_QUEUE_SLOTS; index++) {
    const sc_queue_slot* slot = &queue->slots[index];
    bool is_taken = slot->is_used &&
                    slot->state != SC_TASK_FAILED &&
                    slot->state != SC_TASK_STOPPED &&
                    strcmp(slot->task.strip_label, task->strip_label) == 0 &&
                    strcmp(slot->task.name, task->name) == 0;
    if(is_taken) {
      say_reason(reason, "name exists");
      give_lock_then_tell(queue, NULL);
      return SC_ADD_NAME_EXISTS;
    }
  }
  sc_queue_slot* slot = find_free_or_oldest_ended_slot_locked(queue);
  if(slot == NULL) {
    say_reason(reason, "queue full");
    give_lock_then_tell(queue, NULL);
    return SC_ADD_FULL;
  }
  sc_queue_strip* entry = find_or_take_strip_locked(queue, task->strip_label);
  if(entry == NULL) {
    say_reason(reason, "too many strips");
    give_lock_then_tell(queue, NULL);
    return SC_ADD_FULL;
  }
  entry->task_count++;
  memset(slot, 0, sizeof *slot);
  slot->is_used = true;
  slot->id = queue->next_id;
  queue->next_id++;
  slot->task = *task;
  slot->state = SC_TASK_QUEUED;
  *id = slot->id;
  note_change_locked(queue);
  give_lock_then_tell(queue, NULL);
  return SC_ADD_QUEUED;
}

sc_answer_result sc_queue_answer_focus(sc_queue* queue, uint32_t id,
                                       const sc_focus* answer,
                                       char reason[SC_REASON_TEXT_BYTES]) {
  reason[0] = 0;
  sc_lock_take(&queue->lock);
  sc_queue_slot* slot = find_slot_locked(queue, id);
  sc_answer_result result = SC_ANSWER_ACCEPTED;
  if(slot == NULL) {
    result = SC_ANSWER_NO_SUCH_TASK;
  } else if(slot->state != SC_TASK_WAITING || slot->is_delete_asked) {
    result = SC_ANSWER_NOT_WAITING;
  } else if(answer->form == SC_FOCUS_OFFSET) {
    sc_window window =
      window_at_offset(&slot->task, answer->offset_from_curve_steps);
    if(is_window_safe_on(&queue->lens_of_the_running_task, &slot->task, &window,
                         reason)) {
      queue->window_focus_offset = answer->offset_from_curve_steps;
      slot->phase = SC_PHASE_WINDOW;
      slot->state = SC_TASK_RUNNING;
    } else {
      result = SC_ANSWER_UNSAFE_OFFSET;
    }
  } else if(answer->form == SC_FOCUS_SWEEP &&
            answer->sweep_count >= 1 &&
            answer->sweep_count <= SC_FOCUS_CROPS_MAX) {
    if(slot->crops_done + answer->sweep_count > SC_FOCUS_CROPS_IN_ALL_MAX) {
      result = SC_ANSWER_TOO_MANY_CROPS;
    }
    for(uint32_t index = 0;
        index < answer->sweep_count && result == SC_ANSWER_ACCEPTED; index++) {
      sc_window crop =
        sweep_window_at_offset(&slot->task, answer->sweep[index]);
      if(is_window_safe_on(&queue->lens_of_the_running_task, &slot->task, &crop,
                           reason) == false) {
        result = SC_ANSWER_UNSAFE_OFFSET;
      }
    }
    if(result == SC_ANSWER_ACCEPTED) {
      memcpy(queue->pending_sweep_offsets, answer->sweep,
             sizeof queue->pending_sweep_offsets);
      queue->pending_sweep_count = answer->sweep_count;
      slot->phase = SC_PHASE_SWEEP;
      slot->state = SC_TASK_RUNNING;
    }
  } else {
    result = SC_ANSWER_MALFORMED;
  }
  if(result == SC_ANSWER_ACCEPTED) note_change_locked(queue);
  give_lock_then_tell(queue, NULL);
  return result;
}

sc_delete_result sc_queue_delete(sc_queue* queue, uint32_t id) {
  sc_lock_take(&queue->lock);
  sc_queue_slot* slot = find_slot_locked(queue, id);
  sc_delete_result result = SC_DELETE_DROPPED;
  if(slot == NULL) {
    result = SC_DELETE_NO_SUCH_TASK;
  } else if(slot->state == SC_TASK_RUNNING || slot->state == SC_TASK_WAITING) {
    slot->is_delete_asked = true;
    sc_atomic_flag_set(&queue->abort);
    result = SC_DELETE_STOPPING;
    note_change_locked(queue);
  } else {
    if(slot->state == SC_TASK_QUEUED) drop_from_strip_locked(queue, slot);
    memset(slot, 0, sizeof *slot);
    forget_job_if_empty_locked(queue);
    note_change_locked(queue);
  }
  give_lock_then_tell(queue, NULL);
  return result;
}

uint32_t sc_queue_clear_queued(sc_queue* queue) {
  uint32_t dropped = 0;
  sc_lock_take(&queue->lock);
  for(uint32_t index = 0; index < SC_QUEUE_SLOTS; index++) {
    sc_queue_slot* slot = &queue->slots[index];
    if(slot->is_used && slot->state == SC_TASK_QUEUED) {
      drop_from_strip_locked(queue, slot);
      memset(slot, 0, sizeof *slot);
      dropped++;
    }
  }
  if(dropped > 0) {
    forget_job_if_empty_locked(queue);
    note_change_locked(queue);
  }
  give_lock_then_tell(queue, NULL);
  return dropped;
}

void sc_queue_end_job(sc_queue* queue) {
  sc_lock_take(&queue->lock);
  queue->is_end_job_asked = true;
  queue->next_job_first_id = queue->next_id;
  sc_atomic_flag_set(&queue->abort);
  note_change_locked(queue);
  give_lock_then_tell(queue, NULL);
}

bool sc_queue_has_job(sc_queue* queue) {
  sc_lock_take(&queue->lock);
  bool has_job = has_job_locked(queue);
  give_lock_then_tell(queue, NULL);
  return has_job;
}

static const sc_queue_slot* slot_after_locked(const sc_queue* queue,
                                              uint32_t after_id) {
  const sc_queue_slot* next = NULL;
  for(uint32_t index = 0; index < SC_QUEUE_SLOTS; index++) {
    const sc_queue_slot* slot = &queue->slots[index];
    if(slot->is_used == false || slot->id <= after_id) continue;
    if(next == NULL || slot->id < next->id) next = slot;
  }
  return next;
}

static void copy_status(const sc_queue_slot* slot, sc_task_status* status) {
  memset(status, 0, sizeof *status);
  status->id = slot->id;
  memcpy(status->strip_label, slot->task.strip_label,
         sizeof status->strip_label);
  memcpy(status->name, slot->task.name, sizeof status->name);
  memcpy(status->frames, slot->task.frames, sizeof status->frames);
  status->kind = slot->task.kind;
  status->state = slot->state;
  snprintf(status->reason, sizeof status->reason, "%s",
           sc_end_reason_word(slot->reason));
  status->crops_done = slot->crops_done;
}

static void copy_queue_status(const sc_queue* queue, sc_queue_status* status) {
  status->revision = queue->revision;
  status->is_park_failed = queue->is_park_failed;
}

uint32_t sc_queue_snapshot(sc_queue* queue,
                           sc_task_status tasks[SC_QUEUE_SLOTS],
                           sc_queue_status* status_or_null) {
  uint32_t count = 0;
  uint32_t after_id = 0;
  sc_lock_take(&queue->lock);
  const sc_queue_slot* next;
  while((next = slot_after_locked(queue, after_id)) != NULL) {
    copy_status(next, &tasks[count]);
    count++;
    after_id = next->id;
  }
  if(status_or_null != NULL) copy_queue_status(queue, status_or_null);
  give_lock_then_tell(queue, NULL);
  return count;
}

bool sc_queue_status_after(sc_queue* queue, uint32_t after_id,
                           sc_task_status* task_or_null,
                           sc_queue_status* status_or_null) {
  sc_lock_take(&queue->lock);
  const sc_queue_slot* next = slot_after_locked(queue, after_id);
  if(next != NULL && task_or_null != NULL) copy_status(next, task_or_null);
  if(status_or_null != NULL) copy_queue_status(queue, status_or_null);
  give_lock_then_tell(queue, NULL);
  return next != NULL;
}

uint64_t sc_queue_wait_for_change(sc_queue* queue, uint64_t since_revision,
                                  uint32_t timeout_ms) {
  uint32_t start_ms = read_clock(queue);
  sc_lock_take(&queue->lock);
  for(;;) {
    uint32_t spent_ms = read_clock(queue) - start_ms;
    if(queue->revision != since_revision || spent_ms >= timeout_ms) break;
    sc_lock_wait(&queue->lock, timeout_ms - spent_ms);
  }
  uint64_t revision = queue->revision;
  give_lock_then_tell(queue, NULL);
  return revision;
}

typedef struct task_progress {
  sc_queue* queue;
  uint32_t id;
} task_progress;

static void report_progress(void* context, const ft_progress* event) {
  const task_progress* target = context;
  const sc_queue_outputs* outputs = &target->queue->config.outputs;
  if(outputs->progress != NULL) {
    outputs->progress(outputs->context, target->id, event);
  }
}

typedef enum {
  SCAN_DONE,
  SCAN_FAILED,
  SCAN_REFUSED,
  SCAN_NO_OUTPUT,
  SCAN_DROPPED_THE_PAGE_FELL_BEHIND,
  SCAN_INVALID_HOLDER,
  SCAN_UNRECOGNIZED_HOLDER,
  SCAN_BARCODE_PASS_FAILED,
  SCAN_REFUSED_AFTER_BARCODE_PASS
} scan_outcome;

static scan_outcome classify_scan(sc_window_outcome outcome,
                                  sc_output_kept kept) {
  if(kept == SC_OUTPUT_DROPPED_THE_PAGE_FELL_BEHIND) {
    return SCAN_DROPPED_THE_PAGE_FELL_BEHIND;
  }
  switch(outcome) {
    case SC_WINDOW_SCANNED:
      return SCAN_DONE;
    case SC_WINDOW_FAILED:
      return SCAN_FAILED;
    case SC_WINDOW_REFUSED:
      return SCAN_REFUSED;
    case SC_WINDOW_INVALID_HOLDER:
      return SCAN_INVALID_HOLDER;
    case SC_WINDOW_UNRECOGNIZED_HOLDER:
      return SCAN_UNRECOGNIZED_HOLDER;
    case SC_WINDOW_BARCODE_PASS_FAILED:
      return SCAN_BARCODE_PASS_FAILED;
    case SC_WINDOW_REFUSED_AFTER_BARCODE_PASS:
      return SCAN_REFUSED_AFTER_BARCODE_PASS;
  }
  return SCAN_FAILED;
}

static scan_outcome scan_once(sc_queue* queue, uint32_t id, const sc_task* task,
                              uint32_t crop, const sc_window* window,
                              sc_scan_result* result) {
  const sc_queue_outputs* outputs = &queue->config.outputs;
  const sc_queue_scanner* scanner = &queue->config.scanner;
  sc_scan_sinks sinks;
  memset(&sinks, 0, sizeof sinks);
  memset(result, 0, sizeof *result);
  if(outputs->open(outputs->context, id, task, crop, &sinks) != 0) {
    return SCAN_NO_OUTPUT;
  }
  task_progress target;
  target.queue = queue;
  target.id = id;
  sc_task_context context;
  memset(&context, 0, sizeof context);
  context.abort_flag_or_null = &queue->abort;
  context.lamp_level_or_keep = queue->config.lamp;
  context.first_hold_ms = queue->config.first_hold_ms;
  context.is_calibration_reused =
    task->is_single_pass == false && crop > FIRST_SWEEP_CROP;
  context.lens = &queue->lens_of_the_running_task;
  context.sinks = &sinks;
  context.progress = report_progress;
  context.progress_context = &target;
  context.message = &queue->config.message;
  context.holder_id = task->holder;
  context.is_single_pass = task->is_single_pass;
  context.strip_label_or_null = task->strip_label;
  context.task_id = id;
  context.client_keeps_calibrations_from_task_or_0 =
    task->client_keeps_calibrations_from_task_or_0;

  sc_lock_take(&queue->lock);
  queue->needs_park = true;
  give_lock_then_tell(queue, NULL);

  sc_window_outcome outcome;
  if(task->kind == SC_TASK_PREVIEW) {
    outcome = scanner->scan_preview(scanner->context, SC_WINDOW_ALL_LINES,
                                    SC_QUEUE_SCAN_HOLD_MS, &context, result);
  } else if(task->is_single_pass && crop != SC_QUEUE_WINDOW_CROP) {
    int32_t y_um_inside_the_window = (int32_t)get_focus_y_um(&task->focus);
    outcome = scanner->read_focus_and_hold(
      scanner->context, window, y_um_inside_the_window, SC_QUEUE_SCAN_HOLD_MS,
      &context, result);
  } else {
    outcome =
      scanner->scan_window(scanner->context, window, SC_WINDOW_ALL_LINES,
                           SC_QUEUE_SCAN_HOLD_MS, &context, result);
  }
  sc_output_kept kept = outputs->close(outputs->context, id, task, crop, result,
                                       outcome == SC_WINDOW_SCANNED);
  return classify_scan(outcome, kept);
}

static sc_end_reason failure_reason(scan_outcome outcome) {
  switch(outcome) {
    case SCAN_DONE:
    case SCAN_FAILED:
    case SCAN_BARCODE_PASS_FAILED:
      return SC_END_SCAN_FAILED;
    case SCAN_REFUSED:
    case SCAN_REFUSED_AFTER_BARCODE_PASS:
      return SC_END_REFUSED;
    case SCAN_NO_OUTPUT:
      return SC_END_OUTPUT;
    case SCAN_DROPPED_THE_PAGE_FELL_BEHIND:
      return SC_END_PAGE_FELL_BEHIND;
    case SCAN_INVALID_HOLDER:
      return SC_END_INVALID_HOLDER_DEFINITION;
    case SCAN_UNRECOGNIZED_HOLDER:
      return SC_END_UNRECOGNIZED_HOLDER;
  }
  return SC_END_SCAN_FAILED;
}

static bool leaves_the_holder_unsettled(scan_outcome outcome) {
  return outcome == SCAN_INVALID_HOLDER ||
         outcome == SCAN_UNRECOGNIZED_HOLDER ||
         outcome == SCAN_BARCODE_PASS_FAILED ||
         outcome == SCAN_REFUSED_AFTER_BARCODE_PASS;
}

static void fail_slot_locked(sc_queue* queue, sc_queue_slot* slot,
                             scan_outcome outcome) {
  slot->is_parked_whatever_then = leaves_the_holder_unsettled(outcome);
  end_slot_locked(queue, slot, SC_TASK_FAILED, failure_reason(outcome));
}

static sc_step_result finish_task_and_unlock(sc_queue* queue,
                                             sc_queue_slot* slot) {
  untold_hooks hooks;
  clear_hooks(&hooks);
  note_ledger_record_locked(queue, slot, &hooks);
  bool has_a_single_pass_failed =
    slot->task.is_single_pass && slot->state == SC_TASK_FAILED;
  bool is_home = slot->task.then == SC_THEN_HOME ||
                 slot->is_parked_whatever_then ||
                 has_a_single_pass_failed;
  forget_job_if_empty_locked(queue);
  if(is_home == false) {
    queue->is_holding = true;
    queue->hold_since_ms = read_clock(queue);
    queue->is_holding_for_a_single_pass = slot->task.is_single_pass;
  }
  give_lock_then_tell(queue, &hooks);
  if(is_home) park(queue);
  return SC_STEP_RAN;
}

static bool is_interrupted_locked(const sc_queue* queue,
                                  const sc_queue_slot* slot) {
  return slot->is_delete_asked ||
         queue->is_end_job_asked ||
         queue->is_stop_asked;
}

static SC_NOT_INLINED_SO_ITS_BUFFERS_LEAVE_THE_STACK_WITH_IT sc_step_result
run_sweep(sc_queue* queue, sc_queue_slot* slot) {
  for(;;) {
    sc_lock_take(&queue->lock);
    if(is_interrupted_locked(queue, slot)) {
      give_lock_then_tell(queue, NULL);
      return SC_STEP_RAN;
    }
    if(queue->pending_sweep_count == 0) {
      slot->state = SC_TASK_WAITING;
      slot->phase = SC_PHASE_NONE;
      queue->waiting_since_ms = read_clock(queue);
      note_change_locked(queue);
      give_lock_then_tell(queue, NULL);
      return SC_STEP_RAN;
    }
    int64_t offset = queue->pending_sweep_offsets[0];
    memmove(queue->pending_sweep_offsets, queue->pending_sweep_offsets + 1,
            (queue->pending_sweep_count - 1) *
              sizeof queue->pending_sweep_offsets[0]);
    queue->pending_sweep_count--;
    uint32_t crop = slot->crops_done + 1;
    sc_task task = slot->task;
    uint32_t id = slot->id;
    give_lock_then_tell(queue, NULL);

    ft_progress event;
    memset(&event, 0, sizeof event);
    event.type = FT_PROGRESS_FOCUS;
    event.step = crop;
    event.focus_offset_steps = offset;
    task_progress target;
    target.queue = queue;
    target.id = id;
    report_progress(&target, &event);

    sc_window window = sweep_window_at_offset(&task, offset);
    sc_scan_result result;
    scan_outcome outcome = scan_once(queue, id, &task, crop, &window, &result);

    sc_lock_take(&queue->lock);
    slot->crops_done++;
    note_change_locked(queue);
    if(outcome != SCAN_DONE) {
      if(is_interrupted_locked(queue, slot)) {
        give_lock_then_tell(queue, NULL);
        return SC_STEP_RAN;
      }
      fail_slot_locked(queue, slot, outcome);
      return finish_task_and_unlock(queue, slot);
    }
    give_lock_then_tell(queue, NULL);
  }
}

static SC_NOT_INLINED_SO_ITS_BUFFERS_LEAVE_THE_STACK_WITH_IT sc_step_result
run_window(sc_queue* queue, sc_queue_slot* slot) {
  sc_lock_take(&queue->lock);
  if(is_interrupted_locked(queue, slot)) {
    give_lock_then_tell(queue, NULL);
    return SC_STEP_RAN;
  }
  sc_task task = slot->task;
  uint32_t id = slot->id;
  sc_window window = window_at_offset(&task, queue->window_focus_offset);
  give_lock_then_tell(queue, NULL);

  sc_scan_result result;
  scan_outcome outcome =
    scan_once(queue, id, &task, SC_QUEUE_WINDOW_CROP, &window, &result);

  sc_lock_take(&queue->lock);
  if(outcome == SCAN_DONE) {
    slot->is_window_whole = true;
    end_slot_locked(queue, slot, SC_TASK_DONE, SC_END_NONE);
    return finish_task_and_unlock(queue, slot);
  }
  if(is_interrupted_locked(queue, slot)) {
    give_lock_then_tell(queue, NULL);
    return SC_STEP_RAN;
  }
  fail_slot_locked(queue, slot, outcome);
  return finish_task_and_unlock(queue, slot);
}

static sc_step_result stop_deleted_task_and_unlock(sc_queue* queue,
                                                   sc_queue_slot* slot) {
  end_slot_locked(queue, slot, SC_TASK_STOPPED, SC_END_DELETED);
  untold_hooks hooks;
  clear_hooks(&hooks);
  if(queue->config.outputs.discard != NULL) note_discard_locked(&hooks, slot);
  note_ledger_record_locked(queue, slot, &hooks);
  forget_job_if_empty_locked(queue);
  return unlock_then_park(queue, &hooks);
}

static size_t index_of_strip_in_queue(const sc_queue* queue,
                                      const sc_queue_strip* entry_in_strips) {
  return (size_t)(entry_in_strips - queue->strips);
}

static sc_step_result end_job_and_unlock(sc_queue* queue) {
  untold_hooks hooks;
  clear_hooks(&hooks);
  uint32_t next_job_task_counts[SC_QUEUE_STRIPS];
  memset(next_job_task_counts, 0, sizeof next_job_task_counts);
  uint32_t next_job_first_id = queue->next_job_first_id;
  queue->is_end_job_asked = false;
  queue->next_job_first_id = 0;
  for(uint32_t index = 0; index < SC_QUEUE_SLOTS; index++) {
    sc_queue_slot* slot = &queue->slots[index];
    bool is_open = slot->is_used && sc_task_is_ended(slot->state) == false;
    bool is_stopped = is_open && slot->id < next_job_first_id;
    if(is_open && slot->id >= next_job_first_id) {
      sc_queue_strip* entry = find_strip_locked(queue, slot->task.strip_label);
      if(entry != NULL) {
        next_job_task_counts[index_of_strip_in_queue(queue, entry)]++;
      }
    }
    if(is_stopped == false) continue;
    bool was_started = slot->state != SC_TASK_QUEUED;
    end_slot_locked(queue, slot, SC_TASK_STOPPED, SC_END_JOB_ENDED);
    if(was_started && queue->config.outputs.discard != NULL) {
      note_discard_locked(&hooks, slot);
    }
    note_ledger_record_locked(queue, slot, &hooks);
  }
  for(uint32_t index = 0; index < SC_QUEUE_STRIPS; index++) {
    sc_queue_strip* entry = &queue->strips[index];
    entry->task_count = next_job_task_counts[index];
    entry->is_used = next_job_task_counts[index] > 0;
  }
  forget_job_if_empty_locked(queue);
  queue->is_holding = false;
  note_change_locked(queue);
  unlock_then_park(queue, &hooks);
  return SC_STEP_ENDED_JOB;
}

void sc_queue_change_lens(sc_queue* queue, const ft_lens* lens) {
  sc_lock_take(&queue->lock);
  queue->lens_for_the_next_task = *lens;
  give_lock_then_tell(queue, NULL);
}

bool sc_queue_post_call(sc_queue* queue, sc_queued_call* function,
                        void* context) {
  sc_lock_take(&queue->lock);
  bool is_free = queue->posted_call == NULL;
  if(is_free) {
    queue->posted_call = function;
    queue->posted_call_context = context;
    sc_lock_wake(&queue->lock);
  }
  give_lock_then_tell(queue, NULL);
  return is_free;
}

sc_step_result sc_queue_step(sc_queue* queue) {
  sc_lock_take(&queue->lock);
  if(queue->is_end_job_asked) return end_job_and_unlock(queue);
  sc_queue_slot* head = find_oldest_unended_locked(queue);
  if(head != NULL && head->is_delete_asked) {
    return stop_deleted_task_and_unlock(queue, head);
  }
  if(queue->posted_call != NULL &&
     queue->is_stop_asked == false &&
     (head == NULL || head->state == SC_TASK_QUEUED)) {
    if(queue->is_holding && queue->is_holding_for_a_single_pass)
      return unlock_then_park(queue, NULL);
    sc_queued_call* call = queue->posted_call;
    void* context = queue->posted_call_context;
    queue->posted_call = NULL;
    give_lock_then_tell(queue, NULL);
    call(context);
    return SC_STEP_QUEUED_CALL;
  }
  uint32_t now_ms = read_clock(queue);
  if(head != NULL && head->state == SC_TASK_WAITING) {
    if(now_ms - queue->waiting_since_ms >= SC_FOCUS_ANSWER_MS) {
      end_slot_locked(queue, head, SC_TASK_FAILED, SC_END_NO_ANSWER);
      return finish_task_and_unlock(queue, head);
    }
    give_lock_then_tell(queue, NULL);
    return SC_STEP_WAITING;
  }
  if(head != NULL && queue->is_stop_asked) {
    give_lock_then_tell(queue, NULL);
    return SC_STEP_IDLE;
  }
  if(head != NULL) {
    if(head->state == SC_TASK_QUEUED && queue->is_park_failed) {
      return unlock_then_park(queue, NULL);
    }
    if(head->state == SC_TASK_QUEUED) {
      queue->lens_of_the_running_task = queue->lens_for_the_next_task;
      head->state = SC_TASK_RUNNING;
      head->has_run = true;
      if(head->task.kind == SC_TASK_PREVIEW ||
         head->task.focus.form == SC_FOCUS_OFFSET) {
        head->phase = SC_PHASE_WINDOW;
        queue->window_focus_offset = head->task.focus.offset_from_curve_steps;
      } else {
        head->phase = SC_PHASE_SWEEP;
        memcpy(queue->pending_sweep_offsets, head->task.focus.sweep,
               sizeof queue->pending_sweep_offsets);
        queue->pending_sweep_count = head->task.focus.sweep_count;
      }
      note_change_locked(queue);
    }
    sc_atomic_flag_clear(&queue->abort);
    queue->is_holding = false;
    sc_task_phase phase = head->phase;
    give_lock_then_tell(queue, NULL);
    if(phase == SC_PHASE_SWEEP) return run_sweep(queue, head);
    return run_window(queue, head);
  }
  if(queue->is_holding) {
    if(now_ms - queue->hold_since_ms >= SC_QUEUE_HOLD_MS) {
      return unlock_then_park(queue, NULL);
    }
    give_lock_then_tell(queue, NULL);
    return SC_STEP_HOLDING;
  }
  if(queue->needs_park) {
    return unlock_then_park(queue, NULL);
  }
  give_lock_then_tell(queue, NULL);
  return SC_STEP_IDLE;
}

static void run_executor(void* argument) {
  sc_queue* queue = argument;
  sc_lock_take(&queue->lock);
  while(queue->is_stop_asked == false) {
    give_lock_then_tell(queue, NULL);
    sc_step_result step = sc_queue_step(queue);
    sc_lock_take(&queue->lock);
    bool is_resting = step == SC_STEP_IDLE ||
                      step == SC_STEP_WAITING ||
                      step == SC_STEP_HOLDING ||
                      step == SC_STEP_PARK_FAILED;
    if(is_resting && queue->is_stop_asked == false) {
      sc_lock_wait(&queue->lock, SC_QUEUE_EXECUTOR_RECHECK_MS);
    }
  }
  give_lock_then_tell(queue, NULL);
}

int32_t sc_queue_start(sc_queue* queue) {
  sc_lock_take(&queue->lock);
  if(queue->is_thread_running) {
    give_lock_then_tell(queue, NULL);
    return -1;
  }
  queue->is_thread_running = true;
  queue->is_stop_asked = false;
  give_lock_then_tell(queue, NULL);
  if(sc_thread_start(&queue->thread, run_executor, queue) == 0) return 0;
  sc_lock_take(&queue->lock);
  queue->is_thread_running = false;
  give_lock_then_tell(queue, NULL);
  return -1;
}

int32_t sc_queue_stop(sc_queue* queue) {
  sc_lock_take(&queue->lock);
  if(queue->is_thread_running == false) {
    give_lock_then_tell(queue, NULL);
    return 0;
  }
  queue->is_stop_asked = true;
  sc_atomic_flag_set(&queue->abort);
  note_change_locked(queue);
  give_lock_then_tell(queue, NULL);
  sc_thread_join(&queue->thread);
  sc_lock_take(&queue->lock);
  queue->is_thread_running = false;
  queue->is_stop_asked = false;
  untold_hooks hooks;
  clear_hooks(&hooks);
  for(uint32_t index = 0; index < SC_QUEUE_SLOTS; index++) {
    sc_queue_slot* slot = &queue->slots[index];
    bool is_started =
      slot->state == SC_TASK_RUNNING || slot->state == SC_TASK_WAITING;
    if(slot->is_used == false || is_started == false) continue;
    end_slot_locked(
      queue, slot, SC_TASK_STOPPED,
      slot->is_delete_asked ? SC_END_DELETED : SC_END_QUEUE_STOPPED);
    if(queue->config.outputs.discard != NULL) note_discard_locked(&hooks, slot);
    note_ledger_record_locked(queue, slot, &hooks);
  }
  forget_job_if_empty_locked(queue);
  bool needs_park = queue->needs_park;
  give_lock_then_tell(queue, &hooks);
  if(needs_park == false) return 0;
  return park(queue);
}
