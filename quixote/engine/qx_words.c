/* SPDX-License-Identifier: GPL-2.0-or-later */
/* qx_words: the update's and the microcode's words (qx_words.h). */
#include "qx_words.h"

#include <math.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include "ft_text.h"
#include "qx_json.h"

/* "…" in UTF-8 */
#define ELLIPSIS "\xe2\x80\xa6"

/* ------------------------------------------------- JS's view of values */

/* length bytes of text onto buffer as the inside of a JSON string: the
 * quote, the backslash and control characters escaped */
static void append_escaped(ft_text_buffer* buffer, const char* text,
                           size_t length) {
  for(size_t i = 0; i < length; i++) {
    unsigned char character = (unsigned char)text[i];
    char one[2] = {text[i], '\0'};
    if(character == '"' || character == '\\') {
      ft_append_text(buffer, "\\");
      ft_append_text(buffer, one);
    } else if(character < 0x20) {
      ft_append_format(buffer, "\\u%04x", character);
    } else {
      ft_append_text(buffer, one);
    }
  }
}

/* a NUL-terminated text, as append_escaped */
static void add_text(ft_text_buffer* buffer, const char* text) {
  append_escaped(buffer, text, strlen(text));
}

/* number as JS's String(number) writes it: the fewest digits that read
 * back as number, plainly from 1e-6 up to below 1e21, else as
 * "1.5e+21" */
static void append_js_number(ft_text_buffer* buffer, double number) {
  if(isnan(number)) {
    ft_append_text(buffer, "NaN");
    return;
  }
  if(isinf(number)) {
    ft_append_text(buffer, number > 0 ? "Infinity" : "-Infinity");
    return;
  }
  /* -0 too: JS writes it "0" */
  if(number == 0) {
    ft_append_text(buffer, "0");
    return;
  }
  /* "-d.ddde+x": the first digit count that reads back (17 always does) */
  char scientific[40];
  for(int digits = 1; digits <= 17; digits++) {
    ft_text_buffer attempt = {scientific, sizeof scientific, 0};
    ft_append_format(&attempt, "%.*e", digits - 1, number);
    if(strtod(scientific, NULL) == number) break;
  }
  const char* at = scientific;
  if(*at == '-') {
    ft_append_text(buffer, "-");
    at++;
  }
  /* the digits without the point; the shortest has no 0 at its end */
  char digits[20];
  int count = 0;
  for(; *at != 'e'; at++) {
    if(*at != '.') digits[count++] = *at;
  }
  digits[count] = '\0';
  /* where the point goes: 0.digits times 10^point (JS's n) */
  int point = (int)strtol(at + 1, NULL, 10) + 1;
  if(count <= point && point <= 21) {
    ft_append_text(buffer, digits);
    for(int i = count; i < point; i++) ft_append_text(buffer, "0");
  } else if(0 < point && point <= 21) {
    ft_append_format(buffer, "%.*s.%s", point, digits, digits + point);
  } else if(-6 < point && point <= 0) {
    ft_append_text(buffer, "0.");
    for(int i = point; i < 0; i++) ft_append_text(buffer, "0");
    ft_append_text(buffer, digits);
  } else {
    ft_append_format(buffer, "%c", digits[0]);
    if(count > 1) ft_append_format(buffer, ".%s", digits + 1);
    ft_append_format(buffer, "e%c%d", point - 1 >= 0 ? '+' : '-',
                     abs(point - 1));
  }
}

/* number as JS's number.toFixed(1) writes it */
static void append_js_fixed1(ft_text_buffer* buffer, double number) {
  /* JS's own: no fixed notation from 1e21 on */
  const double FIXED_BELOW = 1e21;
  if(isnan(number) || isinf(number) || fabs(number) >= FIXED_BELOW) {
    append_js_number(buffer, number);
    return;
  }
  double magnitude = fabs(number);
  if(number < 0) ft_append_text(buffer, "-");
  /* An odd count of quarters (x.25, x.75) lies exactly between two
   * tenths: JS takes the larger, printf the even one. Every other
   * number printf rounds as JS does. */
  double quarters = magnitude * 4;
  if(fmod(quarters, 2) == 1) {
    /* safe: a whole, odd count of quarters is below 2^53 */
    uint64_t tenths = ((uint64_t)quarters * 5 + 1) / 2;
    ft_append_format(buffer, "%llu.%u", (unsigned long long)(tenths / 10),
                     (unsigned)(tenths % 10));
    return;
  }
  ft_append_format(buffer, "%.1f", magnitude);
}

