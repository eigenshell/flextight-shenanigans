/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "sc_queue.h"

#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "../ftio/io_scsi.h"
#include "sc_internal.h"
#include "sc_motion.h"

/* the reasons a task ends with (the snapshot and the ledger) */
#define REASON_DELETED "deleted"
#define REASON_JOB_ENDED "job ended"
#define REASON_QUEUE_STOPPED "queue stopped"
#define REASON_NO_ANSWER "no focus answer"
#define REASON_SCAN_FAILED "scan failed"
#define REASON_REFUSED "refused"
#define REASON_OUTPUT "output: cannot open"
/* the ledger's job line for an ended job */
#define RESULT_INTERRUPTED "interrupted"
/* the outputs' crop number of the window (or preview) scan */
#define CROP_WINDOW 0
/* printable ASCII, the opaque texts' characters */
#define FIRST_PRINTABLE ' '
#define LAST_PRINTABLE '~'

/* sc_plan_window's refusal, kept by keep_refusal. Written only by
 * sc_queue_add and sc_queue_answer_focus with the queue's lock held
 * (one queue per process). */
static char g_refusal[SC_REASON_MAX];

static void keep_refusal(sc_message_stream stream, const char* text) {
  if(stream != SC_MESSAGE_ERROR) return;
  snprintf(g_refusal, sizeof g_refusal, "%s", text);
  /* one line: without its '\n' */
  size_t length = strlen(g_refusal);
  if(length > 0 && g_refusal[length - 1] == '\n') g_refusal[length - 1] = 0;
}

static uint32_t read_clock(const sc_queue* queue) {
  if(queue->config.now_ms == NULL) return io_now_ms();
  return queue->config.now_ms(queue->config.clock_context);
}

static int64_t read_wall_clock(const sc_queue* queue) {
  if(queue->config.wall_seconds == NULL) return 0;
  return queue->config.wall_seconds(queue->config.clock_context);
}

static void say_reason(char reason[SC_REASON_MAX], const char* text) {
  snprintf(reason, SC_REASON_MAX, "%s", text);
}

/* 1..SC_TASK_NAME_MAX - 1 of [A-Za-z0-9._-], not starting with '.' */
static bool is_name_ok(const char name[SC_TASK_NAME_MAX]) {
  if(memchr(name, 0, SC_TASK_NAME_MAX) == NULL) return false;
  size_t length = strlen(name);
  if(length == 0 || name[0] == '.') return false;
  for(size_t index = 0; index < length; index++) {
    char character = name[index];
    bool is_letter = (character >= 'a' && character <= 'z') ||
                     (character >= 'A' && character <= 'Z');
    bool is_digit = character >= '0' && character <= '9';
    bool is_mark = character == '.' || character == '_' || character == '-';
    if(is_letter == false && is_digit == false && is_mark == false) {
      return false;
    }
  }
  return true;
}

/* 1..SC_CONNECTION_ID_MAX - 1 of [a-z0-9-], not starting with '-'
 * (sc_target's rule, copied: the queue includes core headers only) */
static bool is_connection_ok(const char id[SC_CONNECTION_ID_MAX]) {
  if(memchr(id, 0, SC_CONNECTION_ID_MAX) == NULL) return false;
  size_t length = strlen(id);
  if(length == 0) return false;
  for(size_t index = 0; index < length; index++) {
    char character = id[index];
    bool is_ok = (character >= 'a' && character <= 'z') ||
                 (character >= '0' && character <= '9') ||
                 (index > 0 && character == '-');
    if(is_ok == false) return false;
  }
  return true;
}

/* NUL-terminated within capacity, printable ASCII only */
static bool is_printable(const char* text, size_t capacity) {
  if(memchr(text, 0, capacity) == NULL) return false;
  for(const char* at = text; *at != 0; at++) {
    if(*at < FIRST_PRINTABLE || *at > LAST_PRINTABLE) return false;
  }
  return true;
}

/* "" (no folder), or segments joined by '/', each a name (is_name_ok):
 * no leading or trailing '/', no empty segment, none starting with '.' */
static bool is_dir_ok(const char dir[SC_TASK_DIR_MAX]) {
  if(memchr(dir, 0, SC_TASK_DIR_MAX) == NULL) return false;
  if(dir[0] == 0) return true;
  const char* segment = dir;
  for(;;) {
    const char* slash = strchr(segment, '/');
    /* safe: slash is at or after segment, so the difference is >= 0 */
    size_t length = slash != NULL ? (size_t)(slash - segment) : strlen(segment);
    if(length == 0 || length >= SC_TASK_NAME_MAX) return false;
    char name[SC_TASK_NAME_MAX];
    memcpy(name, segment, length);
    name[length] = 0;
    if(is_name_ok(name) == false) return false;
    if(slash == NULL) return true;
    segment = slash + 1;
  }
}

/* NUL-terminated within SC_TASK_FRAMES_MAX: digits, ',' and ' ' only */
static bool is_frames_ok(const char frames[SC_TASK_FRAMES_MAX]) {
  if(memchr(frames, 0, SC_TASK_FRAMES_MAX) == NULL) return false;
  for(const char* at = frames; *at != 0; at++) {
    bool is_digit = *at >= '0' && *at <= '9';
    if(is_digit == false && *at != ',' && *at != ' ') return false;
  }
  return true;
}

/* NUL-terminated within SC_TASK_NOTE_MAX: [A-Za-z0-9 .,=_+-] only */
static bool is_note_ok(const char note[SC_TASK_NOTE_MAX]) {
  if(memchr(note, 0, SC_TASK_NOTE_MAX) == NULL) return false;
  for(const char* at = note; *at != 0; at++) {
    char c = *at;
    bool is_ok = (c >= 'A' && c <= 'Z') ||
                 (c >= 'a' && c <= 'z') ||
                 (c >= '0' && c <= '9') ||
                 strchr(" .,=_+-", c) != NULL;
    if(is_ok == false) return false;
  }
  return true;
}

static bool is_ended(sc_task_state state) {
  switch(state) {
    case SC_TASK_QUEUED:
    case SC_TASK_RUNNING:
    case SC_TASK_WAITING:
      return false;
    case SC_TASK_DONE:
    case SC_TASK_FAILED:
    case SC_TASK_STOPPED:
      return true;
  }
  return true;
}

