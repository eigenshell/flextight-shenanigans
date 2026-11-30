/* SPDX-License-Identifier: GPL-2.0-or-later */
/* qx_library_view: the library as the page shows it (qx_library_view.h). */
#include "qx_library_view.h"

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "ft_emulsion.h"
#include "ft_paper.h"
#include "ft_pm.h"
#include "ft_text.h"
#include "qx_json.h"

/* the page's characters, as UTF-8 bytes: … · “ ” */
#define ELLIPSIS "\xe2\x80\xa6"
#define MIDDLE_DOT "\xc2\xb7"
#define LEFT_QUOTE "\xe2\x80\x9c"
#define RIGHT_QUOTE "\xe2\x80\x9d"

/* the words for a library that is remembered and needs a click: after a
 * restart Chrome asks once more (its "Allow on every visit" keeps it
 * allowed from then on) */
#define ASK_AGAIN                                                         \
  "remembered: the browser asks once more after a restart: Allow access " \
  "(Chrome: " LEFT_QUOTE "Allow on every visit" RIGHT_QUOTE               \
  " keeps it allowed)"

/* the most significant digits a double needs to read back as itself */
#define DOUBLE_DIGITS 17
/* JS writes a number with an exponent from 10^21 on, and below 10^-6 */
#define JS_LARGEST_POINT_EXPONENT 21
#define JS_SMALLEST_POINT_EXPONENT -6

/* ------------------------------------------------------------ text */

/* The text helpers below are called from a few hundred places: the
 * compiler copying them into each one (inlining) made the page's engine
 * some 40 KB larger, so they stay one copy each. */
#ifdef __GNUC__
#define ONE_COPY __attribute__((noinline))
#else
#define ONE_COPY
#endif

/* A text growing on the heap, the JSON the page gets. */
typedef struct grow {
  /* the text so far, a NUL after it; NULL until the first byte */
  char* bytes;
  /* bytes in it, the NUL not counted */
  size_t length;
  /* bytes allocated */
  size_t capacity;
  /* memory ran out: the text is cut short, never handed out */
  bool failed;
} grow;

/* room for more bytes and the NUL after them; false when memory ran out */
static ONE_COPY bool grow_room(grow* text, size_t more) {
  if(text->failed) return false;
  if(text->length + more + 1 <= text->capacity) return true;
  size_t capacity = text->capacity > 0 ? text->capacity : 256;
  while(capacity < text->length + more + 1) capacity *= 2;
  char* bytes = realloc(text->bytes, capacity);
  if(bytes == NULL) {
    text->failed = true;
    return false;
  }
  text->bytes = bytes;
  text->capacity = capacity;
  return true;
}

static ONE_COPY void grow_bytes(grow* text, const char* bytes, size_t count) {
  if(grow_room(text, count) == false) return;
  if(count > 0) memcpy(text->bytes + text->length, bytes, count);
  text->length += count;
  text->bytes[text->length] = '\0';
}

static ONE_COPY void grow_text(grow* text, const char* words) {
  grow_bytes(text, words, strlen(words));
}

/* value as JSON.stringify writes it (qx_json_write: counted, then
 * written into the room made for it) */
static ONE_COPY void grow_json(grow* text, const qx_json* value) {
  ft_text_buffer count = {NULL, 0, 0};
  qx_json_write(value, &count);
  if(grow_room(text, count.length) == false) return;
  ft_text_buffer fill = {text->bytes + text->length, count.length + 1, 0};
  qx_json_write(value, &fill);
  text->length += count.length;
}

/* count bytes as a JSON string */
static ONE_COPY void grow_json_string(grow* text, const char* bytes,
                                      size_t count) {
  qx_json node;
  memset(&node, 0, sizeof node);
  node.type = QX_JSON_STRING;
  /* safe: qx_json_write only reads the string */
  node.string = (char*)bytes;
  node.string_length = count;
  grow_json(text, &node);
}

/* another text's bytes as a JSON string */
static ONE_COPY void grow_json_text(grow* text, const grow* words) {
  grow_json_string(text, words->bytes, words->length);
}

static ONE_COPY void grow_json_bool(grow* text, bool is_true) {
  grow_text(text, is_true ? "true" : "false");
}

/* a number as JSON, every double read back as itself */
static ONE_COPY void grow_json_number(grow* text, double number) {
  qx_json node;
  memset(&node, 0, sizeof node);
  node.type = QX_JSON_NUMBER;
  node.number = number;
  grow_json(text, &node);
}

/* the text handed out (NULL with error when memory ran out) */
static char* grow_take(grow* text, ft_err* error) {
  if(text->failed == false && text->bytes == NULL) grow_bytes(text, "", 0);
  if(text->failed) {
    free(text->bytes);
    ft_fail(error, "out of memory");
    return NULL;
  }
  return text->bytes;
}

/* A number as JS's String(number) writes it: the fewest digits that read
 * back as the number (ECMAScript Number::toString), with a point or an
 * exponent by its size: 3200, 0.5, 1e+21, 1.5e-7. */
static ONE_COPY void grow_js_number(grow* text, double number) {
  if(isnan(number)) {
    grow_text(text, "NaN");
    return;
  }
  /* -0 is written 0 */
  if(number == 0) {
    grow_text(text, "0");
    return;
  }
  if(number < 0) {
    grow_text(text, "-");
    number = -number;
  }
  if(isinf(number)) {
    grow_text(text, "Infinity");
    return;
  }
  /* "d.ddde+XX" with the fewest digits that read back as number */
  char scientific[40];
  for(int digits = 1; digits <= DOUBLE_DIGITS; digits++) {
    ft_text_buffer buffer = {scientific, sizeof scientific, 0};
    ft_append_format(&buffer, "%.*e", digits - 1, number);
    if(strtod(scientific, NULL) == number) break;
  }
  /* its digits without the point, and the power of ten after the first */
  char digit_list[DOUBLE_DIGITS + 1];
  int32_t digit_count = 0;
  const char* at = scientific;
  for(; *at != 'e' && *at != '\0'; at++) {
    if(*at != '.') digit_list[digit_count++] = *at;
  }
  int32_t exponent = *at == 'e' ? (int32_t)strtol(at + 1, NULL, 10) : 0;
  while(digit_count > 1 && digit_list[digit_count - 1] == '0') digit_count--;
  /* ECMAScript's n: the point goes after the n-th digit */
  int32_t point = exponent + 1;
  if(digit_count <= point && point <= JS_LARGEST_POINT_EXPONENT) {
    grow_bytes(text, digit_list, (size_t)digit_count);
    for(int32_t i = digit_count; i < point; i++) grow_text(text, "0");
  } else if(0 < point && point <= JS_LARGEST_POINT_EXPONENT) {
    grow_bytes(text, digit_list, (size_t)point);
    grow_text(text, ".");
    grow_bytes(text, digit_list + point, (size_t)(digit_count - point));
  } else if(JS_SMALLEST_POINT_EXPONENT < point && point <= 0) {
    grow_text(text, "0.");
    for(int32_t i = point; i < 0; i++) grow_text(text, "0");
    grow_bytes(text, digit_list, (size_t)digit_count);
  } else {
    grow_bytes(text, digit_list, 1);
    if(digit_count > 1) {
      grow_text(text, ".");
      grow_bytes(text, digit_list + 1, (size_t)(digit_count - 1));
    }
    char power[16];
    ft_text_buffer buffer = {power, sizeof power, 0};
    ft_append_format(&buffer, "e%c%d", point - 1 >= 0 ? '+' : '-',
                     abs(point - 1));
    grow_text(text, power);
  }
}

