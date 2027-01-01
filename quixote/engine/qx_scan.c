/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qx_scan.h"

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "ft.h"
#include "ft_text.h"
#include "qx_json.h"
#include "qx_text.h"

typedef enum field_kind {
  KIND_WHOLE_NUMBER,
  KIND_WHOLE_NUMBER_FROM_0,
  KIND_FRAME_NUMBER,
  KIND_FINITE_NUMBER,
  KIND_STRING,
  KIND_BOOL,
  KIND_ROTATE_DEGREES,
  KIND_DECISION,
  KIND_FOCUS_PROBE,
  KIND_FOCUS_SOURCE,
  KIND_SCHEMA,
  KIND_LOCAL_TIME,
  KIND_HOLDER_CODE,
  KIND_SHA256,
  KIND_RAW_FILE,
  KIND_OUT_FILE,
  KIND_OUT_FILE_LIST,
  KIND_THUMB_FILE,
  KIND_FOUR_WHOLE_NUMBERS,
  KIND_CROP_LIST,
  KIND_OFFSET_AND_SCORE,
  KIND_FRAMES,
  KIND_OBJECT
} field_kind;

typedef struct field {
  const char* key_or_null_at_end;
  field_kind kind;
  bool may_be_null;
  const struct field* object_shape;
} field;

#define END_OF_SHAPE {NULL, KIND_FINITE_NUMBER, false, NULL}

static const field DETAIL_NOISE_REDUCTION[] = {
  {"nr_sensor", KIND_FINITE_NUMBER, false, NULL},
  {"nr_chroma", KIND_FINITE_NUMBER, false, NULL},
  END_OF_SHAPE,
};

static const field FRAME_FOCUS[] = {
  {"offset", KIND_WHOLE_NUMBER, false, NULL},
  {"scale", KIND_FINITE_NUMBER, false, NULL},
  {"source", KIND_FOCUS_SOURCE, false, NULL},
  {"ccd", KIND_WHOLE_NUMBER, true, NULL},
  {"lens", KIND_WHOLE_NUMBER, true, NULL},
  {"expected", KIND_FINITE_NUMBER, true, NULL},
  {"peak", KIND_FINITE_NUMBER, true, NULL},
  {"top", KIND_FINITE_NUMBER, true, NULL},
  {"crops", KIND_CROP_LIST, false, NULL},
  {"check", KIND_FINITE_NUMBER, true, NULL},
  END_OF_SHAPE,
};

static const field RAW_DNG[] = {
  {"file", KIND_RAW_FILE, false, NULL},
  {"bytes", KIND_WHOLE_NUMBER_FROM_0, false, NULL},
  {"sha256", KIND_SHA256, false, NULL},
  {"task", KIND_WHOLE_NUMBER, false, NULL},
  {"boot", KIND_WHOLE_NUMBER, false, NULL},
  {"columns", KIND_WHOLE_NUMBER, true, NULL},
  {"rows", KIND_WHOLE_NUMBER, true, NULL},
  END_OF_SHAPE,
};

static const field OUT_JPEG_AND_RECIPE[] = {
  {"file", KIND_OUT_FILE, false, NULL},
  {"thumb", KIND_THUMB_FILE, false, NULL},
  {"libft", KIND_STRING, false, NULL},
  {"emulsion", KIND_STRING, false, NULL},
  {"paper", KIND_STRING, false, NULL},
  {"cmyd", KIND_FOUR_WHOLE_NUMBERS, false, NULL},
  {"tone", KIND_FOUR_WHOLE_NUMBERS, false, NULL},
  {"rotate", KIND_ROTATE_DEGREES, false, NULL},
  {"dust", KIND_BOOL, false, NULL},
  {"detail", KIND_OBJECT, false, DETAIL_NOISE_REDUCTION},
  END_OF_SHAPE,
};

static const field FRAME[] = {
  {"n", KIND_FRAME_NUMBER, false, NULL},
  {"number", KIND_FRAME_NUMBER, true, NULL},
  {"decision", KIND_DECISION, false, NULL},
  {"ppi", KIND_FINITE_NUMBER, true, NULL},
  {"focus_probe", KIND_FOCUS_PROBE, true, NULL},
  {"fastest", KIND_BOOL, false, NULL},
  {"hdr", KIND_BOOL, false, NULL},
  {"name", KIND_STRING, false, NULL},
  {"cmyd", KIND_FOUR_WHOLE_NUMBERS, false, NULL},
  {"tone", KIND_FOUR_WHOLE_NUMBERS, false, NULL},
  {"rotate", KIND_ROTATE_DEGREES, false, NULL},
  {"paper", KIND_STRING, false, NULL},
  {"dust", KIND_BOOL, false, NULL},
  {"detail", KIND_OBJECT, false, DETAIL_NOISE_REDUCTION},
  {"focus", KIND_OBJECT, true, FRAME_FOCUS},
  {"raw", KIND_OBJECT, true, RAW_DNG},
  {"failed", KIND_STRING, true, NULL},
  {"out", KIND_OBJECT, true, OUT_JPEG_AND_RECIPE},
  {"earlier", KIND_OUT_FILE_LIST, false, NULL},
  END_OF_SHAPE,
};