/* the task's window at offset */
static sc_window window_at(const sc_task* task, int64_t offset) {
  sc_window window = task->window;
  window.focus_offset = offset;
  return window;
}

/* the task's focus crop at offset: its band, the window's ppi and bin */
static sc_window crop_at(const sc_task* task, int64_t offset) {
  sc_window window = task->window;
  window.x_um = task->focus.crop_x_um;
  window.y_um = task->focus.crop_y_um;
  window.w_um = task->focus.crop_w_um;
  window.h_um = task->focus.crop_h_um;
  window.focus_offset = offset;
  return window;
}

/* sc_plan_window passes window; else reason is its message (lock held) */
static bool is_safe(const sc_queue* queue, const sc_window* window,
                    char reason[SC_REASON_MAX]) {
  sc_window_fields fields;
  g_refusal[0] = 0;
  if(sc_plan_window(window, queue->config.lens, &fields, keep_refusal) == 0) {
    return true;
  }
  say_reason(reason, g_refusal);
  return false;
}

/* The fields of a posted task: SC_ADD_QUEUED, or SC_ADD_BAD and why. */
static sc_add_result check_fields(const sc_task* task,
                                  char reason[SC_REASON_MAX]) {
  const char* bad = NULL;
  if(is_name_ok(task->strip) == false) bad = "bad strip";
  if(bad == NULL && is_name_ok(task->name) == false) bad = "bad name";
  if(bad == NULL && is_frames_ok(task->frames) == false) bad = "bad frames";
  if(bad == NULL && is_dir_ok(task->dir) == false) bad = "bad dir";
  if(bad == NULL && is_note_ok(task->note) == false) {
    bad = "note: bad characters";
  }
  if(bad == NULL &&
     task->connection[0] != 0 &&
     is_connection_ok(task->connection) == false) {
    bad = "bad conn";
  }
  if(bad == NULL && (is_printable(task->body, SC_TASK_BODY_MAX) == false ||
                     task->body[0] == 0)) {
    bad = "bad body";
  }
  if(bad == NULL && task->then != SC_THEN_WAIT && task->then != SC_THEN_HOME) {
    bad = "bad then";
  }
  if(bad == NULL &&
     task->kind != SC_TASK_PREVIEW &&
     task->kind != SC_TASK_SHARE &&
     task->kind != SC_TASK_ARCHIVE &&
     task->kind != SC_TASK_FOCUS) {
    bad = "bad kind";
  }
  if(bad == NULL) {
    const sc_focus* focus = &task->focus;
    bool is_sweep_ok = focus->form == SC_FOCUS_SWEEP &&
                       focus->sweep_count >= 1 &&
                       focus->sweep_count <= SC_FOCUS_CROPS_MAX;
    switch(task->kind) {
      case SC_TASK_PREVIEW:
        if(focus->form != SC_FOCUS_NONE) bad = "bad focus";
        break;
      case SC_TASK_SHARE:
      case SC_TASK_ARCHIVE:
        if(focus->form != SC_FOCUS_OFFSET && is_sweep_ok == false) {
          bad = "bad focus";
        }
        break;
      case SC_TASK_FOCUS:
        if(focus->form != SC_FOCUS_SWEEP) {
          bad = "focus: a sweep only";
        } else if(is_sweep_ok == false) {
          bad = "bad focus";
        }
        break;
    }
  }
  if(bad == NULL &&
     task->kind == SC_TASK_ARCHIVE &&
     task->output == SC_OUTPUT_UNSET) {
    bad = "out: a connection or out=local";
  }
  if(bad == NULL) return SC_ADD_QUEUED;
  say_reason(reason, bad);
  return SC_ADD_BAD;
}

/* Every window the task will scan, before anything moves (lock held). */
static bool is_task_safe(const sc_queue* queue, const sc_task* task,
                         char reason[SC_REASON_MAX]) {
  if(task->kind == SC_TASK_PREVIEW) return true;
  const sc_focus* focus = &task->focus;
  if(focus->form == SC_FOCUS_OFFSET) {
    sc_window window = window_at(task, focus->offset);
    return is_safe(queue, &window, reason);
  }
  /* a sweep: the window on the curve, and the crop at every offset */
  sc_window window = window_at(task, 0);
  if(is_safe(queue, &window, reason) == false) return false;
  for(uint32_t index = 0; index < focus->sweep_count; index++) {
    sc_window crop = crop_at(task, focus->sweep[index]);
    if(is_safe(queue, &crop, reason) == false) return false;
  }
  return true;
}

static sc_queue_slot* find_slot(sc_queue* queue, uint32_t id) {
  for(uint32_t index = 0; index < SC_QUEUE_SLOTS; index++) {
    sc_queue_slot* slot = &queue->slots[index];
    if(slot->is_used && slot->id == id) return slot;
  }
  return NULL;
}

/* the oldest task that has not ended: the one the executor works on */
static sc_queue_slot* find_head(sc_queue* queue) {
  sc_queue_slot* head = NULL;
  for(uint32_t index = 0; index < SC_QUEUE_SLOTS; index++) {
    sc_queue_slot* slot = &queue->slots[index];
    if(slot->is_used == false || is_ended(slot->state)) continue;
    if(head == NULL || slot->id < head->id) head = slot;
  }
  return head;
}

/* a free slot, else the one that ended first; NULL: none */
static sc_queue_slot* find_free_slot(sc_queue* queue) {
  sc_queue_slot* oldest = NULL;
  for(uint32_t index = 0; index < SC_QUEUE_SLOTS; index++) {
    sc_queue_slot* slot = &queue->slots[index];
    if(slot->is_used == false) return slot;
    if(is_ended(slot->state) &&
       (oldest == NULL || slot->ended_order < oldest->ended_order)) {
      oldest = slot;
    }
  }
  return oldest;
}

/* Something changed (lock held). */
static void note_change(sc_queue* queue) {
  queue->revision++;
  sc_lock_wake(&queue->lock);
}