/* String(value), escaped as append_escaped; NULL (no such member):
 * "undefined" */
static void add_value(ft_text_buffer* buffer, const qx_json* value) {
  if(value == NULL) {
    ft_append_text(buffer, "undefined");
    return;
  }
  switch(value->type) {
    case QX_JSON_NULL:
      ft_append_text(buffer, "null");
      break;
    case QX_JSON_BOOL:
      ft_append_text(buffer, value->is_true ? "true" : "false");
      break;
    case QX_JSON_NUMBER:
      append_js_number(buffer, value->number);
      break;
    case QX_JSON_STRING:
      append_escaped(buffer, value->string, value->string_length);
      break;
    case QX_JSON_ARRAY:
      /* join(","): a null member as nothing */
      for(const qx_json* m = value->first; m != NULL; m = m->next) {
        if(m != value->first) ft_append_text(buffer, ",");
        if(m->type != QX_JSON_NULL) add_value(buffer, m);
      }
      break;
    case QX_JSON_OBJECT:
      ft_append_text(buffer, "[object Object]");
      break;
  }
}

/* value as an element's textContent takes it: null and undefined as
 * nothing, else add_value */
static void add_shown(ft_text_buffer* buffer, const qx_json* value) {
  if(value == NULL || value->type == QX_JSON_NULL) return;
  add_value(buffer, value);
}

/* JS's !!value; NULL (undefined) false */
static bool is_truthy(const qx_json* value) {
  if(value == NULL) return false;
  switch(value->type) {
    case QX_JSON_NULL:
      return false;
    case QX_JSON_BOOL:
      return value->is_true;
    case QX_JSON_NUMBER:
      return value->number != 0 && isnan(value->number) == false;
    case QX_JSON_STRING:
      return value->string_length > 0;
    case QX_JSON_ARRAY:
    case QX_JSON_OBJECT:
      return true;
  }
  return false;
}

/* JS's Number(value) for what Sancho sends: a number, null 0, a boolean
 * 0 or 1; anything else (undefined, a text) NaN */
static double number_of(const qx_json* value) {
  if(value == NULL) return NAN;
  switch(value->type) {
    case QX_JSON_NULL:
      return 0;
    case QX_JSON_BOOL:
      return value->is_true ? 1 : 0;
    case QX_JSON_NUMBER:
      return value->number;
    case QX_JSON_STRING:
    case QX_JSON_ARRAY:
    case QX_JSON_OBJECT:
      return NAN;
  }
  return NAN;
}

/* "true" or "false" */
static void append_bool(ft_text_buffer* buffer, bool is_true) {
  ft_append_text(buffer, is_true ? "true" : "false");
}

/* writes the text from what context holds onto buffer */
typedef void write_function(const void* context, ft_text_buffer* buffer);

/* what write writes, counted first, then into a new text (malloc'd);
 * NULL when memory ran out */
static char* text_from(write_function* write, const void* context) {
  ft_text_buffer count = {NULL, 0, 0};
  write(context, &count);
  char* text = malloc(count.length + 1);
  if(text == NULL) return NULL;
  ft_text_buffer fill = {text, count.length + 1, 0};
  write(context, &fill);
  return text;
}

/* ------------------------------------------------------------- update */

/* what Sancho's update does now (its "state") */
typedef enum update_state {
  /* nothing under way */
  UPDATE_IDLE,
  /* the channel being checked */
  UPDATE_CHECKING,
  /* the offer coming down */
  UPDATE_DOWNLOADING,
  /* the offer's digest checked */
  UPDATE_VERIFYING,
  /* installed: Sancho restarts into it once the scanner is idle */
  UPDATE_READY,
  /* the last step failed (error says why) */
  UPDATE_FAILED,
  /* any other word */
  UPDATE_OTHER
} update_state;

