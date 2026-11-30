/* SPDX-License-Identifier: GPL-2.0-or-later */
/* qx_scan: scan.json read as found, brought up to schema 4 and checked
 * (qx_scan.h). */
#include "qx_scan.h"

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "ft.h"
#include "ft_text.h"
#include "qx_json.h"

/* what one key of the record must hold */
typedef enum field_kind {
  /* a whole number */
  KIND_WHOLE,
  /* a whole number from 0 */
  KIND_COUNT,
  /* a frame's number: a whole number from 1 */
  KIND_FRAME_NUMBER,
  /* a finite number */
  KIND_NUMBER,
  KIND_STRING,
  /* true or false */
  KIND_BOOL,
  /* a turn: 0, 90, 180 or 270 */
  KIND_ROTATE,
  /* "pending", "confirmed" or "skipped" */
  KIND_DECISION,
  /* a focus peek: 0 or 1 */
  KIND_PEEK,
  /* where a frame's focus came from */
  KIND_FOCUS_SOURCE,
  /* this schema's number, QX_SCAN_SCHEMA */
  KIND_SCHEMA,
  /* a local time, YYYY-MM-DDTHH:MM:SS */
  KIND_TIME,
  /* a holder barcode as read: 4 upper-case hex digits, none or unclear */
  KIND_HOLDER_CODE,
  /* a SHA-256: 64 lower-case hex digits */
  KIND_SHA256,
  /* a file in raw/, out/ or out/thumbs/ */
  KIND_RAW_FILE,
  KIND_OUT_FILE,
  KIND_THUMB_FILE,
  /* C, M, Y, D clicks: a list of 4 whole numbers */
  KIND_CMYD,
  /* a list of whole numbers */
  KIND_WHOLE_LIST,
  /* a list of frames, each an object of the field's shape */
  KIND_FRAMES,
  /* an object of the field's shape */
  KIND_OBJECT
} field_kind;

/* One key of an object's shape; a shape is a list of them, ending with a
 * field whose key is NULL. */
typedef struct field {
  /* the key; NULL ends the shape */
  const char* key;
  /* what its value must be */
  field_kind kind;
  /* whether null is also fine */
  bool may_be_null;
  /* KIND_OBJECT and KIND_FRAMES: the shape of the object(s) */
  const struct field* shape;
} field;

/* the noise reduction (libft ft_look_detail; nr_sensor 0: none) */
static const field DETAIL[] = {
  {"nr_sensor", KIND_NUMBER, false, NULL},
  {"nr_chroma", KIND_NUMBER, false, NULL},
  {"nr_grain", KIND_NUMBER, false, NULL},
  {"sharpen", KIND_NUMBER, false, NULL},
  {NULL, KIND_NUMBER, false, NULL},
};

/* a frame's focus: the offset it scanned at, and how it was found */
static const field FOCUS[] = {
  {"offset", KIND_WHOLE, false, NULL},
  {"scale", KIND_NUMBER, false, NULL},
  {"source", KIND_FOCUS_SOURCE, false, NULL},
  {"sweep", KIND_WHOLE_LIST, false, NULL},
  {"stats", KIND_STRING, false, NULL},
  {NULL, KIND_NUMBER, false, NULL},
};

/* a frame's DNG, as written */
static const field RAW[] = {
  {"file", KIND_RAW_FILE, false, NULL}, {"bytes", KIND_COUNT, false, NULL},
  {"sha256", KIND_SHA256, false, NULL}, {"task", KIND_WHOLE, false, NULL},
  {"boot", KIND_WHOLE, false, NULL},    {NULL, KIND_NUMBER, false, NULL},
};

/* a frame's JPEG and the recipe it was made with */
static const field OUT[] = {
  {"file", KIND_OUT_FILE, false, NULL},
  {"thumb", KIND_THUMB_FILE, false, NULL},
  {"libft", KIND_STRING, false, NULL},
  {"stock", KIND_STRING, false, NULL},
  {"look", KIND_STRING, false, NULL},
  {"cmyd", KIND_CMYD, false, NULL},
  {"rotate", KIND_ROTATE, false, NULL},
  {"dust", KIND_BOOL, false, NULL},
  {"detail", KIND_OBJECT, false, DETAIL},
  {NULL, KIND_NUMBER, false, NULL},
};

