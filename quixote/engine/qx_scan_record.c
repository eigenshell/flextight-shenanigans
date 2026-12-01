/* SPDX-License-Identifier: GPL-2.0-or-later */
/* qx_scan_record: the open scan's record as the review makes and
 * changes it (qx_scan_record.h). */
#include "qx_scan_record.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "ft_text.h"
#include "qx_json.h"
#include "qx_scan.h"

/* a macro's value as a string literal (4, not QX_SCAN_SCHEMA) */
#define TEXT_OF(x) #x
#define VALUE_TEXT_OF(x) TEXT_OF(x)

/* a frame's entry as the page made it: its number set after */
static const char NEW_FRAME[] =
  "{\"n\":0,\"decision\":\"pending\",\"ppi\":null,\"peek\":null,"
  "\"name\":\"\",\"emulsion\":null,\"cmyd\":[0,0,0,0],\"rotate\":0,"
  "\"dust\":false,\"detail\":{\"nr_sensor\":1,\"nr_chroma\":2,"
  "\"nr_grain\":0,\"sharpen\":0},\"focus\":null,\"raw\":null,"
  "\"failed\":null,\"out\":null}";

/* a new scan's record, in the page's key order: the landing's choices
 * set into it after */
static const char NEW_SCAN[] =
  "{\"schema\":" VALUE_TEXT_OF(QX_SCAN_SCHEMA) ",\"created\":\"\","
  "\"versions\":{\"libft\":\"\"},\"holder\":{\"choice\":null,"
  "\"type\":null,\"code\":null,\"note\":\"\"},\"ppi\":null,"
  "\"jpeg\":null,\"stock\":null,\"look\":\"\",\"proxy\":null,"
  "\"detected\":null,\"job\":null,\"focus\":null,\"frames\":[]}";

/* what a change does (its "op") */
typedef enum change_kind {
  CHANGE_SYNC,
  CHANGE_PRUNE,
  CHANGE_FOCUS,
  CHANGE_STATS,
  CHANGE_FAILED,
  CHANGE_RAW,
  CHANGE_OUT,
  CHANGE_UNKNOWN
} change_kind;

/* JS's truthiness of a value; NULL (missing: undefined) is false */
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

/* a value's number; NaN when it is not one (sorts as an equal) */
static double number_of(const qx_json* value) {
  if(value == NULL || value->type != QX_JSON_NUMBER) return NAN;
  return value->number;
}

/* JS's ToInt32 (a number given to an int32 call): whole part, modulo
 * 2^32, read as signed; what is not a number is 0 */
static int32_t int32_of(const qx_json* value) {
  double number = number_of(value);
  if(value != NULL && value->type == QX_JSON_BOOL) number = value->is_true;
  if(isfinite(number) == false) return 0;
  double wrapped = fmod(trunc(number), 4294967296.0);
  if(wrapped < 0) wrapped += 4294967296.0;
  if(wrapped >= 2147483648.0) wrapped -= 4294967296.0;
  /* safe: wrapped is a whole number inside int32_t's range now */
  return (int32_t)wrapped;
}

/* a new string value: before, middle's bytes (when it is a string),
 * after; NULL when memory ran out */
static qx_json* new_string(const char* before, const qx_json* middle,
                           const char* after) {
  size_t before_length = strlen(before), after_length = strlen(after);
  size_t middle_length = 0;
  if(middle != NULL && middle->type == QX_JSON_STRING)
    middle_length = middle->string_length;
  size_t length = before_length + middle_length + after_length;
  qx_json* value = qx_json_new_null();
  char* bytes = malloc(length + 1);
  if(value == NULL || bytes == NULL) {
    free(bytes);
    qx_json_free(value);
    return NULL;
  }
  memcpy(bytes, before, before_length);
  if(middle_length > 0)
    memcpy(bytes + before_length, middle->string, middle_length);
  memcpy(bytes + before_length + middle_length, after, after_length + 1);
  value->type = QX_JSON_STRING;
  value->string = bytes;
  value->string_length = length;
  return value;
}

