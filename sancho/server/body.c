/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "body.h"

#include <inttypes.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* a key's text at its longest, NUL included */
#define KEY_MAX 16
/* a string field's text at its longest, NUL included (dir is the
 * longest field) */
#define TEXT_MAX SC_TASK_DIR_MAX
/* printable ASCII, the only characters a string may hold */
#define FIRST_PRINTABLE ' '
#define LAST_PRINTABLE '~'

/* Where the parser is in the text, and why it stopped. */
typedef struct reader {
  /* the next byte, and one past the last */
  const char* at;
  const char* end;
  /* the text's first byte (a refusal names the offset) */
  const char* start;
  /* why it was refused */
  char* reason;
  /* a refusal was said: later ones keep the first */
  bool is_refused;
} reader;

/* Refuses with a reason (the first one stays). Returns -1. */
static int32_t refuse(reader* r, const char* format, ...) {
  if(r->is_refused) return -1;
  va_list arguments;
  va_start(arguments, format);
  vsnprintf(r->reason, BODY_REASON_MAX, format, arguments);
  va_end(arguments);
  r->is_refused = true;
  return -1;
}

/* Refuses with "bad JSON at byte N". Returns -1. */
static int32_t refuse_syntax(reader* r) {
  /* safe: at is at or after start, inside the text */
  return refuse(r, "bad JSON at byte %lu", (unsigned long)(r->at - r->start));
}

static void skip_space(reader* r) {
  while(r->at < r->end &&
        (*r->at == ' ' || *r->at == '\t' || *r->at == '\n' || *r->at == '\r')) {
    r->at++;
  }
}

/* true (and past it) when the next byte after any space is c */
static bool take(reader* r, char c) {
  skip_space(r);
  if(r->at < r->end && *r->at == c) {
    r->at++;
    return true;
  }
  return false;
}

/* A string: printable ASCII, escapes \" and \\ only, into out
 * (capacity, NUL included). 0, or -1 (refused). */
static int32_t read_string(reader* r, char* out, size_t capacity,
                           const char* field) {
  if(take(r, '"') == false) return refuse_syntax(r);
  size_t length = 0;
  for(;;) {
    if(r->at >= r->end) return refuse_syntax(r);
    char c = *r->at;
    r->at++;
    if(c == '"') break;
    if(c == '\\') {
      if(r->at >= r->end || (*r->at != '"' && *r->at != '\\')) {
        return refuse(r, "%s: only \\\" and \\\\ are escapes", field);
      }
      c = *r->at;
      r->at++;
    } else if(c < FIRST_PRINTABLE || c > LAST_PRINTABLE) {
      return refuse(r, "%s: printable ASCII only", field);
    }
    if(length + 1 >= capacity) return refuse(r, "%s: too long", field);
    out[length] = c;
    length++;
  }
  out[length] = 0;
  return 0;
}

/* An integer: an optional '-', then digits (no leading zero but "0"),
 * within minimum..maximum. 0, or -1 (refused). */
static int32_t read_integer(reader* r, int64_t minimum, int64_t maximum,
                            int64_t* value, const char* field) {
  skip_space(r);
  bool is_negative = false;
  if(r->at < r->end && *r->at == '-') {
    is_negative = true;
    r->at++;
  }
  const char* digits = r->at;
  /* the magnitude, as a negative number: INT64_MIN fits */
  int64_t negative = 0;
  while(r->at < r->end && *r->at >= '0' && *r->at <= '9') {
    int64_t digit = *r->at - '0';
    if(negative < (INT64_MIN + digit) / 10) {
      return refuse(r, "%s: out of range", field);
    }
    negative = negative * 10 - digit;
    r->at++;
  }
  /* safe: r->at is at or after digits */
  size_t count = (size_t)(r->at - digits);
  if(count == 0) return refuse_syntax(r);
  if(count > 1 && digits[0] == '0') return refuse_syntax(r);
  if(r->at < r->end && (*r->at == '.' || *r->at == 'e' || *r->at == 'E')) {
    return refuse(r, "%s: a whole number", field);
  }
  if(is_negative == false && negative == INT64_MIN) {
    return refuse(r, "%s: out of range", field);
  }
  int64_t number = is_negative ? negative : -negative;
  if(number < minimum || number > maximum) {
    return refuse(r, "%s: out of range", field);
  }
  *value = number;
  return 0;
}

