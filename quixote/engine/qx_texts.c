/* SPDX-License-Identifier: GPL-2.0-or-later */
/* qx_texts: the page's words from the engine's results (qx_texts.h). */
#include "qx_texts.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "ft_text.h"
#include "qx_json.h"

/* from here on JS writes a number with an exponent, and toFixed gives up
 * (it writes the number as String() does) */
#define JS_EXPONENT_FROM 1e21
/* the most digits after the point a double has (2^-1074 has 1074): its
 * exact decimal text ends within them */
#define DOUBLE_FRACTION_DIGITS 1074
/* the most digits before the point a number below 1e21 has */
#define JS_FIXED_INTEGER_DIGITS 21
/* the most significant digits that bring any double back */
#define DOUBLE_DIGITS 17

/* writes a text onto buffer; -1 with error when it cannot be written */
typedef int32_t write_function(const void* context, ft_text_buffer* buffer,
                               ft_err* error);

/* write's text in a new text (malloc'd), written twice: once to count
 * the bytes, once into a text that size */
static int32_t build_text(write_function* write, const void* context,
                          char** text, ft_err* error) {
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

/* write's text as a JSON string onto buffer */
static int32_t write_as_json_string(write_function* write, const void* context,
                                    ft_text_buffer* buffer, ft_err* error) {
  char* text = NULL;
  if(build_text(write, context, &text, error) != 0) return -1;
  qx_json_write_string(text, buffer);
  free(text);
  return 0;
}

/* ---- numbers and values as JS writes them ---- */

/* JS's String(number): the fewest digits that read back as the number,
 * without an exponent from 1e-6 to below 1e21 */
static void write_js_number(double number, ft_text_buffer* buffer) {
  if(isnan(number)) {
    ft_append_text(buffer, "NaN");
    return;
  }
  if(isinf(number)) {
    ft_append_text(buffer, number < 0 ? "-Infinity" : "Infinity");
    return;
  }
  /* -0 too: String(-0) is "0" */
  if(number == 0) {
    ft_append_text(buffer, "0");
    return;
  }
  if(number < 0) {
    ft_append_text(buffer, "-");
    number = -number;
  }
  /* d.ddde+x with as few digits as bring the number back */
  char shortest[32];
  for(int32_t precision = 0; precision < DOUBLE_DIGITS; precision++) {
    ft_text_buffer attempt = {shortest, sizeof shortest, 0};
    ft_append_format(&attempt, "%.*e", (int)precision, number);
    if(strtod(shortest, NULL) == number) break;
  }
  char digits[DOUBLE_DIGITS + 1];
  int32_t count = 0;
  const char* at = shortest;
  for(; *at != 'e'; at++) {
    if(*at != '.') digits[count++] = *at;
  }
  digits[count] = 0;
  /* the point's place after the first digit, as the ECMAScript spec
   * counts it (n): 1.5e+2 is 150, n = 3 */
  int32_t point = (int32_t)strtol(at + 1, NULL, 10) + 1;
  if(count <= point && point <= JS_FIXED_INTEGER_DIGITS) {
    ft_append_text(buffer, digits);
    for(int32_t i = count; i < point; i++) ft_append_text(buffer, "0");
  } else if(0 < point && point <= JS_FIXED_INTEGER_DIGITS) {
    ft_append_format(buffer, "%.*s.%s", (int)point, digits, digits + point);
  } else if(point > -6 && point <= 0) {
    ft_append_text(buffer, "0.");
    for(int32_t i = point; i < 0; i++) ft_append_text(buffer, "0");
    ft_append_text(buffer, digits);
  } else {
    ft_append_format(buffer, "%c", digits[0]);
    if(count > 1) ft_append_format(buffer, ".%s", digits + 1);
    ft_append_format(buffer, "e%c%d", point - 1 >= 0 ? '+' : '-',
                     (int)abs(point - 1));
  }
}

/* JS's number.toFixed(places): the exact value rounded half up (a tie
 * goes to the larger), unlike printf's half to even */
static void write_js_fixed(double number, int32_t places,
                           ft_text_buffer* buffer) {
  if(isnan(number) || fabs(number) >= JS_EXPONENT_FROM) {
    write_js_number(number, buffer);
    return;
  }
  /* -0 is not below 0: (-0).toFixed(1) is "0.0" */
  if(number < 0) {
    ft_append_text(buffer, "-");
    number = -number;
  }
  /* the number's exact digits, nothing rounded */
  char exact[JS_FIXED_INTEGER_DIGITS + DOUBLE_FRACTION_DIGITS + 8];
  ft_text_buffer whole = {exact, sizeof exact, 0};
  ft_append_format(&whole, "%.*f", DOUBLE_FRACTION_DIGITS, number);
  size_t point = 0;
  while(exact[point] != '.') point++;
  /* kept: exact[0 .. end); the first digit cut decides */
  size_t end = point + 1 + (size_t)places;
  bool is_up = exact[end] >= '5';
  exact[end] = 0;
  if(places == 0) exact[point] = 0;
  /* rounding up: 1 carried leftwards over the 9s (the point skipped) */
  bool is_carried = is_up;
  for(size_t at = end; is_carried && at > 0; at--) {
    char* digit = &exact[at - 1];
    if(*digit == '.' || *digit == 0) continue;
    if(*digit == '9') {
      *digit = '0';
    } else {
      (*digit)++;
      is_carried = false;
    }
  }
  if(is_carried) ft_append_text(buffer, "1");
  ft_append_text(buffer, exact);
}

/* JS's Math.round: half up, toward the larger */
static double js_round(double number) {
  double below = floor(number);
  return number - below >= 0.5 ? below + 1 : below;
}

static void write_js_join(const qx_json* list, const char* separator,
                          ft_text_buffer* buffer);

/* "..." + value as JS joins it: value NULL is undefined */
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
      write_js_number(value->number, buffer);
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

/* JS's list.join(separator): null members as "" */
static void write_js_join(const qx_json* list, const char* separator,
                          ft_text_buffer* buffer) {
  for(const qx_json* member = list->first; member != NULL;
      member = member->next) {
    if(member != list->first) ft_append_text(buffer, separator);
    if(member->type != QX_JSON_NULL) write_js_value(member, buffer);
  }
}

/* whether JS reads value (NULL: undefined) as true in an if */
static bool is_js_true(const qx_json* value) {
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

/* value.toFixed(places): value must be a number */
static int32_t write_fixed_of(const qx_json* value, int32_t places,
                              ft_text_buffer* buffer, ft_err* error) {
  if(value == NULL || value->type != QX_JSON_NUMBER) {
    return ft_fail(error, "a number missing in the engine's result");
  }
  write_js_fixed(value->number, places, buffer);
  return 0;
}

/* list[index] (NULL: past its end, undefined); list must be a list */
static int32_t get_element(const qx_json* list, size_t index,
                           const qx_json** element, ft_err* error) {
  if(list == NULL || list->type != QX_JSON_ARRAY) {
    return ft_fail(error, "a list missing in the engine's result");
  }
  const qx_json* member = list->first;
  for(size_t i = 0; i < index && member != NULL; i++) member = member->next;
  *element = member;
  return 0;
}

/* text (length bytes) read as JSON into *value; -1 with error */
static int32_t parse(const char* text, size_t length, qx_json** value,
                     ft_err* error) {
  *value = qx_json_parse(text != NULL ? text : "", length, error);
  return *value != NULL ? 0 : -1;
}

/* ---- the DNG's description and date ---- */

/* the description's words, in their order */
static const char* const DNG_WORDS[] = {"holder",   "ppi",   "bin",  "scan",
                                        "emulsion", "frame", "proxy"};

static int32_t write_description(const void* context, ft_text_buffer* buffer,
                                 ft_err* error) {
  (void)error;
  const qx_json* words = context;
  bool is_first = true;
  for(size_t i = 0; i < sizeof DNG_WORDS / sizeof DNG_WORDS[0]; i++) {
    const qx_json* value = qx_json_get(words, DNG_WORDS[i]);
    if(value == NULL) continue;
    ft_append_format(buffer, "%s%s=", is_first ? "" : " ", DNG_WORDS[i]);
    write_js_value(value, buffer);
    is_first = false;
  }
  return 0;
}

/* the clock checked: count fields */
static int32_t check_clock(const int32_t* clock, size_t count, ft_err* error) {
  if(clock == NULL || count != QX_TEXTS_CLOCK_FIELDS) {
    return ft_fail(error,
                   "clock: year, month, day, hours, minutes, "
                   "seconds");
  }
  return 0;
}

/* the words and the clock */
typedef struct dng_text {
  /* the words: an object */
  const qx_json* words;
  /* QX_TEXTS_CLOCK_FIELDS values */
  const int32_t* clock;
} dng_text;

static int32_t write_dng(const void* context, ft_text_buffer* buffer,
                         ft_err* error) {
  const dng_text* dng = context;
  ft_append_text(buffer, "{\"description\":");
  if(write_as_json_string(write_description, dng->words, buffer, error) != 0)
    return -1;
  /* the EXIF DateTime: local time, two digits a field but the year's */
  const int32_t* c = dng->clock;
  ft_append_format(buffer, ",\"date\":\"%d:%02d:%02d %02d:%02d:%02d\"}",
                   (int)c[0], (int)c[1], (int)c[2], (int)c[3], (int)c[4],
                   (int)c[5]);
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
  int32_t rc = build_text(write_dng, &dng, text, error);
  qx_json_free(parsed);
  return rc;
}

int32_t qx_texts_day(const int32_t* clock, size_t count, ft_err* error) {
  if(check_clock(clock, count, error) != 0) return -1;
  int64_t day = (int64_t)clock[0] * 10000 + (int64_t)clock[1] * 100 + clock[2];
  if(day < 0 || day > INT32_MAX) return ft_fail(error, "clock: no such day");
  /* safe: inside 0 .. INT32_MAX, checked above */
  return (int32_t)day;
}

/* ---- the edge check's warnings ---- */

/* one block out of its band: the task's name, the block, the band */
typedef struct edge_block {
  /* the task's name ("frame 3") */
  const char* what;
  /* the block ({mm, spread, ...}) */
  const qx_json* block;
  /* the whole result ({low, high}) */
  const qx_json* result;
} edge_block;

static int32_t write_edge_warning(const void* context, ft_text_buffer* buffer,
                                  ft_err* error) {
  const edge_block* edge = context;
  const qx_json* mm = qx_json_get(edge->block, "mm");
  const qx_json* from = NULL;
  const qx_json* to = NULL;
  if(get_element(mm, 0, &from, error) != 0) return -1;
  if(get_element(mm, 1, &to, error) != 0) return -1;
  ft_append_text(buffer, edge->what);
  ft_append_text(buffer, ": the holder's edge at ");
  write_js_value(from, buffer);
  ft_append_text(buffer, "-");
  write_js_value(to, buffer);
  ft_append_text(buffer, " mm is out of its usual sharpness (spread ");
  if(write_fixed_of(qx_json_get(edge->block, "spread"), 1, buffer, error) != 0)
    return -1;
  ft_append_text(buffer, " um, band ");
  if(write_fixed_of(qx_json_get(edge->result, "low"), 1, buffer, error) != 0)
    return -1;
  ft_append_text(buffer, "-");
  if(write_fixed_of(qx_json_get(edge->result, "high"), 1, buffer, error) != 0)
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
  const qx_json* blocks = qx_json_get(edge.result, "blocks");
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
    if(is_out(b) == false || is_js_true(at) == false) continue;
    if(is_first == false) ft_append_text(buffer, ",");
    qx_json_write(at, buffer);
    is_first = false;
  }
  ft_append_text(buffer, "]}");
  return 0;
}

int32_t qx_texts_edge(const char* what, const char* result, size_t length,
                      char** text, ft_err* error) {
  qx_json* parsed = NULL;
  if(parse(result, length, &parsed, error) != 0) return -1;
  edge_block edge = {what != NULL ? what : "", NULL, parsed};
  int32_t rc = build_text(write_edge, &edge, text, error);
  qx_json_free(parsed);
  return rc;
}

/* ---- the focus calibration's warning ---- */

/* the calibration result and which rule */
typedef struct calibration {
  /* {bucket, median, dof95, warn} */
  const qx_json* result;
  /* rule a: a sweep found no peak inside its reach */
  bool is_edge;
} calibration;

static int32_t write_calibration(const void* context, ft_text_buffer* buffer,
                                 ft_err* error) {
  const calibration* c = context;
  if(c->is_edge == false && is_js_true(qx_json_get(c->result, "warn")) == false)
    return 0;
  ft_append_text(buffer, "focus calibration required at ");
  write_js_value(qx_json_get(c->result, "bucket"), buffer);
  if(c->is_edge) {
    ft_append_text(buffer, ": no peak inside the sweep's reach");
    return 0;
  }
  const qx_json* dof95 = qx_json_get(c->result, "dof95");
  if(dof95 == NULL || dof95->type != QX_JSON_NUMBER) {
    return ft_fail(error, "a number missing in the engine's result");
  }
  ft_append_text(buffer, ": the map's median offset ");
  write_js_value(qx_json_get(c->result, "median"), buffer);
  ft_append_text(buffer, " steps is past DOF95 ");
  write_js_number(js_round(dof95->number), buffer);
  return 0;
}

int32_t qx_texts_calibration(const char* result, size_t length, bool is_edge,
                             char** text, ft_err* error) {
  qx_json* parsed = NULL;
  if(parse(result, length, &parsed, error) != 0) return -1;
  calibration c = {parsed, is_edge};
  int32_t rc = build_text(write_calibration, &c, text, error);
  qx_json_free(parsed);
  return rc;
}

/* ---- the re-detect's note ---- */

static int32_t write_redetect(const void* context, ft_text_buffer* buffer,
                              ft_err* error) {
  const qx_json* result = context;
  const qx_json* shift = qx_json_get(result, "shift");
  if(is_js_true(shift)) {
    const qx_json* along = NULL;
    const qx_json* across = NULL;
    if(get_element(shift, 0, &along, error) != 0) return -1;
    if(get_element(shift, 1, &across, error) != 0) return -1;
    ft_append_text(buffer, "user frames kept (film shifted ");
    if(write_fixed_of(along, 1, buffer, error) != 0) return -1;
    ft_append_text(buffer, ", ");
    if(write_fixed_of(across, 1, buffer, error) != 0) return -1;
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
  int32_t rc = build_text(write_redetect, parsed, text, error);
  qx_json_free(parsed);
  return rc;
}

/* ---- the focus map's warning ---- */

/* why the map could not be read, its unknown keys, Sancho's status */
typedef struct focusmap_boot {
  /* NULL: read */
  const char* load_error;
  /* the keys that are no holder type: a list */
  const qx_json* unknown;
  /* /api/focusmap/status, null when Sancho did not answer */
  const qx_json* status;
} focusmap_boot;

/* the status's state is word */
static bool is_state(const qx_json* status, const char* word) {
  return qx_json_string_is(qx_json_get(status, "state"), word);
}

/* the warning that applies: the last of them in the page's order */
static int32_t write_focusmap_warning(const void* context,
                                      ft_text_buffer* buffer, ft_err* error) {
  (void)error;
  const focusmap_boot* boot = context;
  const qx_json* status = boot->status;
  if(is_js_true(qx_json_get(status, "store_failed"))) {
    ft_append_text(buffer,
                   "focus map not saved to flash: retried at the next job end");
  } else if(is_state(status, "corrupt")) {
    ft_append_text(buffer,
                   "focus map corrupt (kept as focusmap.txt.bad): "
                   "starting empty, first strips will sweep");
  } else if(is_state(status, "missing") &&
            is_js_true(qx_json_get(status, "records")) == false) {
    ft_append_text(buffer, "no focus map: first strips will sweep");
  } else if(boot->unknown->count > 0) {
    ft_append_text(buffer, "focus map: rows of ");
    write_js_join(boot->unknown, ", ", buffer);
    ft_append_text(buffer, " (not a holder type): kept, unused");
  } else if(boot->load_error != NULL) {
    ft_append_format(buffer, "focus map unreadable (%s): treated as empty",
                     boot->load_error);
  }
  return 0;
}

int32_t qx_texts_focusmap_warning(const char* load_error, const char* unknown,
                                  size_t unknown_length, const char* status,
                                  size_t status_length, char** text,
                                  ft_err* error) {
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
  focusmap_boot boot = {load_error, unknown_list, status_value};
  int32_t rc = build_text(write_focusmap_warning, &boot, text, error);
  qx_json_free(unknown_list);
  qx_json_free(status_value);
  return rc;
}

/* ---- the holder code an END record names ---- */

/* JS's \w: a letter, a digit or _ (ASCII) */
static bool is_word_character(char c) {
  return (c >= '0' && c <= '9') ||
         (c >= 'a' && c <= 'z') ||
         (c >= 'A' && c <= 'Z') ||
         c == '_';
}

/* the bytes of the white space character JS's \s finds at text[at]
 * (UTF-8), 0 when it is none: ASCII's, U+00A0, U+1680, U+2000-U+200A,
 * U+2028, U+2029, U+202F, U+205F, U+3000 and U+FEFF */
static size_t js_space_length(const char* text, size_t length, size_t at) {
  const unsigned char* t = (const unsigned char*)text + at;
  size_t left = length - at;
  if(t[0] == ' ' || (t[0] >= '\t' && t[0] <= '\r')) return 1;
  if(left >= 2 && t[0] == 0xc2 && t[1] == 0xa0) return 2;
  if(left < 3) return 0;
  /* the three-byte characters: lead, second and third byte */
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
    /* \b before the h: no word character before it */
    if(at > 0 && is_word_character(end[at - 1])) continue;
    size_t from = at + KEY_LENGTH;
    size_t to = from;
    while(to < length && js_space_length(end, length, to) == 0) to++;
    if(to == from) continue;
    *start = from;
    *code_length = to - from;
    return true;
  }
  return false;
}

/* ---- the landing page's resolution buttons ---- */

/* one resolution and why its Dmax is missing */
typedef struct resolution {
  /* {ppi, mp, dmax, dmax_scale, dmax_taken} */
  const qx_json* value;
  /* "" none */
  const char* why;
} resolution;

/* whether JS's value == null: null or undefined */
static bool is_js_nullish(const qx_json* value) {
  return value == NULL || value->type == QX_JSON_NULL;
}

static int32_t write_button(const void* context, ft_text_buffer* buffer,
                            ft_err* error) {
  const qx_json* r = ((const resolution*)context)->value;
  ft_append_text(buffer, "<b>");
  write_js_value(qx_json_get(r, "ppi"), buffer);
  /* U+00B7, the middle dot */
  ft_append_text(buffer, "</b><small>ppi \xc2\xb7 ");
  if(write_fixed_of(qx_json_get(r, "mp"), 1, buffer, error) != 0) return -1;
  ft_append_text(buffer, " MP</small><small>Dmax");
  const qx_json* dmax = qx_json_get(r, "dmax");
  if(is_js_nullish(dmax)) {
    ft_append_text(buffer, ": #N/A");
  } else {
    ft_append_text(buffer, " ");
    if(write_fixed_of(dmax, 1, buffer, error) != 0) return -1;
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
  } else if(r->why[0] != 0) {
    ft_append_format(buffer, "Dmax: none measured (%s)", r->why);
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
    resolution one = {r, all->why};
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
                             const char* why, char** text, ft_err* error) {
  qx_json* parsed = NULL;
  if(parse(resolutions, length, &parsed, error) != 0) return -1;
  if(parsed->type != QX_JSON_ARRAY) {
    qx_json_free(parsed);
    return ft_fail(error, "a list missing in the engine's result");
  }
  resolution all = {parsed, why != NULL ? why : ""};
  int32_t rc = build_text(write_resolutions, &all, text, error);
  qx_json_free(parsed);
  return rc;
}