/* a value read from a JSON text this file holds */
static qx_json* parse_text(const char* text) {
  return qx_json_parse(text, strlen(text), NULL);
}

/* object[key] = a copy of source, or the key gone when source is
 * missing (undefined: JSON.stringify leaves it out). -1: memory ran out */
static int set_copy(qx_json* object, const char* key, const qx_json* source) {
  if(source == NULL) {
    qx_json_remove(object, key);
    return 0;
  }
  return qx_json_set(object, key, qx_json_new_copy(source));
}

/* object[key] = value || fallback (a JSON text): JS's `||` */
static int set_or(qx_json* object, const char* key, const qx_json* value,
                  const char* fallback) {
  if(is_truthy(value)) return set_copy(object, key, value);
  return qx_json_set(object, key, parse_text(fallback));
}

/* value appended to an array (value has no key); -1: value is NULL */
static int append_item(qx_json* array, qx_json* value) {
  if(value == NULL) return -1;
  if(array->last == NULL) {
    array->first = value;
  } else {
    array->last->next = value;
  }
  array->last = value;
  array->count++;
  return 0;
}

/* whether two values are the same string, byte for byte (JS's ===) */
static bool same_string(const qx_json* a, const qx_json* b) {
  return a != NULL &&
         b != NULL &&
         a->type == QX_JSON_STRING &&
         b->type == QX_JSON_STRING &&
         a->string_length == b->string_length &&
         memcmp(a->string, b->string, a->string_length) == 0;
}

/* an item's sort key: a frame's n (by_number false) or the number */
static double sort_key(const qx_json* item, bool by_number) {
  return number_of(by_number ? item : qx_json_get(item, "n"));
}

/* list sorted as JS's stable sort((a, b) => a - b) sorts it: each item
 * goes before the first one sorted already whose key is greater */
static void sort_list(qx_json* list, bool by_number) {
  qx_json* rest = list->first;
  list->first = NULL;
  list->last = NULL;
  while(rest != NULL) {
    qx_json* item = rest;
    rest = rest->next;
    double key = sort_key(item, by_number);
    qx_json** at = &list->first;
    while(*at != NULL && (sort_key(*at, by_number) - key > 0) == false)
      at = &(*at)->next;
    item->next = *at;
    *at = item;
    if(item->next == NULL) list->last = item;
  }
}

/* frames' entry of number n (the first: JS's find), or NULL */
static qx_json* find_frame(const qx_json* frames, const qx_json* n) {
  if(n == NULL || n->type != QX_JSON_NUMBER) return NULL;
  for(qx_json* entry = frames->first; entry != NULL; entry = entry->next)
    if(number_of(qx_json_get(entry, "n")) == n->number) return entry;
  return NULL;
}

/* frames' entry of number n, made with its defaults when missing (the
 * frames then sorted by n); NULL when n is not a number or memory ran
 * out */
static qx_json* make_frame(qx_json* frames, const qx_json* n) {
  qx_json* entry = find_frame(frames, n);
  if(entry != NULL || n == NULL || n->type != QX_JSON_NUMBER) return entry;
  entry = parse_text(NEW_FRAME);
  if(entry == NULL || qx_json_set(entry, "n", qx_json_new_copy(n)) != 0) {
    qx_json_free(entry);
    return NULL;
  }
  append_item(frames, entry);
  sort_list(frames, false);
  return entry;
}

/* the change's kind, by its "op" */
static change_kind kind_of(const qx_json* change) {
  static const char* const OPS[] = {"sync",   "prune", "focus", "stats",
                                    "failed", "raw",   "out"};
  const qx_json* op = qx_json_get(change, "op");
  for(int kind = 0; kind < CHANGE_UNKNOWN; kind++)
    if(qx_json_string_is(op, OPS[kind])) return (change_kind)kind;
  return CHANGE_UNKNOWN;
}

/* "sync": the page's maps into each frame's entry; the film's stock and
 * look into result */