/* value as JS's String(value) writes it (NULL: undefined) */
static ONE_COPY void grow_js_text(grow* text, const qx_json* value) {
  if(value == NULL) {
    grow_text(text, "undefined");
    return;
  }
  switch(value->type) {
    case QX_JSON_NULL:
      grow_text(text, "null");
      return;
    case QX_JSON_BOOL:
      grow_text(text, value->is_true ? "true" : "false");
      return;
    case QX_JSON_NUMBER:
      grow_js_number(text, value->number);
      return;
    case QX_JSON_STRING:
      grow_bytes(text, value->string, value->string_length);
      return;
    case QX_JSON_ARRAY:
      /* join(","): null in a list is written as nothing */
      for(const qx_json* m = value->first; m != NULL; m = m->next) {
        if(m->type != QX_JSON_NULL) grow_js_text(text, m);
        if(m->next != NULL) grow_text(text, ",");
      }
      return;
    case QX_JSON_OBJECT:
      grow_text(text, "[object Object]");
      return;
  }
}

/* ------------------------------------------------------------ values */

/* JS's truthiness (NULL: undefined) */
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

/* JS's a === b (NULL: undefined). Two lists or objects read from JSON
 * are never the same one. */
static bool is_same(const qx_json* a, const qx_json* b) {
  if(a == NULL || b == NULL) return a == b;
  if(a->type != b->type) return false;
  switch(a->type) {
    case QX_JSON_NULL:
      return true;
    case QX_JSON_BOOL:
      return a->is_true == b->is_true;
    case QX_JSON_NUMBER:
      return a->number == b->number;
    case QX_JSON_STRING:
      return a->string_length == b->string_length &&
             memcmp(a->string, b->string, a->string_length) == 0;
    case QX_JSON_ARRAY:
    case QX_JSON_OBJECT:
      return a == b;
  }
  return false;
}

/* a list's members one by one === the other's (viewer.js vwSame) */
static bool is_same_list(const qx_json* a, const qx_json* b) {
  if(a == NULL || b == NULL) return false;
  if(a->type != QX_JSON_ARRAY || b->type != QX_JSON_ARRAY) return false;
  if(a->count != b->count) return false;
  for(const qx_json *x = a->first, *y = b->first; x != NULL;
      x = x->next, y = y->next) {
    if(is_same(x, y) == false) return false;
  }
  return true;
}

/* value === the NUL-terminated text */
static bool is_text(const qx_json* value, const char* words) {
  return qx_json_string_is(value, words);
}

/* JS's a.b with a an object, else undefined (NULL) */
static const qx_json* member(const qx_json* object, const char* key) {
  return qx_json_is_object(object) ? qx_json_get(object, key) : NULL;
}

/* the first member of list whose "n" === n (JS's find), else NULL */
static const qx_json* find_frame(const qx_json* list, const qx_json* n) {
  if(list == NULL || list->type != QX_JSON_ARRAY) return NULL;
  for(const qx_json* m = list->first; m != NULL; m = m->next) {
    if(is_same(member(m, "n"), n)) return m;
  }
  return NULL;
}

/* the text's bytes from start on (JS's slice(start) of a text whose
 * first start characters are ASCII: raw/, out/, out/thumbs/) */
static void grow_slice(grow* text, const qx_json* value, size_t start) {
  if(value == NULL || value->type != QX_JSON_STRING) return;
  if(value->string_length <= start) return;
  grow_bytes(text, value->string + start, value->string_length - start);
}

/* ------------------------------------------------------------ the library */

/* where the library stands, in the order the page asks */
typedef enum library_case {
  /* no folder write API (iOS, Firefox) */
  LIBRARY_NO_API,
  /* no folder chosen */
  LIBRARY_NO_FOLDER,
  /* remembered: the browser asks once more, with a click */
  LIBRARY_ASK,
  /* the browser refused access */
  LIBRARY_REFUSED,
  /* not opened (an open that failed: why says it) */
  LIBRARY_NOT_OPENED,
  /* a library of this page's schema */
  LIBRARY_OPEN,
  /* a folder without library.json */
  LIBRARY_NOT_A_LIBRARY,
  /* a newer schema: read only */
  LIBRARY_NEWER,
  /* library.json broken */
  LIBRARY_BROKEN,
  /* a state this page does not know */
  LIBRARY_OTHER
} library_case;

static library_case classify_library(const qx_json* in) {
  const qx_json* state = member(in, "state");
  const qx_json* dir = member(in, "dir");
  if(is_truthy(member(in, "api")) == false) return LIBRARY_NO_API;
  if(dir == NULL || dir->type != QX_JSON_STRING) return LIBRARY_NO_FOLDER;
  if(is_text(member(in, "perm"), "prompt")) return LIBRARY_ASK;
  if(is_text(member(in, "perm"), "denied")) return LIBRARY_REFUSED;
  if(is_truthy(state) == false) return LIBRARY_NOT_OPENED;
  if(is_text(state, "library")) return LIBRARY_OPEN;
  if(is_text(state, "not-a-library")) return LIBRARY_NOT_A_LIBRARY;
  if(is_text(state, "newer")) return LIBRARY_NEWER;
  if(is_text(state, "broken")) return LIBRARY_BROKEN;
  return LIBRARY_OTHER;
}

/* JS's why || otherwise */
static void grow_why_or(grow* text, const qx_json* why, const char* otherwise) {
  if(is_truthy(why)) {
    grow_js_text(text, why);
  } else {
    grow_text(text, otherwise);
  }
}

/* Card C's words for the library (output.js); *bad: said as an error,
 * *allow, *make: Allow access, Create library here shown */
