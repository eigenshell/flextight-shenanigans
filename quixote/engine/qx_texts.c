/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qx_texts.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "ft_text.h"
#include "qx_json.h"

#define JS_EXPONENT_AND_NO_TO_FIXED_FROM 1e21
#define FRACTION_DIGITS_OF_SMALLEST_DOUBLE_2_TO_MINUS_1074 1074
#define JS_PLAIN_MOST_INTEGER_DIGITS 21
#define DOUBLE_ROUND_TRIP_DIGITS 17
#define MIDDLE_DOT "\xc2\xb7"

typedef int32_t write_function(const void* context, ft_text_buffer* buffer,
                               ft_err* error);

static int32_t build_text_counted_then_written(write_function* write,
                                               const void* context, char** text,
                                               ft_err* error) {
  ft_text_buffer count = {NULL, 0, 0};
  if(write(context, &count, error) != 0) return -1;
  char* built = malloc(count.length + 1);
  if(built == NULL) return ft_fail(error, "out of memory");
  /* an empty text: nothing appended writes no NUL */
  built[0] = 0;
  ft_text_buffer fill = {built, count.length + 1, 0};
  /* the same text again: it cannot fail where counting did not */
  write(context, &fill, error);
  *text = built;
  return 0;
}

static int32_t write_as_json_string(write_function* write, const void* context,
                                    ft_text_buffer* buffer, ft_err* error) {
  char* text = NULL;
  if(build_text_counted_then_written(write, context, &text, error) != 0)
    return -1;
  qx_json_write_string(text, buffer);
  free(text);
  return 0;
}

static void write_js_string_of_number(double number, ft_text_buffer* buffer) {
  if(isnan(number)) {
    ft_append_text(buffer, "NaN");
    return;
  }
  if(isinf(number)) {
    ft_append_text(buffer, number < 0 ? "-Infinity" : "Infinity");
    return;
  }
  if(number == 0) {
    ft_append_text(buffer, "0");
    return;
  }
  if(number < 0) {
    ft_append_text(buffer, "-");
    number = -number;
  }
  char shortest_scientific[32];
  for(int32_t precision = 0; precision < DOUBLE_ROUND_TRIP_DIGITS;
      precision++) {
    ft_text_buffer attempt = {shortest_scientific, sizeof shortest_scientific,
                              0};
    ft_append_format(&attempt, "%.*e", (int)precision, number);
    if(strtod(shortest_scientific, NULL) == number) break;
  }
  char digits[DOUBLE_ROUND_TRIP_DIGITS + 1];
  int32_t count = 0;
  const char* at = shortest_scientific;
  for(; *at != 'e'; at++) {
    if(*at != '.') digits[count++] = *at;
  }
  digits[count] = 0;
  int32_t digits_before_point = (int32_t)strtol(at + 1, NULL, 10) + 1;
  if(count <= digits_before_point &&
     digits_before_point <= JS_PLAIN_MOST_INTEGER_DIGITS) {
    ft_append_text(buffer, digits);
    for(int32_t i = count; i < digits_before_point; i++)
      ft_append_text(buffer, "0");
  } else if(0 < digits_before_point &&
            digits_before_point <= JS_PLAIN_MOST_INTEGER_DIGITS) {
    ft_append_format(buffer, "%.*s.%s", (int)digits_before_point, digits,
                     digits + digits_before_point);
  } else if(digits_before_point > -6 && digits_before_point <= 0) {
    ft_append_text(buffer, "0.");
    for(int32_t i = digits_before_point; i < 0; i++)
      ft_append_text(buffer, "0");
    ft_append_text(buffer, digits);
  } else {
    ft_append_format(buffer, "%c", digits[0]);
    if(count > 1) ft_append_format(buffer, ".%s", digits + 1);
    ft_append_format(buffer, "e%c%d", digits_before_point - 1 >= 0 ? '+' : '-',
                     (int)abs(digits_before_point - 1));
  }
}