static int sync_frames(qx_json* frames, const qx_json* change,
                       qx_json* result) {
  const qx_json* list = qx_json_get(change, "frames");
  int rc = 0;
  for(const qx_json* c = list ? list->first : NULL; rc == 0 && c != NULL;
      c = c->next) {
    qx_json* entry = make_frame(frames, qx_json_get(c, "n"));
    if(entry == NULL) return -1;
    rc |= set_or(entry, "decision", qx_json_get(c, "decision"), "\"pending\"");
    rc |= set_or(entry, "ppi", qx_json_get(c, "ppi"), "null");
    rc |= set_copy(entry, "peek", qx_json_get(c, "peek"));
    rc |= set_copy(entry, "dust", qx_json_get(c, "dust"));
    rc |= set_copy(entry, "detail", qx_json_get(c, "detail"));
    /* the name, clicks and turn once the print is read here */
    const qx_json* print = qx_json_get(c, "print");
    if(qx_json_is_object(print)) {
      rc |= set_or(entry, "name", qx_json_get(print, "name"), "\"\"");
      rc |= set_copy(entry, "cmyd", qx_json_get(print, "cmyd"));
      rc |= set_copy(entry, "rotate", qx_json_get(print, "rotate"));
    }
  }
  const qx_json* film = qx_json_get(change, "film");
  if(is_truthy(film)) {
    rc |= qx_json_set(result, "film", qx_json_new_bool(true));
    rc |= set_copy(result, "stock", qx_json_get(film, "emulsion"));
    rc |= set_copy(result, "look", qx_json_get(film, "paper"));
  }
  return rc;
}

/* whether n is one of keep's numbers */
static bool is_kept(const qx_json* keep, const qx_json* n) {
  for(const qx_json* k = keep ? keep->first : NULL; k != NULL; k = k->next)
    if(n != NULL && n->type == QX_JSON_NUMBER && number_of(k) == n->number)
      return true;
  return false;
}

/* "prune": entries of numbers not kept go, unless they hold a file's
 * record (failed undefined is not null: kept) */
static void prune_frames(qx_json* frames, const qx_json* change) {
  const qx_json* keep = qx_json_get(change, "keep");
  qx_json** at = &frames->first;
  qx_json* previous = NULL;
  while(*at != NULL) {
    qx_json* entry = *at;
    const qx_json* failed = qx_json_get(entry, "failed");
    bool stays = is_kept(keep, qx_json_get(entry, "n")) ||
                 is_truthy(qx_json_get(entry, "raw")) ||
                 is_truthy(qx_json_get(entry, "out")) ||
                 failed == NULL ||
                 failed->type != QX_JSON_NULL;
    if(stays) {
      previous = entry;
      at = &entry->next;
      continue;
    }
    *at = entry->next;
    entry->next = NULL;
    qx_json_free(entry);
    frames->count--;
  }
  frames->last = previous;
}

/* "focus": each frame's focus record */
static int focus_frames(qx_json* frames, const qx_json* change) {
  static const char* const KEYS[] = {"offset", "scale", "source", "sweep"};
  const qx_json* list = qx_json_get(change, "frames");
  for(const qx_json* n = list ? list->first : NULL; n != NULL; n = n->next) {
    qx_json* entry = make_frame(frames, n);
    qx_json* focus = parse_text("{}");
    int rc = entry == NULL || focus == NULL ? -1 : 0;
    for(size_t i = 0; rc == 0 && i < sizeof KEYS / sizeof *KEYS; i++)
      rc = set_copy(focus, KEYS[i], qx_json_get(change, KEYS[i]));
    rc = rc ? rc : set_or(focus, "stats", qx_json_get(change, "stats"), "\"\"");
    if(rc != 0) {
      qx_json_free(focus);
      return -1;
    }
    if(qx_json_set(entry, "focus", focus) != 0) return -1;
  }
  return 0;
}