static update_state read_update_state(const qx_json* state) {
  static const struct {
    const char* name;
    update_state state;
  } NAMES[] = {
    {"idle", UPDATE_IDLE},
    {"checking", UPDATE_CHECKING},
    {"downloading", UPDATE_DOWNLOADING},
    {"verifying", UPDATE_VERIFYING},
    {"ready", UPDATE_READY},
    {"failed", UPDATE_FAILED},
  };
  for(size_t i = 0; i < sizeof NAMES / sizeof NAMES[0]; i++) {
    if(qx_json_string_is(state, NAMES[i].name)) return NAMES[i].state;
  }
  return UPDATE_OTHER;
}

/* what qx_words_update_view reads */
typedef struct update_view {
  /* Sancho's answer; NULL: not JSON */
  const qx_json* status;
  /* the version Sancho runs, another than the page's; "" none */
  const char* running;
} update_view;

/* the state in words, with its progress */
static void add_state(ft_text_buffer* buffer, const qx_json* status,
                      update_state state) {
  const qx_json* offer = qx_json_get(status, "available");
  const qx_json* size = qx_json_get(offer, "size");
  const qx_json* version = qx_json_get(offer, "version");
  /* in whole percent; 0 without an offer or its size */
  double percent = 0;
  if(is_truthy(offer) && is_truthy(size)) {
    percent =
      floor(100 * number_of(qx_json_get(status, "progress")) / number_of(size));
  }
  switch(state) {
    case UPDATE_CHECKING:
      add_text(buffer, "checking the ");
      add_value(buffer, qx_json_get(status, "channel"));
      add_text(buffer, " channel");
      return;
    case UPDATE_DOWNLOADING:
    case UPDATE_VERIFYING:
      add_text(buffer,
               state == UPDATE_DOWNLOADING ? "downloading " : "verifying ");
      add_value(buffer, version);
      add_text(buffer, ": ");
      append_js_number(buffer, percent);
      add_text(buffer, " %");
      return;
    case UPDATE_READY:
      add_value(buffer, version);
      add_text(buffer, " installed: Sancho restarts once the scanner is idle");
      return;
    case UPDATE_FAILED:
      add_text(buffer, "failed: ");
      add_value(buffer, qx_json_get(status, "error"));
      return;
    case UPDATE_IDLE:
    case UPDATE_OTHER:
      break;
  }
  if(is_truthy(offer) == false) {
    add_text(buffer, "up to date");
    return;
  }
  /* an older build than the running one: offered after a channel
   * switch */
  bool is_downgrade = number_of(qx_json_get(offer, "build")) <
                      number_of(qx_json_get(status, "current_build"));
  add_text(buffer, is_downgrade ? "downgrade to " : "update ");
  add_value(buffer, version);
  add_text(buffer, " available");
}

/* an offer's size: whole KB below a MB, else MB to a tenth */
static void add_size(ft_text_buffer* buffer, double bytes) {
  if(bytes < 1e6) {
    append_js_number(buffer, ceil(bytes / 1e3));
    add_text(buffer, " KB");
  } else {
    append_js_fixed1(buffer, bytes / 1e6);
    add_text(buffer, " MB");
  }
}

/* the changelog's lines (split at "\n", the empty ones left out) as JSON
 * strings, a comma between */
static void add_changelog(ft_text_buffer* buffer, const qx_json* changelog) {
  if(changelog == NULL || changelog->type != QX_JSON_STRING) return;
  bool is_first = true;
  size_t start = 0;
  for(size_t i = 0; i <= changelog->string_length; i++) {
    if(i < changelog->string_length && changelog->string[i] != '\n') continue;
    if(i > start) {
      ft_append_text(buffer, is_first ? "\"" : ",\"");
      append_escaped(buffer, changelog->string + start, i - start);
      ft_append_text(buffer, "\"");
      is_first = false;
    }
    start = i + 1;
  }
}