static const field VERSIONS[] = {
  {"libft", KIND_STRING, false, NULL},
  {"sancho", KIND_STRING, false, NULL},
  END_OF_SHAPE,
};

static const field HOLDER_PICKED_AND_READ[] = {
  {"choice", KIND_STRING, false, NULL},
  {"type", KIND_STRING, true, NULL},
  {"note", KIND_STRING, false, NULL},
  {"code", KIND_HOLDER_CODE, true, NULL},
  END_OF_SHAPE,
};

static const field SCAN[] = {
  {"schema", KIND_SCHEMA, false, NULL},
  {"created", KIND_LOCAL_TIME, false, NULL},
  {"versions", KIND_OBJECT, false, VERSIONS},
  {"holder", KIND_OBJECT, false, HOLDER_PICKED_AND_READ},
  {"ppi", KIND_FINITE_NUMBER, false, NULL},
  {"jpeg", KIND_BOOL, false, NULL},
  {"emulsion", KIND_STRING, false, NULL},
  {"paper", KIND_STRING, false, NULL},
  {"proxy", KIND_RAW_FILE, true, NULL},
  {"detected", KIND_STRING, true, NULL},
  {"job", KIND_STRING, true, NULL},
  {"focus", KIND_STRING, true, NULL},
  {"first_frame", KIND_FRAME_NUMBER, true, NULL},
  {"frames", KIND_FRAMES, false, FRAME},
  END_OF_SHAPE,
};

typedef struct value_path {
  const struct value_path* parent_or_null_for_record;
  const char* member_key_or_null_for_element;
  size_t member_key_length;
  size_t element_index;
} value_path;

static void append_bytes_up_to_nul(ft_text_buffer* buffer, const char* key,
                                   size_t key_length) {
  for(size_t i = 0; i < key_length && key[i] != '\0'; i++) {
    char one[2] = {key[i], '\0'};
    ft_append_text(buffer, one);
  }
}

static void append_path(ft_text_buffer* buffer, const value_path* at) {
  if(at == NULL) return;
  append_path(buffer, at->parent_or_null_for_record);
  if(at->member_key_or_null_for_element == NULL) {
    ft_append_format(buffer, "[%zu]", at->element_index);
    return;
  }
  if(at->parent_or_null_for_record != NULL) ft_append_text(buffer, ".");
  append_bytes_up_to_nul(buffer, at->member_key_or_null_for_element,
                         at->member_key_length);
}

static bool fail_saying_is_not(ft_text_buffer* why, const value_path* at,
                               const char* what) {
  append_path(why, at);
  ft_append_text(why, " is not ");
  ft_append_text(why, what);
  return false;
}

static bool is_js_integer(const qx_json* value) {
  return value->type == QX_JSON_NUMBER &&
         isfinite(value->number) &&
         floor(value->number) == value->number;
}

static bool is_one_of_numbers(const qx_json* value, const double* numbers,
                              size_t count) {
  if(value->type != QX_JSON_NUMBER) return false;
  for(size_t i = 0; i < count; i++) {
    if(value->number == numbers[i]) return true;
  }
  return false;
}

static bool is_one_of_texts(const qx_json* value, const char* const* texts,
                            size_t count) {
  for(size_t i = 0; i < count; i++) {
    if(qx_json_string_is(value, texts[i])) return true;
  }
  return false;
}

static bool is_ascii_digit(char c) { return c >= '0' && c <= '9'; }

static bool is_upper_hex(char c) {
  return is_ascii_digit(c) || (c >= 'A' && c <= 'F');
}

static bool is_lower_hex(char c) {
  return is_ascii_digit(c) || (c >= 'a' && c <= 'f');
}

static bool is_local_time_text(const qx_json* value) {
  static const char ANY_DIGIT = '9';
  static const char PATTERN[] = "9999-99-99T99:99:99";
  if(value->type != QX_JSON_STRING) return false;
  if(value->string_length != sizeof PATTERN - 1) return false;
  for(size_t i = 0; i < value->string_length; i++) {
    char c = value->string[i];
    bool fits = PATTERN[i] == ANY_DIGIT ? is_ascii_digit(c) : c == PATTERN[i];
    if(fits == false) return false;
  }
  return true;
}

static bool is_holder_code_text(const qx_json* value) {
  if(value->type != QX_JSON_STRING) return false;
  if(qx_json_string_is(value, "none") || qx_json_string_is(value, "unclear"))
    return true;
  if(value->string_length != 4) return false;
  for(size_t i = 0; i < 4; i++) {
    if(is_upper_hex(value->string[i]) == false) return false;
  }
  return true;
}

static bool is_sha256_text(const qx_json* value) {
  const size_t SHA256_BYTES = 32;
  const size_t SHA256_HEX_DIGITS = SHA256_BYTES * 2;
  if(value->type != QX_JSON_STRING) return false;
  if(value->string_length != SHA256_HEX_DIGITS) return false;
  for(size_t i = 0; i < SHA256_HEX_DIGITS; i++) {
    if(is_lower_hex(value->string[i]) == false) return false;
  }
  return true;
}

