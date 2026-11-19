/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "sc_ledger.h"

#include <inttypes.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* a line being written: its text and how much of it is used */
typedef struct line_builder {
  /* the line */
  char text[SC_LEDGER_LINE_MAX];
  /* bytes written so far */
  size_t length;
  /* something did not fit */
  bool is_full;
} line_builder;

/* Appends printf-style text to line; marks it full when it does not fit. */
static void append(line_builder* line, const char* format, ...) {
  if(line->is_full) return;
  va_list arguments;
  va_start(arguments, format);
  int written = vsnprintf(line->text + line->length,
                          sizeof line->text - line->length, format, arguments);
  va_end(arguments);
  /* safe: checked for negative first */
  if(written < 0 || (size_t)written >= sizeof line->text - line->length) {
    line->is_full = true;
    return;
  }
  /* safe: 0..the room left here (checked above) */
  line->length += (size_t)written;
}

/* Appends text with '"' made '\'' and control characters made spaces:
 * a quoted value never ends early, a line never breaks. */
static void append_quoted(line_builder* line, const char* text) {
  append(line, "\"");
  for(const char* at = text; *at != 0 && line->is_full == false; at++) {
    char character = *at;
    if(character == '"') character = '\'';
    /* safe: unsigned char holds every char value; it puts the high
     * bytes above ' ' so only control characters are replaced */
    if((unsigned char)character < ' ') character = ' ';
    append(line, "%c", character);
  }
  append(line, "\"");
}

/* a task line's start, and the decimal digits of a task id at most */
#define TASK_PREFIX "task id="
#define TASK_ID_DIGITS_MAX 10
#define DECIMAL_BASE 10

/* The id of a "task id=<id> ..." line; 0: not a task line, or no id. */
static uint32_t read_task_id(const char* line) {
  size_t prefix_length = strlen(TASK_PREFIX);
  if(strncmp(line, TASK_PREFIX, prefix_length) != 0) return 0;
  uint64_t id = 0;
  uint32_t digits = 0;
  for(const char* at = line + prefix_length; *at >= '0' && *at <= '9'; at++) {
    digits++;
    if(digits > TASK_ID_DIGITS_MAX) return 0;
    /* safe: *at is '0'..'9' here */
    id = id * DECIMAL_BASE + (uint64_t)(*at - '0');
  }
  if(id > UINT32_MAX) return 0;
  /* safe: at most UINT32_MAX (checked above) */
  return (uint32_t)id;
}

/* A task line was loaded or added (lock held). */
static void note_task_id(sc_ledger* ledger, const char* line) {
  uint32_t id = read_task_id(line);
  if(id > ledger->last_task_id) ledger->last_task_id = id;
}

/* the held stats of task id (lock held); NULL: none */
static sc_ledger_pending* find_pending(sc_ledger* ledger, uint32_t id) {
  for(uint32_t index = 0; index < SC_LEDGER_PENDING_MAX; index++) {
    sc_ledger_pending* pending = &ledger->pending[index];
    if(pending->is_used && pending->id == id) return pending;
  }
  return NULL;
}

/* Holds stats for task id (lock held): a free entry, else the oldest. */
static void hold_stats(sc_ledger* ledger, uint32_t id, const char* stats) {
  sc_ledger_pending* target = NULL;
  for(uint32_t index = 0; index < SC_LEDGER_PENDING_MAX; index++) {
    sc_ledger_pending* pending = &ledger->pending[index];
    if(pending->is_used == false) {
      target = pending;
      break;
    }
    if(target == NULL || pending->order < target->order) target = pending;
  }
  ledger->pending_count++;
  target->is_used = true;
  target->id = id;
  target->order = ledger->pending_count;
  snprintf(target->stats, sizeof target->stats, "%s", stats);
}

/* the slot of the index-th line, oldest first */
static char* line_at(sc_ledger* ledger, uint32_t index) {
  return ledger->lines[(ledger->first + index) % SC_LEDGER_LINES];
}

/* Adds one line (lock held), dropping the oldest when full. */
static void push_line(sc_ledger* ledger, const char* text) {
  if(ledger->count == SC_LEDGER_LINES) {
    ledger->first = (ledger->first + 1) % SC_LEDGER_LINES;
    ledger->count--;
  }
  char* slot = line_at(ledger, ledger->count);
  snprintf(slot, SC_LEDGER_LINE_MAX, "%s", text);
  ledger->count++;
}