/* An integer that fits int32_t. 0, or -1. */
static int32_t read_int32(reader* r, int32_t* value, const char* field) {
  int64_t number;
  if(read_integer(r, INT32_MIN, INT32_MAX, &number, field) != 0) return -1;
  /* safe: read_integer kept it within int32_t */
  *value = (int32_t)number;
  return 0;
}

/* [n, ...] of 0..maximum integers within minimum..maximum. 0, or -1. */
static int32_t read_integers(reader* r, int64_t minimum, int64_t maximum,
                             int64_t* values, uint32_t capacity,
                             uint32_t* count, const char* field) {
  *count = 0;
  if(take(r, '[') == false) return refuse_syntax(r);
  if(take(r, ']')) return 0;
  for(;;) {
    if(*count == capacity) {
      return refuse(r, "%s: at most %" PRIu32 " numbers", field, capacity);
    }
    if(read_integer(r, minimum, maximum, &values[*count], field) != 0) {
      return -1;
    }
    (*count)++;
    if(take(r, ']')) return 0;
    if(take(r, ',') == false) return refuse_syntax(r);
  }
}

/* The next key of an object (after '{' or a value): 1 with key read and
 * its ':' passed, 0 at the closing '}', -1 refused. */
static int32_t next_key(reader* r, bool* is_first, char key[KEY_MAX]) {
  if(take(r, '}')) return 0;
  if(*is_first == false && take(r, ',') == false) return refuse_syntax(r);
  *is_first = false;
  if(read_string(r, key, KEY_MAX, "key") != 0) return -1;
  if(take(r, ':') == false) return refuse_syntax(r);
  return 1;
}

/* key's index in names (count of them), or -1 refused (unknown key, or
 * one seen before: seen is updated). */
static int32_t find_key(reader* r, const char* key, const char* const* names,
                        uint32_t count, bool* seen) {
  for(uint32_t index = 0; index < count; index++) {
    if(strcmp(key, names[index]) != 0) continue;
    if(seen[index]) return refuse(r, "key \"%s\" twice", key);
    seen[index] = true;
    /* safe: index < count, a handful */
    return (int32_t)index;
  }
  return refuse(r, "unknown key \"%s\"", key);
}

/* The text must end after the value (spaces aside). 0, or -1. */
static int32_t expect_end(reader* r) {
  skip_space(r);
  if(r->at != r->end) return refuse_syntax(r);
  return 0;
}

static void start_reader(reader* r, const char* text, size_t length,
                         char reason[BODY_REASON_MAX]) {
  r->at = text;
  r->end = text + length;
  r->start = text;
  r->reason = reason;
  r->is_refused = false;
  reason[0] = 0;
}

/* A rectangle's keys; with ppi and bin, a window's. */
typedef enum { RECT_X, RECT_Y, RECT_W, RECT_H, RECT_PPI, RECT_BIN } rect_key;
static const char* const RECT_KEYS[] = {"x", "y", "w", "h", "ppi", "bin"};
#define RECT_KEYS_CROP 4
#define RECT_KEYS_WINDOW 6

/* {"x","y","w","h"} (key_count 4) or with "ppi","bin" (6), every key
 * needed, into values. 0, or -1. */
static int32_t read_rect(reader* r, uint32_t key_count, int32_t values[6],
                         const char* field) {
  bool seen[RECT_KEYS_WINDOW] = {false};
  if(take(r, '{') == false) return refuse_syntax(r);
  bool is_first = true;
  char key[KEY_MAX];
  int32_t got;
  while((got = next_key(r, &is_first, key)) == 1) {
    int32_t index = find_key(r, key, RECT_KEYS, key_count, seen);
    if(index < 0) return -1;
    if(read_int32(r, &values[index], RECT_KEYS[index]) != 0) return -1;
  }
  if(got < 0) return -1;
  for(uint32_t index = 0; index < key_count; index++) {
    if(seen[index] == false) {
      return refuse(r, "%s: needs %s", field, RECT_KEYS[index]);
    }
  }
  return 0;
}