static bool is_unhidden_file_right_in_folder(const qx_json* value,
                                             const char* folder) {
  if(value->type != QX_JSON_STRING) return false;
  size_t folder_length = strlen(folder);
  if(value->string_length <= folder_length + 1) return false;
  if(memcmp(value->string, folder, folder_length) != 0) return false;
  if(value->string[folder_length] != '/') return false;
  const char* name = value->string + folder_length + 1;
  size_t name_length = value->string_length - folder_length - 1;
  if(name[0] == '.') return false;
  for(size_t i = 0; i < name_length; i++) {
    if(name[i] == '/' || name[i] == '\\') return false;
  }
  return true;
}

static bool check_value(const qx_json* value, const field* rule,
                        const value_path* at, ft_text_buffer* why);

static bool check_each_element(const qx_json* value, field_kind element_kind,
                               const field* element_shape, const value_path* at,
                               ft_text_buffer* why) {
  if(value->type != QX_JSON_ARRAY) return fail_saying_is_not(why, at, "a list");
  field element_rule = {NULL, element_kind, false, element_shape};
  size_t index = 0;
  for(const qx_json* element = value->first; element != NULL;
      element = element->next, index++) {
    value_path element_at = {at, NULL, 0, index};
    if(check_value(element, &element_rule, &element_at, why) == false)
      return false;
  }
  return true;
}

static bool check_whole_number_list(const qx_json* value, size_t required_count,
                                    const value_path* at, ft_text_buffer* why) {
  if(value->type != QX_JSON_ARRAY) return fail_saying_is_not(why, at, "a list");
  if(value->count != required_count) {
    append_path(why, at);
    ft_append_format(why, " does not hold %zu", required_count);
    return false;
  }
  return check_each_element(value, KIND_WHOLE_NUMBER, NULL, at, why);
}

static bool is_offset_and_score(const qx_json* value) {
  return value->type == QX_JSON_ARRAY &&
         value->count == 2 &&
         is_js_integer(value->first) &&
         value->first->next->type == QX_JSON_NUMBER &&
         isfinite(value->first->next->number);
}

static bool is_in_shape(const qx_json* member, const field* shape) {
  for(const field* rule = shape; rule->key_or_null_at_end != NULL; rule++) {
    if(strlen(rule->key_or_null_at_end) == member->key_length &&
       memcmp(rule->key_or_null_at_end, member->key, member->key_length) == 0) {
      return true;
    }
  }
  return false;
}

static const qx_json* find_first_unknown_key_in_object_keys_order(
  const qx_json* object, const field* shape) {
  const qx_json* smallest_index_key = NULL;
  double smallest_index = 0;
  for(const qx_json* member = object->first; member != NULL;
      member = member->next) {
    double index = 0;
    if(qx_json_is_index_key(member, &index) &&
       (smallest_index_key == NULL || index < smallest_index)) {
      smallest_index_key = member;
      smallest_index = index;
    }
  }
  if(smallest_index_key != NULL) return smallest_index_key;
  for(const qx_json* member = object->first; member != NULL;
      member = member->next) {
    if(is_in_shape(member, shape) == false) return member;
  }
  return NULL;
}

static bool check_object(const qx_json* value, const field* shape,
                         const value_path* at, ft_text_buffer* why) {
  if(qx_json_is_object(value) == false) {
    if(at == NULL) {
      ft_append_text(why, "it is not an object");
      return false;
    }
    return fail_saying_is_not(why, at, "an object");
  }
  const qx_json* unknown =
    find_first_unknown_key_in_object_keys_order(value, shape);
  if(unknown != NULL) {
    value_path unknown_at = {at, unknown->key, unknown->key_length, 0};
    append_path(why, &unknown_at);
    ft_append_text(why, " is an unknown key");
    return false;
  }
  for(const field* rule = shape; rule->key_or_null_at_end != NULL; rule++) {
    value_path member_at = {at, rule->key_or_null_at_end,
                            strlen(rule->key_or_null_at_end), 0};
    const qx_json* member = qx_json_get(value, rule->key_or_null_at_end);
    if(member == NULL) {
      append_path(why, &member_at);
      ft_append_text(why, " is missing");
      return false;
    }
    if(check_value(member, rule, &member_at, why) == false) return false;
  }
  return true;
}

