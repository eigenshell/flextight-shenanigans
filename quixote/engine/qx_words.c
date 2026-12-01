/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qx_words.h"

#include <math.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include "ft_text.h"
#include "qx_json.h"
#include "qx_text.h"

#define ELLIPSIS "\xe2\x80\xa6"
#define DOUBLE_ROUND_TRIP_DIGITS 17
#define JS_PLAIN_MOST_INTEGER_DIGITS 21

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

static void add_text(ft_text_buffer* buffer, const char* text) {
  append_escaped(buffer, text, strlen(text));
}

static void append_js_string_of_number(ft_text_buffer* buffer, double number) {
  if(isnan(number)) {
    ft_append_text(buffer, "NaN");
    return;
  }
  if(isinf(number)) {
    ft_append_text(buffer, number > 0 ? "Infinity" : "-Infinity");
    return;
  }
  if(number == 0) {
    ft_append_text(buffer, "0");
    return;
  }
  char scientific[40];
  for(int digits = 1; digits <= DOUBLE_ROUND_TRIP_DIGITS; digits++) {
    ft_text_buffer attempt = {scientific, sizeof scientific, 0};
    ft_append_format(&attempt, "%.*e", digits - 1, number);
    if(strtod(scientific, NULL) == number) break;
  }
  const char* at = scientific;
  if(*at == '-') {
    ft_append_text(buffer, "-");
    at++;
  }
  char digits[20];
  int count = 0;
  for(; *at != 'e'; at++) {
    if(*at != '.') digits[count++] = *at;
  }
  digits[count] = '\0';
  int digits_before_point = (int)strtol(at + 1, NULL, 10) + 1;
  if(count <= digits_before_point &&
     digits_before_point <= JS_PLAIN_MOST_INTEGER_DIGITS) {
    ft_append_text(buffer, digits);
    for(int i = count; i < digits_before_point; i++)
      ft_append_text(buffer, "0");
  } else if(0 < digits_before_point &&
            digits_before_point <= JS_PLAIN_MOST_INTEGER_DIGITS) {
    ft_append_format(buffer, "%.*s.%s", digits_before_point, digits,
                     digits + digits_before_point);
  } else if(-6 < digits_before_point && digits_before_point <= 0) {
    ft_append_text(buffer, "0.");
    for(int i = digits_before_point; i < 0; i++) ft_append_text(buffer, "0");
    ft_append_text(buffer, digits);
  } else {
    ft_append_format(buffer, "%c", digits[0]);
    if(count > 1) ft_append_format(buffer, ".%s", digits + 1);
    ft_append_format(buffer, "e%c%d", digits_before_point - 1 >= 0 ? '+' : '-',
                     abs(digits_before_point - 1));
  }
}

static bool is_tie_js_rounds_up_but_printf_to_even(double quarters) {
  return fmod(quarters, 2) == 1;
}

static uint64_t tenths_rounding_the_tie_up(
  double odd_whole_quarters_below_2_to_53) {
  return ((uint64_t)odd_whole_quarters_below_2_to_53 * 5 + 1) / 2;
}

static void append_js_to_fixed_1(ft_text_buffer* buffer, double number) {
  const double JS_TO_FIXED_BELOW = 1e21;
  if(isnan(number) || isinf(number) || fabs(number) >= JS_TO_FIXED_BELOW) {
    append_js_string_of_number(buffer, number);
    return;
  }
  double magnitude = fabs(number);
  if(number < 0) ft_append_text(buffer, "-");
  double quarters = magnitude * 4;
  if(is_tie_js_rounds_up_but_printf_to_even(quarters)) {
    uint64_t tenths = tenths_rounding_the_tie_up(quarters);
    ft_append_format(buffer, "%llu.%u", (unsigned long long)(tenths / 10),
                     (unsigned)(tenths % 10));
    return;
  }
  ft_append_format(buffer, "%.1f", magnitude);
}

static void add_js_string_of_value(ft_text_buffer* buffer,
                                   const qx_json* value) {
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
      append_js_string_of_number(buffer, value->number);
      break;
    case QX_JSON_STRING:
      append_escaped(buffer, value->string, value->string_length);
      break;
    case QX_JSON_ARRAY:
      for(const qx_json* m = value->first; m != NULL; m = m->next) {
        if(m != value->first) ft_append_text(buffer, ",");
        if(m->type != QX_JSON_NULL) add_js_string_of_value(buffer, m);
      }
      break;
    case QX_JSON_OBJECT:
      ft_append_text(buffer, "[object Object]");
      break;
  }
}