/* "stats": onto the focus each frame has (none: nothing) */
static int stats_frames(qx_json* frames, const qx_json* change) {
  const qx_json* list = qx_json_get(change, "frames");
  int rc = 0;
  for(const qx_json* n = list ? list->first : NULL; n != NULL; n = n->next) {
    qx_json* focus = qx_json_get(find_frame(frames, n), "focus");
    if(qx_json_is_object(focus))
      rc |= set_copy(focus, "stats", qx_json_get(change, "stats"));
  }
  return rc;
}

/* a copy of value onto list (gone: a file named no more); missing:
 * nothing */
static int append_copy(qx_json* list, const qx_json* value) {
  if(value == NULL) return 0;
  return append_item(list, qx_json_new_copy(value));
}

/* "raw": the frame's DNG record, failed null; an older DNG of another
 * name onto gone */
static int raw_frame(qx_json* frames, const qx_json* change, qx_json* gone) {
  static const char* const KEYS[] = {"bytes", "sha256", "task", "boot"};
  qx_json* entry = make_frame(frames, qx_json_get(change, "n"));
  qx_json* raw = parse_text("{}");
  int rc = entry == NULL || raw == NULL ? -1 : 0;
  rc = rc
         ? rc
         : qx_json_set(raw, "file",
                       new_string("raw/", qx_json_get(change, "base"), ".dng"));
  for(size_t i = 0; rc == 0 && i < sizeof KEYS / sizeof *KEYS; i++)
    rc = set_copy(raw, KEYS[i], qx_json_get(change, KEYS[i]));
  if(rc != 0) {
    qx_json_free(raw);
    return -1;
  }
  const qx_json* old = qx_json_get(entry, "raw");
  const qx_json* old_file = qx_json_get(old, "file");
  if(is_truthy(old) && same_string(old_file, qx_json_get(raw, "file")) == false)
    rc |= append_copy(gone, old_file);
  rc |= qx_json_set(entry, "raw", raw);
  return rc | qx_json_set(entry, "failed", qx_json_new_null());
}

/* "out": the frame's JPEG record; an older JPEG and thumb of another
 * name onto gone */
static int out_frame(qx_json* frames, const qx_json* change, qx_json* gone) {
  const qx_json* n = qx_json_get(change, "n");
  const qx_json* out = qx_json_get(change, "out");
  bool existing = is_truthy(qx_json_get(change, "existing"));
  qx_json* entry = existing ? find_frame(frames, n) : make_frame(frames, n);
  if(entry == NULL) return existing ? 0 : -1;
  const qx_json* old = qx_json_get(entry, "out");
  int rc = 0;
  if(is_truthy(old) &&
     same_string(qx_json_get(old, "file"), qx_json_get(out, "file")) == false) {
    rc |= append_copy(gone, qx_json_get(old, "file"));
    rc |= append_copy(gone, qx_json_get(old, "thumb"));
  }
  return rc | set_copy(entry, "out", out);
}

/* one change done to frames, result's film and gone filled */
static int change_frames(qx_json* frames, const qx_json* change,
                         qx_json* result, ft_err* error) {
  qx_json* gone = qx_json_get(result, "gone");
  int rc = 0;
  switch(kind_of(change)) {
    case CHANGE_SYNC:
      rc = sync_frames(frames, change, result);
      break;
    case CHANGE_PRUNE:
      prune_frames(frames, change);
      break;
    case CHANGE_FOCUS:
      rc = focus_frames(frames, change);
      break;
    case CHANGE_STATS:
      rc = stats_frames(frames, change);
      break;
    case CHANGE_FAILED: {
      qx_json* entry = make_frame(frames, qx_json_get(change, "n"));
      rc = entry ? set_copy(entry, "failed", qx_json_get(change, "why")) : -1;
      break;
    }
    case CHANGE_RAW:
      rc = raw_frame(frames, change, gone);
      break;
    case CHANGE_OUT:
      rc = out_frame(frames, change, gone);
      break;
    case CHANGE_UNKNOWN:
      return ft_fail(error, "scan record: an unknown change");
  }
  return rc != 0 ? ft_fail(error,
                           "scan record: out of memory or a frame "
                           "with no number")
                 : 0;
}