static void card_words(const qx_json* in, library_case where, grow* words,
                       bool* bad, bool* allow, bool* make) {
  const qx_json* why = member(in, "why");
  *bad = false;
  *allow = false;
  *make = false;
  switch(where) {
    case LIBRARY_NO_API:
      grow_text(words, QX_LIBRARY_VIEW_NO_API);
      *bad = true;
      break;
    case LIBRARY_NO_FOLDER:
      grow_why_or(words, why,
                  "no library chosen: Choose" ELLIPSIS
                  " a folder (an empty one becomes a new library)");
      *bad = is_truthy(why);
      break;
    case LIBRARY_ASK:
      *allow = true;
      grow_text(words, ASK_AGAIN);
      break;
    case LIBRARY_REFUSED:
      *allow = true;
      grow_text(words,
                "the browser refused access: Allow access, or Choose "
                "another" ELLIPSIS " folder");
      *bad = true;
      break;
    case LIBRARY_NOT_OPENED:
      grow_why_or(words, why, "not opened");
      *bad = true;
      break;
    case LIBRARY_OPEN:
      grow_text(words, "library open: read and write allowed");
      break;
    case LIBRARY_NOT_A_LIBRARY:
      *make = true;
      grow_text(words, "not a library yet (");
      grow_js_text(words, why);
      grow_text(words, "): Create library here makes one");
      break;
    case LIBRARY_NEWER:
      grow_js_text(words, why);
      grow_text(words, ": read only, nothing is written (update this page)");
      *bad = true;
      break;
    case LIBRARY_BROKEN:
      grow_js_text(words, why);
      grow_text(words, ": nothing is written or repaired");
      *bad = true;
      break;
    case LIBRARY_OTHER:
      break;
  }
}

/* The viewer's words on top (viewer.js); false when the scans can be
 * listed (no words) */
static bool viewer_words(const qx_json* in, library_case where, grow* words,
                         bool* bad) {
  const qx_json* why = member(in, "why");
  const qx_json* dir = member(in, "dir");
  *bad = true;
  switch(where) {
    case LIBRARY_NO_API:
      grow_text(words, QX_LIBRARY_VIEW_NO_API);
      return true;
    case LIBRARY_NO_FOLDER:
      grow_why_or(words, why,
                  "no library chosen: choose its folder on the scan screen "
                  "(card C)");
      *bad = is_truthy(why);
      return true;
    case LIBRARY_ASK:
      grow_js_text(words, dir);
      grow_text(words, ": " ASK_AGAIN);
      *bad = false;
      return true;
    case LIBRARY_REFUSED:
      grow_js_text(words, dir);
      grow_text(words, ": the browser refused access: Allow access");
      return true;
    case LIBRARY_NOT_A_LIBRARY:
      grow_js_text(words, dir);
      grow_text(words, " is not a library (");
      grow_js_text(words, why);
      grow_text(words, "): card C makes one");
      return true;
    case LIBRARY_BROKEN:
      grow_js_text(words, dir);
      grow_text(words, ": ");
      grow_js_text(words, why);
      grow_text(words, ": nothing is read or written");
      return true;
    case LIBRARY_NOT_OPENED:
    case LIBRARY_OTHER:
      grow_js_text(words, dir);
      grow_text(words, ": ");
      grow_why_or(words, why, "not opened");
      return true;
    case LIBRARY_OPEN:
    case LIBRARY_NEWER:
      return false;
  }
  return false;
}

char* qx_library_view_words(const char* text, size_t length, ft_err* error) {
  qx_json* in = qx_json_parse(text, length, error);
  if(in == NULL) return NULL;
  library_case where = classify_library(in);
  const qx_json* dir = member(in, "dir");
  bool has_dir = dir != NULL && dir->type == QX_JSON_STRING;
  grow card = {NULL, 0, 0, false};
  bool card_bad = false;
  bool allow = false;
  bool make = false;
  card_words(in, where, &card, &card_bad, &allow, &make);
  /* the last click's outcome after them */
  const qx_json* said = member(in, "said");
  if(is_truthy(said)) {
    grow_text(&card, " " MIDDLE_DOT " ");
    grow_js_text(&card, said);
  }
  card_bad = card_bad || is_truthy(member(in, "said_bad"));
  grow viewer = {NULL, 0, 0, false};
  bool viewer_bad = false;
  bool has_words = viewer_words(in, where, &viewer, &viewer_bad);
  bool perm_asks = is_text(member(in, "perm"), "prompt") ||
                   is_text(member(in, "perm"), "denied");

  grow out = {NULL, 0, 0, false};
  grow_text(&out, "{\"card\":{\"path\":");
  if(has_dir) {
    grow_json(&out, dir);
  } else {
    grow_text(&out, "\"no folder chosen\"");
  }
  grow_text(&out, ",\"path_none\":");
  grow_json_bool(&out, has_dir == false);
  grow_text(&out, ",\"pick_hidden\":");
  grow_json_bool(&out, where == LIBRARY_NO_API);
  grow_text(&out, ",\"pick_label\":");
  grow_text(&out, has_dir ? "\"Choose another" ELLIPSIS "\""
                          : "\"Choose" ELLIPSIS "\"");
  grow_text(&out, ",\"make_hidden\":");
  grow_json_bool(&out, make == false);
  grow_text(&out, ",\"allow_hidden\":");
  grow_json_bool(&out, allow == false);
  grow_text(&out, ",\"text\":");
  grow_json_text(&out, &card);
  grow_text(&out, ",\"bad\":");
  grow_json_bool(&out, card_bad);
  grow_text(&out, "},\"viewer\":{\"words\":");
  if(has_words) {
    grow_text(&out, "{\"text\":");
    grow_json_text(&out, &viewer);
    grow_text(&out, ",\"bad\":");
    grow_json_bool(&out, viewer_bad);
    grow_text(&out, "}");
  } else {
    grow_text(&out, "null");
  }
  grow_text(&out, ",\"allow\":");
  grow_json_bool(&out, has_dir && perm_asks);
  grow_text(&out, "}}");
  free(card.bytes);
  free(viewer.bytes);
  qx_json_free(in);
  if(card.failed || viewer.failed) out.failed = true;
  return grow_take(&out, error);
}

/* ------------------------------------------------------------ a scan */

/* One file of the scan folder as the page listed it. */
typedef struct listed_file {
  /* its path from the scan folder (a string in the input) */
  const qx_json* path;
  /* its size in bytes; NULL or null when not asked */
  const qx_json* size;
  /* scan.json names it */
  bool is_known;
} listed_file;

/* the listed file whose path === path, else NULL */
static listed_file* find_file(listed_file* files, size_t count,
                              const qx_json* path) {
  for(size_t i = 0; i < count; i++) {
    if(is_same(files[i].path, path)) return &files[i];
  }
  return NULL;
}

/* path marked as named by scan.json; whether it is in the folder */
static bool mark_known(listed_file* files, size_t count, const qx_json* path) {
  listed_file* file = find_file(files, count, path);
  if(file == NULL) return false;
  file->is_known = true;
  return true;
}

/* The next UTF-16 code unit of a UTF-8 text from *at (JS strings are
 * UTF-16: a character past U+FFFF is two units, its high surrogate
 * first); *pending holds the low one for the next call (0: none). */
