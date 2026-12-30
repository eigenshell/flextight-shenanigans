/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "sc_body.h"

#include <inttypes.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define KEY_MAX 16
#define WORD_MAX SC_TASK_NAME_MAX
#define FIRST_PRINTABLE ' '
#define LAST_PRINTABLE '~'

typedef struct reader {
  const char* at;
  const char* end;
  const char* start;
  char* reason;
  bool is_refused;
} reader;

static int32_t refuse(reader* r, const char* format, ...) {
  if(r->is_refused) return -1;
  va_list arguments;
  va_start(arguments, format);
  vsnprintf(r->reason, SC_BODY_REASON_MAX, format, arguments);
  va_end(arguments);
  r->is_refused = true;
  return -1;
}

static size_t bytes_between(const char* from, const char* at_or_after_from) {
  return (size_t)(at_or_after_from - from);
}

static int32_t refuse_syntax(reader* r) {
  return refuse(r, "bad JSON at byte %lu",
                (unsigned long)bytes_between(r->start, r->at));
}

static void skip_space(reader* r) {
  while(r->at < r->end &&
        (*r->at == ' ' || *r->at == '\t' || *r->at == '\n' || *r->at == '\r')) {
    r->at++;
  }
}

static bool skip_spaces_and_take(reader* r, char c) {
  skip_space(r);
  if(r->at < r->end && *r->at == c) {
    r->at++;
    return true;
  }
  return false;
}