/* frames' text read as a list; NULL with error said */
static qx_json* read_frames(const char* text, size_t length, ft_err* error) {
  qx_json* frames = qx_json_parse(text, length, error);
  if(frames != NULL && frames->type != QX_JSON_ARRAY) {
    qx_json_free(frames);
    ft_fail(error, "scan record: its frames are not a list");
    return NULL;
  }
  return frames;
}

/* value as a new text (malloc'd), value freed; NULL with error said */
static char* text_of(qx_json* value, int rc, ft_err* error) {
  char* text = rc == 0 && value != NULL ? qx_json_to_text(value) : NULL;
  qx_json_free(value);
  if(text == NULL && error != NULL && error->message[0] == '\0')
    ft_fail(error, "out of memory");
  return text;
}

char* qx_scan_record_change(const char* frames_text, size_t frames_length,
                            const char* change_text, size_t change_length,
                            ft_err* error) {
  qx_json* frames = read_frames(frames_text, frames_length, error);
  if(frames == NULL) return NULL;
  qx_json* change = qx_json_parse(change_text, change_length, error);
  qx_json* result = parse_text("{\"frames\":[],\"gone\":[],\"film\":false}");
  int rc = change == NULL || result == NULL ? -1 : 0;
  if(error != NULL && rc == 0) error->message[0] = '\0';
  rc = rc ? rc : change_frames(frames, change, result, error);
  qx_json_free(change);
  if(rc == 0) {
    rc = qx_json_set(result, "frames", frames);
  } else {
    qx_json_free(frames);
  }
  return text_of(result, rc, error);
}

char* qx_scan_record_out(const char* args_text, size_t length, ft_err* error) {
  static const char* const KEYS[] = {"libft", "stock", "look", "cmyd",
                                     "rotate"};
  qx_json* args = qx_json_parse(args_text, length, error);
  qx_json* out = parse_text("{}");
  int rc = args == NULL || out == NULL ? -1 : 0;
  if(error != NULL && rc == 0) error->message[0] = '\0';
  const qx_json* base = qx_json_get(args, "base");
  rc = rc ? rc : qx_json_set(out, "file", new_string("out/", base, ".jpg"));
  rc = rc ? rc
          : qx_json_set(out, "thumb", new_string("out/thumbs/", base, ".jpg"));
  for(size_t i = 0; rc == 0 && i < sizeof KEYS / sizeof *KEYS; i++)
    rc = set_copy(out, KEYS[i], qx_json_get(args, KEYS[i]));
  /* never dust removal: it needs the whole DNG (the page's outRender) */
  rc = rc ? rc : qx_json_set(out, "dust", qx_json_new_bool(false));
  rc = rc ? rc : set_copy(out, "detail", qx_json_get(args, "detail"));
  qx_json_free(args);
  return text_of(out, rc, error);
}

/* String(n) as a key, into key (whole numbers as JS writes them) */
static void key_of(const qx_json* n, char* key, size_t size) {
  ft_text_buffer buffer = {key, size, 0};
  double number = number_of(n);
  if(isfinite(number) && floor(number) == number) {
    qx_json_write_js_whole(number, &buffer);
  } else {
    ft_append_format(&buffer, "%.17g", number);
  }
}