/* value as JSON; NULL (undefined) as null */
static void append_json(ft_text_buffer* buffer, const qx_json* value) {
  if(value == NULL) {
    ft_append_text(buffer, "null");
    return;
  }
  qx_json_write(value, buffer);
}

static void write_update_view(const void* context, ft_text_buffer* buffer) {
  const update_view* view = context;
  const qx_json* status = view->status;
  const qx_json* offer = qx_json_get(status, "available");
  const qx_json* version = qx_json_get(offer, "version");
  bool has_offer = is_truthy(offer);
  update_state state = read_update_state(qx_json_get(status, "state"));
  bool is_moving = state == UPDATE_DOWNLOADING || state == UPDATE_VERIFYING;
  bool is_active =
    state == UPDATE_CHECKING || is_moving || state == UPDATE_READY;
  ft_append_text(buffer, "{\"notice\":\"");
  if(view->running[0] != '\0') {
    add_text(buffer, "Sancho runs ");
    add_text(buffer, view->running);
    add_text(buffer, ": the page reloads after this scan");
  } else if(has_offer || is_active) {
    add_state(buffer, status, state);
  }
  ft_append_text(buffer, "\",\"running\":\"");
  add_value(buffer, qx_json_get(status, "current"));
  add_text(buffer, " (build ");
  add_value(buffer, qx_json_get(status, "current_build"));
  add_text(buffer, ")");
  ft_append_text(buffer, "\",\"channel\":\"");
  add_value(buffer, qx_json_get(status, "channel"));
  ft_append_text(buffer, "\",\"state\":\"");
  add_state(buffer, status, state);
  ft_append_text(buffer, "\",\"size\":\"");
  if(has_offer) {
    add_text(buffer, "build ");
    add_value(buffer, qx_json_get(offer, "build"));
    add_text(buffer, ", ");
    add_size(buffer, number_of(qx_json_get(offer, "size")));
  }
  ft_append_text(buffer, "\",\"changelog\":[");
  if(has_offer) add_changelog(buffer, qx_json_get(offer, "changelog"));
  ft_append_text(buffer, "],\"moving\":");
  append_bool(buffer, is_moving);
  ft_append_text(buffer, ",\"max\":");
  append_json(buffer, qx_json_get(offer, "size"));
  ft_append_text(buffer, ",\"value\":");
  append_json(buffer, qx_json_get(status, "progress"));
  ft_append_text(buffer, ",\"install\":\"Install");
  if(has_offer) {
    add_text(buffer, " ");
    add_value(buffer, version);
  }
  ft_append_text(buffer, "\",\"can_install\":");
  append_bool(buffer, state == UPDATE_IDLE && has_offer);
  ft_append_text(buffer, ",\"settled\":");
  append_bool(buffer, state == UPDATE_IDLE || state == UPDATE_FAILED);
  ft_append_text(buffer, ",\"active\":");
  append_bool(buffer, is_active);
  /* Install is refused while a task is queued, running or waiting
   * (Sancho refuses it then too) or another device controls the
   * scanner */
  const char* idle = "";
  const char* busy = "";
  if(has_offer && state == UPDATE_FAILED) {
    idle = "Check now, then Install again";
    busy = idle;
  } else if(has_offer && state == UPDATE_IDLE) {
    busy = "a scan is queued or running: install when the scanner is idle";
  }
  ft_append_text(buffer, ",\"why\":{\"away\":\"");
  add_text(buffer, "another device controls the scanner (Take over)");
  ft_append_text(buffer, "\",\"idle\":\"");
  add_text(buffer, idle);
  ft_append_text(buffer, "\",\"busy\":\"");
  add_text(buffer, busy);
  ft_append_text(buffer, "\"}}");
}

char* qx_words_update_view(const char* status, size_t length,
                           const char* running) {
  ft_err error;
  qx_json* parsed = qx_json_parse(status, length, &error);
  update_view view = {parsed, running};
  char* text = text_from(write_update_view, &view);
  qx_json_free(parsed);
  return text;
}

/* ---------------------------------------------------------- microcode */