static bool has_job_locked(const sc_queue* queue) {
  for(uint32_t index = 0; index < SC_QUEUE_SLOTS; index++) {
    const sc_queue_slot* slot = &queue->slots[index];
    if(slot->is_used && is_ended(slot->state) == false) return true;
  }
  return false;
}

/* The queue went empty: a new job starts with the next task (lock held). */
static void forget_job_if_empty(sc_queue* queue) {
  if(has_job_locked(queue)) return;
  memset(queue->strips, 0, sizeof queue->strips);
  if(queue->is_detached) {
    queue->is_detached = false;
    note_change(queue);
  }
}

/* the job's entry of strip (lock held); NULL: none */
static sc_queue_strip* find_strip(sc_queue* queue, const char* strip) {
  for(uint32_t index = 0; index < SC_QUEUE_STRIPS; index++) {
    sc_queue_strip* entry = &queue->strips[index];
    if(entry->is_used && strcmp(entry->name, strip) == 0) return entry;
  }
  return NULL;
}

/* the job's entry of strip, a new one if it has none (lock held); NULL:
 * the job has SC_QUEUE_STRIPS other strips */
static sc_queue_strip* take_strip(sc_queue* queue, const char* strip) {
  sc_queue_strip* entry = find_strip(queue, strip);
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

/* A queued task is dropped: it leaves its strip's count (lock held). */
static void drop_from_strip(sc_queue* queue, const sc_queue_slot* slot) {
  sc_queue_strip* entry = find_strip(queue, slot->task.strip);
  if(entry == NULL || entry->total == 0) return;
  entry->total--;
  if(entry->total == 0) entry->is_used = false;
}

/* Ends a task (lock held). */
static void end_slot(sc_queue* queue, sc_queue_slot* slot, sc_task_state state,
                     const char* reason) {
  if(state == SC_TASK_DONE) {
    sc_queue_strip* entry = find_strip(queue, slot->task.strip);
    if(entry != NULL) entry->done++;
  }
  slot->state = state;
  say_reason(slot->reason, reason);
  slot->phase = SC_PHASE_NONE;
  slot->pending_count = 0;
  queue->ended_count++;
  slot->ended_order = queue->ended_count;
  note_change(queue);
}

static const char* kind_text(sc_task_kind kind) {
  switch(kind) {
    case SC_TASK_PREVIEW:
      return "preview";
    case SC_TASK_SHARE:
      return "share";
    case SC_TASK_ARCHIVE:
      return "archive";
    case SC_TASK_FOCUS:
      return "focus";
  }
  return "?";
}

static const char* result_text(sc_task_state state) {
  switch(state) {
    case SC_TASK_DONE:
      return "done";
    case SC_TASK_FAILED:
      return "failed";
    case SC_TASK_STOPPED:
      return "stopped";
    case SC_TASK_QUEUED:
    case SC_TASK_RUNNING:
    case SC_TASK_WAITING:
      return "?";
  }
  return "?";
}

/* An ended task that ran gets its ledger line (lock held). */
static void write_ledger_line(sc_queue* queue, const sc_queue_slot* slot) {
  if(queue->config.ledger == NULL || slot->has_run == false) return;
  sc_ledger_task line;
  memset(&line, 0, sizeof line);
  line.id = slot->id;
  line.time_seconds = read_wall_clock(queue);
  line.strip = slot->task.strip;
  line.name = slot->task.name;
  line.kind = kind_text(slot->task.kind);
  line.has_window = slot->task.kind != SC_TASK_PREVIEW;
  line.x_um = slot->task.window.x_um;
  line.y_um = slot->task.window.y_um;
  line.w_um = slot->task.window.w_um;
  line.h_um = slot->task.window.h_um;
  line.ppi = slot->task.window.ppi;
  line.bin = slot->task.window.bin;
  line.has_offset =
    slot->is_window_started && slot->task.kind != SC_TASK_PREVIEW;
  line.offset = slot->window_offset;
  line.sweep_count = slot->crops_done;
  memcpy(line.sweep, slot->crop_offsets, sizeof line.sweep);
  line.lines = slot->kept_lines;
  line.duration_ms = read_clock(queue) - slot->started_ms;
  line.result = result_text(slot->state);
  line.reason = slot->reason;
  if(sc_ledger_add_task(queue->config.ledger, &line) != 0) {
    sc_say(queue->config.message, SC_MESSAGE_ERROR,
           "ledger: task %" PRIu32 "'s line not stored\n", slot->id);
  }
}

/* After a failed park, true once SC_QUEUE_PARK_RETRY_MS went by since
 * the last try; true when the last park did not fail (lock held). */
static bool is_park_due(const sc_queue* queue) {
  if(queue->is_park_failed == false) return true;
  return read_clock(queue) - queue->park_tried_ms >= SC_QUEUE_PARK_RETRY_MS;
}

/* Parks (no lock held): 0, or -1 when it failed, or when a park failed
 * less than SC_QUEUE_PARK_RETRY_MS ago (not tried again). A failure
 * leaves needs_park set and sets is_park_failed; a success clears
 * both. */
static int32_t park(sc_queue* queue) {
  sc_lock_take(&queue->lock);
  queue->is_holding = false;
  bool is_due = is_park_due(queue);
  sc_lock_give(&queue->lock);
  if(is_due == false) return -1;
  const sc_queue_scanner* scanner = &queue->config.scanner;
  int32_t parked = scanner->park != NULL
                     ? scanner->park(scanner->context, queue->config.message)
                     : sc_park(queue->config.message);
  sc_lock_take(&queue->lock);
  queue->park_tried_ms = read_clock(queue);
  bool is_failed = parked != 0;
  queue->needs_park = is_failed;
  if(queue->is_park_failed != is_failed) {
    queue->is_park_failed = is_failed;
    note_change(queue);
  }
  sc_lock_give(&queue->lock);
  return parked == 0 ? 0 : -1;
}

/* SC_STEP_PARKED or SC_STEP_PARK_FAILED, after park */
static sc_step_result park_step(sc_queue* queue) {
  return park(queue) == 0 ? SC_STEP_PARKED : SC_STEP_PARK_FAILED;
}

void sc_queue_init(sc_queue* queue, const sc_queue_config* config) {
  memset(queue, 0, sizeof *queue);
  queue->config = *config;
  /* ids go on above the ledger's newest task: a restart never reuses
   * one (stats would land on an old line) */
  queue->next_id = 1;
  if(config->ledger != NULL) {
    uint32_t last_id = sc_ledger_last_task_id(config->ledger);
    if(last_id < UINT32_MAX) queue->next_id = last_id + 1;
  }
  sc_lock_init(&queue->lock);
}

void sc_queue_destroy(sc_queue* queue) { sc_lock_destroy(&queue->lock); }

sc_add_result sc_queue_add(sc_queue* queue, const sc_task* task, uint32_t* id,
                           char reason[SC_REASON_MAX]) {
  reason[0] = 0;
  *id = SC_NO_TASK;
  sc_add_result answer = check_fields(task, reason);
  if(answer != SC_ADD_QUEUED) return answer;
  sc_lock_take(&queue->lock);
  bool is_detached_kind =
    task->kind == SC_TASK_ARCHIVE && task->focus.form == SC_FOCUS_OFFSET;
  if(queue->is_detached && is_detached_kind == false) {
    say_reason(reason, "detached: archive tasks with an offset only");
    sc_lock_give(&queue->lock);
    return SC_ADD_DETACHED;
  }
  if(is_task_safe(queue, task, reason) == false) {
    sc_lock_give(&queue->lock);
    return SC_ADD_UNSAFE;
  }
  for(uint32_t index = 0; index < SC_QUEUE_SLOTS; index++) {
    const sc_queue_slot* slot = &queue->slots[index];
    bool is_taken = slot->is_used &&
                    slot->state != SC_TASK_FAILED &&
                    slot->state != SC_TASK_STOPPED &&
                    strcmp(slot->task.strip, task->strip) == 0 &&
                    strcmp(slot->task.name, task->name) == 0;
    if(is_taken) {
      say_reason(reason, "name exists");
      sc_lock_give(&queue->lock);
      return SC_ADD_NAME_EXISTS;
    }
  }
  sc_queue_slot* slot = find_free_slot(queue);
  if(slot == NULL) {
    say_reason(reason, "queue full");
    sc_lock_give(&queue->lock);
    return SC_ADD_FULL;
  }
  /* the slot may be reused below: its old task leaves no count behind
   * (it ended; the job keeps counting it) */
  sc_queue_strip* entry = take_strip(queue, task->strip);
  if(entry == NULL) {
    say_reason(reason, "too many strips");
    sc_lock_give(&queue->lock);
    return SC_ADD_FULL;
  }
  entry->total++;
  memset(slot, 0, sizeof *slot);
  slot->is_used = true;
  slot->id = queue->next_id;
  queue->next_id++;
  slot->task = *task;
  slot->state = SC_TASK_QUEUED;
  *id = slot->id;
  note_change(queue);
  sc_lock_give(&queue->lock);
  return SC_ADD_QUEUED;
}

sc_answer_result sc_queue_answer_focus(sc_queue* queue, uint32_t id,
                                       const sc_focus* answer,
                                       char reason[SC_REASON_MAX]) {
  reason[0] = 0;
  sc_lock_take(&queue->lock);
  sc_queue_slot* slot = find_slot(queue, id);
  sc_answer_result result = SC_ANSWER_ACCEPTED;
  if(slot == NULL) {
    result = SC_ANSWER_UNKNOWN;
  } else if(slot->state != SC_TASK_WAITING || slot->is_delete_asked) {
    result = SC_ANSWER_NOT_WAITING;
  } else if(answer->form == SC_FOCUS_OFFSET) {
    sc_window window = window_at(&slot->task, answer->offset);
    if(is_safe(queue, &window, reason)) {
      slot->window_offset = answer->offset;
      slot->phase = SC_PHASE_WINDOW;
      slot->state = SC_TASK_RUNNING;
    } else {
      result = SC_ANSWER_UNSAFE;
    }
  } else if(answer->form == SC_FOCUS_SWEEP &&
            answer->sweep_count >= 1 &&
            answer->sweep_count <= SC_FOCUS_CROPS_MAX) {
    if(slot->crops_done + answer->sweep_count > SC_FOCUS_CROPS_MAX) {
      result = SC_ANSWER_TOO_MANY_CROPS;
    }
    for(uint32_t index = 0;
        index < answer->sweep_count && result == SC_ANSWER_ACCEPTED; index++) {
      sc_window crop = crop_at(&slot->task, answer->sweep[index]);
      if(is_safe(queue, &crop, reason) == false) result = SC_ANSWER_UNSAFE;
    }
    if(result == SC_ANSWER_ACCEPTED) {
      memcpy(slot->pending, answer->sweep, sizeof slot->pending);
      slot->pending_count = answer->sweep_count;
      slot->phase = SC_PHASE_SWEEP;
      slot->state = SC_TASK_RUNNING;
    }
  } else {
    result = SC_ANSWER_BAD;
  }
  if(result == SC_ANSWER_ACCEPTED) note_change(queue);
  sc_lock_give(&queue->lock);
  return result;
}

sc_delete_result sc_queue_delete(sc_queue* queue, uint32_t id) {
  sc_lock_take(&queue->lock);
  sc_queue_slot* slot = find_slot(queue, id);
  sc_delete_result result = SC_DELETE_DROPPED;
  if(slot == NULL) {
    result = SC_DELETE_UNKNOWN;
  } else if(slot->state == SC_TASK_RUNNING || slot->state == SC_TASK_WAITING) {
    slot->is_delete_asked = true;
    queue->abort = 1;
    result = SC_DELETE_STOPPING;
    note_change(queue);
  } else {
    if(slot->state == SC_TASK_QUEUED) drop_from_strip(queue, slot);
    memset(slot, 0, sizeof *slot);
    forget_job_if_empty(queue);
    note_change(queue);
  }
  sc_lock_give(&queue->lock);
  return result;
}

uint32_t sc_queue_clear_queued(sc_queue* queue) {
  uint32_t dropped = 0;
  sc_lock_take(&queue->lock);
  for(uint32_t index = 0; index < SC_QUEUE_SLOTS; index++) {
    sc_queue_slot* slot = &queue->slots[index];
    if(slot->is_used && slot->state == SC_TASK_QUEUED) {
      drop_from_strip(queue, slot);
      memset(slot, 0, sizeof *slot);
      dropped++;
    }
  }
  if(dropped > 0) {
    forget_job_if_empty(queue);
    note_change(queue);
  }
  sc_lock_give(&queue->lock);
  return dropped;
}

void sc_queue_end_job(sc_queue* queue) {
  sc_lock_take(&queue->lock);
  queue->is_end_job_asked = true;
  /* tasks added from now on are the next job's */
  queue->end_before_id = queue->next_id;
  queue->abort = 1;
  note_change(queue);
  sc_lock_give(&queue->lock);
}

bool sc_queue_has_job(sc_queue* queue) {
  sc_lock_take(&queue->lock);
  bool has_job = has_job_locked(queue);
  sc_lock_give(&queue->lock);
  return has_job;
}

int32_t sc_queue_detach(sc_queue* queue, char reason[SC_REASON_MAX]) {
  reason[0] = 0;
  sc_lock_take(&queue->lock);
  int32_t answer = 0;
  if(has_job_locked(queue) == false) {
    say_reason(reason, "no job");
    answer = -1;
  }
  for(uint32_t index = 0; answer == 0 && index < SC_QUEUE_SLOTS; index++) {
    const sc_queue_slot* slot = &queue->slots[index];
    if(slot->is_used == false || is_ended(slot->state)) continue;
    bool is_archive = slot->task.kind == SC_TASK_ARCHIVE &&
                      slot->task.focus.form == SC_FOCUS_OFFSET;
    if(is_archive) continue;
    snprintf(reason, SC_REASON_MAX, "task %s is %s: it needs the page",
             slot->task.name, kind_text(slot->task.kind));
    answer = -1;
  }
  if(answer == 0 && queue->is_detached == false) {
    queue->is_detached = true;
    note_change(queue);
  }
  sc_lock_give(&queue->lock);
  return answer;
}

bool sc_queue_is_detached(sc_queue* queue) {
  sc_lock_take(&queue->lock);
  bool is_detached = queue->is_detached;
  sc_lock_give(&queue->lock);
  return is_detached;
}

uint32_t sc_queue_snapshot(sc_queue* queue,
                           sc_task_status tasks[SC_QUEUE_SLOTS],
                           sc_queue_status* status) {
  uint32_t count = 0;
  uint32_t after_id = 0;
  sc_lock_take(&queue->lock);
  /* in id order: each round takes the smallest id after the last one */
  for(;;) {
    const sc_queue_slot* next = NULL;
    for(uint32_t index = 0; index < SC_QUEUE_SLOTS; index++) {
      const sc_queue_slot* slot = &queue->slots[index];
      if(slot->is_used == false || slot->id <= after_id) continue;
      if(next == NULL || slot->id < next->id) next = slot;
    }
    if(next == NULL) break;
    sc_task_status* status = &tasks[count];
    memset(status, 0, sizeof *status);
    status->id = next->id;
    memcpy(status->strip, next->task.strip, sizeof status->strip);
    memcpy(status->name, next->task.name, sizeof status->name);
    memcpy(status->connection, next->task.connection,
           sizeof status->connection);
    memcpy(status->frames, next->task.frames, sizeof status->frames);
    status->kind = next->task.kind;
    status->state = next->state;
    memcpy(status->reason, next->reason, sizeof status->reason);
    status->crops_done = next->crops_done;
    count++;
    after_id = next->id;
  }
  if(status != NULL) {
    status->revision = queue->revision;
    status->is_park_failed = queue->is_park_failed;
    status->is_detached = queue->is_detached;
    /* lock order: the queue's, then the ledger's (as write_ledger_line) */
    status->is_ledger_failed = queue->config.ledger != NULL &&
                               sc_ledger_is_store_failed(queue->config.ledger);
  }
  sc_lock_give(&queue->lock);
  return count;
}

uint64_t sc_queue_wait_for_change(sc_queue* queue, uint64_t since,
                                  uint32_t timeout_ms) {
  uint32_t start_ms = read_clock(queue);
  sc_lock_take(&queue->lock);
  for(;;) {
    uint32_t spent_ms = read_clock(queue) - start_ms;
    if(queue->revision != since || spent_ms >= timeout_ms) break;
    sc_lock_wait(&queue->lock, timeout_ms - spent_ms);
  }
  uint64_t revision = queue->revision;
  sc_lock_give(&queue->lock);
  return revision;
}

/* the progress of one task's scans */
typedef struct task_progress {
  /* the queue (its outputs' progress function) */
  sc_queue* queue;
  /* the task */
  uint32_t id;
} task_progress;

static void report_progress(void* context, const ft_progress* event) {
  const task_progress* target = context;
  const sc_queue_outputs* outputs = &target->queue->config.outputs;
  if(outputs->progress != NULL) {
    outputs->progress(outputs->context, target->id, event);
  }
}

/* How one scan of a task went. */
typedef enum {
  SCAN_DONE,
  SCAN_FAILED,
  SCAN_REFUSED,
  SCAN_NO_OUTPUT
} scan_outcome;

/* One scan of a task (no lock held): its outputs opened, the window
 * (or the preview) scanned, the outputs closed. crop 0: the window. */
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
  context.abort = &queue->abort;
  context.lamp = queue->config.lamp;
  context.first_hold_ms = queue->config.first_hold_ms;
  context.image_hooks_on = false;
  context.lens = queue->config.lens;
  context.sinks = &sinks;
  context.progress = report_progress;
  context.progress_context = &target;
  context.message = queue->config.message;

  sc_lock_take(&queue->lock);
  queue->needs_park = true;
  sc_lock_give(&queue->lock);

  sc_window_outcome outcome;
  if(task->kind == SC_TASK_PREVIEW) {
    outcome = scanner->scan_preview != NULL
                ? scanner->scan_preview(scanner->context, 0,
                                        SC_QUEUE_SCAN_HOLD_MS, &context, result)
                : sc_scan_preview(0, SC_QUEUE_SCAN_HOLD_MS, &context, result);
  } else {
    /* an archive window only: its crops (crop > 0) are refused anyway */
    int64_t keep_lines = task->kind == SC_TASK_ARCHIVE && crop == CROP_WINDOW
                           ? queue->config.keep_lines_max
                           : 0;
    outcome = scanner->scan_window != NULL
                ? scanner->scan_window(scanner->context, window, keep_lines,
                                       SC_QUEUE_SCAN_HOLD_MS, &context, result)
                : sc_scan_window(window, keep_lines, SC_QUEUE_SCAN_HOLD_MS,
                                 &context, result);
  }
  outputs->close(outputs->context, id, task, crop, result,
                 outcome == SC_WINDOW_SCANNED);
  switch(outcome) {
    case SC_WINDOW_SCANNED:
      return SCAN_DONE;
    case SC_WINDOW_FAILED:
      return SCAN_FAILED;
    case SC_WINDOW_REFUSED:
      return SCAN_REFUSED;
  }
  return SCAN_FAILED;
}