static void write_js_to_fixed(double number, int32_t places,
                              ft_text_buffer* buffer) {
  if(isnan(number) || fabs(number) >= JS_EXPONENT_AND_NO_TO_FIXED_FROM) {
    write_js_string_of_number(number, buffer);
    return;
  }
  if(number < 0) {
    ft_append_text(buffer, "-");
    number = -number;
  }
  char exact_digits[JS_PLAIN_MOST_INTEGER_DIGITS +
                    FRACTION_DIGITS_OF_SMALLEST_DOUBLE_2_TO_MINUS_1074 +
                    8];
  ft_text_buffer whole = {exact_digits, sizeof exact_digits, 0};
  ft_append_format(&whole, "%.*f",
                   FRACTION_DIGITS_OF_SMALLEST_DOUBLE_2_TO_MINUS_1074, number);
  size_t point = 0;
  while(exact_digits[point] != '.') point++;
  size_t first_cut_digit_at = point + 1 + (size_t)places;
  bool is_rounded_up = exact_digits[first_cut_digit_at] >= '5';
  exact_digits[first_cut_digit_at] = 0;
  if(places == 0) exact_digits[point] = 0;
  bool is_carried = is_rounded_up;
  for(size_t at = first_cut_digit_at; is_carried && at > 0; at--) {
    char* digit = &exact_digits[at - 1];
    if(*digit == '.' || *digit == 0) continue;
    if(*digit == '9') {
      *digit = '0';
    } else {
      (*digit)++;
      is_carried = false;
    }
  }
  if(is_carried) ft_append_text(buffer, "1");
  ft_append_text(buffer, exact_digits);
}

static double js_math_round(double number) {
  double below = floor(number);
  return number - below >= 0.5 ? below + 1 : below;
}

static void write_js_join(const qx_json* list, const char* separator,
                          ft_text_buffer* buffer);

static void write_js_value(const qx_json* value, ft_text_buffer* buffer) {
  if(value == NULL) {
    ft_append_text(buffer, "undefined");
    return;
  }
  switch(value->type) {
    case QX_JSON_NULL:
      ft_append_text(buffer, "null");
      return;
    case QX_JSON_BOOL:
      ft_append_text(buffer, value->is_true ? "true" : "false");
      return;
    case QX_JSON_NUMBER:
      write_js_string_of_number(value->number, buffer);
      return;
    case QX_JSON_STRING:
      ft_append_text(buffer, value->string);
      return;
    case QX_JSON_ARRAY:
      write_js_join(value, ",", buffer);
      return;
    case QX_JSON_OBJECT:
      ft_append_text(buffer, "[object Object]");
      return;
  }
}

static void write_js_join(const qx_json* list, const char* separator,
                          ft_text_buffer* buffer) {
  for(const qx_json* member = list->first; member != NULL;
      member = member->next) {
    if(member != list->first) ft_append_text(buffer, separator);
    if(member->type != QX_JSON_NULL) write_js_value(member, buffer);
  }
}