static void add_as_text_content(ft_text_buffer* buffer, const qx_json* value) {
  if(value == NULL || value->type == QX_JSON_NULL) return;
  add_js_string_of_value(buffer, value);
}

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

static double js_number_of(const qx_json* value) {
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

static void append_bool(ft_text_buffer* buffer, bool is_true) {
  ft_append_text(buffer, is_true ? "true" : "false");
}

typedef enum update_state {
  UPDATE_IDLE,
  UPDATE_CHECKING,
  UPDATE_DOWNLOADING,
  UPDATE_VERIFYING,
  UPDATE_READY,
  UPDATE_FAILED,
  UPDATE_OTHER_WORD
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
  return UPDATE_OTHER_WORD;
}

typedef struct update_view {
  const qx_json* status_or_null_if_not_json;
  const char* running_version_if_other_or_empty;
} update_view;

static void add_state(ft_text_buffer* buffer, const qx_json* status,
                      update_state state) {
  const qx_json* offer = qx_json_get(status, "available");
  const qx_json* size = qx_json_get(offer, "size");
  const qx_json* version = qx_json_get(offer, "version");
  double whole_percent = 0;
  if(is_truthy(offer) && is_truthy(size)) {
    whole_percent = floor(
      100 * js_number_of(qx_json_get(status, "progress")) / js_number_of(size));
  }
  switch(state) {
    case UPDATE_CHECKING:
      add_text(buffer, "checking the ");
      add_js_string_of_value(buffer, qx_json_get(status, "channel"));
      add_text(buffer, " channel");
      return;
    case UPDATE_DOWNLOADING:
    case UPDATE_VERIFYING:
      add_text(buffer,
               state == UPDATE_DOWNLOADING ? "downloading " : "verifying ");
      add_js_string_of_value(buffer, version);
      add_text(buffer, ": ");
      append_js_string_of_number(buffer, whole_percent);
      add_text(buffer, " %");
      return;
    case UPDATE_READY:
      add_js_string_of_value(buffer, version);
      add_text(buffer, " installed: Scanner restarts once the scanner is idle");
      return;
    case UPDATE_FAILED:
      add_text(buffer, "failed: ");
      add_js_string_of_value(buffer, qx_json_get(status, "error"));
      return;
    case UPDATE_IDLE:
    case UPDATE_OTHER_WORD:
      break;
  }
  if(is_truthy(offer) == false) {
    add_text(buffer, "up to date");
    return;
  }
  bool is_downgrade = js_number_of(qx_json_get(offer, "build")) <
                      js_number_of(qx_json_get(status, "current_build"));
  add_text(buffer, is_downgrade ? "downgrade to " : "update ");
  add_js_string_of_value(buffer, version);
  add_text(buffer, " available");
}

static void add_size(ft_text_buffer* buffer, double bytes) {
  if(bytes < 1e6) {
    append_js_string_of_number(buffer, ceil(bytes / 1e3));
    add_text(buffer, " KB");
  } else {
    append_js_to_fixed_1(buffer, bytes / 1e6);
    add_text(buffer, " MB");
  }
}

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

static void append_json_or_null(ft_text_buffer* buffer, const qx_json* value) {
  if(value == NULL) {
    ft_append_text(buffer, "null");
    return;
  }
  qx_json_write(value, buffer);
}

static int32_t write_update_view(const void* context, ft_text_buffer* buffer,
                                 ft_err* error) {
  (void)error;
  const update_view* view = context;
  const qx_json* status = view->status_or_null_if_not_json;
  const qx_json* offer = qx_json_get(status, "available");
  const qx_json* version = qx_json_get(offer, "version");
  bool has_offer = is_truthy(offer);
  update_state state = read_update_state(qx_json_get(status, "state"));
  bool is_moving = state == UPDATE_DOWNLOADING || state == UPDATE_VERIFYING;
  bool is_active =
    state == UPDATE_CHECKING || is_moving || state == UPDATE_READY;
  ft_append_text(buffer, "{\"notice\":\"");
  if(view->running_version_if_other_or_empty[0] != '\0') {
    add_text(buffer, "Scanner runs ");
    add_text(buffer, view->running_version_if_other_or_empty);
    add_text(buffer, ": the page reloads after this scan");
  } else if(has_offer || is_active) {
    add_state(buffer, status, state);
  }
  ft_append_text(buffer, "\",\"running\":\"");
  add_js_string_of_value(buffer, qx_json_get(status, "current"));
  add_text(buffer, " (build ");
  add_js_string_of_value(buffer, qx_json_get(status, "current_build"));
  add_text(buffer, ")");
  ft_append_text(buffer, "\",\"channel\":\"");
  add_js_string_of_value(buffer, qx_json_get(status, "channel"));
  ft_append_text(buffer, "\",\"state\":\"");
  add_state(buffer, status, state);
  ft_append_text(buffer, "\",\"size\":\"");
  if(has_offer) {
    add_text(buffer, "build ");
    add_js_string_of_value(buffer, qx_json_get(offer, "build"));
    add_text(buffer, ", ");
    add_size(buffer, js_number_of(qx_json_get(offer, "size")));
  }
  ft_append_text(buffer, "\",\"changelog\":[");
  if(has_offer) add_changelog(buffer, qx_json_get(offer, "changelog"));
  ft_append_text(buffer, "],\"moving\":");
  append_bool(buffer, is_moving);
  ft_append_text(buffer, ",\"max\":");
  append_json_or_null(buffer, qx_json_get(offer, "size"));
  ft_append_text(buffer, ",\"value\":");
  append_json_or_null(buffer, qx_json_get(status, "progress"));
  ft_append_text(buffer, ",\"install\":\"Install");
  if(has_offer) {
    add_text(buffer, " ");
    add_js_string_of_value(buffer, version);
  }
  ft_append_text(buffer, "\",\"can_install\":");
  append_bool(buffer, state == UPDATE_IDLE && has_offer);
  ft_append_text(buffer, ",\"settled\":");
  append_bool(buffer, state == UPDATE_IDLE || state == UPDATE_FAILED);
  ft_append_text(buffer, ",\"active\":");
  append_bool(buffer, is_active);
  const char* why_when_no_task_queued_running_or_waiting = "";
  const char* why_when_a_task_is_queued_running_or_waiting = "";
  if(has_offer && state == UPDATE_FAILED) {
    why_when_no_task_queued_running_or_waiting =
      "Check now, then Install again";
    why_when_a_task_is_queued_running_or_waiting =
      why_when_no_task_queued_running_or_waiting;
  } else if(has_offer && state == UPDATE_IDLE) {
    why_when_a_task_is_queued_running_or_waiting =
      "a scan is queued or running: install when the scanner is idle";
  }
  ft_append_text(buffer, ",\"why\":{\"away\":\"");
  add_text(buffer, "another device controls the scanner (Take over)");
  ft_append_text(buffer, "\",\"idle\":\"");
  add_text(buffer, why_when_no_task_queued_running_or_waiting);
  ft_append_text(buffer, "\",\"busy\":\"");
  add_text(buffer, why_when_a_task_is_queued_running_or_waiting);
  ft_append_text(buffer, "\"}}");
  return 0;
}

char* qx_words_update_view(const char* status, size_t length,
                           const char* running_version_if_other_or_empty) {
  ft_err error;
  qx_json* parsed = qx_json_parse(status, length, &error);
  update_view view = {parsed, running_version_if_other_or_empty};
  char* text = qx_write_into_new_text(write_update_view, &view, NULL);
  qx_json_free(parsed);
  return text;
}

static void add_upload_failed(ft_text_buffer* buffer, const qx_json* error,
                              const char* way_on) {
  add_text(buffer, "the upload failed: ");
  if(is_truthy(error)) {
    add_js_string_of_value(buffer, error);
  } else {
    add_text(buffer, "the scanner did not start its microcode");
  }
  add_text(buffer, way_on);
}

static int32_t write_microcode_status(const void* context,
                                      ft_text_buffer* buffer,
                                      ft_err* error_or_null) {
  (void)error_or_null;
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
    add_js_string_of_value(buffer, error);
    add_text(buffer, ". Pick the file again to retry.");
    ft_append_text(buffer, "\",\"is_error\":true}");
  } else {
    ft_append_text(buffer, "null");
  }
  ft_append_text(buffer, ",\"version\":\"");
  if(is_truthy(stored)) {
    add_as_text_content(buffer, qx_json_get(stored, "version"));
  } else {
    add_text(buffer, "none stored");
  }
  ft_append_text(buffer, "\",\"replace\":\"");
  add_text(buffer, is_truthy(stored) ? "Replace" : "Choose" ELLIPSIS);
  ft_append_text(buffer, "\"}");
  return 0;
}