static const char* failure_reason(scan_outcome outcome) {
  switch(outcome) {
    case SCAN_DONE:
    case SCAN_FAILED:
      return REASON_SCAN_FAILED;
    case SCAN_REFUSED:
      return REASON_REFUSED;
    case SCAN_NO_OUTPUT:
      return REASON_OUTPUT;
  }
  return REASON_SCAN_FAILED;
}

/* Every queued archive task to a connection stops with reason (lock
 * held). They never ran: no ledger line, and they stay counted in their
 * strip (stopped, not dropped). */
static void stop_target_tasks(sc_queue* queue, const char* reason) {
  for(uint32_t index = 0; index < SC_QUEUE_SLOTS; index++) {
    sc_queue_slot* slot = &queue->slots[index];
    if(slot->is_used == false || slot->state != SC_TASK_QUEUED) continue;
    if(slot->task.kind != SC_TASK_ARCHIVE ||
       slot->task.output != SC_OUTPUT_CONNECTION) {
      continue;
    }
    end_slot(queue, slot, SC_TASK_STOPPED, reason);
  }
}

/* The outputs' word on a scan (no lock held): the verdict, reason
 * filled for TASK and JOB. */
static sc_verdict ask_verdict(sc_queue* queue, uint32_t id, const sc_task* task,
                              char reason[SC_REASON_MAX]) {
  const sc_queue_outputs* outputs = &queue->config.outputs;
  reason[0] = 0;
  if(outputs->verdict == NULL) return SC_VERDICT_NONE;
  return outputs->verdict(outputs->context, id, task, reason);
}