/* the upload failed, in words (error or the reason the page knows) and
 * the way on (tail) */
static void add_upload_failed(ft_text_buffer* buffer, const qx_json* error,
                              const char* tail) {
  add_text(buffer, "the upload failed: ");
  if(is_truthy(error)) {
    add_value(buffer, error);
  } else {
    add_text(buffer, "the scanner did not start its microcode");
  }
  add_text(buffer, tail);
}

static void write_microcode_status(const void* context,
                                   ft_text_buffer* buffer) {
  const qx_json* status = context;
  const qx_json* scanner = qx_json_get(status, "scanner");
  const qx_json* stored = qx_json_get(status, "stored");
  const qx_json* error = qx_json_get(status, "error");
  bool is_uploading =
    qx_json_string_is(qx_json_get(status, "state"), "uploading");
  bool is_failed = qx_json_string_is(qx_json_get(status, "state"), "failed");
  bool has_none_stored = stored != NULL && stored->type == QX_JSON_NULL;
  bool is_needed = is_uploading || (qx_json_string_is(scanner, "loader") &&
                                    (has_none_stored || is_failed));
  ft_append_text(buffer, "{\"needed\":");
  append_bool(buffer, is_needed);
  ft_append_text(buffer, ",\"outcome\":");
  if(is_uploading) {
    ft_append_text(buffer, "\"wait\"");
  } else if(qx_json_string_is(scanner, "microcode")) {
    ft_append_text(buffer, "\"runs\"");
  } else {
    ft_append_text(buffer, "\"failed\"");
  }
  ft_append_text(buffer, ",\"failed_retry\":\"");
  add_upload_failed(buffer, error,
                    ". The file is stored: Try again sends it once more.");
  ft_append_text(buffer, "\",\"failed_pick\":\"");
  add_upload_failed(buffer, error, ". Pick the file again to retry.");
  ft_append_text(buffer, "\",\"step\":");
  if(is_uploading) {
    ft_append_text(buffer, "{\"text\":\"");
    add_text(buffer, "uploading the microcode to the scanner" ELLIPSIS);
    ft_append_text(buffer, "\",\"is_error\":false}");
  } else if(is_failed) {
    ft_append_text(buffer, "{\"text\":\"");
    add_text(buffer, "the last upload failed: ");
    add_value(buffer, error);
    add_text(buffer, ". Pick the file again to retry.");
    ft_append_text(buffer, "\",\"is_error\":true}");
  } else {
    ft_append_text(buffer, "null");
  }
  ft_append_text(buffer, ",\"version\":\"");
  if(is_truthy(stored)) {
    add_shown(buffer, qx_json_get(stored, "version"));
  } else {
    add_text(buffer, "none stored");
  }
  ft_append_text(buffer, "\",\"replace\":\"");
  add_text(buffer, is_truthy(stored) ? "Replace" : "Choose" ELLIPSIS);
  ft_append_text(buffer, "\"}");
}

char* qx_words_microcode_status(const char* status, size_t length) {
  ft_err error;
  qx_json* parsed = qx_json_parse(status, length, &error);
  char* text = text_from(write_microcode_status, parsed);
  qx_json_free(parsed);
  return text;
}

/* what qx_words_microcode_sent reads */
typedef struct microcode_sent {
  /* the POST's HTTP status */
  int32_t http_status;
  /* its JSON answer; NULL: not JSON */
  const qx_json* answer;
} microcode_sent;

/* why Sancho refused the POST, in words */
static void add_refusal(ft_text_buffer* buffer, const microcode_sent* sent) {
  const qx_json* error = qx_json_get(sent->answer, "error");
  switch(sent->http_status) {
    case 400:
      add_text(buffer, "Sancho refused it: ");
      add_value(buffer, qx_json_get(sent->answer, "size"));
      ft_append_format(buffer, " bytes, not %lu. Please report it.",
                       (unsigned long)FT_MICROCODE_BYTES);
      return;
    case 422:
      add_text(buffer, "Sancho refused it: sha256 ");
      add_value(buffer, qx_json_get(sent->answer, "sha256"));
      add_text(buffer, " is not on its known list. Please report it.");
      return;
    case 401:
    case 403:
      add_text(buffer, "another device controls the scanner: Take over first");
      return;
    case 409:
      add_text(buffer, "the scanner is busy (");
      if(is_truthy(error)) {
        add_value(buffer, error);
      } else {
        add_text(buffer, "a scan");
      }
      add_text(buffer, "): try again when it is done");
      return;
  }
  ft_append_format(buffer, "Sancho: %ld", (long)sent->http_status);
  if(is_truthy(error)) {
    add_text(buffer, " ");
    add_value(buffer, error);
  }
}