char* qx_words_microcode_status(const char* status, size_t length) {
  ft_err error;
  qx_json* parsed = qx_json_parse(status, length, &error);
  char* text = qx_write_into_new_text(write_microcode_status, parsed, NULL);
  qx_json_free(parsed);
  return text;
}

typedef struct microcode_sent {
  int32_t http_status;
  const qx_json* answer_or_null_if_not_json;
} microcode_sent;

static void add_refusal(ft_text_buffer* buffer, const microcode_sent* sent) {
  const qx_json* error = qx_json_get(sent->answer_or_null_if_not_json, "error");
  switch(sent->http_status) {
    case 400:
      add_text(buffer, "Scanner refused it: ");
      add_js_string_of_value(
        buffer, qx_json_get(sent->answer_or_null_if_not_json, "size"));
      ft_append_format(buffer, " bytes, not %lu. Please report it.",
                       (unsigned long)FT_MICROCODE_BYTES);
      return;
    case 422:
      add_text(buffer, "Scanner refused it: sha256 ");
      add_js_string_of_value(
        buffer, qx_json_get(sent->answer_or_null_if_not_json, "sha256"));
      add_text(buffer, " is not on its known list. Please report it.");
      return;
    case 401:
    case 403:
      add_text(buffer, "another device controls the scanner: Take over first");
      return;
    case 409:
      add_text(buffer, "the scanner is busy (");
      if(is_truthy(error)) {
        add_js_string_of_value(buffer, error);
      } else {
        add_text(buffer, "a scan");
      }
      add_text(buffer, "): try again when it is done");
      return;
  }
  ft_append_format(buffer, "Scanner: %ld", (long)sent->http_status);
  if(is_truthy(error)) {
    add_text(buffer, " ");
    add_js_string_of_value(buffer, error);
  }
}