/* the page's maps and ledger from one frame's entry, onto read */
static int decode_frame(const qx_json* entry, qx_json* read) {
  const qx_json* n = qx_json_get(entry, "n");
  char key[40];
  key_of(n, key, sizeof key);
  int rc =
    set_copy(qx_json_get(read, "dec"), key, qx_json_get(entry, "decision"));
  static const char* const KEPT[] = {"ppi", "peek"};
  for(size_t i = 0; i < sizeof KEPT / sizeof *KEPT; i++) {
    const qx_json* value = qx_json_get(entry, KEPT[i]);
    if(value != NULL && value->type != QX_JSON_NULL)
      rc |= set_copy(qx_json_get(read, KEPT[i]), key, value);
  }
  if(is_truthy(qx_json_get(entry, "dust")))
    rc |= qx_json_set(qx_json_get(read, "dust"), key, qx_json_new_bool(true));
  /* Object.assign({}, detail): what is not an object copies nothing */
  const qx_json* detail = qx_json_get(entry, "detail");
  rc |= qx_json_set(
    qx_json_get(read, "detail"), key,
    qx_json_is_object(detail) ? qx_json_new_copy(detail) : parse_text("{}"));
  const qx_json* raw = qx_json_get(entry, "raw");
  if(is_truthy(raw)) {
    qx_json* row = parse_text("[]");
    const qx_json* parts[] = {qx_json_get(raw, "boot"),
                              qx_json_get(raw, "task"), n};
    for(size_t i = 0; row != NULL && i < 3; i++)
      rc |= append_item(
        row, parts[i] ? qx_json_new_copy(parts[i]) : qx_json_new_null());
    rc |= append_item(qx_json_get(read, "ledger"), row);
  }
  const qx_json* failed = qx_json_get(entry, "failed");
  if(failed == NULL || failed->type != QX_JSON_NULL) {
    rc |= append_copy(qx_json_get(read, "failed"), n);
  } else if(is_truthy(raw)) {
    rc |= append_copy(qx_json_get(read, "landed"), n);
  }
  return rc;
}

char* qx_scan_record_decode(const char* text, size_t length, ft_err* error) {
  qx_json* frames = read_frames(text, length, error);
  if(frames == NULL) return NULL;
  qx_json* read = parse_text(
    "{\"dec\":{},\"ppi\":{},\"peek\":{},\"dust\":{},\"detail\":{},"
    "\"ledger\":[],\"failed\":[],\"landed\":[]}");
  int rc = read == NULL ? -1 : 0;
  for(const qx_json* e = frames->first; rc == 0 && e != NULL; e = e->next)
    rc = decode_frame(e, read);
  if(rc == 0) sort_list(qx_json_get(read, "landed"), true);
  qx_json_free(frames);
  if(error != NULL) error->message[0] = '\0';
  return text_of(read, rc, error);
}

/* String(n).padStart(2, "0") of a time's part onto buffer (pad false:
 * the year, as it is) */
static void append_time_part(ft_text_buffer* buffer, const qx_json* part,
                             bool pad) {
  char digits[40];
  key_of(part, digits, sizeof digits);
  if(pad && strlen(digits) < 2) ft_append_text(buffer, "0");
  ft_append_text(buffer, digits);
}

char* qx_scan_record_new(const char* args_text, size_t length,
                         const char* libft, ft_err* error) {
  static const char* const SEPARATORS[] = {"", "-", "-", "T", ":", ":"};
  static const char* const KEYS[] = {"ppi", "jpeg", "stock"};
  qx_json* args = qx_json_parse(args_text, length, error);
  qx_json* scan = parse_text(NEW_SCAN);
  const qx_json* created = qx_json_get(args, "created");
  if(args == NULL ||
     scan == NULL ||
     created == NULL ||
     created->type != QX_JSON_ARRAY ||
     created->count != 6) {
    if(args != NULL) ft_fail(error, "scan record: no time it was created");
    qx_json_free(args);
    return text_of(scan, -1, error);
  }
  if(error != NULL) error->message[0] = '\0';
  /* "YYYY-MM-DDTHH:MM:SS": 6 parts of at most 40 bytes each */
  char created_text[6 * 41];
  ft_text_buffer buffer = {created_text, sizeof created_text, 0};
  const qx_json* part = created->first;
  for(int i = 0; i < 6; i++, part = part->next) {
    ft_append_text(&buffer, SEPARATORS[i]);
    append_time_part(&buffer, part, i > 0);
  }
  qx_json* versions = qx_json_get(scan, "versions");
  int rc = qx_json_set(scan, "created", new_string(created_text, NULL, ""));
  rc |= qx_json_set(versions, "libft", new_string(libft, NULL, ""));
  rc |= set_copy(versions, "sancho", qx_json_get(args, "sancho"));
  rc |= set_copy(qx_json_get(scan, "holder"), "choice",
                 qx_json_get(args, "holder"));
  for(size_t i = 0; i < sizeof KEYS / sizeof *KEYS; i++)
    rc |= set_copy(scan, KEYS[i], qx_json_get(args, KEYS[i]));
  qx_json_free(args);
  return text_of(scan, rc, error);
}