static bool check_value(const qx_json* value, const field* rule,
                        const value_path* at, ft_text_buffer* why) {
  static const double TURNS[] = {0, 90, 180, 270};
  static const double PROBES[] = {0, 1};
  static const double SCHEMAS[] = {QX_SCAN_SCHEMA};
  static const char* const DECISIONS[] = {"pending", "confirmed", "skipped"};
  static const char* const SOURCES[] = {"offset", "probe"};
  if(rule->may_be_null && value->type == QX_JSON_NULL) return true;
  switch(rule->kind) {
    case KIND_WHOLE_NUMBER:
      return is_js_integer(value) ||
             fail_saying_is_not(why, at, "a whole number");
    case KIND_WHOLE_NUMBER_FROM_0:
      return (is_js_integer(value) && value->number >= 0) ||
             fail_saying_is_not(why, at, "a whole number from 0");
    case KIND_FRAME_NUMBER:
      return (is_js_integer(value) && value->number >= 1) ||
             fail_saying_is_not(why, at, "a whole number from 1");
    case KIND_FINITE_NUMBER:
      return (value->type == QX_JSON_NUMBER && isfinite(value->number)) ||
             fail_saying_is_not(why, at, "a number");
    case KIND_STRING:
      return value->type == QX_JSON_STRING ||
             fail_saying_is_not(why, at, "a string");
    case KIND_BOOL:
      return value->type == QX_JSON_BOOL ||
             fail_saying_is_not(why, at, "true or false");
    case KIND_ROTATE_DEGREES:
      return is_one_of_numbers(value, TURNS, 4) ||
             fail_saying_is_not(why, at, "one of 0, 90, 180, 270");
    case KIND_DECISION:
      return is_one_of_texts(value, DECISIONS, 3) ||
             fail_saying_is_not(
               why, at, "one of \"pending\", \"confirmed\", \"skipped\"");
    case KIND_FOCUS_PROBE:
      return is_one_of_numbers(value, PROBES, 2) ||
             fail_saying_is_not(why, at, "one of 0, 1");
    case KIND_FOCUS_SOURCE:
      return is_one_of_texts(value, SOURCES, 2) ||
             fail_saying_is_not(why, at, "one of \"offset\", \"probe\"");
    case KIND_SCHEMA:
      return is_one_of_numbers(value, SCHEMAS, 1) ||
             fail_saying_is_not(why, at, "one of 4");
    case KIND_LOCAL_TIME:
      return is_local_time_text(value) ||
             fail_saying_is_not(why, at, "a time YYYY-MM-DDTHH:MM:SS");
    case KIND_HOLDER_CODE:
      return is_holder_code_text(value) ||
             fail_saying_is_not(why, at, "XXXX (hex), \"none\" or \"unclear\"");
    case KIND_SHA256:
      return is_sha256_text(value) ||
             fail_saying_is_not(why, at, "64 hex digits");
    case KIND_RAW_FILE:
      return is_unhidden_file_right_in_folder(value, "raw") ||
             fail_saying_is_not(why, at, "a file in raw/");
    case KIND_OUT_FILE:
      return is_unhidden_file_right_in_folder(value, "out") ||
             fail_saying_is_not(why, at, "a file in out/");
    case KIND_OUT_FILE_LIST:
      return check_each_element(value, KIND_OUT_FILE, NULL, at, why);
    case KIND_THUMB_FILE:
      return is_unhidden_file_right_in_folder(value, "out/thumbs") ||
             fail_saying_is_not(why, at, "a file in out/thumbs/");
    case KIND_FOUR_WHOLE_NUMBERS:
      return check_whole_number_list(value, 4, at, why);
    case KIND_CROP_LIST:
      return check_each_element(value, KIND_OFFSET_AND_SCORE, NULL, at, why);
    case KIND_OFFSET_AND_SCORE:
      return is_offset_and_score(value) ||
             fail_saying_is_not(why, at, "[offset, score]");
    case KIND_FRAMES:
      return check_each_element(value, KIND_OBJECT, rule->object_shape, at,
                                why);
    case KIND_OBJECT:
      return check_object(value, rule->object_shape, at, why);
  }
  return false;
}

static bool fail_when_held_by_two_frames(const qx_json* frames, const char* key,
                                         const char* before, const char* after,
                                         ft_text_buffer* why) {
  for(const qx_json* frame = frames->first; frame != NULL;
      frame = frame->next) {
    const qx_json* held = qx_json_get(frame, key);
    if(held->type == QX_JSON_NULL) continue;
    double number = held->number;
    for(const qx_json* earlier = frames->first; earlier != frame;
        earlier = earlier->next) {
      const qx_json* other = qx_json_get(earlier, key);
      if(other->type == QX_JSON_NULL || other->number != number) continue;
      ft_append_text(why, before);
      qx_json_write_js_whole(number, why);
      ft_append_text(why, after);
      return false;
    }
  }
  return true;
}

static bool check_record_and_frame_numbers_once(const qx_json* record,
                                                ft_text_buffer* why) {
  if(check_object(record, SCAN, NULL, why) == false) return false;
  const qx_json* frames = qx_json_get(record, "frames");
  return fail_when_held_by_two_frames(frames, "n", "frame ", " is there twice",
                                      why) &&
         fail_when_held_by_two_frames(frames, "number",
                                      "two frames have the number ", "", why);
}

static int32_t write_why_record_does_not_fit(const void* context,
                                             ft_text_buffer* why,
                                             ft_err* error) {
  (void)error;
  check_record_and_frame_numbers_once(context, why);
  return 0;
}

static int32_t write_not_json(const void* context, ft_text_buffer* buffer,
                              ft_err* error) {
  (void)error;
  ft_append_format(buffer, "it is not JSON (%s)", (const char*)context);
  return 0;
}

static char* new_why_text_empty_when_record_fits(const qx_json* record) {
  return qx_write_into_new_text(write_why_record_does_not_fit, record, NULL);
}

char* qx_scan_check(const char* record_json, size_t record_json_length_bytes) {
  ft_err error;
  qx_json* record =
    qx_json_parse(record_json, record_json_length_bytes, &error);
  if(record == NULL) {
    return qx_write_into_new_text(write_not_json, error.message, NULL);
  }
  char* why = new_why_text_empty_when_record_fits(record);
  qx_json_free(record);
  return why;
}