/* A failed task's end with its verdict (lock held): the outputs' reason,
 * else the queue's; JOB stops the target tasks too. */
static void fail_slot(sc_queue* queue, sc_queue_slot* slot,
                      scan_outcome outcome, sc_verdict verdict,
                      const char* said) {
  if(verdict == SC_VERDICT_NONE) {
    end_slot(queue, slot, SC_TASK_FAILED, failure_reason(outcome));
    return;
  }
  end_slot(queue, slot, SC_TASK_FAILED, said);
  if(verdict == SC_VERDICT_JOB) stop_target_tasks(queue, said);
}

/* After a task ended on its own (lock held on entry, given back here):
 * its ledger line, then its then. */
static sc_step_result finish_task(sc_queue* queue, sc_queue_slot* slot) {
  write_ledger_line(queue, slot);
  bool is_home = slot->task.then == SC_THEN_HOME;
  forget_job_if_empty(queue);
  if(is_home == false) {
    queue->is_holding = true;
    queue->hold_since_ms = read_clock(queue);
  }
  sc_lock_give(&queue->lock);
  if(is_home) park(queue);
  return SC_STEP_RAN;
}

/* The executor leaves the task as it is: a delete, the job's end or a
 * stop ends it (lock held). */
static bool is_interrupted(const sc_queue* queue, const sc_queue_slot* slot) {
  return slot->is_delete_asked ||
         queue->is_end_job_asked ||
         queue->is_stop_asked;
}