static void write_microcode_sent(const void* context, ft_text_buffer* buffer) {
  const microcode_sent* sent = context;
  /* Sancho took the file: 202 Accepted */
  const int32_t HTTP_ACCEPTED = 202;
  bool is_accepted = sent->http_status == HTTP_ACCEPTED;
  const qx_json* version =
    qx_json_get(qx_json_get(sent->answer, "stored"), "version");
  ft_append_text(buffer, "{\"accepted\":");
  append_bool(buffer, is_accepted);
  ft_append_text(buffer, ",\"refusal\":\"");
  if(is_accepted == false) add_refusal(buffer, sent);
  ft_append_text(buffer, "\",\"uploading\":");
  append_bool(buffer, is_truthy(qx_json_get(sent->answer, "uploading")));
  ft_append_text(buffer, ",\"stored\":\"");
  add_text(buffer, "stored: ");
  add_value(buffer, version);
  ft_append_text(buffer, "\",\"runs\":\"");
  add_text(buffer, "the microcode runs: ");
  add_value(buffer, version);
  ft_append_text(buffer, "\"}");
}

char* qx_words_microcode_sent(int32_t http_status, const char* answer,
                              size_t length) {
  ft_err error;
  qx_json* parsed = qx_json_parse(answer, length, &error);
  microcode_sent sent = {http_status, parsed};
  char* text = text_from(write_microcode_sent, &sent);
  qx_json_free(parsed);
  return text;
}

/* what qx_words_microcode_picked reads */
typedef struct microcode_picked {
  /* the file's check */
  const ft_microcode_match* match;
  /* its size in bytes */
  size_t length;
  /* its name */
  const char* name;
} microcode_picked;

static void write_microcode_picked(const void* context,
                                   ft_text_buffer* buffer) {
  const microcode_picked* picked = context;
  const char* result = "ok";
  switch(picked->match->result) {
    case FT_MICROCODE_OK:
      break;
    case FT_MICROCODE_WRONG_SIZE:
      result = "size";
      break;
    case FT_MICROCODE_UNKNOWN:
      result = "unknown";
      break;
  }
  ft_append_format(buffer, "{\"result\":\"%s\",\"refusal\":\"", result);
  switch(picked->match->result) {
    case FT_MICROCODE_OK:
      break;
    case FT_MICROCODE_WRONG_SIZE:
      add_text(buffer, picked->name);
      ft_append_format(buffer, " is %lu bytes, not %lu (sha256 %s)",
                       (unsigned long)picked->length,
                       (unsigned long)FT_MICROCODE_BYTES,
                       picked->match->sha256);
      add_text(buffer,
               ": not the scanner's microcode. Pick MICROCOD.3XX; if this "
               "is the file from your FlexColor install, please report its "
               "size and sha256.");
      break;
    case FT_MICROCODE_UNKNOWN:
      add_text(buffer, picked->name);
      ft_append_format(buffer,
                       " is not a microcode this page knows (sha256 %s)",
                       picked->match->sha256);
      add_text(buffer,
               ": not sent, an untested microcode could drive the scanner "
               "wrong. Please report the sha256 with your FlexColor "
               "version and scanner model.");
      break;
  }
  ft_append_text(buffer, "\"}");
}

char* qx_words_microcode_picked(const ft_microcode_match* match, size_t length,
                                const char* name) {
  microcode_picked picked = {match, length, name};
  return text_from(write_microcode_picked, &picked);
}