static qx_json* first_frame_or_null(const qx_json* record) {
  const qx_json* frames = qx_json_get(record, "frames");
  if(frames == NULL || frames->type != QX_JSON_ARRAY) return NULL;
  return frames->first;
}

static int bring_up_v1_to_v2(qx_json* record) {
  qx_json_remove(record, "focus_checked");
  if(qx_json_get(record, "focus") == NULL &&
     qx_json_set(record, "focus", qx_json_new_null()) != 0)
    return -1;
  return qx_json_set(record, "schema", qx_json_new_number(2));
}

static int bring_up_v2_to_v3(qx_json* record) {
  if(qx_json_get(record, "focus_checked") != NULL) {
    qx_json_remove(record, "focus_checked");
    if(qx_json_get(record, "focus") == NULL &&
       qx_json_set(record, "focus", qx_json_new_null()) != 0)
      return -1;
  }
  for(qx_json* frame = first_frame_or_null(record); frame != NULL;
      frame = frame->next) {
    if(qx_json_is_object(frame) == false) continue;
    if(qx_json_get(frame, "dust") == NULL &&
       qx_json_set(frame, "dust", qx_json_new_bool(false)) != 0)
      return -1;
    qx_json* out = qx_json_get(frame, "out");
    if(qx_json_is_object(out) &&
       qx_json_get(out, "dust") == NULL &&
       qx_json_set(out, "dust", qx_json_new_bool(false)) != 0)
      return -1;
  }
  return qx_json_set(record, "schema", qx_json_new_number(3));
}

static int bring_up_v3_to_v4(qx_json* record) {
  for(qx_json* frame = first_frame_or_null(record); frame != NULL;
      frame = frame->next) {
    if(qx_json_is_object(frame) == false) continue;
    qx_json* out = qx_json_get(frame, "out");
    if(qx_json_is_object(out) == false || qx_json_get(out, "detail") != NULL)
      continue;
    qx_json* detail = qx_json_get(frame, "detail");
    qx_json* copy =
      qx_json_is_object(detail) ? qx_json_new_copy(detail) : qx_json_new_null();
    if(qx_json_set(out, "detail", copy) != 0) return -1;
  }
  return qx_json_set(record, "schema", qx_json_new_number(4));
}

static int bring_up_v4_to_v5(qx_json* record) {
  for(qx_json* frame = first_frame_or_null(record); frame != NULL;
      frame = frame->next) {
    if(qx_json_is_object(frame) == false) continue;
    qx_json* raw = qx_json_get(frame, "raw");
    if(qx_json_is_object(raw) &&
       qx_json_get(raw, "columns") == NULL &&
       (qx_json_set(raw, "columns", qx_json_new_null()) != 0 ||
        qx_json_set(raw, "rows", qx_json_new_null()) != 0))
      return -1;
    if(qx_json_get(frame, "earlier") != NULL) continue;
    ft_err error;
    qx_json* no_earlier_renders = qx_json_parse("[]", 2, &error);
    if(no_earlier_renders == NULL ||
       qx_json_set(frame, "earlier", no_earlier_renders) != 0)
      return -1;
  }
  return qx_json_set(record, "schema", qx_json_new_number(5));
}

static int add_false_to_each_frame_lacking(qx_json* record, const char* key) {
  for(qx_json* frame = first_frame_or_null(record); frame != NULL;
      frame = frame->next) {
    if(qx_json_is_object(frame) == false) continue;
    if(qx_json_get(frame, key) != NULL) continue;
    if(qx_json_set(frame, key, qx_json_new_bool(false)) != 0) return -1;
  }
  return 0;
}

static int bring_up_v5_to_v6(qx_json* record) {
  if(add_false_to_each_frame_lacking(record, "fastest") != 0) return -1;
  return qx_json_set(record, "schema", qx_json_new_number(6));
}

static int bring_up_v6_to_v7(qx_json* record) {
  if(add_false_to_each_frame_lacking(record, "hdr") != 0) return -1;
  return qx_json_set(record, "schema", qx_json_new_number(7));
}

static const char V7_PROBE_STATS_PREFIX[] = "sharp=";

static int32_t write_crops_of_v7_stats(const void* context,
                                       ft_text_buffer* buffer, ft_err* error) {
  (void)error;
  const qx_json* stats = context;
  ft_append_text(buffer, "[");
  if(stats != NULL &&
     stats->type == QX_JSON_STRING &&
     strncmp(stats->string, V7_PROBE_STATS_PREFIX,
             sizeof V7_PROBE_STATS_PREFIX - 1) == 0) {
    const char* at = stats->string + sizeof V7_PROBE_STATS_PREFIX - 1;
    bool is_first = true;
    for(;;) {
      char* after_offset;
      char* after_score;
      double offset = strtod(at, &after_offset);
      if(after_offset == at || *after_offset != ':') break;
      double score = strtod(after_offset + 1, &after_score);
      if(after_score == after_offset + 1 ||
         isfinite(score) == false ||
         isfinite(offset) == false ||
         floor(offset) != offset)
        break;
      ft_append_text(buffer, is_first ? "[" : ",[");
      qx_json_write_js_whole(offset, buffer);
      ft_append_text(buffer, ",");
      qx_json_write_number(score, buffer);
      ft_append_text(buffer, "]");
      is_first = false;
      if(*after_score != ',') break;
      at = after_score + 1;
    }
  }
  ft_append_text(buffer, "]");
  return 0;
}