/* The head task's pending sweep crops, then waiting (no lock held). */
static sc_step_result run_sweep(sc_queue* queue, sc_queue_slot* slot) {
  for(;;) {
    sc_lock_take(&queue->lock);
    if(is_interrupted(queue, slot)) {
      sc_lock_give(&queue->lock);
      return SC_STEP_RAN;
    }
    if(slot->pending_count == 0) {
      slot->state = SC_TASK_WAITING;
      slot->phase = SC_PHASE_NONE;
      slot->waiting_since_ms = read_clock(queue);
      note_change(queue);
      sc_lock_give(&queue->lock);
      return SC_STEP_RAN;
    }
    int64_t offset = slot->pending[0];
    memmove(slot->pending, slot->pending + 1,
            (slot->pending_count - 1) * sizeof slot->pending[0]);
    slot->pending_count--;
    uint32_t crop = slot->crops_done + 1;
    sc_task task = slot->task;
    uint32_t id = slot->id;
    sc_lock_give(&queue->lock);

    ft_progress event;
    memset(&event, 0, sizeof event);
    event.type = FT_PROGRESS_FOCUS;
    event.step = crop;
    event.offset = offset;
    task_progress target;
    target.queue = queue;
    target.id = id;
    report_progress(&target, &event);

    sc_window window = crop_at(&task, offset);
    sc_scan_result result;
    scan_outcome outcome = scan_once(queue, id, &task, crop, &window, &result);

    char said[SC_REASON_MAX];
    sc_verdict verdict = outcome == SCAN_DONE
                           ? SC_VERDICT_NONE
                           : ask_verdict(queue, id, &task, said);

    sc_lock_take(&queue->lock);
    slot->crop_offsets[slot->crops_done] = offset;
    slot->crops_done++;
    note_change(queue);
    if(outcome != SCAN_DONE) {
      if(is_interrupted(queue, slot)) {
        sc_lock_give(&queue->lock);
        return SC_STEP_RAN;
      }
      fail_slot(queue, slot, outcome, verdict, said);
      return finish_task(queue, slot);
    }
    sc_lock_give(&queue->lock);
  }
}