static uint32_t next_unit(const qx_json* text, size_t* at, uint32_t* pending) {
  if(*pending != 0) {
    uint32_t unit = *pending;
    *pending = 0;
    return unit;
  }
  const unsigned char* bytes = (const unsigned char*)text->string;
  size_t left = text->string_length - *at;
  uint32_t first = bytes[*at];
  /* the lead byte says how many bytes the character takes: 0xxxxxxx 1,
   * 110xxxxx 2, 1110xxxx 3, 11110xxx 4; each next byte adds 6 bits */
  size_t count = 1;
  uint32_t code = first;
  if(first >= 0xf0 && left >= 4) {
    count = 4;
    code = first & 0x07;
  } else if(first >= 0xe0 && left >= 3) {
    count = 3;
    code = first & 0x0f;
  } else if(first >= 0xc0 && left >= 2) {
    count = 2;
    code = first & 0x1f;
  }
  for(size_t i = 1; i < count; i++)
    code = (code << 6) | (bytes[*at + i] & 0x3f);
  *at += count;
  if(code < 0x10000) return code;
  /* past U+FFFF: 20 bits split into two surrogates of 10 bits each */
  code -= 0x10000;
  *pending = 0xdc00 | (code & 0x3ff);
  return 0xd800 | (code >> 10);
}

/* JS's default sort order of two texts: by UTF-16 code units */
static int compare_js_text(const qx_json* a, const qx_json* b) {
  size_t at_a = 0;
  size_t at_b = 0;
  uint32_t pending_a = 0;
  uint32_t pending_b = 0;
  while(true) {
    bool a_done = at_a >= a->string_length && pending_a == 0;
    bool b_done = at_b >= b->string_length && pending_b == 0;
    if(a_done || b_done) return a_done == b_done ? 0 : (a_done ? -1 : 1);
    uint32_t unit_a = next_unit(a, &at_a, &pending_a);
    uint32_t unit_b = next_unit(b, &at_b, &pending_b);
    if(unit_a != unit_b) return unit_a < unit_b ? -1 : 1;
  }
}

/* qsort's comparison for listed files' paths */
static int compare_paths(const void* a, const void* b) {
  const listed_file* file_a = *(const listed_file* const*)a;
  const listed_file* file_b = *(const listed_file* const*)b;
  return compare_js_text(file_a->path, file_b->path);
}

/* the look of one scan, the input read (scanLook) */
static void write_look(grow* out, const qx_json* scan, listed_file* files,
                       size_t file_count, ft_err* error) {
  (void)error;
  /* scan.json itself is known */
  for(size_t i = 0; i < file_count; i++) {
    if(is_text(files[i].path, "scan.json")) files[i].is_known = true;
  }
  const char* proxy = "none";
  const qx_json* proxy_path = member(scan, "proxy");
  if(proxy_path != NULL && proxy_path->type != QX_JSON_NULL) {
    proxy = mark_known(files, file_count, proxy_path) ? "ok" : "missing";
  }
  grow_text(out, "{\"proxy\":\"");
  grow_text(out, proxy);
  grow_text(out, "\",\"frames\":[");
  const qx_json* frames = member(scan, "frames");
  bool first = true;
  for(const qx_json* f =
        frames != NULL && frames->type == QX_JSON_ARRAY ? frames->first : NULL;
      f != NULL; f = f->next) {
    const char* raw = "none";
    const char* rendered = "not rendered";
    const qx_json* raw_record = member(f, "raw");
    if(is_truthy(raw_record)) {
      const qx_json* raw_path = member(raw_record, "file");
      listed_file* file = find_file(files, file_count, raw_path);
      if(file == NULL) {
        raw = "missing";
      } else {
        file->is_known = true;
        bool same = is_same(file->size, member(raw_record, "bytes"));
        raw = same ? "ok" : "size changed";
      }
    }
    const qx_json* out_record = member(f, "out");
    if(is_truthy(out_record)) {
      bool has_jpeg = mark_known(files, file_count, member(out_record, "file"));
      bool has_thumb =
        mark_known(files, file_count, member(out_record, "thumb"));
      if(has_jpeg && has_thumb) rendered = "rendered";
    }
    if(first == false) grow_text(out, ",");
    first = false;
    grow_text(out, "{\"n\":");
    const qx_json* n = member(f, "n");
    if(n != NULL) {
      grow_json(out, n);
    } else {
      grow_text(out, "null");
    }
    grow_text(out, ",\"raw\":\"");
    grow_text(out, raw);
    grow_text(out, "\",\"out\":\"");
    grow_text(out, rendered);
    grow_text(out, "\"}");
  }
  grow_text(out, "],\"unknown\":[");
  /* the files not named, sorted */
  const listed_file** unknown = malloc((file_count + 1) * sizeof *unknown);
  if(unknown == NULL) {
    out->failed = true;
    return;
  }
  size_t unknown_count = 0;
  for(size_t i = 0; i < file_count; i++) {
    if(files[i].is_known == false) unknown[unknown_count++] = &files[i];
  }
  qsort(unknown, unknown_count, sizeof *unknown, compare_paths);
  for(size_t i = 0; i < unknown_count; i++) {
    if(i > 0) grow_text(out, ",");
    grow_json(out, unknown[i]->path);
  }
  free(unknown);
  grow_text(out, "]}");
}

char* qx_library_view_look(const char* text, size_t length, ft_err* error) {
  qx_json* in = qx_json_parse(text, length, error);
  if(in == NULL) return NULL;
  const qx_json* list = member(in, "files");
  size_t count = list != NULL && list->type == QX_JSON_ARRAY ? list->count : 0;
  listed_file* files = malloc((count + 1) * sizeof *files);
  if(files == NULL) {
    qx_json_free(in);
    ft_fail(error, "out of memory");
    return NULL;
  }
  size_t file_count = 0;
  for(const qx_json* m = count > 0 ? list->first : NULL; m != NULL;
      m = m->next) {
    /* [path, size]: a path that is not a text is no file */
    const qx_json* path = m->type == QX_JSON_ARRAY ? m->first : NULL;
    if(path == NULL || path->type != QX_JSON_STRING) continue;
    files[file_count].path = path;
    files[file_count].size = path->next;
    files[file_count].is_known = false;
    file_count++;
  }
  grow out = {NULL, 0, 0, false};
  write_look(&out, member(in, "scan"), files, file_count, error);
  free(files);
  qx_json_free(in);
  return grow_take(&out, error);
}

/* ------------------------------------------------------------ a frame */

/* Whether frame's JPEG was made with another recipe than scan's stock
 * and look and the frame's clicks, turn, dust removal and noise
 * reduction (viewer.js vwState, editor.js edState) */
static bool is_out_of_date(const qx_json* stock, const qx_json* look,
                           const qx_json* frame) {
  const qx_json* out = member(frame, "out");
  const qx_json* out_detail = member(out, "detail");
  const qx_json* detail = member(frame, "detail");
  return is_same(member(out, "stock"), stock) == false ||
         is_same(member(out, "look"), look) == false ||
         is_same_list(member(out, "cmyd"), member(frame, "cmyd")) == false ||
         is_same(member(out, "rotate"), member(frame, "rotate")) == false ||
         is_same(member(out, "dust"), member(frame, "dust")) == false ||
         is_same(member(out_detail, "nr_sensor"),
                 member(detail, "nr_sensor")) == false ||
         is_same(member(out_detail, "nr_chroma"),
                 member(detail, "nr_chroma")) == false;
}