/* The whole text into text (lock held); returns the length it needs. */
static size_t join_lines(sc_ledger* ledger, char* text, size_t capacity) {
  /* the length needed, and the whole lines that fit (room for the NUL) */
  size_t length = 0;
  size_t written = 0;
  for(uint32_t index = 0; index < ledger->count; index++) {
    const char* line = line_at(ledger, index);
    size_t line_length = strlen(line);
    if(written == length && length + line_length + 1 < capacity) {
      memcpy(text + length, line, line_length);
      text[length + line_length] = '\n';
      written = length + line_length + 1;
    }
    length += line_length + 1;
  }
  if(capacity > 0) text[written] = 0;
  return length;
}

/* Hands the whole text to the store function (lock held). 0, or -1
 * when the store failed, or the text did not fit whole (nothing handed
 * over; text is sized for every line at its longest, so this does not
 * happen). Either way is_store_failed tells. */
static int32_t store(sc_ledger* ledger) {
  if(ledger->store == NULL) return 0;
  size_t length = join_lines(ledger, ledger->text, sizeof ledger->text);
  bool is_failed =
    length >= sizeof ledger->text ||
    ledger->store(ledger->store_context, ledger->text, length) != 0;
  ledger->is_store_failed = is_failed;
  return is_failed ? -1 : 0;
}

void sc_ledger_init(sc_ledger* ledger, sc_ledger_store* store_function,
                    void* store_context) {
  ledger->first = 0;
  ledger->count = 0;
  ledger->last_task_id = 0;
  memset(ledger->pending, 0, sizeof ledger->pending);
  ledger->pending_count = 0;
  ledger->store = store_function;
  ledger->store_context = store_context;
  ledger->is_store_failed = false;
  sc_lock_init(&ledger->lock);
}

void sc_ledger_destroy(sc_ledger* ledger) { sc_lock_destroy(&ledger->lock); }

uint32_t sc_ledger_load(sc_ledger* ledger, const char* text, size_t length) {
  sc_lock_take(&ledger->lock);
  ledger->first = 0;
  ledger->count = 0;
  size_t start = 0;
  for(size_t index = 0; index < length; index++) {
    if(text[index] != '\n') continue;
    size_t line_length = index - start;
    if(line_length > 0 && line_length < SC_LEDGER_LINE_MAX) {
      char line[SC_LEDGER_LINE_MAX];
      memcpy(line, text + start, line_length);
      line[line_length] = 0;
      push_line(ledger, line);
      note_task_id(ledger, line);
    }
    start = index + 1;
  }
  uint32_t kept = ledger->count;
  sc_lock_give(&ledger->lock);
  return kept;
}

int32_t sc_ledger_add_task(sc_ledger* ledger, const sc_ledger_task* task) {
  line_builder line;
  line.length = 0;
  line.is_full = false;
  append(&line, "task id=%" PRIu32 " time=%" PRId64 " strip=%s kind=%s name=%s",
         task->id, task->time_seconds, task->strip, task->kind, task->name);
  if(task->has_window) {
    append(&line,
           " x=%" PRId32 " y=%" PRId32 " w=%" PRId32 " h=%" PRId32
           " ppi=%" PRId32 " bin=%" PRId32,
           task->x_um, task->y_um, task->w_um, task->h_um, task->ppi,
           task->bin);
  }
  if(task->has_offset) append(&line, " offset=%" PRId64, task->offset);
  for(uint32_t index = 0;
      index < task->sweep_count && index < SC_LEDGER_SWEEP_MAX; index++) {
    append(&line, index == 0 ? " sweep=%" PRId64 : ",%" PRId64,
           task->sweep[index]);
  }
  append(&line, " lines=%" PRId64 " ms=%" PRIu32 " result=%s", task->lines,
         task->duration_ms, task->result);
  if(task->reason != NULL && task->reason[0] != 0) {
    append(&line, " reason=");
    append_quoted(&line, task->reason);
  }
  if(line.is_full) return -1;
  sc_lock_take(&ledger->lock);
  /* stats that came while it ran: attached, if they fit */
  sc_ledger_pending* pending = find_pending(ledger, task->id);
  if(pending != NULL) {
    line_builder with_stats = line;
    append(&with_stats, " stats=");
    append_quoted(&with_stats, pending->stats);
    if(with_stats.is_full == false) line = with_stats;
    pending->is_used = false;
  }
  push_line(ledger, line.text);
  note_task_id(ledger, line.text);
  int32_t stored = store(ledger);
  sc_lock_give(&ledger->lock);
  return stored;
}

int32_t sc_ledger_add_job(sc_ledger* ledger, const char* strip, uint32_t done,
                          uint32_t of, const char* result) {
  line_builder line;
  line.length = 0;
  line.is_full = false;
  append(&line, "job strip=%s done=%" PRIu32 " of=%" PRIu32 " result=%s", strip,
         done, of, result);
  if(line.is_full) return -1;
  sc_lock_take(&ledger->lock);
  push_line(ledger, line.text);
  int32_t stored = store(ledger);
  sc_lock_give(&ledger->lock);
  return stored;
}