static const field FRAME[] = {
  {"n", KIND_FRAME_NUMBER, false, NULL},
  {"decision", KIND_DECISION, false, NULL},
  {"ppi", KIND_NUMBER, true, NULL},
  {"peek", KIND_PEEK, true, NULL},
  {"name", KIND_STRING, false, NULL},
  {"emulsion", KIND_STRING, true, NULL},
  {"cmyd", KIND_CMYD, false, NULL},
  {"rotate", KIND_ROTATE, false, NULL},
  /* the dust taken off its JPEG (dust.js), a frame's own choice */
  {"dust", KIND_BOOL, false, NULL},
  /* the noise reduction its JPEG takes, a frame's own choice */
  {"detail", KIND_OBJECT, false, DETAIL},
  {"focus", KIND_OBJECT, true, FOCUS},
  {"raw", KIND_OBJECT, true, RAW},
  {"failed", KIND_STRING, true, NULL},
  {"out", KIND_OBJECT, true, OUT},
  {NULL, KIND_NUMBER, false, NULL},
};

static const field VERSIONS[] = {
  {"libft", KIND_STRING, false, NULL},
  {"sancho", KIND_STRING, false, NULL},
  {NULL, KIND_NUMBER, false, NULL},
};

/* the holder picked and the barcode as read (code null: not read yet) */
static const field HOLDER[] = {
  {"choice", KIND_STRING, false, NULL}, {"type", KIND_STRING, true, NULL},
  {"note", KIND_STRING, false, NULL},   {"code", KIND_HOLDER_CODE, true, NULL},
  {NULL, KIND_NUMBER, false, NULL},
};

static const field SCAN[] = {
  {"schema", KIND_SCHEMA, false, NULL},
  {"created", KIND_TIME, false, NULL},
  {"versions", KIND_OBJECT, false, VERSIONS},
  {"holder", KIND_OBJECT, false, HOLDER},
  {"ppi", KIND_NUMBER, false, NULL},
  {"jpeg", KIND_BOOL, false, NULL},
  {"stock", KIND_STRING, false, NULL},
  {"look", KIND_STRING, false, NULL},
  {"proxy", KIND_RAW_FILE, true, NULL},
  {"detected", KIND_STRING, true, NULL},
  {"job", KIND_STRING, true, NULL},
  /* the strip's measured frames (spec 2026-11-25 rule 6: the engine's
   * ftw_focus_strip_* text; null: none) */
  {"focus", KIND_STRING, true, NULL},
  {"frames", KIND_FRAMES, false, FRAME},
  {NULL, KIND_NUMBER, false, NULL},
};

/* Where a value sits in the record: its key in its object, or its index
 * in its list, below its parent's place. Only written out on failure. */
typedef struct path {
  /* the place of the object or list it is in; NULL: the record itself */
  const struct path* parent;
  /* a member: its key and its length; NULL for a list's element */
  const char* key;
  size_t key_length;
  /* a list's element: its index */
  size_t index;
} path;

/* key_length bytes of key onto buffer (up to a NUL inside it) */
static void append_bytes(ft_text_buffer* buffer, const char* key,
                         size_t key_length) {
  for(size_t i = 0; i < key_length && key[i] != '\0'; i++) {
    char one[2] = {key[i], '\0'};
    ft_append_text(buffer, one);
  }
}

/* the page's path text: "frames[0].raw.bytes"; "" for the record */
static void append_path(ft_text_buffer* buffer, const path* at) {
  if(at == NULL) return;
  append_path(buffer, at->parent);
  if(at->key == NULL) {
    ft_append_format(buffer, "[%zu]", at->index);
    return;
  }
  if(at->parent != NULL) ft_append_text(buffer, ".");
  append_bytes(buffer, at->key, at->key_length);
}

/* "<path> is not <what>"; returns false (the value does not fit) */
static bool say_is_not(ft_text_buffer* why, const path* at, const char* what) {
  append_path(why, at);
  ft_append_text(why, " is not ");
  ft_append_text(why, what);
  return false;
}

/* Number.isInteger */
static bool is_whole(const qx_json* value) {
  return value->type == QX_JSON_NUMBER &&
         isfinite(value->number) &&
         floor(value->number) == value->number;
}