/* where a frame of the viewer stands */
typedef enum frame_state {
  FRAME_NOT_SCANNED,
  FRAME_RAW_MISSING,
  FRAME_RAW_CHANGED,
  FRAME_NOT_RENDERED,
  FRAME_OUT_OF_DATE,
  FRAME_RENDERED
} frame_state;

/* frame f of scan s as scanLook found it (look: {raw, out}) */
static frame_state classify_frame(const qx_json* scan, const qx_json* frame,
                                  const qx_json* look) {
  if(is_truthy(member(frame, "raw")) == false) return FRAME_NOT_SCANNED;
  if(is_text(member(look, "raw"), "missing")) return FRAME_RAW_MISSING;
  if(is_text(member(look, "raw"), "size changed")) return FRAME_RAW_CHANGED;
  if(is_text(member(look, "out"), "rendered") == false)
    return FRAME_NOT_RENDERED;
  if(is_out_of_date(member(scan, "stock"), member(scan, "look"), frame))
    return FRAME_OUT_OF_DATE;
  return FRAME_RENDERED;
}

/* String(n).padStart(2, "0") */
static void grow_two_digits(grow* text, const qx_json* n) {
  grow number = {NULL, 0, 0, false};
  grow_js_text(&number, n);
  /* the number is ASCII: its bytes are its characters */
  if(number.failed == false && number.length < 2) grow_text(text, "0");
  if(number.failed) text->failed = true;
  grow_bytes(text, number.bytes, number.length);
  free(number.bytes);
}

/* one frame's tile (viewer.js vwFrame) */
static void write_tile(grow* out, const qx_json* scan, const qx_json* frame,
                       const qx_json* look, const qx_json* libft,
                       bool can_render) {
  const qx_json* out_record = member(frame, "out");
  const char* state = "";
  const char* act = "";
  switch(classify_frame(scan, frame, look)) {
    case FRAME_NOT_SCANNED:
      state = "not scanned";
      break;
    case FRAME_RAW_MISSING:
      state = "raw missing";
      break;
    case FRAME_RAW_CHANGED:
      state = "raw changed";
      break;
    case FRAME_NOT_RENDERED:
      state = "not rendered";
      act = "Render";
      break;
    case FRAME_OUT_OF_DATE:
      state = "out of date";
      act = "Render";
      break;
    case FRAME_RENDERED:
      state = "rendered";
      act = is_same(member(out_record, "libft"), libft) ? "Render again"
                                                        : "Update look";
      break;
  }
  grow label = {NULL, 0, 0, false};
  grow_two_digits(&label, member(frame, "n"));
  const qx_json* name = member(frame, "name");
  if(is_truthy(name)) {
    grow_text(&label, " ");
    grow_js_text(&label, name);
  }
  grow words = {NULL, 0, 0, false};
  grow_text(&words, state);
  bool is_rendered = strcmp(state, "rendered") == 0;
  if(is_rendered && is_same(member(out_record, "libft"), libft) == false) {
    grow_text(&words, " with libft ");
    grow_js_text(&words, member(out_record, "libft"));
    grow_text(&words, " (today ");
    grow_js_text(&words, libft);
    grow_text(&words, ")");
  }
  grow_text(out, "{\"n\":");
  const qx_json* n = member(frame, "n");
  if(n != NULL) {
    grow_json(out, n);
  } else {
    grow_text(out, "null");
  }
  grow_text(out, ",\"label\":");
  grow_json_text(out, &label);
  grow_text(out, ",\"state\":\"");
  grow_text(out, state);
  grow_text(out, "\",\"text\":");
  grow_json_text(out, &words);
  grow_text(out, ",\"render\":\"");
  grow_text(out, can_render ? act : "");
  grow_text(out, "\",\"edit\":");
  grow_json_bool(out, can_render && is_text(member(look, "raw"), "ok"));
  grow_text(out, ",\"thumb\":");
  const qx_json* thumb = member(out_record, "thumb");
  if(is_text(member(look, "out"), "rendered") && thumb != NULL) {
    grow_json(out, thumb);
  } else {
    grow_text(out, "null");
  }
  grow_text(out, "}");
  if(label.failed || words.failed) out->failed = true;
  free(label.bytes);
  free(words.bytes);
}

/* the name a person reads for a stock: libft's, else its id */
static void grow_stock_name(grow* text, const qx_json* stock) {
  if(stock != NULL && stock->type == QX_JSON_STRING) {
    for(uint32_t i = 0; ft_get_emulsion_at(i) != NULL; i++) {
      const ft_emulsion* emulsion = ft_get_emulsion_at(i);
      if(qx_json_string_is(stock, emulsion->id)) {
        grow_text(text, emulsion->name);
        return;
      }
    }
  }
  grow_js_text(text, stock);
}

/* an ok scan's line: when, film, paper, ppi, the strip's balance */
static void scan_note(grow* note, const qx_json* look, const qx_json* scan) {
  /* created's first T a space (JS's replace("T", " ")) */
  grow created = {NULL, 0, 0, false};
  grow_js_text(&created, member(scan, "created"));
  for(size_t i = 0; i < created.length; i++) {
    if(created.bytes[i] == 'T') {
      created.bytes[i] = ' ';
      break;
    }
  }
  if(created.failed) note->failed = true;
  grow_bytes(note, created.bytes, created.length);
  free(created.bytes);
  grow_text(note, " " MIDDLE_DOT " ");
  grow_stock_name(note, member(scan, "stock"));
  grow_text(note, " " MIDDLE_DOT " ");
  const qx_json* paper = member(scan, "look");
  if(is_truthy(paper)) {
    grow_text(note, "on ");
    grow_js_text(note, paper);
  } else {
    grow_text(note, "the stock's own print");
  }
  grow_text(note, " " MIDDLE_DOT " ");
  grow_js_text(note, member(scan, "ppi"));
  grow_text(note, " ppi");
  if(is_text(member(look, "proxy"), "missing")) {
    grow_text(note, " " MIDDLE_DOT " ");
    grow_js_text(note, member(scan, "proxy"));
    grow_text(note,
              " (the strip's balance) is missing: no frame can be "
              "rendered");
  }
}