/* a copy of a string value's bytes (NUL after them) as the page's
 * TextEncoder gave its calls the text: a lone surrogate (ED A0..BF xx,
 * qx_json's) becomes U+FFFD (EF BF BD, as long). NULL when memory ran
 * out */
static char* copy_text(const qx_json* value) {
  qx_json* copy = new_string("", value, "");
  if(copy == NULL) return NULL;
  char* text = copy->string;
  for(size_t i = 0; i + 2 < copy->string_length; i++) {
    if((unsigned char)text[i] == 0xed &&
       ((unsigned char)text[i + 1] & 0xe0) == 0xa0) {
      memcpy(text + i, "\xef\xbf\xbd", 3);
      i += 2;
    }
  }
  copy->string = NULL;
  qx_json_free(copy);
  return text;
}

/* one frame's print from its entry; -1 with error said */
static int read_print_frame(const qx_json* entry,
                            qx_scan_record_print_frame* frame, ft_err* error) {
  const qx_json* cmyd = qx_json_get(entry, "cmyd");
  if(cmyd == NULL || cmyd->type != QX_JSON_ARRAY)
    return ft_fail(error, "scan record: a frame's cmyd is not a list");
  frame->n = int32_of(qx_json_get(entry, "n"));
  /* cmyd.some((k) => k !== 0) */
  const qx_json* click = cmyd->first;
  for(int i = 0; i < 4; i++) {
    frame->cmyd[i] = int32_of(click);
    if(click != NULL) click = click->next;
  }
  for(click = cmyd->first; click != NULL; click = click->next)
    if(click->type != QX_JSON_NUMBER || click->number != 0)
      frame->has_clicks = true;
  const qx_json* rotate = qx_json_get(entry, "rotate");
  frame->has_rotate = is_truthy(rotate);
  frame->rotate = int32_of(rotate);
  const qx_json* name = qx_json_get(entry, "name");
  if(is_truthy(name) && name->type == QX_JSON_STRING) {
    frame->name = copy_text(name);
    if(frame->name == NULL) return ft_fail(error, "out of memory");
  }
  return 0;
}

int qx_scan_record_print_read(const char* text, size_t length,
                              qx_scan_record_print* print, ft_err* error) {
  memset(print, 0, sizeof *print);
  qx_json* scan = qx_json_parse(text, length, error);
  if(scan == NULL) return -1;
  const qx_json* frames = qx_json_get(scan, "frames");
  const qx_json* stock = qx_json_get(scan, "stock");
  const qx_json* look = qx_json_get(scan, "look");
  int rc = frames != NULL && frames->type == QX_JSON_ARRAY
             ? 0
             : ft_fail(error, "scan record: its frames are not a list");
  if(rc == 0) {
    print->stock = copy_text(stock);
    if(is_truthy(look)) print->look = copy_text(look);
    print->frames = calloc(frames->count + 1, sizeof *print->frames);
    if(print->stock == NULL ||
       print->frames == NULL ||
       (is_truthy(look) && print->look == NULL))
      rc = ft_fail(error, "out of memory");
  }
  for(const qx_json* e = rc == 0 ? frames->first : NULL; rc == 0 && e != NULL;
      e = e->next)
    rc = read_print_frame(e, &print->frames[print->frame_count++], error);
  qx_json_free(scan);
  if(rc != 0) qx_scan_record_print_free(print);
  return rc;
}

void qx_scan_record_print_free(qx_scan_record_print* print) {
  for(size_t i = 0; print->frames != NULL && i < print->frame_count; i++)
    free(print->frames[i].name);
  free(print->frames);
  free(print->stock);
  free(print->look);
  memset(print, 0, sizeof *print);
}