/* The head task's window (or preview) scan (no lock held). */
static sc_step_result run_window(sc_queue* queue, sc_queue_slot* slot) {
  sc_lock_take(&queue->lock);
  if(is_interrupted(queue, slot)) {
    sc_lock_give(&queue->lock);
    return SC_STEP_RAN;
  }
  slot->is_window_started = true;
  if(slot->task.kind == SC_TASK_FOCUS) {
    /* the answer is the measurement: nothing to scan */
    end_slot(queue, slot, SC_TASK_DONE, "");
    return finish_task(queue, slot);
  }
  sc_task task = slot->task;
  uint32_t id = slot->id;
  sc_window window = window_at(&task, slot->window_offset);
  sc_lock_give(&queue->lock);

  sc_scan_result result;
  scan_outcome outcome =
    scan_once(queue, id, &task, CROP_WINDOW, &window, &result);
  /* a finished scan too: its writer may have failed at the end */
  char said[SC_REASON_MAX];
  sc_verdict verdict = ask_verdict(queue, id, &task, said);

  sc_lock_take(&queue->lock);
  slot->kept_lines = result.kept_lines;
  /* done: the outputs' note, if any, is its reason (the DNG's name) */
  if(outcome == SCAN_DONE && verdict == SC_VERDICT_NONE) {
    end_slot(queue, slot, SC_TASK_DONE, said);
    return finish_task(queue, slot);
  }
  if(is_interrupted(queue, slot)) {
    sc_lock_give(&queue->lock);
    return SC_STEP_RAN;
  }
  fail_slot(queue, slot, outcome, verdict, said);
  return finish_task(queue, slot);
}

/* A deleted running or waiting task (lock held on entry, given back). */
static sc_step_result stop_task(sc_queue* queue, sc_queue_slot* slot) {
  end_slot(queue, slot, SC_TASK_STOPPED, REASON_DELETED);
  const sc_queue_outputs* outputs = &queue->config.outputs;
  if(outputs->discard != NULL) {
    outputs->discard(outputs->context, slot->id, &slot->task);
  }
  write_ledger_line(queue, slot);
  forget_job_if_empty(queue);
  sc_lock_give(&queue->lock);
  return park_step(queue);
}

/* strip's stopped task bodies, in id order, one per line, into
 * resume_text (lock held). Returns the length. */
static size_t build_resume(sc_queue* queue, const char* strip,
                           const bool was_stopped[SC_QUEUE_SLOTS]) {
  size_t length = 0;
  uint32_t after_id = 0;
  for(;;) {
    const sc_queue_slot* next = NULL;
    for(uint32_t index = 0; index < SC_QUEUE_SLOTS; index++) {
      const sc_queue_slot* slot = &queue->slots[index];
      if(was_stopped[index] == false ||
         slot->id <= after_id ||
         strcmp(slot->task.strip, strip) != 0) {
        continue;
      }
      if(next == NULL || slot->id < next->id) next = slot;
    }
    if(next == NULL) break;
    after_id = next->id;
    size_t body_length = strlen(next->task.body);
    if(length + body_length + 1 < sizeof queue->resume_text) {
      memcpy(queue->resume_text + length, next->task.body, body_length);
      queue->resume_text[length + body_length] = '\n';
      length += body_length + 1;
    } else {
      /* cannot happen (resume_text holds every slot's longest body):
       * said, never dropped in silence */
      sc_say(queue->config.message, SC_MESSAGE_ERROR,
             "strip.resume of %s: no room for task %" PRIu32 "\n", strip,
             next->id);
    }
  }
  queue->resume_text[length] = 0;
  return length;
}

/* The job's end, section 7 of the spec (lock held on entry, given back).
 * The job is the tasks with ids below end_before_id; those added after
 * sc_queue_end_job are the next job's and stay queued. */
static sc_step_result end_job(sc_queue* queue) {
  const sc_queue_outputs* outputs = &queue->config.outputs;
  bool was_stopped[SC_QUEUE_SLOTS];
  /* per strip entry: its tasks of the next job (not counted here) */
  uint32_t later[SC_QUEUE_STRIPS];
  memset(later, 0, sizeof later);
  uint32_t end_before_id = queue->end_before_id;
  queue->is_end_job_asked = false;
  queue->end_before_id = 0;
  /* 1, 2: abort the running or waiting task, its outputs go; the queued
   * ones are cleared */
  for(uint32_t index = 0; index < SC_QUEUE_SLOTS; index++) {
    sc_queue_slot* slot = &queue->slots[index];
    bool is_open = slot->is_used && is_ended(slot->state) == false;
    was_stopped[index] = is_open && slot->id < end_before_id;
    if(is_open && slot->id >= end_before_id) {
      sc_queue_strip* entry = find_strip(queue, slot->task.strip);
      /* safe: entry points into strips: 0..SC_QUEUE_STRIPS - 1 */
      if(entry != NULL) later[(size_t)(entry - queue->strips)]++;
    }
    if(was_stopped[index] == false) continue;
    bool was_started = slot->state != SC_TASK_QUEUED;
    end_slot(queue, slot, SC_TASK_STOPPED, REASON_JOB_ENDED);
    if(was_started && outputs->discard != NULL) {
      outputs->discard(outputs->context, slot->id, &slot->task);
    }
    write_ledger_line(queue, slot);
  }
  /* 4: per strip of the job, in the order they came, its unfinished
   * bodies and its job line (a strip with only next-job tasks has none) */
  for(uint32_t index = 0; index < SC_QUEUE_STRIPS; index++) {
    const sc_queue_strip* entry = &queue->strips[index];
    if(entry->is_used == false || entry->total <= later[index]) continue;
    size_t length = build_resume(queue, entry->name, was_stopped);
    if(length > 0 && outputs->write_resume != NULL) {
      outputs->write_resume(outputs->context, entry->name, queue->resume_text,
                            length);
    }
    if(queue->config.ledger != NULL &&
       sc_ledger_add_job(queue->config.ledger, entry->name, entry->done,
                         entry->total - later[index],
                         RESULT_INTERRUPTED) != 0) {
      sc_say(queue->config.message, SC_MESSAGE_ERROR,
             "ledger: the job line of %s not stored\n", entry->name);
    }
  }
  /* the next job: the tasks added after the request, nothing done yet */
  for(uint32_t index = 0; index < SC_QUEUE_STRIPS; index++) {
    sc_queue_strip* entry = &queue->strips[index];
    entry->done = 0;
    entry->total = later[index];
    entry->is_used = later[index] > 0;
  }
  forget_job_if_empty(queue);
  /* the job that was detached is over (the next job's tasks are not) */
  queue->is_detached = false;
  queue->is_holding = false;
  note_change(queue);
  sc_lock_give(&queue->lock);
  /* 3: park (after the files: a park that fails leaves them written) */
  park(queue);
  return SC_STEP_ENDED_JOB;
}