char* qx_library_view_tiles(const char* text, size_t length, ft_err* error) {
  qx_json* in = qx_json_parse(text, length, error);
  if(in == NULL) return NULL;
  const qx_json* look = member(in, "look");
  const qx_json* scan = member(look, "scan");
  const qx_json* state = member(look, "state");
  const qx_json* why = member(look, "why");
  const qx_json* libft = member(in, "libft");
  grow note = {NULL, 0, 0, false};
  grow out = {NULL, 0, 0, false};
  if(is_text(state, "ok") == false) {
    bool is_read_only = is_text(state, "read-only");
    grow_text(&note, is_read_only ? "read only: " : "broken: ");
    grow_js_text(&note, why);
    grow_text(&note, is_read_only ? ": nothing is rendered or written here"
                                  : ": shown as it is, never written over");
    grow_text(&out, "{\"note\":");
    grow_json_text(&out, &note);
    grow_text(&out, ",\"bad\":");
    grow_json_bool(&out, is_text(state, "broken"));
    grow_text(&out, ",\"tiles\":null,\"unknown\":\"\"}");
  } else {
    bool can_render = is_truthy(member(in, "read_only")) == false &&
                      is_truthy(member(in, "writable")) &&
                      is_text(member(look, "proxy"), "ok");
    scan_note(&note, look, scan);
    grow_text(&out, "{\"note\":");
    grow_json_text(&out, &note);
    grow_text(&out, ",\"bad\":false,\"tiles\":[");
    const qx_json* looks = member(look, "frames");
    bool first = true;
    for(const qx_json* f =
          looks != NULL && looks->type == QX_JSON_ARRAY ? looks->first : NULL;
        f != NULL; f = f->next) {
      const qx_json* frame = find_frame(member(scan, "frames"), member(f, "n"));
      /* every look comes from one of the scan's frames */
      if(frame == NULL) continue;
      if(first == false) grow_text(&out, ",");
      first = false;
      write_tile(&out, scan, frame, f, libft, can_render);
    }
    grow_text(&out, "],\"unknown\":");
    const qx_json* unknown = member(look, "unknown");
    if(unknown != NULL &&
       unknown->type == QX_JSON_ARRAY &&
       unknown->count > 0) {
      grow words = {NULL, 0, 0, false};
      grow_text(&words,
                "files this scan does not name (left as they are, "
                "never used): ");
      for(const qx_json* m = unknown->first; m != NULL; m = m->next) {
        if(m->type != QX_JSON_NULL) grow_js_text(&words, m);
        if(m->next != NULL) grow_text(&words, ", ");
      }
      grow_json_text(&out, &words);
      if(words.failed) out.failed = true;
      free(words.bytes);
    } else {
      grow_text(&out, "\"\"");
    }
    grow_text(&out, "}");
  }
  if(note.failed) out.failed = true;
  free(note.bytes);
  qx_json_free(in);
  return grow_take(&out, error);
}

/* why the frame cannot be rendered or edited ("" it can), the checks in
 * the page's order; frame: the scan's frame n when found */
static void frame_why(grow* why, const qx_json* read, const qx_json* n,
                      const qx_json* size, const qx_json** frame) {
  const qx_json* scan = member(read, "scan");
  *frame = NULL;
  if(is_text(member(read, "state"), "ok") == false) {
    grow_text(why, "scan.json ");
    grow_js_text(why, member(read, "state"));
    grow_text(why, ": ");
    grow_js_text(why, member(read, "why"));
    return;
  }
  const qx_json* f = find_frame(member(scan, "frames"), n);
  if(f == NULL || is_truthy(member(f, "raw")) == false) {
    grow_text(why, "frame ");
    grow_js_text(why, n);
    grow_text(why, " has no raw in scan.json");
    return;
  }
  if(is_truthy(member(scan, "proxy")) == false) {
    grow_text(why, "scan.json names no strip proxy (the strip's balance)");
    return;
  }
  *frame = f;
  const qx_json* raw = member(f, "raw");
  if(size == NULL || size->type == QX_JSON_NULL) return;
  if(is_same(size, member(raw, "bytes"))) return;
  grow_js_text(why, member(raw, "file"));
  grow_text(why, " is ");
  grow_js_text(why, size);
  grow_text(why, " bytes, scan.json recorded ");
  grow_js_text(why, member(raw, "bytes"));
  grow_text(why, ": it changed since the scan");
}

char* qx_library_view_frame(const char* text, size_t length, ft_err* error) {
  qx_json* in = qx_json_parse(text, length, error);
  if(in == NULL) return NULL;
  const qx_json* read = member(in, "read");
  const qx_json* frame = NULL;
  grow why = {NULL, 0, 0, false};
  frame_why(&why, read, member(in, "n"), member(in, "size"), &frame);
  grow out = {NULL, 0, 0, false};
  grow_text(&out, "{\"why\":");
  grow_json_text(&out, &why);
  if(why.length == 0 && frame != NULL) {
    const qx_json* raw = member(frame, "raw");
    const qx_json* out_record = member(frame, "out");
    const qx_json* raw_path = member(raw, "file");
    /* its files: the names scan.json has, else the raw's (raw/01_2.dng:
     * out/01_2.jpg, out/thumbs/01_2.jpg) */
    grow base = {NULL, 0, 0, false};
    grow_slice(&base, raw_path, sizeof "raw/" - 1);
    static const char DNG[] = ".dng";
    size_t dng_length = sizeof DNG - 1;
    if(base.length >= dng_length &&
       memcmp(base.bytes + base.length - dng_length, DNG, dng_length) == 0) {
      base.length -= dng_length;
      base.bytes[base.length] = '\0';
    }
    grow jpg = {NULL, 0, 0, false};
    grow thumb = {NULL, 0, 0, false};
    if(is_truthy(out_record)) {
      grow_js_text(&jpg, member(out_record, "file"));
      grow_js_text(&thumb, member(out_record, "thumb"));
    } else {
      grow_text(&jpg, "out/");
      grow_bytes(&jpg, base.bytes, base.length);
      grow_text(&jpg, ".jpg");
      grow_text(&thumb, "out/thumbs/");
      grow_bytes(&thumb, base.bytes, base.length);
      grow_text(&thumb, ".jpg");
    }
    grow_text(&out, ",\"raw\":");
    grow_json(&out, raw_path);
    grow_text(&out, ",\"bytes\":");
    grow_json(&out, member(raw, "bytes"));
    grow_text(&out, ",\"proxy\":");
    grow_json(&out, member(member(read, "scan"), "proxy"));
    grow_text(&out, ",\"jpg\":");
    grow_json_text(&out, &jpg);
    grow_text(&out, ",\"thumb\":");
    grow_json_text(&out, &thumb);
    /* their names in out/ and out/thumbs/ (JS's slice(4), slice(11)) */
    size_t jpg_from = sizeof "out/" - 1;
    size_t thumb_from = sizeof "out/thumbs/" - 1;
    grow_text(&out, ",\"jpg_name\":");
    grow_json_string(&out, jpg.length > jpg_from ? jpg.bytes + jpg_from : "",
                     jpg.length > jpg_from ? jpg.length - jpg_from : 0);
    grow_text(&out, ",\"thumb_name\":");
    grow_json_string(&out,
                     thumb.length > thumb_from ? thumb.bytes + thumb_from : "",
                     thumb.length > thumb_from ? thumb.length - thumb_from : 0);
    if(base.failed || jpg.failed || thumb.failed) out.failed = true;
    free(base.bytes);
    free(jpg.bytes);
    free(thumb.bytes);
  }
  grow_text(&out, "}");
  if(why.failed) out.failed = true;
  free(why.bytes);
  qx_json_free(in);
  return grow_take(&out, error);
}