/* a number value equal to one of count numbers (JS includes: -0 is 0) */
static bool is_number_of(const qx_json* value, const double* numbers,
                         size_t count) {
  if(value->type != QX_JSON_NUMBER) return false;
  for(size_t i = 0; i < count; i++) {
    if(value->number == numbers[i]) return true;
  }
  return false;
}

/* a string value equal to one of count texts */
static bool is_text_of(const qx_json* value, const char* const* texts,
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

/* ^\d{4}-\d\d-\d\dT\d\d:\d\d:\d\d$ */
static bool is_time_text(const qx_json* value) {
  /* the pattern, '9' standing for a digit */
  static const char PATTERN[] = "9999-99-99T99:99:99";
  if(value->type != QX_JSON_STRING) return false;
  if(value->string_length != sizeof PATTERN - 1) return false;
  for(size_t i = 0; i < value->string_length; i++) {
    char c = value->string[i];
    bool fits = PATTERN[i] == '9' ? is_ascii_digit(c) : c == PATTERN[i];
    if(fits == false) return false;
  }
  return true;
}

/* ^([0-9A-F]{4}|none|unclear)$ */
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

/* ^[0-9a-f]{64}$ */
static bool is_sha256_text(const qx_json* value) {
  /* a SHA-256 is 32 bytes, two hex digits each */
  const size_t SHA256_HEX_DIGITS = 64;
  if(value->type != QX_JSON_STRING) return false;
  if(value->string_length != SHA256_HEX_DIGITS) return false;
  for(size_t i = 0; i < SHA256_HEX_DIGITS; i++) {
    if(is_lower_hex(value->string[i]) == false) return false;
  }
  return true;
}

/* ^<folder>/(?!\.)[^/\\]+$: a file's path from the scan folder, inside
 * folder (a name not starting with a dot: no "..", nothing hidden) */
static bool is_file_text(const qx_json* value, const char* folder) {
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

static bool check_value(const qx_json* value, const field* rule, const path* at,
                        ft_text_buffer* why);

/* a list of whole numbers (count: how many it must hold; 0: any) */
static bool check_whole_list(const qx_json* value, size_t count, const path* at,
                             ft_text_buffer* why) {
  if(value->type != QX_JSON_ARRAY) return say_is_not(why, at, "a list");
  if(count > 0 && value->count != count) {
    append_path(why, at);
    ft_append_format(why, " does not hold %zu", count);
    return false;
  }
  size_t index = 0;
  for(const qx_json* element = value->first; element != NULL;
      element = element->next, index++) {
    path element_at = {at, NULL, 0, index};
    if(is_whole(element) == false)
      return say_is_not(why, &element_at, "a whole number");
  }
  return true;
}

/* An array index's key ("0", "17": JS lists those first, in numeric
 * order, in Object.keys): its value in *index. */
static bool is_index_key(const qx_json* member, double* index) {
  /* 2^32 - 2: the largest array index */
  const double LARGEST_INDEX = 4294967294.0;
  const char* key = member->key;
  size_t length = member->key_length;
  if(length == 0 || length > 10) return false;
  if(key[0] == '0' && length > 1) return false;
  double value = 0;
  for(size_t i = 0; i < length; i++) {
    if(is_ascii_digit(key[i]) == false) return false;
    value = value * 10 + (key[i] - '0');
  }
  *index = value;
  return value <= LARGEST_INDEX;
}

static bool is_in_shape(const qx_json* member, const field* shape) {
  for(const field* rule = shape; rule->key != NULL; rule++) {
    if(strlen(rule->key) == member->key_length &&
       memcmp(rule->key, member->key, member->key_length) == 0) {
      return true;
    }
  }
  return false;
}

/* The first key of object (in Object.keys order: index keys first, the
 * smallest first, then the rest as written) that shape does not have;
 * NULL when there is none. No shape has an index key. */
static const qx_json* find_unknown_key(const qx_json* object,
                                       const field* shape) {
  const qx_json* smallest_index_key = NULL;
  double smallest_index = 0;
  for(const qx_json* member = object->first; member != NULL;
      member = member->next) {
    double index = 0;
    if(is_index_key(member, &index) &&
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

/* an object of shape: none of its keys unknown, then each key of the
 * shape there and fitting, in the shape's order */
static bool check_object(const qx_json* value, const field* shape,
                         const path* at, ft_text_buffer* why) {
  if(qx_json_is_object(value) == false) {
    if(at == NULL) {
      ft_append_text(why, "it is not an object");
      return false;
    }
    return say_is_not(why, at, "an object");
  }
  const qx_json* unknown = find_unknown_key(value, shape);
  if(unknown != NULL) {
    path unknown_at = {at, unknown->key, unknown->key_length, 0};
    append_path(why, &unknown_at);
    ft_append_text(why, " is an unknown key");
    return false;
  }
  for(const field* rule = shape; rule->key != NULL; rule++) {
    path member_at = {at, rule->key, strlen(rule->key), 0};
    const qx_json* member = qx_json_get(value, rule->key);
    if(member == NULL) {
      append_path(why, &member_at);
      ft_append_text(why, " is missing");
      return false;
    }
    if(check_value(member, rule, &member_at, why) == false) return false;
  }
  return true;
}

static bool check_frames(const qx_json* value, const field* shape,
                         const path* at, ft_text_buffer* why) {
  if(value->type != QX_JSON_ARRAY) return say_is_not(why, at, "a list");
  size_t index = 0;
  for(const qx_json* element = value->first; element != NULL;
      element = element->next, index++) {
    path element_at = {at, NULL, 0, index};
    if(check_object(element, shape, &element_at, why) == false) return false;
  }
  return true;
}

static bool check_value(const qx_json* value, const field* rule, const path* at,
                        ft_text_buffer* why) {
  static const double TURNS[] = {0, 90, 180, 270};
  static const double PEEKS[] = {0, 1};
  static const double SCHEMAS[] = {QX_SCAN_SCHEMA};
  static const char* const DECISIONS[] = {"pending", "confirmed", "skipped"};
  static const char* const SOURCES[] = {"offset", "check", "sweep", "search"};
  if(rule->may_be_null && value->type == QX_JSON_NULL) return true;
  switch(rule->kind) {
    case KIND_WHOLE:
      return is_whole(value) || say_is_not(why, at, "a whole number");
    case KIND_COUNT:
      return (is_whole(value) && value->number >= 0) ||
             say_is_not(why, at, "a whole number from 0");
    case KIND_FRAME_NUMBER:
      return (is_whole(value) && value->number >= 1) ||
             say_is_not(why, at, "a whole number from 1");
    case KIND_NUMBER:
      return (value->type == QX_JSON_NUMBER && isfinite(value->number)) ||
             say_is_not(why, at, "a number");
    case KIND_STRING:
      return value->type == QX_JSON_STRING || say_is_not(why, at, "a string");
    case KIND_BOOL:
      return value->type == QX_JSON_BOOL ||
             say_is_not(why, at, "true or false");
    case KIND_ROTATE:
      return is_number_of(value, TURNS, 4) ||
             say_is_not(why, at, "one of 0, 90, 180, 270");
    case KIND_DECISION:
      return is_text_of(value, DECISIONS, 3) ||
             say_is_not(why, at,
                        "one of \"pending\", \"confirmed\", \"skipped\"");
    case KIND_PEEK:
      return is_number_of(value, PEEKS, 2) ||
             say_is_not(why, at, "one of 0, 1");
    case KIND_FOCUS_SOURCE:
      return is_text_of(value, SOURCES, 4) ||
             say_is_not(why, at,
                        "one of \"offset\", \"check\", \"sweep\", \"search\"");
    case KIND_SCHEMA:
      return is_number_of(value, SCHEMAS, 1) || say_is_not(why, at, "one of 4");
    case KIND_TIME:
      return is_time_text(value) ||
             say_is_not(why, at, "a time YYYY-MM-DDTHH:MM:SS");
    case KIND_HOLDER_CODE:
      return is_holder_code_text(value) ||
             say_is_not(why, at, "XXXX (hex), \"none\" or \"unclear\"");
    case KIND_SHA256:
      return is_sha256_text(value) || say_is_not(why, at, "64 hex digits");
    case KIND_RAW_FILE:
      return is_file_text(value, "raw") ||
             say_is_not(why, at, "a file in raw/");
    case KIND_OUT_FILE:
      return is_file_text(value, "out") ||
             say_is_not(why, at, "a file in out/");
    case KIND_THUMB_FILE:
      return is_file_text(value, "out/thumbs") ||
             say_is_not(why, at, "a file in out/thumbs/");
    case KIND_CMYD:
      return check_whole_list(value, 4, at, why);
    case KIND_WHOLE_LIST:
      return check_whole_list(value, 0, at, why);
    case KIND_FRAMES:
      return check_frames(value, rule->shape, at, why);
    case KIND_OBJECT:
      return check_object(value, rule->shape, at, why);
  }
  return false;
}

/* a number as JS's String(number) writes a whole one: digits below 1e21,
 * else the shortest text that reads back, 1e+21 */
static void append_js_whole_number(ft_text_buffer* buffer, double number) {
  /* JS writes whole numbers from 1e21 on with an exponent */
  const double JS_EXPONENT_FROM = 1e21;
  if(fabs(number) < JS_EXPONENT_FROM) {
    ft_append_format(buffer, "%.0f", number);
    return;
  }
  for(int digits = 1; digits <= 17; digits++) {
    char text[32];
    ft_text_buffer try_buffer = {text, sizeof text, 0};
    ft_append_format(&try_buffer, "%.*g", digits, number);
    if(strtod(text, NULL) == number || digits == 17) {
      ft_append_text(buffer, text);
      return;
    }
  }
}

/* the record against schema 4, then no frame number twice; false with
 * why written when it does not fit */
static bool check_record(const qx_json* record, ft_text_buffer* why) {
  if(check_object(record, SCAN, NULL, why) == false) return false;
  const qx_json* frames = qx_json_get(record, "frames");
  for(const qx_json* frame = frames->first; frame != NULL;
      frame = frame->next) {
    double n = qx_json_get(frame, "n")->number;
    for(const qx_json* before = frames->first; before != frame;
        before = before->next) {
      if(qx_json_get(before, "n")->number == n) {
        ft_append_text(why, "frame ");
        append_js_whole_number(why, n);
        ft_append_text(why, " is there twice");
        return false;
      }
    }
  }
  return true;
}

/* check_record's why as a new text: "" when it fits */
static char* check_record_text(const qx_json* record) {
  /* checked twice: once to count the reason's bytes, once to write it */
  ft_text_buffer count = {NULL, 0, 0};
  check_record(record, &count);
  char* why = malloc(count.length + 1);
  if(why == NULL) return NULL;
  why[0] = '\0';
  ft_text_buffer fill = {why, count.length + 1, 0};
  check_record(record, &fill);
  return why;
}

char* qx_scan_check(const char* text, size_t length) {
  ft_err error;
  qx_json* record = qx_json_parse(text, length, &error);
  if(record == NULL) {
    ft_text_buffer count = {NULL, 0, 0};
    ft_append_format(&count, "it is not JSON (%s)", error.message);
    char* why = malloc(count.length + 1);
    if(why == NULL) return NULL;
    ft_text_buffer fill = {why, count.length + 1, 0};
    ft_append_format(&fill, "it is not JSON (%s)", error.message);
    return why;
  }
  char* why = check_record_text(record);
  qx_json_free(record);
  return why;
}

/* ---- older schemas, brought up in place; only what is missing added:
 * anything else unfit stays for the check to say ---- */

/* the first of the record's frames; NULL when there is none or frames
 * is not a list */
static qx_json* first_frame(const qx_json* record) {
  const qx_json* frames = qx_json_get(record, "frames");
  if(frames == NULL || frames->type != QX_JSON_ARRAY) return NULL;
  return frames->first;
}

/* v1 -> v2: v2 keeps the strip's measured frames (focus, spec
 * 2026-11-25: none before) where v1 had the peek's focus_checked */
static int bring_up_from_v1(qx_json* record) {
  qx_json_remove(record, "focus_checked");
  if(qx_json_get(record, "focus") == NULL &&
     qx_json_set(record, "focus", qx_json_new_null()) != 0)
    return -1;
  return qx_json_set(record, "schema", qx_json_new_number(2));
}

/* v2 -> v3: v3 added dust removal per frame (frames[].dust) and in a
 * JPEG's recipe (frames[].out.dust), none before. A dust-model page's own
 * v2 (before the focus search's v2) has dust already and the peek's
 * focus_checked where v2 has focus: that is read as v1's is. */
static int bring_up_from_v2(qx_json* record) {
  if(qx_json_get(record, "focus_checked") != NULL) {
    qx_json_remove(record, "focus_checked");
    if(qx_json_get(record, "focus") == NULL &&
       qx_json_set(record, "focus", qx_json_new_null()) != 0)
      return -1;
  }
  for(qx_json* frame = first_frame(record); frame != NULL;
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

/* v3 -> v4: v4 added the noise reduction to a JPEG's recipe
 * (frames[].out.detail). A v3 JPEG was made with its frame's own
 * (frames[].detail), copied; null when the frame has none. */
static int bring_up_from_v3(qx_json* record) {
  for(qx_json* frame = first_frame(record); frame != NULL;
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

/* {"state","why","scan"} as a new text: scan the record (NULL: null) */
static char* state_text(const char* state, const char* why,
                        const qx_json* record) {
  ft_text_buffer count = {NULL, 0, 0};
  char* text = NULL;
  /* written twice: once to count, once into a text that size */
  for(int pass = 0; pass < 2; pass++) {
    ft_text_buffer fill = {text, count.length + 1, 0};
    ft_text_buffer* buffer = pass == 0 ? &count : &fill;
    ft_append_text(buffer, "{\"state\":");
    qx_json_write_string(state, buffer);
    ft_append_text(buffer, ",\"why\":");
    qx_json_write_string(why, buffer);
    ft_append_text(buffer, ",\"scan\":");
    if(record == NULL) {
      ft_append_text(buffer, "null");
    } else {
      qx_json_write(record, buffer);
    }
    ft_append_text(buffer, "}");
    if(pass == 0) {
      text = malloc(count.length + 1);
      if(text == NULL) return NULL;
    }
  }
  return text;
}

/* "scan.json " + what, broken */
static char* broken_text(const char* what) {
  ft_text_buffer count = {NULL, 0, 0};
  ft_append_format(&count, "scan.json %s", what);
  char* why = malloc(count.length + 1);
  if(why == NULL) return NULL;
  ft_text_buffer fill = {why, count.length + 1, 0};
  ft_append_format(&fill, "scan.json %s", what);
  char* state = state_text("broken", why, NULL);
  free(why);
  return state;
}

char* qx_scan_state(const char* text, size_t length) {
  ft_err error;
  qx_json* record = qx_json_parse(text, length, &error);
  if(record == NULL) {
    char what[sizeof error.message + 32];
    ft_text_buffer buffer = {what, sizeof what, 0};
    ft_append_format(&buffer, "is not JSON (%s)", error.message);
    return broken_text(what);
  }
  if(qx_json_is_object(record) == false) {
    qx_json_free(record);
    return broken_text("is not a JSON object");
  }
  /* v1 is the first schema: below 1 is broken */
  const qx_json* schema = qx_json_get(record, "schema");
  if(schema == NULL || is_whole(schema) == false || schema->number < 1) {
    qx_json_free(record);
    return broken_text("has no schema (a whole number from 1)");
  }
  double number = schema->number;
  if(number > QX_SCAN_SCHEMA) {
    qx_json_free(record);
    char why[160];
    ft_text_buffer buffer = {why, sizeof why, 0};
    ft_append_text(&buffer,
                   "made by a newer version of this page (scan schema ");
    append_js_whole_number(&buffer, number);
    ft_append_format(&buffer, ", this page knows %d)", QX_SCAN_SCHEMA);
    return state_text("read-only", why, NULL);
  }
  int rc = 0;
  if(number == 1) rc = bring_up_from_v1(record);
  if(rc == 0 && number <= 2) rc = bring_up_from_v2(record);
  if(rc == 0 && number <= 3) rc = bring_up_from_v3(record);
  if(rc != 0) {
    qx_json_free(record);
    return NULL;
  }
  char* why = check_record_text(record);
  if(why == NULL) {
    qx_json_free(record);
    return NULL;
  }
  char* state = NULL;
  if(why[0] == '\0') {
    state = state_text("ok", "", record);
  } else {
    char* what = malloc(strlen(why) + sizeof "scan.json ");
    if(what != NULL) {
      ft_text_buffer buffer = {what, strlen(why) + sizeof "scan.json ", 0};
      ft_append_text(&buffer, "scan.json ");
      ft_append_text(&buffer, why);
      state = state_text("broken", what, NULL);
      free(what);
    }
  }
  free(why);
  qx_json_free(record);
  return state;
}