static int32_t read_string(reader* r, char* out, size_t capacity,
                           const char* field) {
  if(skip_spaces_and_take(r, '"') == false) return refuse_syntax(r);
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

static int32_t read_integer(reader* r, int64_t minimum, int64_t maximum,
                            int64_t* value, const char* field) {
  skip_space(r);
  bool is_negative = false;
  if(r->at < r->end && *r->at == '-') {
    is_negative = true;
    r->at++;
  }
  const char* digits = r->at;
  int64_t negated_magnitude = 0;
  while(r->at < r->end && *r->at >= '0' && *r->at <= '9') {
    int64_t digit = *r->at - '0';
    if(negated_magnitude < (INT64_MIN + digit) / 10) {
      return refuse(r, "%s: out of range", field);
    }
    negated_magnitude = negated_magnitude * 10 - digit;
    r->at++;
  }
  size_t count = bytes_between(digits, r->at);
  if(count == 0) return refuse_syntax(r);
  if(count > 1 && digits[0] == '0') return refuse_syntax(r);
  if(r->at < r->end && (*r->at == '.' || *r->at == 'e' || *r->at == 'E')) {
    return refuse(r, "%s: a whole number", field);
  }
  if(is_negative == false && negated_magnitude == INT64_MIN) {
    return refuse(r, "%s: out of range", field);
  }
  int64_t number = is_negative ? negated_magnitude : -negated_magnitude;
  if(number < minimum || number > maximum) {
    return refuse(r, "%s: out of range", field);
  }
  *value = number;
  return 0;
}

static int32_t read_int32(reader* r, int32_t* value, const char* field) {
  int64_t number;
  if(read_integer(r, INT32_MIN, INT32_MAX, &number, field) != 0) return -1;
  *value = (int32_t)number;
  return 0;
}

static int32_t read_integers(reader* r, int64_t minimum, int64_t maximum,
                             int64_t* values, uint32_t capacity,
                             uint32_t* count, const char* field) {
  *count = 0;
  if(skip_spaces_and_take(r, '[') == false) return refuse_syntax(r);
  if(skip_spaces_and_take(r, ']')) return 0;
  for(;;) {
    if(*count == capacity) {
      return refuse(r, "%s: at most %" PRIu32 " numbers", field, capacity);
    }
    if(read_integer(r, minimum, maximum, &values[*count], field) != 0) {
      return -1;
    }
    (*count)++;
    if(skip_spaces_and_take(r, ']')) return 0;
    if(skip_spaces_and_take(r, ',') == false) return refuse_syntax(r);
  }
}

typedef enum { KEY_REFUSED = -1, KEY_OBJECT_END = 0, KEY_READ = 1 } key_step;

static key_step next_key(reader* r, bool* is_first, char key[KEY_MAX]) {
  if(skip_spaces_and_take(r, '}')) return KEY_OBJECT_END;
  if(*is_first == false && skip_spaces_and_take(r, ',') == false) {
    refuse_syntax(r);
    return KEY_REFUSED;
  }
  *is_first = false;
  if(read_string(r, key, KEY_MAX, "key") != 0) return KEY_REFUSED;
  if(skip_spaces_and_take(r, ':') == false) {
    refuse_syntax(r);
    return KEY_REFUSED;
  }
  return KEY_READ;
}

static int32_t find_key(reader* r, const char* key,
                        const char (*names)[KEY_MAX], int32_t count,
                        bool* seen) {
  for(int32_t index = 0; index < count; index++) {
    if(strcmp(key, names[index]) != 0) continue;
    if(seen[index]) return refuse(r, "key \"%s\" twice", key);
    seen[index] = true;
    return index;
  }
  return refuse(r, "unknown key \"%s\"", key);
}

static int32_t expect_end(reader* r) {
  skip_space(r);
  if(r->at != r->end) return refuse_syntax(r);
  return 0;
}

static void start_reader(reader* r, const char* text, size_t length,
                         char reason[SC_BODY_REASON_MAX]) {
  r->at = text;
  r->end = text + length;
  r->start = text;
  r->reason = reason;
  r->is_refused = false;
  reason[0] = 0;
}

typedef enum { RECT_X, RECT_Y, RECT_W, RECT_H, RECT_PPI, RECT_BIN } rect_key;
static const char RECT_KEYS[][KEY_MAX] = {"x", "y", "w", "h", "ppi", "bin"};
#define RECT_KEYS_CROP 4
#define RECT_KEYS_WINDOW 6

static int32_t read_rect(reader* r, int32_t key_count, int32_t values[6],
                         const char* field) {
  bool seen[RECT_KEYS_WINDOW] = {false};
  if(skip_spaces_and_take(r, '{') == false) return refuse_syntax(r);
  bool is_first = true;
  char key[KEY_MAX];
  key_step got;
  while((got = next_key(r, &is_first, key)) == KEY_READ) {
    int32_t index = find_key(r, key, RECT_KEYS, key_count, seen);
    if(index < 0) return -1;
    if(read_int32(r, &values[index], RECT_KEYS[index]) != 0) return -1;
  }
  if(got == KEY_REFUSED) return -1;
  for(int32_t index = 0; index < key_count; index++) {
    if(seen[index] == false) {
      return refuse(r, "%s: needs %s", field, RECT_KEYS[index]);
    }
  }
  return 0;
}

typedef enum { FOCUS_OFFSET, FOCUS_SWEEP, FOCUS_CROP } focus_key;
static const char FOCUS_KEYS[][KEY_MAX] = {"offset", "sweep", "crop"};
#define FOCUS_KEY_COUNT 3

static int32_t read_focus(reader* r, bool is_answer_reusing_task_crop,
                          sc_focus* focus) {
  bool seen[FOCUS_KEY_COUNT] = {false};
  memset(focus, 0, sizeof *focus);
  if(skip_spaces_and_take(r, '{') == false) return refuse_syntax(r);
  bool is_first = true;
  char key[KEY_MAX];
  key_step got;
  while((got = next_key(r, &is_first, key)) == KEY_READ) {
    int32_t index = find_key(r, key, FOCUS_KEYS, FOCUS_KEY_COUNT, seen);
    if(index < 0) return -1;
    int32_t crop[RECT_KEYS_WINDOW];
    focus_key found_key = (focus_key)index;
    switch(found_key) {
      case FOCUS_OFFSET:
        if(read_integer(r, INT64_MIN, INT64_MAX,
                        &focus->offset_from_curve_steps, "offset") != 0) {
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
  if(got == KEY_REFUSED) return -1;
  bool has_offset = seen[FOCUS_OFFSET];
  bool has_sweep = seen[FOCUS_SWEEP];
  bool has_crop = seen[FOCUS_CROP];
  if(has_offset && has_sweep == false && has_crop == false) {
    focus->form = SC_FOCUS_OFFSET;
    return 0;
  }
  bool is_sweep_whole = has_sweep &&
                        has_offset == false &&
                        has_crop == (is_answer_reusing_task_crop == false);
  if(is_sweep_whole == false) {
    if(is_answer_reusing_task_crop)
      return refuse(r, "focus: {\"offset\":N} or {\"sweep\":[..]}");
    return refuse(r, "focus: {\"offset\":N} or {\"sweep\":[..],\"crop\":{..}}");
  }
  if(focus->sweep_count == 0) return refuse(r, "sweep: at least one offset");
  focus->form = SC_FOCUS_SWEEP;
  return 0;
}

static int32_t read_frames(reader* r, char frames[SC_TASK_FRAMES_TEXT_BYTES]) {
  int64_t numbers[SC_TASK_FRAMES_TEXT_BYTES];
  uint32_t count;
  if(read_integers(r, 0, SC_BODY_FRAME_MAX, numbers, SC_TASK_FRAMES_TEXT_BYTES,
                   &count, "frames") != 0) {
    return -1;
  }
  size_t length = 0;
  frames[0] = 0;
  for(uint32_t index = 0; index < count; index++) {
    int written =
      snprintf(frames + length, SC_TASK_FRAMES_TEXT_BYTES - length,
               index == 0 ? "%" PRId64 : ",%" PRId64, numbers[index]);
    if(written < 0 || (size_t)written >= SC_TASK_FRAMES_TEXT_BYTES - length) {
      return refuse(r, "frames: too many");
    }
    length += (size_t)written;
  }
  return 0;
}

static int32_t read_task_id(reader* r, uint32_t* id) {
  int32_t value = 0;
  if(read_int32(r, &value, "calibration") != 0) return -1;
  if(value < 0) return refuse(r, "calibration: a task id");
  uint32_t id_not_negative = (uint32_t)value;
  *id = id_not_negative;
  return 0;
}

static int32_t read_true(reader* r, bool* value, const char* field) {
  static const char TRUE_WORD[] = "true";
  skip_space(r);
  size_t length = sizeof TRUE_WORD - 1;
  if((size_t)(r->end - r->at) < length ||
     memcmp(r->at, TRUE_WORD, length) != 0) {
    return refuse(r, "%s: true, or left out", field);
  }
  r->at += length;
  *value = true;
  return 0;
}

typedef enum {
  TASK_STRIP,
  TASK_KIND,
  TASK_NAME,
  TASK_WINDOW,
  TASK_FOCUS,
  TASK_FRAMES,
  TASK_THEN,
  TASK_EXPOSURE,
  TASK_HOLDER,
  TASK_SINGLE_PASS,
  TASK_CALIBRATION
} task_key;
static const char TASK_KEYS[][KEY_MAX] = {
  "strip", "kind",     "name",   "window",      "focus",      "frames",
  "then",  "exposure", "holder", "single_pass", "calibration"};
#define TASK_KEY_COUNT 11
#define TASK_NEEDED_KEY_COUNT 5

static int32_t check_task(reader* r, const sc_task* task, const bool* seen) {
  const char* const needed[] = {"strip", "kind", "name", "then", "holder"};
  const task_key needed_keys[] = {TASK_STRIP, TASK_KIND, TASK_NAME, TASK_THEN,
                                  TASK_HOLDER};
  for(uint32_t index = 0; index < TASK_NEEDED_KEY_COUNT; index++) {
    if(seen[needed_keys[index]] == false) {
      return refuse(r, "needs %s", needed[index]);
    }
  }
  if(seen[TASK_CALIBRATION] && seen[TASK_SINGLE_PASS] == false)
    return refuse(r, "calibration: only with single_pass");
  switch(task->kind) {
    case SC_TASK_PREVIEW:
      if(seen[TASK_WINDOW] || seen[TASK_FOCUS] || seen[TASK_EXPOSURE]) {
        return refuse(r, "preview: no window, focus or exposure");
      }
      if(seen[TASK_SINGLE_PASS])
        return refuse(r, "single_pass: only for a scan");
      break;
    case SC_TASK_SCAN:
      if(seen[TASK_WINDOW] == false) return refuse(r, "needs window");
      if(seen[TASK_FOCUS] == false) return refuse(r, "needs focus");
      if(strcmp(task->holder, FT_HOLDER_AUTO) == 0) {
        return refuse(r, "scan: a holder id, not auto");
      }
      break;
  }
  return 0;
}

int32_t sc_body_parse_task(const char* body_text, size_t body_length,
                           sc_task* task, char reason[SC_BODY_REASON_MAX]) {
  reader r;
  start_reader(&r, body_text, body_length, reason);
  memset(task, 0, sizeof *task);
  task->then = SC_THEN_HOME;
  bool seen[TASK_KEY_COUNT] = {false};
  if(skip_spaces_and_take(&r, '{') == false) return refuse_syntax(&r);
  bool is_first = true;
  char key[KEY_MAX];
  key_step got;
  while((got = next_key(&r, &is_first, key)) == KEY_READ) {
    int32_t index = find_key(&r, key, TASK_KEYS, TASK_KEY_COUNT, seen);
    if(index < 0) return -1;
    char word[WORD_MAX];
    int32_t window[RECT_KEYS_WINDOW];
    int32_t answer = 0;
    task_key found_key = (task_key)index;
    switch(found_key) {
      case TASK_STRIP:
        answer =
          read_string(&r, task->strip_label, sizeof task->strip_label, "strip");
        break;
      case TASK_NAME:
        answer = read_string(&r, task->name, sizeof task->name, "name");
        break;
      case TASK_KIND:
        answer = read_string(&r, word, sizeof word, "kind");
        if(answer != 0) break;
        if(strcmp(word, "preview") == 0) {
          task->kind = SC_TASK_PREVIEW;
        } else if(strcmp(word, "scan") == 0) {
          task->kind = SC_TASK_SCAN;
        } else {
          answer = refuse(&r, "kind: preview or scan");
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
      case TASK_EXPOSURE:
        answer = read_int32(&r, &task->window.exposure_x100_or_0_for_stock,
                            "exposure");
        break;
      case TASK_HOLDER:
        answer = read_string(&r, task->holder, sizeof task->holder, "holder");
        break;
      case TASK_SINGLE_PASS:
        answer = read_true(&r, &task->is_single_pass, "single_pass");
        break;
      case TASK_CALIBRATION:
        answer =
          read_task_id(&r, &task->client_keeps_calibrations_from_task_or_0);
        break;
    }
    if(answer != 0) return -1;
  }
  if(got == KEY_REFUSED || expect_end(&r) != 0) return -1;
  return check_task(&r, task, seen);
}

int32_t sc_body_parse_focus(const char* text, size_t length, sc_focus* answer,
                            char reason[SC_BODY_REASON_MAX]) {
  reader r;
  start_reader(&r, text, length, reason);
  if(read_focus(&r, true, answer) != 0) return -1;
  return expect_end(&r);
}

int32_t sc_body_parse_channel(const char* text, size_t length,
                              char channel[SC_BODY_CHANNEL_MAX],
                              char reason[SC_BODY_REASON_MAX]) {
  reader r;
  start_reader(&r, text, length, reason);
  channel[0] = 0;
  if(skip_spaces_and_take(&r, '{') == false) return refuse_syntax(&r);
  bool is_first = true;
  bool seen[1] = {false};
  const char keys[][KEY_MAX] = {"channel"};
  char key[KEY_MAX];
  key_step got;
  while((got = next_key(&r, &is_first, key)) == KEY_READ) {
    if(find_key(&r, key, keys, 1, seen) < 0) return -1;
    if(read_string(&r, channel, SC_BODY_CHANNEL_MAX, "channel") != 0) return -1;
  }
  if(got == KEY_REFUSED || expect_end(&r) != 0) return -1;
  if(seen[0] == false) return refuse(&r, "needs channel");
  return 0;
}

typedef struct writer {
  char* out;
  size_t capacity;
  size_t length;
  bool is_full;
} writer;

static void put(writer* w, const char* format, ...) {
  if(w->is_full) return;
  va_list arguments;
  va_start(arguments, format);
  int written =
    vsnprintf(w->out + w->length, w->capacity - w->length, format, arguments);
  va_end(arguments);
  if(written < 0 || (size_t)written >= w->capacity - w->length) {
    w->is_full = true;
    return;
  }
  w->length += (size_t)written;
}

static void put_string(writer* w, const char* text) {
  put(w, "\"");
  for(const char* at = text; *at != 0 && w->is_full == false; at++) {
    unsigned char c = *at;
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
  if(w->is_full || w->length > INT32_MAX) {
    if(w->capacity > 0) w->out[0] = 0;
    return -1;
  }
  return (int32_t)w->length;
}

static void start_writer(writer* w, char* out, size_t capacity) {
  w->out = out;
  w->capacity = capacity;
  w->length = 0;
  w->is_full = capacity == 0;
  if(capacity > 0) out[0] = 0;
}

int32_t sc_body_write_string(const char* text, char* out, size_t capacity) {
  writer w;
  start_writer(&w, out, capacity);
  put_string(&w, text);
  return finish(&w);
}

int32_t sc_body_write_snapshot_head(uint64_t revision, uint32_t boot,
                                    bool is_park_failed,
                                    char out[SC_BODY_SNAPSHOT_PIECE_MAX]) {
  writer w;
  start_writer(&w, out, SC_BODY_SNAPSHOT_PIECE_MAX);
  put(&w,
      "{\"rev\":%" PRIu64 ",\"boot\":%" PRIu32
      ",\"is_park_failed\":%s,\"tasks\":[",
      revision, boot, is_park_failed ? "true" : "false");
  return finish(&w);
}

int32_t sc_body_write_snapshot_task(const sc_task_status* task,
                                    bool is_first_without_comma,
                                    char out[SC_BODY_SNAPSHOT_PIECE_MAX]) {
  writer w;
  start_writer(&w, out, SC_BODY_SNAPSHOT_PIECE_MAX);
  put(&w, "%s{\"id\":%" PRIu32 ",\"strip\":", is_first_without_comma ? "" : ",",
      task->id);
  put_string(&w, task->strip_label);
  put(&w, ",\"kind\":\"%s\",\"name\":", sc_task_kind_word(task->kind));
  put_string(&w, task->name);
  put(&w, ",\"frames\":");
  put_frames(&w, task->frames);
  put(&w, ",\"state\":\"%s\",\"reason\":", sc_task_state_word(task->state));
  put_string(&w, task->reason);
  put(&w, ",\"crops\":%" PRIu32 "}", task->crops_done);
  return finish(&w);
}

int32_t sc_body_write_snapshot_tail(char out[SC_BODY_SNAPSHOT_PIECE_MAX]) {
  memcpy(out, "]}", 3);
  return 2;
}

int32_t sc_body_write_session(uint64_t revision, uint32_t boot,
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

int32_t sc_body_write_ledger(const sc_ledger_record* records, uint32_t count,
                             char* out, size_t capacity) {
  writer w;
  start_writer(&w, out, capacity);
  put(&w, "[");
  for(uint32_t index = 0; index < count; index++) {
    const sc_ledger_record* record = &records[index];
    put(&w,
        "%s{\"boot\":%" PRIu32 ",\"id\":%" PRIu32 ",\"scan\":%" PRIu32
        ",\"kind\":\"%s\",\"frame\":%u,\"result\":\"%s\",\"reason\":",
        index == 0 ? "" : ",", record->boot_id, record->task_id,
        record->strip_label_hash,
        sc_task_kind_word((sc_task_kind)record->task_kind),
        (unsigned)record->first_frame_or_0,
        sc_task_state_word((sc_task_state)record->end_state));
    put_string(&w, sc_end_reason_word((sc_end_reason)record->end_reason));
    put(&w, ",\"whole\":%s}",
        (record->flags & SC_LEDGER_FLAG_ENDED_WHOLE) != 0 ? "true" : "false");
  }
  put(&w, "]");
  return finish(&w);
}