static qx_json* new_parsed_or_null(char* owned_text) {
  if(owned_text == NULL) return NULL;
  ft_err error;
  qx_json* value = qx_json_parse(owned_text, strlen(owned_text), &error);
  free(owned_text);
  return value;
}

static int bring_up_v7_focus(qx_json* focus) {
  static const char* const NEW_KEYS_UNKNOWN_FOR_V7[] = {
    "ccd", "lens", "expected", "peak", "top", "check"};
  const qx_json* source = qx_json_get(focus, "source");
  static const char PROBE_SOURCE_JSON[] = "\"probe\"";
  ft_err error;
  bool is_a_v7_probe_source =
    source != NULL && (qx_json_string_is(source, "check") ||
                       qx_json_string_is(source, "sweep") ||
                       qx_json_string_is(source, "search"));
  if(is_a_v7_probe_source &&
     qx_json_set(focus, "source",
                 qx_json_parse(PROBE_SOURCE_JSON, sizeof PROBE_SOURCE_JSON - 1,
                               &error)) != 0)
    return -1;
  qx_json* crops = new_parsed_or_null(qx_write_into_new_text(
    write_crops_of_v7_stats, qx_json_get(focus, "stats"), NULL));
  if(qx_json_set(focus, "crops", crops) != 0) return -1;
  qx_json_remove(focus, "sweep");
  qx_json_remove(focus, "stats");
  for(size_t k = 0;
      k < sizeof NEW_KEYS_UNKNOWN_FOR_V7 / sizeof *NEW_KEYS_UNKNOWN_FOR_V7;
      k++) {
    if(qx_json_get(focus, NEW_KEYS_UNKNOWN_FOR_V7[k]) == NULL &&
       qx_json_set(focus, NEW_KEYS_UNKNOWN_FOR_V7[k], qx_json_new_null()) != 0)
      return -1;
  }
  return 0;
}

static const char V7_PROBE_JOB_KEY[] = "peek = ";
static const char V8_PROBE_JOB_KEY[] = "focus_probe = ";

static int32_t write_job_with_v8_probe_key(const void* context,
                                           ft_text_buffer* buffer,
                                           ft_err* error) {
  const qx_json* job = context;
  size_t longer_per_key = sizeof V8_PROBE_JOB_KEY - sizeof V7_PROBE_JOB_KEY;
  size_t lines = 1;
  for(size_t at = 0; at < job->string_length; at++)
    lines += job->string[at] == '\n';
  char* text = malloc(job->string_length + lines * longer_per_key + 1);
  if(text == NULL) return ft_fail(error, "out of memory");
  size_t length = 0;
  for(size_t at = 0; at < job->string_length;) {
    bool is_line_start = at == 0 || job->string[at - 1] == '\n';
    size_t left = job->string_length - at;
    if(is_line_start &&
       left >= sizeof V7_PROBE_JOB_KEY - 1 &&
       memcmp(job->string + at, V7_PROBE_JOB_KEY,
              sizeof V7_PROBE_JOB_KEY - 1) == 0) {
      memcpy(text + length, V8_PROBE_JOB_KEY, sizeof V8_PROBE_JOB_KEY - 1);
      length += sizeof V8_PROBE_JOB_KEY - 1;
      at += sizeof V7_PROBE_JOB_KEY - 1;
      continue;
    }
    text[length++] = job->string[at++];
  }
  qx_json_write_string_bytes(text, length, buffer);
  free(text);
  return 0;
}

static int bring_up_v7_to_v8(qx_json* record) {
  const qx_json* job = qx_json_get(record, "job");
  if(job != NULL &&
     job->type == QX_JSON_STRING &&
     qx_json_set(record, "job",
                 new_parsed_or_null(qx_write_into_new_text(
                   write_job_with_v8_probe_key, job, NULL))) != 0)
    return -1;
  for(qx_json* frame = first_frame_or_null(record); frame != NULL;
      frame = frame->next) {
    if(qx_json_is_object(frame) == false) continue;
    const qx_json* probe = qx_json_get(frame, "peek");
    if(probe != NULL) {
      if(qx_json_set(frame, "focus_probe", qx_json_new_copy(probe)) != 0)
        return -1;
      qx_json_remove(frame, "peek");
    }
    qx_json* focus = qx_json_get(frame, "focus");
    if(qx_json_is_object(focus) && bring_up_v7_focus(focus) != 0) return -1;
  }
  return qx_json_set(record, "schema", qx_json_new_number(8));
}

static int rename_v8_print_keys(qx_json* object) {
  if(qx_json_rename_in_place(object, "stock", "emulsion") != 0) return -1;
  return qx_json_rename_in_place(object, "look", "paper");
}