/* ------------------------------------------------------------ the editor */

/* one choice of a select: {"id","name","selected"} */
static void write_choice(grow* out, const char* id, const char* name,
                         bool is_selected) {
  grow_text(out, "{\"id\":");
  grow_json_string(out, id, strlen(id));
  grow_text(out, ",\"name\":");
  grow_json_string(out, name, strlen(name));
  grow_text(out, ",\"selected\":");
  grow_json_bool(out, is_selected);
  grow_text(out, "}");
}

char* qx_library_view_editor(const char* text, size_t length, ft_err* error) {
  qx_json* in = qx_json_parse(text, length, error);
  if(in == NULL) return NULL;
  const qx_json* stock = member(in, "stock");
  const qx_json* look = member(in, "look");
  const qx_json* frame = member(in, "frame");
  grow out = {NULL, 0, 0, false};
  /* the frame's JPEG against its recipe now */
  const char* state = "rendered";
  if(is_truthy(member(frame, "out")) == false) {
    state = "not rendered";
  } else if(is_out_of_date(stock, look, frame)) {
    state = "out of date";
  }
  grow_text(&out, "{\"state\":\"");
  grow_text(&out, state);
  grow_text(&out, "\",\"films\":[");
  /* the films of the stock's own film type (none for a stock libft does
   * not know) */
  const ft_emulsion* own = NULL;
  for(uint32_t i = 0; ft_get_emulsion_at(i) != NULL; i++) {
    const ft_emulsion* emulsion = ft_get_emulsion_at(i);
    if(qx_json_string_is(stock, emulsion->id)) {
      own = emulsion;
      break;
    }
  }
  bool first = true;
  for(uint32_t i = 0; own != NULL && ft_get_emulsion_at(i) != NULL; i++) {
    const ft_emulsion* emulsion = ft_get_emulsion_at(i);
    if(emulsion->mode != own->mode) continue;
    if(first == false) grow_text(&out, ",");
    first = false;
    write_choice(&out, emulsion->id, emulsion->name,
                 qx_json_string_is(stock, emulsion->id));
  }
  /* the papers that print it: a stock that prints through finish */
  bool takes_papers = own != NULL && own->print == &ft_print_module_finish;
  grow_text(&out, "],\"own\":");
  grow_text(&out, takes_papers ? "\"The stock's own print\""
                               : "\"No papers for this film\"");
  grow_text(&out, ",\"own_selected\":");
  grow_json_bool(&out, is_truthy(look) == false);
  grow_text(&out, ",\"papers\":[");
  first = true;
  for(uint32_t i = 0; takes_papers && ft_get_paper_at(i) != NULL; i++) {
    const ft_paper* paper = ft_get_paper_at(i);
    if((paper->films & FT_PAPER_PRINTS(own->mode)) == 0) continue;
    if(first == false) grow_text(&out, ",");
    first = false;
    write_choice(&out, paper->id, paper->name,
                 qx_json_string_is(look, paper->id));
  }
  grow_text(&out, "]}");
  qx_json_free(in);
  return grow_take(&out, error);
}

/* a member's number (NaN when it is not one: JS's arithmetic on it
 * gives NaN too) */
static double number_of(const qx_json* object, const char* key) {
  const qx_json* value = member(object, key);
  if(value == NULL || value->type != QX_JSON_NUMBER) return NAN;
  return value->number;
}

/* JS's Math.min and Math.max: NaN when either is NaN */
static double js_min(double a, double b) {
  if(isnan(a) || isnan(b)) return NAN;
  return a < b ? a : b;
}

static double js_max(double a, double b) {
  if(isnan(a) || isnan(b)) return NAN;
  return a > b ? a : b;
}

/* JS's Math.round: the nearest whole number, halves up */
static double js_round(double number) {
  double down = floor(number);
  return number - down >= 0.5 ? down + 1 : down;
}

/* the bed's margins and the caption under Before / after (CSS px) */
#define BED_MARGIN_PX 8
#define CAPTION_PX 20
/* the smallest print asked for (px on its long side) */
#define SMALLEST_EDGE_PX 16

char* qx_library_view_fit(const char* text, size_t length, ft_err* error) {
  qx_json* in = qx_json_parse(text, length, error);
  if(in == NULL) return NULL;
  bool compare = is_truthy(member(in, "compare"));
  double bed_width = number_of(in, "bed_width");
  double bed_height = number_of(in, "bed_height");
  double dpr = number_of(in, "dpr");
  /* the engine prints the rows as the DNG stores them: a frame lies
   * transposed, so its turn 0 and 180 swap the sides */
  bool swap = fmod(number_of(in, "rotate"), 180) == 0;
  double look_width = swap ? number_of(in, "height") : number_of(in, "width");
  double look_height = swap ? number_of(in, "width") : number_of(in, "height");
  double caption = compare ? CAPTION_PX : 0;
  double width =
    ((compare ? (bed_width - BED_MARGIN_PX) / 2 : bed_width) - BED_MARGIN_PX) *
    dpr;
  double height = (bed_height - BED_MARGIN_PX - caption) * dpr;
  double scale = js_min(width / look_width, height / look_height);
  double edge = 0;
  if(scale > 0) {
    edge = js_max(SMALLEST_EDGE_PX,
                  js_round(js_max(look_width, look_height) * js_min(scale, 1)));
  }
  grow out = {NULL, 0, 0, false};
  grow_text(&out, "{\"width\":");
  grow_json_number(&out, width);
  grow_text(&out, ",\"height\":");
  grow_json_number(&out, height);
  grow_text(&out, ",\"edge\":");
  grow_json_number(&out, edge);
  grow_text(&out, "}");
  qx_json_free(in);
  return grow_take(&out, error);
}

/* EXIF orientations from this one on swap the sides */
#define FIRST_SIDEWAYS_ORIENTATION 5

char* qx_library_view_canvas(const char* text, size_t length, ft_err* error) {
  qx_json* in = qx_json_parse(text, length, error);
  if(in == NULL) return NULL;
  double width = number_of(in, "width");
  double height = number_of(in, "height");
  double dpr = number_of(in, "dpr");
  const qx_json* prints = member(in, "prints");
  grow out = {NULL, 0, 0, false};
  grow_text(&out, "[");
  for(const qx_json* d =
        prints != NULL && prints->type == QX_JSON_ARRAY ? prints->first : NULL;
      d != NULL; d = d->next) {
    bool sideways = number_of(d, "orientation") >= FIRST_SIDEWAYS_ORIENTATION;
    double canvas_width = sideways ? number_of(d, "h") : number_of(d, "w");
    double canvas_height = sideways ? number_of(d, "w") : number_of(d, "h");
    double scale = js_min(width / canvas_width, height / canvas_height) / dpr;
    grow_text(&out, d == prints->first ? "{\"width\":" : ",{\"width\":");
    grow_json_number(&out, canvas_width);
    grow_text(&out, ",\"height\":");
    grow_json_number(&out, canvas_height);
    grow_text(&out, ",\"css_width\":");
    grow_json_number(&out, canvas_width * scale);
    grow_text(&out, ",\"css_height\":");
    grow_json_number(&out, canvas_height * scale);
    grow_text(&out, "}");
  }
  grow_text(&out, "]");
  qx_json_free(in);
  return grow_take(&out, error);
}