sc_step_result sc_queue_step(sc_queue* queue) {
  sc_lock_take(&queue->lock);
  if(queue->is_end_job_asked) return end_job(queue);
  sc_queue_slot* head = find_head(queue);
  if(head != NULL && head->is_delete_asked) return stop_task(queue, head);
  uint32_t now_ms = read_clock(queue);
  if(head != NULL && head->state == SC_TASK_WAITING) {
    if(now_ms - head->waiting_since_ms >= SC_FOCUS_ANSWER_MS) {
      end_slot(queue, head, SC_TASK_FAILED, REASON_NO_ANSWER);
      return finish_task(queue, head);
    }
    sc_lock_give(&queue->lock);
    return SC_STEP_WAITING;
  }
  /* stopping: no task starts or goes on (sc_queue_stop ends it) */
  if(head != NULL && queue->is_stop_asked) {
    sc_lock_give(&queue->lock);
    return SC_STEP_IDLE;
  }
  if(head != NULL) {
    /* a park that failed must succeed before the next task starts */
    if(head->state == SC_TASK_QUEUED && queue->is_park_failed) {
      sc_lock_give(&queue->lock);
      return park_step(queue);
    }
    if(head->state == SC_TASK_QUEUED) {
      head->state = SC_TASK_RUNNING;
      head->started_ms = now_ms;
      head->has_run = true;
      if(head->task.kind == SC_TASK_PREVIEW ||
         head->task.focus.form == SC_FOCUS_OFFSET) {
        head->phase = SC_PHASE_WINDOW;
        head->window_offset = head->task.focus.offset;
      } else {
        head->phase = SC_PHASE_SWEEP;
        memcpy(head->pending, head->task.focus.sweep, sizeof head->pending);
        head->pending_count = head->task.focus.sweep_count;
      }
      note_change(queue);
    }
    /* a new task starts unaborted (a stop asked returned above) */
    queue->abort = 0;
    queue->is_holding = false;
    sc_task_phase phase = head->phase;
    sc_lock_give(&queue->lock);
    if(phase == SC_PHASE_SWEEP) return run_sweep(queue, head);
    return run_window(queue, head);
  }
  if(queue->is_holding) {
    if(now_ms - queue->hold_since_ms >= SC_QUEUE_HOLD_MS) {
      sc_lock_give(&queue->lock);
      return park_step(queue);
    }
    sc_lock_give(&queue->lock);
    return SC_STEP_HOLDING;
  }
  if(queue->needs_park) {
    sc_lock_give(&queue->lock);
    return park_step(queue);
  }
  sc_lock_give(&queue->lock);
  return SC_STEP_IDLE;
}

static void run_executor(void* argument) {
  sc_queue* queue = argument;
  sc_lock_take(&queue->lock);
  while(queue->is_stop_asked == false) {
    sc_lock_give(&queue->lock);
    sc_step_result step = sc_queue_step(queue);
    sc_lock_take(&queue->lock);
    bool is_resting = step == SC_STEP_IDLE ||
                      step == SC_STEP_WAITING ||
                      step == SC_STEP_HOLDING ||
                      step == SC_STEP_PARK_FAILED;
    if(is_resting && queue->is_stop_asked == false) {
      sc_lock_wait(&queue->lock, SC_QUEUE_TICK_MS);
    }
  }
  sc_lock_give(&queue->lock);
}

int32_t sc_queue_start(sc_queue* queue) {
  sc_lock_take(&queue->lock);
  /* one executor: a second start is refused */
  if(queue->is_thread_running) {
    sc_lock_give(&queue->lock);
    return -1;
  }
  queue->is_thread_running = true;
  queue->is_stop_asked = false;
  sc_lock_give(&queue->lock);
  if(sc_thread_start(&queue->thread, run_executor, queue) == 0) return 0;
  sc_lock_take(&queue->lock);
  queue->is_thread_running = false;
  sc_lock_give(&queue->lock);
  return -1;
}

int32_t sc_queue_stop(sc_queue* queue) {
  sc_lock_take(&queue->lock);
  if(queue->is_thread_running == false) {
    sc_lock_give(&queue->lock);
    return 0;
  }
  queue->is_stop_asked = true;
  queue->abort = 1;
  note_change(queue);
  sc_lock_give(&queue->lock);
  sc_thread_join(&queue->thread);
  /* the executor is gone: the task it left running or waiting ends */
  sc_lock_take(&queue->lock);
  queue->is_thread_running = false;
  queue->is_stop_asked = false;
  const sc_queue_outputs* outputs = &queue->config.outputs;
  for(uint32_t index = 0; index < SC_QUEUE_SLOTS; index++) {
    sc_queue_slot* slot = &queue->slots[index];
    bool is_started =
      slot->state == SC_TASK_RUNNING || slot->state == SC_TASK_WAITING;
    if(slot->is_used == false || is_started == false) continue;
    end_slot(queue, slot, SC_TASK_STOPPED,
             slot->is_delete_asked ? REASON_DELETED : REASON_QUEUE_STOPPED);
    if(outputs->discard != NULL) {
      outputs->discard(outputs->context, slot->id, &slot->task);
    }
    write_ledger_line(queue, slot);
  }
  forget_job_if_empty(queue);
  bool needs_park = queue->needs_park;
  sc_lock_give(&queue->lock);
  if(needs_park == false) return 0;
  return park(queue);
}