static int32_t write_microcode_sent(const void* context, ft_text_buffer* buffer,
                                    ft_err* error) {
  (void)error;
  const microcode_sent* sent = context;
  const int32_t HTTP_ACCEPTED = 202;
  bool is_accepted = sent->http_status == HTTP_ACCEPTED;
  const qx_json* version = qx_json_get(
    qx_json_get(sent->answer_or_null_if_not_json, "stored"), "version");
  ft_append_text(buffer, "{\"accepted\":");
  append_bool(buffer, is_accepted);
  ft_append_text(buffer, ",\"refusal\":\"");
  if(is_accepted == false) add_refusal(buffer, sent);
  ft_append_text(buffer, "\",\"uploading\":");
  append_bool(buffer, is_truthy(qx_json_get(sent->answer_or_null_if_not_json,
                                            "uploading")));
  ft_append_text(buffer, ",\"stored\":\"");
  add_text(buffer, "stored: ");
  add_js_string_of_value(buffer, version);
  ft_append_text(buffer, "\",\"runs\":\"");
  add_text(buffer, "the microcode runs: ");
  add_js_string_of_value(buffer, version);
  ft_append_text(buffer, "\"}");
  return 0;
}

char* qx_words_microcode_sent(int32_t http_status, const char* answer,
                              size_t length) {
  ft_err error;
  qx_json* parsed = qx_json_parse(answer, length, &error);
  microcode_sent sent = {http_status, parsed};
  char* text = qx_write_into_new_text(write_microcode_sent, &sent, NULL);
  qx_json_free(parsed);
  return text;
}

typedef struct microcode_picked {
  const ft_microcode_match* match;
  size_t file_length_bytes;
  const char* file_name;
} microcode_picked;

static int32_t write_microcode_picked(const void* context,
                                      ft_text_buffer* buffer, ft_err* error) {
  (void)error;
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
      add_text(buffer, picked->file_name);
      ft_append_format(buffer, " is %lu bytes, not %lu (sha256 %s)",
                       (unsigned long)picked->file_length_bytes,
                       (unsigned long)FT_MICROCODE_BYTES,
                       picked->match->sha256);
      add_text(buffer,
               ": not the scanner's microcode. Pick MICROCOD.3XX; if this "
               "is the file from your FlexColor install, please report its "
               "size and sha256.");
      break;
    case FT_MICROCODE_UNKNOWN:
      add_text(buffer, picked->file_name);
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
  return 0;
}

char* qx_words_microcode_picked(const ft_microcode_match* match,
                                size_t file_length_bytes,
                                const char* file_name) {
  microcode_picked picked = {match, file_length_bytes, file_name};
  return qx_write_into_new_text(write_microcode_picked, &picked, NULL);
}