/* object[key] = a copy of value (NULL, undefined: the key dropped, as
 * JSON.stringify drops it); -1 when memory ran out */
static int set_copy(qx_json* object, const char* key, const qx_json* value) {
  if(value == NULL) {
    qx_json_remove(object, key);
    return 0;
  }
  qx_json* copy = qx_json_new_copy(value);
  if(copy == NULL) return -1;
  return qx_json_set(object, key, copy);
}

/* the frame's choices into the scan as read; -1 when memory ran out */
static int merge_choices(qx_json* scan, qx_json* frame, const qx_json* want) {
  if(set_copy(scan, "stock", member(want, "stock")) != 0) return -1;
  if(set_copy(scan, "look", member(want, "look")) != 0) return -1;
  if(set_copy(frame, "cmyd", member(want, "cmyd")) != 0) return -1;
  if(set_copy(frame, "rotate", member(want, "rotate")) != 0) return -1;
  if(set_copy(frame, "dust", member(want, "dust")) != 0) return -1;
  /* detail: the one there with the wanted keys over it
   * (Object.assign({}, f.detail, w.detail)) */
  qx_json* detail = qx_json_get(frame, "detail");
  qx_json* merged = qx_json_is_object(detail) ? qx_json_new_copy(detail) : NULL;
  if(merged == NULL) {
    /* not an object: Object.assign starts from {} */
    ft_err error;
    merged = qx_json_parse("{}", 2, &error);
    if(merged == NULL) return -1;
  }
  const qx_json* wanted = member(want, "detail");
  for(const qx_json* m = qx_json_is_object(wanted) ? wanted->first : NULL;
      m != NULL; m = m->next) {
    if(set_copy(merged, m->key, m) != 0) {
      qx_json_free(merged);
      return -1;
    }
  }
  return qx_json_set(frame, "detail", merged);
}

char* qx_library_view_merge(const char* text, size_t length, ft_err* error) {
  qx_json* in = qx_json_parse(text, length, error);
  if(in == NULL) return NULL;
  qx_json* read = qx_json_get(in, "read");
  const qx_json* want = member(in, "want");
  qx_json* scan = qx_json_is_object(read) ? qx_json_get(read, "scan") : NULL;
  grow why = {NULL, 0, 0, false};
  grow out = {NULL, 0, 0, false};
  qx_json* frame = NULL;
  if(is_text(member(read, "state"), "ok") == false) {
    grow_text(&why, "scan.json ");
    grow_js_text(&why, member(read, "state"));
    grow_text(&why, ": ");
    grow_js_text(&why, member(read, "why"));
  } else {
    /* safe: find_frame hands back a member of the tree in, ours to
     * change */
    frame = (qx_json*)find_frame(member(scan, "frames"), member(want, "n"));
    if(frame == NULL || qx_json_is_object(frame) == false) {
      frame = NULL;
      grow_text(&why, "frame ");
      grow_js_text(&why, member(want, "n"));
      grow_text(&why, " is no longer in scan.json");
    }
  }
  if(frame != NULL && merge_choices(scan, frame, want) != 0) out.failed = true;
  grow_text(&out, "{\"why\":");
  grow_json_text(&out, &why);
  grow_text(&out, ",\"scan\":");
  if(frame != NULL) {
    grow_json(&out, scan);
  } else {
    grow_text(&out, "null");
  }
  grow_text(&out, "}");
  if(why.failed) out.failed = true;
  free(why.bytes);
  qx_json_free(in);
  return grow_take(&out, error);
}

/* ------------------------------------------------------------ a new scan */

static bool is_ascii_digit(char c) { return c >= '0' && c <= '9'; }

/* The day's number in name when it is <date>_NNN
 * (^(\d{4}-\d\d-\d\d)_(\d{3,})$ with date the first group); false when
 * it is not */
static bool read_day_number(const qx_json* name, const qx_json* date,
                            double* number) {
  /* the date's pattern, '9' standing for a digit */
  static const char DATE[] = "9999-99-99";
  size_t date_length = sizeof DATE - 1;
  if(name->type != QX_JSON_STRING) return false;
  const char* text = name->string;
  size_t length = name->string_length;
  if(length < date_length + 1 + 3) return false;
  for(size_t i = 0; i < date_length; i++) {
    bool fits = DATE[i] == '9' ? is_ascii_digit(text[i]) : text[i] == DATE[i];
    if(fits == false) return false;
  }
  if(text[date_length] != '_') return false;
  for(size_t i = date_length + 1; i < length; i++) {
    if(is_ascii_digit(text[i]) == false) return false;
  }
  if(date == NULL || date->type != QX_JSON_STRING) return false;
  if(date->string_length != date_length) return false;
  if(memcmp(date->string, text, date_length) != 0) return false;
  /* JS's +"0042": the digits as a number, rounded as strtod rounds */
  size_t digit_count = length - date_length - 1;
  char* digits = malloc(digit_count + 1);
  if(digits == NULL) return false;
  memcpy(digits, text + date_length + 1, digit_count);
  digits[digit_count] = '\0';
  *number = strtod(digits, NULL);
  free(digits);
  return true;
}

char* qx_library_view_name(const char* text, size_t length, ft_err* error) {
  qx_json* in = qx_json_parse(text, length, error);
  if(in == NULL) return NULL;
  const qx_json* date = member(in, "date");
  const qx_json* names = member(in, "names");
  double top = 0;
  for(const qx_json* m =
        names != NULL && names->type == QX_JSON_ARRAY ? names->first : NULL;
      m != NULL; m = m->next) {
    double number = 0;
    if(read_day_number(m, date, &number)) top = js_max(top, number);
  }
  /* String(top + 1).padStart(3, "0") */
  grow number = {NULL, 0, 0, false};
  grow_js_number(&number, top + 1);
  grow id = {NULL, 0, 0, false};
  grow_js_text(&id, date);
  grow_text(&id, "_");
  for(size_t i = number.length; i < 3; i++) grow_text(&id, "0");
  grow_bytes(&id, number.bytes, number.length);
  grow out = {NULL, 0, 0, false};
  grow_json_text(&out, &id);
  if(number.failed || id.failed) out.failed = true;
  free(number.bytes);
  free(id.bytes);
  qx_json_free(in);
  return grow_take(&out, error);
}