static void remove_v8_detail_keys_always_0(qx_json* detail) {
  qx_json_remove(detail, "nr_grain");
  qx_json_remove(detail, "sharpen");
}

static int bring_up_v8_to_v9(qx_json* record) {
  if(rename_v8_print_keys(record) != 0) return -1;
  for(qx_json* frame = first_frame_or_null(record); frame != NULL;
      frame = frame->next) {
    if(qx_json_is_object(frame) == false) continue;
    qx_json_remove(frame, "emulsion");
    remove_v8_detail_keys_always_0(qx_json_get(frame, "detail"));
    qx_json* out = qx_json_get(frame, "out");
    if(qx_json_is_object(out) == false) continue;
    if(rename_v8_print_keys(out) != 0) return -1;
    remove_v8_detail_keys_always_0(qx_json_get(out, "detail"));
  }
  return qx_json_set(record, "schema", qx_json_new_number(9));
}

static int set_v10_tone_not_moved(qx_json* object) {
  static const char TONE_NOT_MOVED[] = "[0,0,0,0]";
  ft_err error;
  return qx_json_set(
    object, "tone",
    qx_json_parse(TONE_NOT_MOVED, sizeof TONE_NOT_MOVED - 1, &error));
}

static int bring_up_v9_to_v10(qx_json* record) {
  for(qx_json* frame = first_frame_or_null(record); frame != NULL;
      frame = frame->next) {
    if(qx_json_is_object(frame) == false) continue;
    if(set_v10_tone_not_moved(frame) != 0) return -1;
    qx_json* out = qx_json_get(frame, "out");
    if(qx_json_is_object(out) && set_v10_tone_not_moved(out) != 0) return -1;
  }
  return qx_json_set(record, "schema", qx_json_new_number(10));
}

static void split_v10_clicks_in_thirds(qx_json* object) {
  static const double V11_CLICKS_PER_V10_CLICK = 3;
  qx_json* cmyd = qx_json_get(object, "cmyd");
  if(cmyd == NULL || cmyd->type != QX_JSON_ARRAY) return;
  for(qx_json* click = cmyd->first; click != NULL; click = click->next) {
    if(click->type == QX_JSON_NUMBER) click->number *= V11_CLICKS_PER_V10_CLICK;
  }
}

static int bring_up_v10_to_v11(qx_json* record) {
  for(qx_json* frame = first_frame_or_null(record); frame != NULL;
      frame = frame->next) {
    if(qx_json_is_object(frame) == false) continue;
    split_v10_clicks_in_thirds(frame);
    qx_json* out = qx_json_get(frame, "out");
    if(qx_json_is_object(out)) split_v10_clicks_in_thirds(out);
  }
  return qx_json_set(record, "schema", qx_json_new_number(11));
}

static int bring_up_v11_to_v12(qx_json* record) {
  const qx_json* paper_of_every_frame = qx_json_get(record, "paper");
  for(qx_json* frame = first_frame_or_null(record);
      frame != NULL && paper_of_every_frame != NULL; frame = frame->next) {
    if(qx_json_is_object(frame) == false) continue;
    if(qx_json_set(frame, "paper", qx_json_new_copy(paper_of_every_frame)) != 0)
      return -1;
  }
  return qx_json_set(record, "schema", qx_json_new_number(12));
}

static int bring_up_v12_to_v13(qx_json* record) {
  for(qx_json* frame = first_frame_or_null(record); frame != NULL;
      frame = frame->next) {
    const qx_json* number_of_its_files = qx_json_get(frame, "n");
    if(number_of_its_files == NULL) continue;
    if(qx_json_set(frame, "number", qx_json_new_copy(number_of_its_files)) != 0)
      return -1;
  }
  return qx_json_set(record, "schema", qx_json_new_number(13));
}

static bool was_scanned_or_tried(const qx_json* frame) {
  const qx_json* earlier = qx_json_get(frame, "earlier");
  return qx_json_is_js_truthy(qx_json_get(frame, "raw")) ||
         qx_json_is_js_truthy(qx_json_get(frame, "out")) ||
         qx_json_is_js_truthy(qx_json_get(frame, "failed")) ||
         (earlier != NULL && earlier->count > 0);
}

static double lowest_frame_of_job_or_0(const qx_json* job_text) {
  static const char HEADING[] = "[frame ";
  double lowest = 0;
  if(job_text == NULL || job_text->type != QX_JSON_STRING) return 0;
  for(const char* at = strstr(job_text->string, HEADING); at != NULL;
      at = strstr(at + 1, HEADING)) {
    double n = strtod(at + sizeof HEADING - 1, NULL);
    bool is_frame = n >= 1 && n == floor(n);
    if(is_frame && (lowest == 0 || n < lowest)) lowest = n;
  }
  return lowest;
}

static double lowest_frame_recorded_or_0(const qx_json* record) {
  double lowest = 0;
  for(const qx_json* frame = first_frame_or_null(record); frame != NULL;
      frame = frame->next) {
    const qx_json* n = qx_json_get(frame, "n");
    if(n == NULL || is_js_integer(n) == false || n->number < 1) continue;
    if(lowest == 0 || n->number < lowest) lowest = n->number;
  }
  return lowest;
}