static bool is_js_truthy(const qx_json* value) {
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

static int32_t write_to_fixed_of_number(const qx_json* number_value,
                                        int32_t places, ft_text_buffer* buffer,
                                        ft_err* error) {
  if(number_value == NULL || number_value->type != QX_JSON_NUMBER) {
    return ft_fail(error, "a number missing in the engine's result");
  }
  write_js_to_fixed(number_value->number, places, buffer);
  return 0;
}

static int32_t get_element_or_undefined(const qx_json* list, size_t index,
                                        const qx_json** element_or_null,
                                        ft_err* error) {
  if(list == NULL || list->type != QX_JSON_ARRAY) {
    return ft_fail(error, "a list missing in the engine's result");
  }
  const qx_json* member = list->first;
  for(size_t i = 0; i < index && member != NULL; i++) member = member->next;
  *element_or_null = member;
  return 0;
}

static int32_t parse(const char* text, size_t length_bytes, qx_json** new_value,
                     ft_err* error) {
  *new_value = qx_json_parse(text != NULL ? text : "", length_bytes, error);
  return *new_value != NULL ? 0 : -1;
}

static const char* const DNG_DESCRIPTION_KEYS_IN_ORDER[] = {
  "holder", "ppi", "bin", "scan", "emulsion", "frame", "proxy"};

static int32_t write_description(const void* context, ft_text_buffer* buffer,
                                 ft_err* error) {
  (void)error;
  const qx_json* words = context;
  bool is_first = true;
  for(size_t i = 0; i < sizeof DNG_DESCRIPTION_KEYS_IN_ORDER /
                          sizeof DNG_DESCRIPTION_KEYS_IN_ORDER[0];
      i++) {
    const qx_json* value = qx_json_get(words, DNG_DESCRIPTION_KEYS_IN_ORDER[i]);
    if(value == NULL) continue;
    ft_append_format(buffer, "%s%s=", is_first ? "" : " ",
                     DNG_DESCRIPTION_KEYS_IN_ORDER[i]);
    write_js_value(value, buffer);
    is_first = false;
  }
  return 0;
}

static int32_t check_clock(const int32_t* clock, size_t count, ft_err* error) {
  if(clock == NULL || count != QX_TEXTS_CLOCK_FIELDS) {
    return ft_fail(error,
                   "clock: year, month, day, hours, minutes, "
                   "seconds");
  }
  return 0;
}

typedef struct dng_text {
  const qx_json* words_object;
  const int32_t* clock_fields;
} dng_text;

static int32_t write_dng(const void* context, ft_text_buffer* buffer,
                         ft_err* error) {
  const dng_text* dng = context;
  ft_append_text(buffer, "{\"description\":");
  if(write_as_json_string(write_description, dng->words_object, buffer,
                          error) != 0)
    return -1;
  const int32_t* c = dng->clock_fields;
  ft_append_format(
    buffer, ",\"date\":\"%d:%02d:%02d %02d:%02d:%02d\"}",
    (int)c[QX_TEXTS_CLOCK_YEAR], (int)c[QX_TEXTS_CLOCK_MONTH_FROM_1],
    (int)c[QX_TEXTS_CLOCK_DAY], (int)c[QX_TEXTS_CLOCK_HOURS],
    (int)c[QX_TEXTS_CLOCK_MINUTES], (int)c[QX_TEXTS_CLOCK_SECONDS]);
  return 0;
}

int32_t qx_texts_dng(const char* words, size_t length, const int32_t* clock,
                     size_t count, char** text, ft_err* error) {
  if(check_clock(clock, count, error) != 0) return -1;
  qx_json* parsed = NULL;
  if(parse(words, length, &parsed, error) != 0) return -1;
  if(qx_json_is_object(parsed) == false) {
    qx_json_free(parsed);
    return ft_fail(error, "DNG text: the words are no object");
  }
  dng_text dng = {parsed, clock};
  int32_t rc = build_text_counted_then_written(write_dng, &dng, text, error);
  qx_json_free(parsed);
  return rc;
}

int32_t qx_texts_day(const int32_t* clock, size_t count, ft_err* error) {
  if(check_clock(clock, count, error) != 0) return -1;
  int64_t day = (int64_t)clock[QX_TEXTS_CLOCK_YEAR] * 10000 +
                (int64_t)clock[QX_TEXTS_CLOCK_MONTH_FROM_1] * 100 +
                clock[QX_TEXTS_CLOCK_DAY];
  if(day < 0 || day > INT32_MAX) return ft_fail(error, "clock: no such day");
  return (int32_t)day;
}

typedef struct edge_block {
  const char* task_name;
  const qx_json* block;
  const qx_json* edge_result;
} edge_block;

static int32_t write_edge_warning(const void* context, ft_text_buffer* buffer,
                                  ft_err* error) {
  const edge_block* edge = context;
  const qx_json* mm = qx_json_get(edge->block, "mm");
  const qx_json* from = NULL;
  const qx_json* to = NULL;
  if(get_element_or_undefined(mm, 0, &from, error) != 0) return -1;
  if(get_element_or_undefined(mm, 1, &to, error) != 0) return -1;
  ft_append_text(buffer, edge->task_name);
  ft_append_text(buffer, ": the holder's edge at ");
  write_js_value(from, buffer);
  ft_append_text(buffer, "-");
  write_js_value(to, buffer);
  ft_append_text(buffer, " mm is out of its usual sharpness (spread ");
  if(write_to_fixed_of_number(qx_json_get(edge->block, "spread"), 1, buffer,
                              error) != 0)
    return -1;
  ft_append_text(buffer, " um, band ");
  if(write_to_fixed_of_number(qx_json_get(edge->edge_result, "low"), 1, buffer,
                              error) != 0)
    return -1;
  ft_append_text(buffer, "-");
  if(write_to_fixed_of_number(qx_json_get(edge->edge_result, "high"), 1, buffer,
                              error) != 0)
    return -1;
  ft_append_text(buffer, "): focus may have drifted");
  return 0;
}

static bool is_out(const qx_json* block) {
  return qx_json_string_is(qx_json_get(block, "verdict"), "out");
}

/* the edge result's warnings and marks; context: an edge_block with no
 * block yet */
static int32_t write_edge(const void* context, ft_text_buffer* buffer,
                          ft_err* error) {
  edge_block edge = *(const edge_block*)context;
  const qx_json* blocks = qx_json_get(edge.edge_result, "blocks");
  if(blocks == NULL || blocks->type != QX_JSON_ARRAY) {
    return ft_fail(error, "a list missing in the engine's result");
  }
  ft_append_text(buffer, "{\"said\":[");
  bool is_first = true;
  for(const qx_json* b = blocks->first; b != NULL; b = b->next) {
    if(is_out(b) == false) continue;
    if(is_first == false) ft_append_text(buffer, ",");
    edge.block = b;
    if(write_as_json_string(write_edge_warning, &edge, buffer, error) != 0)
      return -1;
    is_first = false;
  }
  ft_append_text(buffer, "],\"marks\":[");
  is_first = true;
  for(const qx_json* b = blocks->first; b != NULL; b = b->next) {
    const qx_json* at = qx_json_get(b, "at");
    if(is_out(b) == false || is_js_truthy(at) == false) continue;
    if(is_first == false) ft_append_text(buffer, ",");
    qx_json_write(at, buffer);
    is_first = false;
  }
  ft_append_text(buffer, "]}");
  return 0;
}

int32_t qx_texts_edge(const char* task_name, const char* result, size_t length,
                      char** text, ft_err* error) {
  qx_json* parsed = NULL;
  if(parse(result, length, &parsed, error) != 0) return -1;
  edge_block edge = {task_name != NULL ? task_name : "", NULL, parsed};
  int32_t rc = build_text_counted_then_written(write_edge, &edge, text, error);
  qx_json_free(parsed);
  return rc;
}

typedef struct calibration {
  const qx_json* calibration_result;
  bool is_no_peak_inside_sweep_reach;
} calibration;

static int32_t write_calibration(const void* context, ft_text_buffer* buffer,
                                 ft_err* error) {
  const calibration* c = context;
  if(c->is_no_peak_inside_sweep_reach == false &&
     is_js_truthy(qx_json_get(c->calibration_result, "warn")) == false)
    return 0;
  ft_append_text(buffer, "focus calibration required at ");
  write_js_value(qx_json_get(c->calibration_result, "bucket"), buffer);
  if(c->is_no_peak_inside_sweep_reach) {
    ft_append_text(buffer, ": no peak inside the sweep's reach");
    return 0;
  }
  const qx_json* dof95 = qx_json_get(c->calibration_result, "dof95");
  if(dof95 == NULL || dof95->type != QX_JSON_NUMBER) {
    return ft_fail(error, "a number missing in the engine's result");
  }
  ft_append_text(buffer, ": the map's median offset ");
  write_js_value(qx_json_get(c->calibration_result, "median"), buffer);
  ft_append_text(buffer, " steps is past DOF95 ");
  write_js_string_of_number(js_math_round(dof95->number), buffer);
  return 0;
}

int32_t qx_texts_calibration(const char* result, size_t length,
                             bool is_no_peak_inside_sweep_reach, char** text,
                             ft_err* error) {
  qx_json* parsed = NULL;
  if(parse(result, length, &parsed, error) != 0) return -1;
  calibration c = {parsed, is_no_peak_inside_sweep_reach};
  int32_t rc =
    build_text_counted_then_written(write_calibration, &c, text, error);
  qx_json_free(parsed);
  return rc;
}

static int32_t write_redetect(const void* context, ft_text_buffer* buffer,
                              ft_err* error) {
  const qx_json* result = context;
  const qx_json* shift = qx_json_get(result, "shift");
  if(is_js_truthy(shift)) {
    const qx_json* along = NULL;
    const qx_json* across = NULL;
    if(get_element_or_undefined(shift, 0, &along, error) != 0) return -1;
    if(get_element_or_undefined(shift, 1, &across, error) != 0) return -1;
    ft_append_text(buffer, "user frames kept (film shifted ");
    if(write_to_fixed_of_number(along, 1, buffer, error) != 0) return -1;
    ft_append_text(buffer, ", ");
    if(write_to_fixed_of_number(across, 1, buffer, error) != 0) return -1;
    ft_append_text(buffer, " mm)");
    return 0;
  }
  const qx_json* user_frames = qx_json_get(result, "n");
  if(user_frames == NULL || user_frames->type != QX_JSON_ARRAY) {
    return ft_fail(error, "a list missing in the engine's result");
  }
  if(user_frames->count > 0) {
    ft_append_text(buffer,
                   "user frames kept in place: no detected frame matched");
  }
  return 0;
}

int32_t qx_texts_redetect(const char* result, size_t length, char** text,
                          ft_err* error) {
  qx_json* parsed = NULL;
  if(parse(result, length, &parsed, error) != 0) return -1;
  int32_t rc =
    build_text_counted_then_written(write_redetect, parsed, text, error);
  qx_json_free(parsed);
  return rc;
}

typedef struct focusmap_boot {
  const char* load_error_or_null;
  const qx_json* unknown_holder_keys;
  const qx_json* sancho_status_or_json_null;
} focusmap_boot;

static bool is_state(const qx_json* status, const char* word) {
  return qx_json_string_is(qx_json_get(status, "state"), word);
}

static int32_t write_focusmap_warning(const void* context,
                                      ft_text_buffer* buffer, ft_err* error) {
  (void)error;
  const focusmap_boot* boot = context;
  const qx_json* status = boot->sancho_status_or_json_null;
  if(is_js_truthy(qx_json_get(status, "store_failed"))) {
    ft_append_text(buffer,
                   "focus map not saved to flash: retried at the next job end");
  } else if(is_state(status, "corrupt")) {
    ft_append_text(buffer,
                   "focus map corrupt (kept as focusmap.txt.bad): "
                   "starting empty, first strips will sweep");
  } else if(is_state(status, "missing") &&
            is_js_truthy(qx_json_get(status, "records")) == false) {
    ft_append_text(buffer, "no focus map: first strips will sweep");
  } else if(boot->unknown_holder_keys->count > 0) {
    ft_append_text(buffer, "focus map: rows of ");
    write_js_join(boot->unknown_holder_keys, ", ", buffer);
    ft_append_text(buffer, " (not a holder type): kept, unused");
  } else if(boot->load_error_or_null != NULL) {
    ft_append_format(buffer, "focus map unreadable (%s): treated as empty",
                     boot->load_error_or_null);
  }
  return 0;
}

int32_t qx_texts_focusmap_warning(const char* load_error_or_null,
                                  const char* unknown, size_t unknown_length,
                                  const char* status, size_t status_length,
                                  char** text, ft_err* error) {
  qx_json* unknown_list = NULL;
  qx_json* status_value = NULL;
  if(parse(unknown, unknown_length, &unknown_list, error) != 0) return -1;
  if(unknown_list->type != QX_JSON_ARRAY) {
    qx_json_free(unknown_list);
    return ft_fail(error, "a list missing in the engine's result");
  }
  if(parse(status, status_length, &status_value, error) != 0) {
    qx_json_free(unknown_list);
    return -1;
  }
  focusmap_boot boot = {load_error_or_null, unknown_list, status_value};
  int32_t rc =
    build_text_counted_then_written(write_focusmap_warning, &boot, text, error);
  qx_json_free(unknown_list);
  qx_json_free(status_value);
  return rc;
}

static bool is_js_word_character(char c) {
  return (c >= '0' && c <= '9') ||
         (c >= 'a' && c <= 'z') ||
         (c >= 'A' && c <= 'Z') ||
         c == '_';
}

static size_t js_white_space_length_bytes(const char* text, size_t length,
                                          size_t at) {
  const unsigned char* t = (const unsigned char*)text + at;
  size_t left = length - at;
  if(t[0] == ' ' || (t[0] >= '\t' && t[0] <= '\r')) return 1;
  if(left >= 2 && t[0] == 0xc2 && t[1] == 0xa0) return 2;
  if(left < 3) return 0;
  if(t[0] == 0xe1 && t[1] == 0x9a && t[2] == 0x80) return 3;
  if(t[0] == 0xe2 && t[1] == 0x80) {
    bool is_space =
      t[2] <= 0x8a || t[2] == 0xa8 || t[2] == 0xa9 || t[2] == 0xaf;
    return t[2] >= 0x80 && is_space ? 3 : 0;
  }
  if(t[0] == 0xe2 && t[1] == 0x81 && t[2] == 0x9f) return 3;
  if(t[0] == 0xe3 && t[1] == 0x80 && t[2] == 0x80) return 3;
  if(t[0] == 0xef && t[1] == 0xbb && t[2] == 0xbf) return 3;
  return 0;
}

bool qx_texts_find_holder_code(const char* end, size_t length, size_t* start,
                               size_t* code_length) {
  static const char KEY[] = "holder_code=";
  const size_t KEY_LENGTH = sizeof KEY - 1;
  if(end == NULL) return false;
  for(size_t at = 0; at + KEY_LENGTH <= length; at++) {
    if(memcmp(end + at, KEY, KEY_LENGTH) != 0) continue;
    if(at > 0 && is_js_word_character(end[at - 1])) continue;
    size_t from = at + KEY_LENGTH;
    size_t to = from;
    while(to < length && js_white_space_length_bytes(end, length, to) == 0)
      to++;
    if(to == from) continue;
    *start = from;
    *code_length = to - from;
    return true;
  }
  return false;
}

typedef struct resolution {
  const qx_json* value;
  const char* why_dmax_unmeasured_or_empty;
} resolution;

static bool is_js_nullish(const qx_json* value) {
  return value == NULL || value->type == QX_JSON_NULL;
}

static int32_t write_button(const void* context, ft_text_buffer* buffer,
                            ft_err* error) {
  const qx_json* r = ((const resolution*)context)->value;
  ft_append_text(buffer, "<b>");
  write_js_value(qx_json_get(r, "ppi"), buffer);
  ft_append_text(buffer, "</b><small>ppi " MIDDLE_DOT " ");
  if(write_to_fixed_of_number(qx_json_get(r, "mp"), 1, buffer, error) != 0)
    return -1;
  ft_append_text(buffer, " MP</small><small>Dmax");
  const qx_json* dmax = qx_json_get(r, "dmax");
  if(is_js_nullish(dmax)) {
    ft_append_text(buffer, ": #N/A");
  } else {
    ft_append_text(buffer, " ");
    if(write_to_fixed_of_number(dmax, 1, buffer, error) != 0) return -1;
  }
  ft_append_text(buffer, "</small>");
  return 0;
}

static int32_t write_title(const void* context, ft_text_buffer* buffer,
                           ft_err* error) {
  (void)error;
  const resolution* r = context;
  if(is_js_nullish(qx_json_get(r->value, "dmax")) == false) {
    ft_append_text(buffer, "Dmax measured ");
    write_js_value(qx_json_get(r->value, "dmax_taken"), buffer);
    ft_append_text(buffer, " at ");
    write_js_value(qx_json_get(r->value, "dmax_scale"), buffer);
    ft_append_text(buffer, " optics");
  } else if(r->why_dmax_unmeasured_or_empty[0] != 0) {
    ft_append_format(buffer, "Dmax: none measured (%s)",
                     r->why_dmax_unmeasured_or_empty);
  } else {
    ft_append_text(buffer, "Dmax: none measured yet (a preview measures it)");
  }
  return 0;
}

/* the list again, each resolution with its html and title; context: a
 * resolution whose value is the list */
static int32_t write_resolutions(const void* context, ft_text_buffer* buffer,
                                 ft_err* error) {
  const resolution* all = context;
  ft_append_text(buffer, "[");
  for(const qx_json* r = all->value->first; r != NULL; r = r->next) {
    if(r != all->value->first) ft_append_text(buffer, ",");
    if(qx_json_is_object(r) == false) {
      return ft_fail(error, "resolutions: an entry is no object");
    }
    ft_append_text(buffer, "{");
    for(const qx_json* member = r->first; member != NULL;
        member = member->next) {
      qx_json_write_string(member->key, buffer);
      ft_append_text(buffer, ":");
      qx_json_write(member, buffer);
      ft_append_text(buffer, ",");
    }
    resolution one = {r, all->why_dmax_unmeasured_or_empty};
    ft_append_text(buffer, "\"html\":");
    if(write_as_json_string(write_button, &one, buffer, error) != 0) return -1;
    ft_append_text(buffer, ",\"title\":");
    if(write_as_json_string(write_title, &one, buffer, error) != 0) return -1;
    ft_append_text(buffer, "}");
  }
  ft_append_text(buffer, "]");
  return 0;
}

int32_t qx_texts_resolutions(const char* resolutions, size_t length,
                             const char* why_dmax_unmeasured_or_empty,
                             char** text, ft_err* error) {
  qx_json* parsed = NULL;
  if(parse(resolutions, length, &parsed, error) != 0) return -1;
  if(parsed->type != QX_JSON_ARRAY) {
    qx_json_free(parsed);
    return ft_fail(error, "a list missing in the engine's result");
  }
  resolution all = {parsed, why_dmax_unmeasured_or_empty != NULL
                              ? why_dmax_unmeasured_or_empty
                              : ""};
  int32_t rc =
    build_text_counted_then_written(write_resolutions, &all, text, error);
  qx_json_free(parsed);
  return rc;
}