/* A focus object's keys. */
typedef enum { FOCUS_OFFSET, FOCUS_SWEEP, FOCUS_CROP } focus_key;
static const char* const FOCUS_KEYS[] = {"offset", "sweep", "crop"};
#define FOCUS_KEY_COUNT 3

/* {"offset":N} or {"sweep":[..],"crop":{..}} (is_answer: the sweep
 * without a crop, the task's is reused). 0, or -1. */
static int32_t read_focus(reader* r, bool is_answer, sc_focus* focus) {
  bool seen[FOCUS_KEY_COUNT] = {false};
  memset(focus, 0, sizeof *focus);
  if(take(r, '{') == false) return refuse_syntax(r);
  bool is_first = true;
  char key[KEY_MAX];
  int32_t got;
  while((got = next_key(r, &is_first, key)) == 1) {
    int32_t index = find_key(r, key, FOCUS_KEYS, FOCUS_KEY_COUNT, seen);
    if(index < 0) return -1;
    int32_t crop[RECT_KEYS_WINDOW];
    /* safe: find_key returned one of FOCUS_KEYS' indices */
    switch((focus_key)index) {
      case FOCUS_OFFSET:
        if(read_integer(r, INT64_MIN, INT64_MAX, &focus->offset, "offset") !=
           0) {
          return -1;
        }
        break;
      case FOCUS_SWEEP:
        if(read_integers(r, INT64_MIN, INT64_MAX, focus->sweep,
                         SC_FOCUS_CROPS_MAX, &focus->sweep_count,
                         "sweep") != 0) {
          return -1;
        }
        break;
      case FOCUS_CROP:
        if(read_rect(r, RECT_KEYS_CROP, crop, "crop") != 0) return -1;
        focus->crop_x_um = crop[RECT_X];
        focus->crop_y_um = crop[RECT_Y];
        focus->crop_w_um = crop[RECT_W];
        focus->crop_h_um = crop[RECT_H];
        break;
    }
  }
  if(got < 0) return -1;
  bool has_offset = seen[FOCUS_OFFSET];
  bool has_sweep = seen[FOCUS_SWEEP];
  bool has_crop = seen[FOCUS_CROP];
  if(has_offset && has_sweep == false && has_crop == false) {
    focus->form = SC_FOCUS_OFFSET;
    return 0;
  }
  bool is_sweep_whole =
    has_sweep && has_offset == false && has_crop == (is_answer == false);
  if(is_sweep_whole == false) {
    if(is_answer) return refuse(r, "focus: {\"offset\":N} or {\"sweep\":[..]}");
    return refuse(r, "focus: {\"offset\":N} or {\"sweep\":[..],\"crop\":{..}}");
  }
  if(focus->sweep_count == 0) return refuse(r, "sweep: at least one offset");
  focus->form = SC_FOCUS_SWEEP;
  return 0;
}

/* frames [n, ..] as Sancho keeps them: "3,4". 0, or -1. */
static int32_t read_frames(reader* r, char frames[SC_TASK_FRAMES_MAX]) {
  int64_t numbers[SC_TASK_FRAMES_MAX];
  uint32_t count;
  if(read_integers(r, 0, BODY_FRAME_MAX, numbers, SC_TASK_FRAMES_MAX, &count,
                   "frames") != 0) {
    return -1;
  }
  size_t length = 0;
  frames[0] = 0;
  for(uint32_t index = 0; index < count; index++) {
    int written =
      snprintf(frames + length, SC_TASK_FRAMES_MAX - length,
               index == 0 ? "%" PRId64 : ",%" PRId64, numbers[index]);
    /* safe: written is not negative (checked first) */
    if(written < 0 || (size_t)written >= SC_TASK_FRAMES_MAX - length) {
      return refuse(r, "frames: too many");
    }
    length += (size_t)written;
  }
  return 0;
}