static int bring_up_v13_to_v14(qx_json* record) {
  double first = lowest_frame_of_job_or_0(qx_json_get(record, "detected"));
  if(first == 0) first = lowest_frame_recorded_or_0(record);
  for(qx_json* frame = first_frame_or_null(record); frame != NULL;
      frame = frame->next) {
    if(qx_json_is_object(frame) == false || was_scanned_or_tried(frame))
      continue;
    if(qx_json_set(frame, "number", qx_json_new_null()) != 0) return -1;
  }
  if(qx_json_set(record, "first_frame",
                 first > 0 ? qx_json_new_number(first) : qx_json_new_null()) !=
     0)
    return -1;
  return qx_json_set(record, "schema", qx_json_new_number(14));
}

typedef struct scan_state {
  const char* state;
  const char* why;
  const qx_json* record_or_null;
} scan_state;

static int32_t write_state(const void* context, ft_text_buffer* buffer,
                           ft_err* error) {
  (void)error;
  const scan_state* scan = context;
  ft_append_text(buffer, "{\"state\":");
  qx_json_write_string(scan->state, buffer);
  ft_append_text(buffer, ",\"why\":");
  qx_json_write_string(scan->why, buffer);
  ft_append_text(buffer, ",\"scan\":");
  if(scan->record_or_null == NULL) {
    ft_append_text(buffer, "null");
  } else {
    qx_json_write(scan->record_or_null, buffer);
  }
  ft_append_text(buffer, "}");
  return 0;
}

static char* new_state_text(const char* state, const char* why,
                            const qx_json* record_or_null) {
  scan_state scan = {state, why, record_or_null};
  return qx_write_into_new_text(write_state, &scan, NULL);
}

static int32_t write_scan_json_saying(const void* context,
                                      ft_text_buffer* buffer, ft_err* error) {
  (void)error;
  ft_append_format(buffer, "scan.json %s", (const char*)context);
  return 0;
}

static char* new_broken_state_text_scan_json(const char* what) {
  char* why = qx_write_into_new_text(write_scan_json_saying, what, NULL);
  if(why == NULL) return NULL;
  char* state = new_state_text("broken", why, NULL);
  free(why);
  return state;
}

char* qx_scan_state(const char* scan_json, size_t scan_json_length_bytes) {
  static const double FIRST_SCHEMA = 1;
  ft_err error;
  qx_json* record = qx_json_parse(scan_json, scan_json_length_bytes, &error);
  if(record == NULL) {
    char what[sizeof error.message + 32];
    ft_text_buffer buffer = {what, sizeof what, 0};
    ft_append_format(&buffer, "is not JSON (%s)", error.message);
    return new_broken_state_text_scan_json(what);
  }
  if(qx_json_is_object(record) == false) {
    qx_json_free(record);
    return new_broken_state_text_scan_json("is not a JSON object");
  }
  const qx_json* schema = qx_json_get(record, "schema");
  if(schema == NULL ||
     is_js_integer(schema) == false ||
     schema->number < FIRST_SCHEMA) {
    qx_json_free(record);
    return new_broken_state_text_scan_json(
      "has no schema (a whole number from 1)");
  }
  double number = schema->number;
  if(number > QX_SCAN_SCHEMA) {
    qx_json_free(record);
    char why[160];
    ft_text_buffer buffer = {why, sizeof why, 0};
    ft_append_text(&buffer,
                   "made by a newer version of this page (scan schema ");
    qx_json_write_js_whole(number, &buffer);
    ft_append_format(&buffer, ", this page knows %d)", QX_SCAN_SCHEMA);
    return new_state_text("read-only", why, NULL);
  }
  int rc = 0;
  if(number == 1) rc = bring_up_v1_to_v2(record);
  if(rc == 0 && number <= 2) rc = bring_up_v2_to_v3(record);
  if(rc == 0 && number <= 3) rc = bring_up_v3_to_v4(record);
  if(rc == 0 && number <= 4) rc = bring_up_v4_to_v5(record);
  if(rc == 0 && number <= 5) rc = bring_up_v5_to_v6(record);
  if(rc == 0 && number <= 6) rc = bring_up_v6_to_v7(record);
  if(rc == 0 && number <= 7) rc = bring_up_v7_to_v8(record);
  if(rc == 0 && number <= 8) rc = bring_up_v8_to_v9(record);
  if(rc == 0 && number <= 9) rc = bring_up_v9_to_v10(record);
  if(rc == 0 && number <= 10) rc = bring_up_v10_to_v11(record);
  if(rc == 0 && number <= 11) rc = bring_up_v11_to_v12(record);
  if(rc == 0 && number <= 12) rc = bring_up_v12_to_v13(record);
  if(rc == 0 && number <= 13) rc = bring_up_v13_to_v14(record);
  if(rc != 0) {
    qx_json_free(record);
    return NULL;
  }
  char* why = new_why_text_empty_when_record_fits(record);
  if(why == NULL) {
    qx_json_free(record);
    return NULL;
  }
  char* state = NULL;
  if(why[0] == '\0') {
    state = new_state_text("ok", "", record);
  } else {
    state = new_broken_state_text_scan_json(why);
  }
  free(why);
  qx_json_free(record);
  return state;
}