/* a word on a line: 1.. printable characters, no space, no '"' */
static bool is_word_ok(const char* word) {
  if(word == NULL || word[0] == 0) return false;
  for(const char* at = word; *at != 0; at++) {
    /* safe: unsigned char holds every char value; the high bytes land
     * above '~' and are refused */
    unsigned char character = (unsigned char)*at;
    if(character <= ' ' || character > '~' || character == '"') return false;
  }
  return true;
}

int32_t sc_ledger_add_file(sc_ledger* ledger, const sc_ledger_file* file) {
  if(is_word_ok(file->strip) == false ||
     is_word_ok(file->file) == false ||
     is_word_ok(file->result) == false) {
    return -1;
  }
  line_builder line;
  line.length = 0;
  line.is_full = false;
  append(&line,
         "file task=%" PRIu32 " time=%" PRId64 " strip=%s frame=%" PRIu32
         " file=%s result=%s bytes=%" PRIu64,
         file->task_id, file->time_seconds, file->strip, file->frame,
         file->file, file->result, file->bytes);
  if(file->reason != NULL && file->reason[0] != 0) {
    append(&line, " reason=");
    append_quoted(&line, file->reason);
  }
  if(line.is_full) return -1;
  sc_lock_take(&ledger->lock);
  /* no note_task_id: only "task id=" lines carry task ids */
  push_line(ledger, line.text);
  int32_t stored = store(ledger);
  sc_lock_give(&ledger->lock);
  return stored;
}

/* stats: 1..SC_LEDGER_STATS_MAX - 1 printable characters, no '"' */
static bool is_stats_text_ok(const char* stats) {
  size_t length = strlen(stats);
  if(length == 0 || length >= SC_LEDGER_STATS_MAX) return false;
  for(size_t index = 0; index < length; index++) {
    /* safe: unsigned char holds every char value; the high bytes land
     * above '~' and are refused */
    unsigned char character = (unsigned char)stats[index];
    if(character < ' ' || character > '~' || character == '"') return false;
  }
  return true;
}

sc_stats_result sc_ledger_add_stats(sc_ledger* ledger, uint32_t id,
                                    const char* stats) {
  if(is_stats_text_ok(stats) == false) return SC_STATS_BAD;
  char prefix[32];
  snprintf(prefix, sizeof prefix, "task id=%" PRIu32 " ", id);
  sc_lock_take(&ledger->lock);
  /* the newest line of that task */
  char* found = NULL;
  for(uint32_t index = ledger->count; index > 0 && found == NULL; index--) {
    char* line = line_at(ledger, index - 1);
    if(strncmp(line, prefix, strlen(prefix)) == 0) found = line;
  }
  sc_stats_result answer = SC_STATS_ADDED;
  if(found == NULL && find_pending(ledger, id) != NULL) {
    answer = SC_STATS_ALREADY;
  } else if(found == NULL && id > ledger->last_task_id) {
    hold_stats(ledger, id, stats);
    answer = SC_STATS_PENDING;
  } else if(found == NULL) {
    answer = SC_STATS_UNKNOWN;
  } else if(strstr(found, " stats=\"") != NULL) {
    /* a reason never holds '"', so this is the stats key */
    answer = SC_STATS_ALREADY;
  } else {
    line_builder line;
    line.length = 0;
    line.is_full = false;
    append(&line, "%s stats=", found);
    append_quoted(&line, stats);
    if(line.is_full) {
      answer = SC_STATS_BAD;
    } else {
      snprintf(found, SC_LEDGER_LINE_MAX, "%s", line.text);
      if(store(ledger) != 0) answer = SC_STATS_NOT_STORED;
    }
  }
  sc_lock_give(&ledger->lock);
  return answer;
}

bool sc_ledger_is_store_failed(sc_ledger* ledger) {
  sc_lock_take(&ledger->lock);
  bool is_failed = ledger->is_store_failed;
  sc_lock_give(&ledger->lock);
  return is_failed;
}

uint32_t sc_ledger_last_task_id(sc_ledger* ledger) {
  sc_lock_take(&ledger->lock);
  uint32_t id = ledger->last_task_id;
  sc_lock_give(&ledger->lock);
  return id;
}

size_t sc_ledger_text(sc_ledger* ledger, char* text, size_t capacity) {
  sc_lock_take(&ledger->lock);
  size_t length = join_lines(ledger, text, capacity);
  sc_lock_give(&ledger->lock);
  return length;
}