/* A task's keys. */
typedef enum {
  TASK_STRIP,
  TASK_KIND,
  TASK_NAME,
  TASK_DIR,
  TASK_WINDOW,
  TASK_FOCUS,
  TASK_FRAMES,
  TASK_THEN,
  TASK_OUT,
  TASK_NOTE,
  TASK_CONN
} task_key;
static const char* const TASK_KEYS[] = {"strip",  "kind",  "name",   "dir",
                                        "window", "focus", "frames", "then",
                                        "out",    "note",  "conn"};
#define TASK_KEY_COUNT 11

/* the word of each kind, and of each then */
static const char* kind_word(sc_task_kind kind) {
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

static const char* then_word(sc_task_then then) {
  switch(then) {
    case SC_THEN_WAIT:
      return "wait";
    case SC_THEN_HOME:
      return "home";
  }
  return "?";
}

static const char* state_word(sc_task_state state) {
  switch(state) {
    case SC_TASK_QUEUED:
      return "queued";
    case SC_TASK_RUNNING:
      return "running";
    case SC_TASK_WAITING:
      return "waiting";
    case SC_TASK_DONE:
      return "done";
    case SC_TASK_FAILED:
      return "failed";
    case SC_TASK_STOPPED:
      return "stopped";
  }
  return "?";
}

/* name ends in _f<digits>: a focus crop's file name (<name>_f<k>.raw),
 * which would be another task's crop */
static bool is_crop_name(const char* name) {
  size_t length = strlen(name);
  size_t digits = 0;
  while(digits < length &&
        name[length - 1 - digits] >= '0' &&
        name[length - 1 - digits] <= '9') {
    digits++;
  }
  return digits > 0 &&
         length - digits >= 2 &&
         name[length - digits - 2] == '_' &&
         name[length - digits - 1] == 'f';
}

/* the archive note: 1..127 of [A-Za-z0-9 .,=_+-] (sc_queue's rule,
 * which also takes "") */
static bool is_note_text(const char* note) {
  if(note[0] == 0) return false;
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

/* the connection id: [a-z0-9-], 1..31, not starting '-' (sc_target's
 * rule; the body's reason is shorter) */
static bool is_connection_id(const char* id) {
  size_t length = strlen(id);
  if(length < 1 || length >= SC_CONNECTION_ID_MAX) return false;
  for(size_t index = 0; index < length; index++) {
    char character = id[index];
    bool is_ok = (character >= 'a' && character <= 'z') ||
                 (character >= '0' && character <= '9') ||
                 (index > 0 && character == '-');
    if(is_ok == false) return false;
  }
  return true;
}

/* A task's fields after its keys were read: the combinations. 0, or
 * -1. */
static int32_t check_task(reader* r, const sc_task* task, const bool* seen) {
  const char* const needed[] = {"strip", "kind", "name", "then"};
  const task_key needed_keys[] = {TASK_STRIP, TASK_KIND, TASK_NAME, TASK_THEN};
  for(uint32_t index = 0; index < 4; index++) {
    if(seen[needed_keys[index]] == false) {
      return refuse(r, "needs %s", needed[index]);
    }
  }
  switch(task->kind) {
    case SC_TASK_PREVIEW:
      if(seen[TASK_WINDOW] || seen[TASK_FOCUS]) {
        return refuse(r, "preview: no window and no focus");
      }
      break;
    case SC_TASK_SHARE:
    case SC_TASK_ARCHIVE:
    case SC_TASK_FOCUS:
      if(seen[TASK_WINDOW] == false) return refuse(r, "needs window");
      if(seen[TASK_FOCUS] == false) return refuse(r, "needs focus");
      break;
  }
  if(seen[TASK_DIR] && task->kind != SC_TASK_ARCHIVE) {
    return refuse(r, "dir: archive tasks only");
  }
  if(seen[TASK_OUT] && task->kind != SC_TASK_ARCHIVE) {
    return refuse(r, "out: archive tasks only");
  }
  if(seen[TASK_CONN] && task->kind != SC_TASK_ARCHIVE) {
    return refuse(r, "conn: archive tasks only");
  }
  if(seen[TASK_NOTE] && task->kind != SC_TASK_ARCHIVE) {
    return refuse(r, "note: archive tasks only");
  }
  if(task->kind == SC_TASK_ARCHIVE && seen[TASK_OUT] && seen[TASK_CONN]) {
    return refuse(r, "conn: not with out=local");
  }
  if(task->kind == SC_TASK_ARCHIVE && !seen[TASK_OUT] && !seen[TASK_CONN]) {
    return refuse(r, "conn: one of out=local or conn");
  }
  if(is_crop_name(task->name)) {
    return refuse(r, "name: not <name>_f<number> (a focus crop's)");
  }
  return 0;
}

int32_t body_parse_task(const char* text, size_t length, sc_task* task,
                        char reason[BODY_REASON_MAX]) {
  reader r;
  start_reader(&r, text, length, reason);
  memset(task, 0, sizeof *task);
  task->then = SC_THEN_HOME;
  bool seen[TASK_KEY_COUNT] = {false};
  if(take(&r, '{') == false) return refuse_syntax(&r);
  bool is_first = true;
  char key[KEY_MAX];
  int32_t got;
  while((got = next_key(&r, &is_first, key)) == 1) {
    int32_t index = find_key(&r, key, TASK_KEYS, TASK_KEY_COUNT, seen);
    if(index < 0) return -1;
    char word[TEXT_MAX];
    int32_t window[RECT_KEYS_WINDOW];
    int32_t answer = 0;
    /* safe: find_key returned one of TASK_KEYS' indices */
    switch((task_key)index) {
      case TASK_STRIP:
        answer = read_string(&r, task->strip, sizeof task->strip, "strip");
        break;
      case TASK_NAME:
        answer = read_string(&r, task->name, sizeof task->name, "name");
        break;
      case TASK_DIR:
        answer = read_string(&r, task->dir, sizeof task->dir, "dir");
        break;
      case TASK_KIND:
        answer = read_string(&r, word, sizeof word, "kind");
        if(answer != 0) break;
        if(strcmp(word, "preview") == 0) {
          task->kind = SC_TASK_PREVIEW;
        } else if(strcmp(word, "share") == 0) {
          task->kind = SC_TASK_SHARE;
        } else if(strcmp(word, "archive") == 0) {
          task->kind = SC_TASK_ARCHIVE;
        } else if(strcmp(word, "focus") == 0) {
          task->kind = SC_TASK_FOCUS;
        } else {
          answer = refuse(&r, "kind: preview, share, archive or focus");
        }
        break;
      case TASK_THEN:
        answer = read_string(&r, word, sizeof word, "then");
        if(answer != 0) break;
        if(strcmp(word, "wait") == 0) {
          task->then = SC_THEN_WAIT;
        } else if(strcmp(word, "home") == 0) {
          task->then = SC_THEN_HOME;
        } else {
          answer = refuse(&r, "then: wait or home");
        }
        break;
      case TASK_WINDOW:
        answer = read_rect(&r, RECT_KEYS_WINDOW, window, "window");
        if(answer != 0) break;
        task->window.x_um = window[RECT_X];
        task->window.y_um = window[RECT_Y];
        task->window.w_um = window[RECT_W];
        task->window.h_um = window[RECT_H];
        task->window.ppi = window[RECT_PPI];
        task->window.bin = window[RECT_BIN];
        break;
      case TASK_FOCUS:
        answer = read_focus(&r, false, &task->focus);
        break;
      case TASK_FRAMES:
        answer = read_frames(&r, task->frames);
        break;
      case TASK_OUT:
        answer = read_string(&r, word, sizeof word, "out");
        if(answer != 0) break;
        if(strcmp(word, "local") == 0) {
          task->output = SC_OUTPUT_LOCAL;
        } else {
          answer = refuse(&r, "out: local (a target task names conn)");
        }
        break;
      case TASK_NOTE:
        answer = read_string(&r, task->note, sizeof task->note, "note");
        if(answer == 0 && is_note_text(task->note) == false) {
          answer = refuse(&r, "note: 1..127 of A-Z a-z 0-9 space . , = _ + -");
        }
        break;
      case TASK_CONN:
        answer =
          read_string(&r, task->connection, sizeof task->connection, "conn");
        if(answer == 0 && is_connection_id(task->connection) == false) {
          answer = refuse(&r, "conn: [a-z0-9-], 1..31");
        }
        if(answer == 0) task->output = SC_OUTPUT_CONNECTION;
        break;
    }
    if(answer != 0) return -1;
  }
  if(got < 0 || expect_end(&r) != 0) return -1;
  if(check_task(&r, task, seen) != 0) return -1;
  if(body_write_task(task, task->body, sizeof task->body) < 0) {
    return refuse(&r, "task: too long");
  }
  return 0;
}

int32_t body_parse_focus(const char* text, size_t length, sc_focus* answer,
                         char reason[BODY_REASON_MAX]) {
  reader r;
  start_reader(&r, text, length, reason);
  if(read_focus(&r, true, answer) != 0) return -1;
  return expect_end(&r);
}

int32_t body_parse_stats(const char* text, size_t length,
                         char stats[SC_LEDGER_STATS_MAX],
                         char reason[BODY_REASON_MAX]) {
  reader r;
  start_reader(&r, text, length, reason);
  stats[0] = 0;
  if(take(&r, '{') == false) return refuse_syntax(&r);
  bool is_first = true;
  bool seen[1] = {false};
  const char* const keys[] = {"stats"};
  char key[KEY_MAX];
  int32_t got;
  while((got = next_key(&r, &is_first, key)) == 1) {
    if(find_key(&r, key, keys, 1, seen) < 0) return -1;
    if(read_string(&r, stats, SC_LEDGER_STATS_MAX, "stats") != 0) return -1;
  }
  if(got < 0 || expect_end(&r) != 0) return -1;
  if(seen[0] == false) return refuse(&r, "needs stats");
  return 0;
}

/* Where JSON is written. */
typedef struct writer {
  /* the buffer and its size */
  char* out;
  size_t capacity;
  /* bytes written (the NUL not counted) */
  size_t length;
  /* something did not fit: the text is cut */
  bool is_full;
} writer;

static void put(writer* w, const char* format, ...) {
  if(w->is_full) return;
  va_list arguments;
  va_start(arguments, format);
  int written =
    vsnprintf(w->out + w->length, w->capacity - w->length, format, arguments);
  va_end(arguments);
  /* safe: written is not negative (checked first) */
  if(written < 0 || (size_t)written >= w->capacity - w->length) {
    w->is_full = true;
    return;
  }
  w->length += (size_t)written;
}

static void put_string(writer* w, const char* text) {
  put(w, "\"");
  for(const char* at = text; *at != 0 && w->is_full == false; at++) {
    /* safe: unsigned char holds every char value */
    unsigned char c = (unsigned char)*at;
    if(c == '"' || c == '\\') {
      put(w, "\\%c", c);
    } else if(c < FIRST_PRINTABLE) {
      put(w, "\\u%04x", c);
    } else {
      put(w, "%c", c);
    }
  }
  put(w, "\"");
}

/* "3,4" (or "3, 4") as [3,4] */
static void put_frames(writer* w, const char* frames) {
  put(w, "[");
  bool is_first = true;
  const char* at = frames;
  while(*at != 0) {
    if(*at < '0' || *at > '9') {
      at++;
      continue;
    }
    put(w, is_first ? "" : ",");
    is_first = false;
    while(*at >= '0' && *at <= '9') {
      put(w, "%c", *at);
      at++;
    }
  }
  put(w, "]");
}

static int32_t finish(writer* w) {
  if(w->is_full) {
    if(w->capacity > 0) w->out[0] = 0;
    return -1;
  }
  /* safe: length < capacity, which a caller keeps far below 2 GB */
  return (int32_t)w->length;
}

static void start_writer(writer* w, char* out, size_t capacity) {
  w->out = out;
  w->capacity = capacity;
  w->length = 0;
  w->is_full = capacity == 0;
  if(capacity > 0) out[0] = 0;
}

int32_t body_write_string(const char* text, char* out, size_t capacity) {
  writer w;
  start_writer(&w, out, capacity);
  put_string(&w, text);
  return finish(&w);
}

int32_t body_write_task(const sc_task* task, char* out, size_t capacity) {
  writer w;
  start_writer(&w, out, capacity);
  put(&w, "{\"strip\":");
  put_string(&w, task->strip);
  put(&w, ",\"kind\":\"%s\",\"name\":", kind_word(task->kind));
  put_string(&w, task->name);
  if(task->dir[0] != 0) {
    put(&w, ",\"dir\":");
    put_string(&w, task->dir);
  }
  if(task->kind != SC_TASK_PREVIEW) {
    const sc_window* window = &task->window;
    put(&w,
        ",\"window\":{\"x\":%" PRId32 ",\"y\":%" PRId32 ",\"w\":%" PRId32
        ",\"h\":%" PRId32 ",\"ppi\":%" PRId32 ",\"bin\":%" PRId32 "}",
        window->x_um, window->y_um, window->w_um, window->h_um, window->ppi,
        window->bin);
    const sc_focus* focus = &task->focus;
    if(focus->form == SC_FOCUS_SWEEP) {
      put(&w, ",\"focus\":{\"sweep\":[");
      for(uint32_t index = 0; index < focus->sweep_count; index++) {
        put(&w, index == 0 ? "%" PRId64 : ",%" PRId64, focus->sweep[index]);
      }
      put(&w,
          "],\"crop\":{\"x\":%" PRId32 ",\"y\":%" PRId32 ",\"w\":%" PRId32
          ",\"h\":%" PRId32 "}}",
          focus->crop_x_um, focus->crop_y_um, focus->crop_w_um,
          focus->crop_h_um);
    } else {
      put(&w, ",\"focus\":{\"offset\":%" PRId64 "}", focus->offset);
    }
  }
  if(task->kind == SC_TASK_ARCHIVE && task->output == SC_OUTPUT_LOCAL) {
    put(&w, ",\"out\":\"local\"");
  }
  if(task->connection[0] != 0) {
    put(&w, ",\"conn\":");
    put_string(&w, task->connection);
  }
  if(task->note[0] != 0) {
    put(&w, ",\"note\":");
    put_string(&w, task->note);
  }
  put(&w, ",\"frames\":");
  put_frames(&w, task->frames);
  put(&w, ",\"then\":\"%s\"}", then_word(task->then));
  return finish(&w);
}

int32_t body_write_snapshot(uint64_t revision, uint32_t boot,
                            const sc_task_status* tasks, uint32_t count,
                            const sc_queue_status* status, char* out,
                            size_t capacity) {
  writer w;
  start_writer(&w, out, capacity);
  put(&w,
      "{\"rev\":%" PRIu64 ",\"boot\":%" PRIu32
      ",\"is_park_failed\":%s,\"is_ledger_failed\":%s,"
      "\"detached\":%s,\"tasks\":[",
      revision, boot, status->is_park_failed ? "true" : "false",
      status->is_ledger_failed ? "true" : "false",
      status->is_detached ? "true" : "false");
  for(uint32_t index = 0; index < count; index++) {
    const sc_task_status* task = &tasks[index];
    put(&w, "%s{\"id\":%" PRIu32 ",\"strip\":", index == 0 ? "" : ",",
        task->id);
    put_string(&w, task->strip);
    put(&w, ",\"kind\":\"%s\",\"name\":", kind_word(task->kind));
    put_string(&w, task->name);
    if(task->connection[0] != 0) {
      put(&w, ",\"conn\":");
      put_string(&w, task->connection);
    }
    put(&w, ",\"frames\":");
    put_frames(&w, task->frames);
    put(&w, ",\"state\":\"%s\",\"reason\":", state_word(task->state));
    put_string(&w, task->reason);
    put(&w, ",\"crops\":%" PRIu32 "}", task->crops_done);
  }
  put(&w, "]}");
  return finish(&w);
}

int32_t body_write_session(uint64_t revision, uint32_t boot,
                           bool has_controller, uint32_t epoch, char* out,
                           size_t capacity) {
  writer w;
  start_writer(&w, out, capacity);
  put(&w,
      "{\"rev\":%" PRIu64 ",\"boot\":%" PRIu32
      ",\"has_controller\":%s,\"epoch\":%" PRIu32 "}",
      revision, boot, has_controller ? "true" : "false", epoch);
  return finish(&w);
}
