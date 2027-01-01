/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qx_scan_record.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "ft_text.h"
#include "qx_json.h"
#include "qx_plan.h"
#include "qx_scan.h"

#define TOKENS_AS_STRING_LITERAL(x) #x
#define MACRO_VALUE_AS_STRING_LITERAL(x) TOKENS_AS_STRING_LITERAL(x)

enum { TIME_PART_COUNT = 6, NUMBER_TEXT_BYTES = 40 };

static const char NEW_FRAME_ENTRY[] =
  "{\"n\":0,\"number\":null,\"decision\":\"pending\",\"ppi\":null,\"focus_"
  "probe\":"
  "null,"
  "\"fastest\":false,\"hdr\":false,\"name\":\"\","
  "\"cmyd\":[0,0,0,0],\"tone\":[0,0,0,0],\"rotate\":0,\"paper\":\"\","
  "\"dust\":false,\"detail\":{\"nr_sensor\":1,\"nr_chroma\":2},"
  "\"focus\":null,\"raw\":null,"
  "\"failed\":null,\"out\":null,\"earlier\":[]}";

static const char NEW_SCAN_RECORD[] =
  "{\"schema\":" MACRO_VALUE_AS_STRING_LITERAL(QX_SCAN_SCHEMA) ",\"created\":\"\","
  "\"versions\":{\"libft\":\"\"},\"holder\":{\"choice\":null,"
  "\"type\":null,\"code\":null,\"note\":\"\"},\"ppi\":null,"
  "\"jpeg\":null,\"emulsion\":null,\"paper\":\"\",\"proxy\":null,"
  "\"detected\":null,\"job\":null,\"focus\":null,"
  "\"first_frame\":null,\"frames\":[]}";

static const char REPLACEMENT_CHARACTER_UTF8[] = "\xef\xbf\xbd";

typedef enum change_kind {
  CHANGE_SYNC,
  CHANGE_PRUNE,
  CHANGE_FOCUS,
  CHANGE_CHECK,
  CHANGE_FAILED,
  CHANGE_RAW,
  CHANGE_OUT,
  CHANGE_NUMBER,
  CHANGE_GIVE_BACK,
  CHANGE_UNKNOWN
} change_kind;

static double number_or_nan(const qx_json* value) {
  if(value == NULL || value->type != QX_JSON_NUMBER) return NAN;
  return value->number;
}

static int32_t js_to_int32(const qx_json* value) {
  double number = number_or_nan(value);
  if(value != NULL && value->type == QX_JSON_BOOL) number = value->is_true;
  return qx_plan_js_to_int32(number);
}

static qx_json* new_joined_string(const char* before,
                                  const qx_json* middle_if_string,
                                  const char* after) {
  const qx_json* middle = middle_if_string;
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

static qx_json* parse_own_json_text(const char* text) {
  return qx_json_parse(text, strlen(text), NULL);
}

static int set_copy_or_remove_when_missing(qx_json* object, const char* key,
                                           const qx_json* source_or_null) {
  if(source_or_null == NULL) {
    qx_json_remove(object, key);
    return 0;
  }
  return qx_json_set(object, key, qx_json_new_copy(source_or_null));
}

static int set_js_or(qx_json* object, const char* key, const qx_json* value,
                     const char* fallback_json) {
  if(qx_json_is_js_truthy(value))
    return set_copy_or_remove_when_missing(object, key, value);
  return qx_json_set(object, key, parse_own_json_text(fallback_json));
}

static int set_copy_or_json_when_missing(qx_json* object, const char* key,
                                         const qx_json* value_or_null,
                                         const char* json_when_missing) {
  if(value_or_null == NULL || value_or_null->type == QX_JSON_NULL)
    return qx_json_set(object, key, parse_own_json_text(json_when_missing));
  return qx_json_set(object, key, qx_json_new_copy(value_or_null));
}

static int append_keyless_item(qx_json* array, qx_json* value_or_null) {
  qx_json* value = value_or_null;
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

static bool is_same_string(const qx_json* a, const qx_json* b) {
  return a != NULL &&
         b != NULL &&
         a->type == QX_JSON_STRING &&
         b->type == QX_JSON_STRING &&
         a->string_length == b->string_length &&
         memcmp(a->string, b->string, a->string_length) == 0;
}

static double sort_key(const qx_json* item, bool item_is_the_number) {
  return number_or_nan(item_is_the_number ? item : qx_json_get(item, "n"));
}

static void stable_sort_ascending_like_js(qx_json* list,
                                          bool items_are_numbers) {
  qx_json* rest = list->first;
  list->first = NULL;
  list->last = NULL;
  while(rest != NULL) {
    qx_json* item = rest;
    rest = rest->next;
    double key = sort_key(item, items_are_numbers);
    qx_json** at = &list->first;
    while(*at != NULL && (sort_key(*at, items_are_numbers) - key > 0) == false)
      at = &(*at)->next;
    item->next = *at;
    *at = item;
    if(item->next == NULL) list->last = item;
  }
}

static qx_json* find_first_frame_entry(const qx_json* frames,
                                       const qx_json* n) {
  if(n == NULL || n->type != QX_JSON_NUMBER) return NULL;
  for(qx_json* entry = frames->first; entry != NULL; entry = entry->next)
    if(number_or_nan(qx_json_get(entry, "n")) == n->number) return entry;
  return NULL;
}

static qx_json* find_or_make_frame_entry(qx_json* frames, const qx_json* n,
                                         const qx_json* change) {
  qx_json* entry = find_first_frame_entry(frames, n);
  if(entry != NULL || n == NULL || n->type != QX_JSON_NUMBER) return entry;
  entry = parse_own_json_text(NEW_FRAME_ENTRY);
  const qx_json* paper = qx_json_get(change, "new_frame_paper");
  if(entry == NULL ||
     qx_json_set(entry, "n", qx_json_new_copy(n)) != 0 ||
     (paper != NULL &&
      qx_json_set(entry, "paper", qx_json_new_copy(paper)) != 0)) {
    qx_json_free(entry);
    return NULL;
  }
  append_keyless_item(frames, entry);
  stable_sort_ascending_like_js(frames, false);
  return entry;
}

static change_kind change_kind_of_op(const qx_json* change) {
  static const char* const OPS[] = {"sync",  "prune",  "focus",
                                    "check", "failed", "raw",
                                    "out",   "number", "give_back"};
  const qx_json* op = qx_json_get(change, "op");
  for(int kind = 0; kind < CHANGE_UNKNOWN; kind++)
    if(qx_json_string_is(op, OPS[kind])) return (change_kind)kind;
  return CHANGE_UNKNOWN;
}

static int sync_frames(qx_json* frames, const qx_json* change,
                       qx_json* result) {
  const qx_json* list = qx_json_get(change, "frames");
  int rc = 0;
  for(const qx_json* c = list ? list->first : NULL; rc == 0 && c != NULL;
      c = c->next) {
    qx_json* entry =
      find_or_make_frame_entry(frames, qx_json_get(c, "n"), change);
    if(entry == NULL) return -1;
    rc |=
      set_js_or(entry, "decision", qx_json_get(c, "decision"), "\"pending\"");
    rc |= set_js_or(entry, "ppi", qx_json_get(c, "ppi"), "null");
    rc |= set_js_or(entry, "fastest", qx_json_get(c, "fastest"), "false");
    rc |= set_js_or(entry, "hdr", qx_json_get(c, "hdr"), "false");
    rc |=
      set_copy_or_remove_when_missing(entry, "dust", qx_json_get(c, "dust"));
    rc |= set_copy_or_remove_when_missing(entry, "detail",
                                          qx_json_get(c, "detail"));
    const qx_json* print = qx_json_get(c, "print");
    if(qx_json_is_object(print)) {
      rc |= set_js_or(entry, "name", qx_json_get(print, "name"), "\"\"");
      rc |= set_copy_or_remove_when_missing(entry, "cmyd",
                                            qx_json_get(print, "cmyd"));
      rc |= set_copy_or_remove_when_missing(entry, "tone",
                                            qx_json_get(print, "tone"));
      rc |= set_copy_or_remove_when_missing(entry, "rotate",
                                            qx_json_get(print, "rotate"));
      const qx_json* paper = qx_json_get(print, "paper");
      if(paper != NULL)
        rc |= qx_json_set(entry, "paper", qx_json_new_copy(paper));
    }
  }
  const qx_json* film = qx_json_get(change, "film");
  if(qx_json_is_js_truthy(film)) {
    rc |= qx_json_set(result, "film", qx_json_new_bool(true));
    rc |= set_copy_or_remove_when_missing(result, "emulsion",
                                          qx_json_get(film, "emulsion"));
    rc |= set_copy_or_remove_when_missing(result, "paper",
                                          qx_json_get(film, "paper"));
  }
  return rc;
}

static bool is_number_kept(const qx_json* keep, const qx_json* n) {
  for(const qx_json* k = keep ? keep->first : NULL; k != NULL; k = k->next)
    if(n != NULL && n->type == QX_JSON_NUMBER && number_or_nan(k) == n->number)
      return true;
  return false;
}

static bool has_earlier_renders(const qx_json* entry) {
  const qx_json* earlier = qx_json_get(entry, "earlier");
  return earlier != NULL &&
         earlier->type == QX_JSON_ARRAY &&
         earlier->count > 0;
}

static bool has_a_file(const qx_json* entry) {
  return qx_json_is_js_truthy(qx_json_get(entry, "raw")) ||
         qx_json_is_js_truthy(qx_json_get(entry, "out")) ||
         has_earlier_renders(entry);
}

static bool has_a_number(const qx_json* entry) {
  return isnan(number_or_nan(qx_json_get(entry, "number"))) == false;
}

static int set_number_unless_it_has_one(qx_json* entry,
                                        const qx_json* number_or_null) {
  if(number_or_null == NULL || has_a_number(entry)) return 0;
  return qx_json_set(entry, "number", qx_json_new_copy(number_or_null));
}

static bool is_held_by_another_frame(const qx_json* frames,
                                     const qx_json* entry,
                                     const qx_json* number) {
  for(const qx_json* other = frames->first; other != NULL; other = other->next)
    if(other != entry &&
       number_or_nan(qx_json_get(other, "number")) == number_or_nan(number))
      return true;
  return false;
}

static int number_frames(qx_json* frames, const qx_json* change,
                         ft_err* error) {
  const qx_json* list = qx_json_get(change, "frames");
  for(const qx_json* c = list ? list->first : NULL; c != NULL; c = c->next) {
    const qx_json* number = qx_json_get(c, "number");
    qx_json* entry =
      find_or_make_frame_entry(frames, qx_json_get(c, "n"), change);
    if(entry == NULL) return -1;
    if(has_a_number(entry)) continue;
    if(is_held_by_another_frame(frames, entry, number))
      return ft_fail(error, "scan record: another frame has this number");
    if(set_number_unless_it_has_one(entry, number) != 0) return -1;
  }
  return 0;
}

static int give_back_number(qx_json* frames, const qx_json* change) {
  qx_json* entry = find_first_frame_entry(frames, qx_json_get(change, "n"));
  if(entry == NULL || has_a_file(entry)) return 0;
  return qx_json_set(entry, "number", qx_json_new_null());
}

static void prune_frames(qx_json* frames, const qx_json* change) {
  const qx_json* keep = qx_json_get(change, "keep");
  qx_json** at = &frames->first;
  qx_json* previous = NULL;
  while(*at != NULL) {
    qx_json* entry = *at;
    const qx_json* failed = qx_json_get(entry, "failed");
    bool stays = is_number_kept(keep, qx_json_get(entry, "n")) ||
                 has_a_file(entry) ||
                 has_a_number(entry) ||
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

static int focus_frames(qx_json* frames, const qx_json* change) {
  static const char* const KEYS[] = {"offset", "scale", "source"};
  static const char* const KEYS_NULL_WHEN_UNKNOWN[] = {
    "ccd", "lens", "expected", "peak", "top"};
  const qx_json* list = qx_json_get(change, "frames");
  for(const qx_json* n = list ? list->first : NULL; n != NULL; n = n->next) {
    qx_json* entry = find_or_make_frame_entry(frames, n, change);
    qx_json* focus = parse_own_json_text("{}");
    int rc = entry == NULL || focus == NULL ? -1 : 0;
    for(size_t i = 0; rc == 0 && i < sizeof KEYS / sizeof *KEYS; i++)
      rc = set_copy_or_remove_when_missing(focus, KEYS[i],
                                           qx_json_get(change, KEYS[i]));
    for(size_t i = 0; rc == 0 && i < sizeof KEYS_NULL_WHEN_UNKNOWN /
                                       sizeof *KEYS_NULL_WHEN_UNKNOWN;
        i++)
      rc = set_copy_or_json_when_missing(
        focus, KEYS_NULL_WHEN_UNKNOWN[i],
        qx_json_get(change, KEYS_NULL_WHEN_UNKNOWN[i]), "null");
    rc = rc ? rc
            : set_copy_or_json_when_missing(focus, "crops",
                                            qx_json_get(change, "crops"), "[]");
    rc = rc ? rc
            : set_copy_or_json_when_missing(
                focus, "check", qx_json_get(change, "check"), "null");
    if(rc != 0) {
      qx_json_free(focus);
      return -1;
    }
    if(qx_json_set(entry, "focus", focus) != 0) return -1;
  }
  return 0;
}

static int check_frames(qx_json* frames, const qx_json* change) {
  const qx_json* list = qx_json_get(change, "frames");
  int rc = 0;
  for(const qx_json* n = list ? list->first : NULL; n != NULL; n = n->next) {
    qx_json* focus = qx_json_get(find_first_frame_entry(frames, n), "focus");
    if(qx_json_is_object(focus))
      rc |= set_copy_or_json_when_missing(focus, "check",
                                          qx_json_get(change, "check"), "null");
  }
  return rc;
}

static int append_copy_unless_missing(qx_json* list,
                                      const qx_json* value_or_null) {
  if(value_or_null == NULL) return 0;
  return append_keyless_item(list, qx_json_new_copy(value_or_null));
}

static bool is_replaced(const qx_json* old, const qx_json* new_record,
                        const char* key) {
  const qx_json* old_value = qx_json_get(old, key);
  const qx_json* new_value = qx_json_get(new_record, key);
  return qx_json_is_js_truthy(old) &&
         is_same_string(old_value, new_value) == false;
}

static int raw_frame(qx_json* frames, const qx_json* change, qx_json* gone) {
  static const char* const KEYS[] = {"bytes", "sha256", "task", "boot"};
  qx_json* entry =
    find_or_make_frame_entry(frames, qx_json_get(change, "n"), change);
  qx_json* raw = parse_own_json_text("{}");
  int rc = entry == NULL || raw == NULL ? -1 : 0;
  rc = rc ? rc
          : qx_json_set(
              raw, "file",
              new_joined_string("raw/", qx_json_get(change, "base"), ".dng"));
  for(size_t i = 0; rc == 0 && i < sizeof KEYS / sizeof *KEYS; i++)
    rc = set_copy_or_remove_when_missing(raw, KEYS[i],
                                         qx_json_get(change, KEYS[i]));
  rc =
    rc ? rc : set_js_or(raw, "columns", qx_json_get(change, "columns"), "null");
  rc = rc ? rc : set_js_or(raw, "rows", qx_json_get(change, "rows"), "null");
  if(rc != 0) {
    qx_json_free(raw);
    return -1;
  }
  const qx_json* old = qx_json_get(entry, "raw");
  if(is_replaced(old, raw, "file"))
    rc |= append_copy_unless_missing(gone, qx_json_get(old, "file"));
  rc |= qx_json_set(entry, "raw", raw);
  rc |= set_number_unless_it_has_one(entry, qx_json_get(change, "number"));
  return rc | qx_json_set(entry, "failed", qx_json_new_null());
}

static int keep_as_earlier_render(qx_json* entry, const qx_json* file) {
  qx_json* earlier = qx_json_get(entry, "earlier");
  if(earlier == NULL || earlier->type != QX_JSON_ARRAY) {
    if(qx_json_set(entry, "earlier", parse_own_json_text("[]")) != 0) return -1;
    earlier = qx_json_get(entry, "earlier");
  }
  for(const qx_json* kept = earlier->first; kept != NULL; kept = kept->next)
    if(is_same_string(kept, file)) return 0;
  return append_copy_unless_missing(earlier, file);
}

static int out_frame(qx_json* frames, const qx_json* change, qx_json* gone) {
  const qx_json* n = qx_json_get(change, "n");
  const qx_json* out = qx_json_get(change, "out");
  bool existing = qx_json_is_js_truthy(qx_json_get(change, "existing"));
  qx_json* entry = existing ? find_first_frame_entry(frames, n)
                            : find_or_make_frame_entry(frames, n, change);
  if(entry == NULL) return existing ? 0 : -1;
  const qx_json* old = qx_json_get(entry, "out");
  int rc = 0;
  bool keeps_the_older_jpeg =
    qx_json_is_js_truthy(qx_json_get(change, "keeps_the_older_jpeg"));
  if(is_replaced(old, out, "file"))
    rc |= keeps_the_older_jpeg
            ? keep_as_earlier_render(entry, qx_json_get(old, "file"))
            : append_copy_unless_missing(gone, qx_json_get(old, "file"));
  if(is_replaced(old, out, "thumb"))
    rc |= append_copy_unless_missing(gone, qx_json_get(old, "thumb"));
  return rc | set_copy_or_remove_when_missing(entry, "out", out);
}

static int change_frames(qx_json* frames, const qx_json* change,
                         qx_json* result, ft_err* error) {
  qx_json* gone = qx_json_get(result, "gone");
  int rc = 0;
  switch(change_kind_of_op(change)) {
    case CHANGE_SYNC:
      rc = sync_frames(frames, change, result);
      break;
    case CHANGE_PRUNE:
      prune_frames(frames, change);
      break;
    case CHANGE_FOCUS:
      rc = focus_frames(frames, change);
      break;
    case CHANGE_CHECK:
      rc = check_frames(frames, change);
      break;
    case CHANGE_FAILED: {
      qx_json* entry =
        find_or_make_frame_entry(frames, qx_json_get(change, "n"), change);
      rc = entry ? set_copy_or_remove_when_missing(entry, "failed",
                                                   qx_json_get(change, "why"))
                 : -1;
      break;
    }
    case CHANGE_RAW:
      rc = raw_frame(frames, change, gone);
      break;
    case CHANGE_OUT:
      rc = out_frame(frames, change, gone);
      break;
    case CHANGE_NUMBER:
      rc = number_frames(frames, change, error);
      break;
    case CHANGE_GIVE_BACK:
      rc = give_back_number(frames, change);
      break;
    case CHANGE_UNKNOWN:
      return ft_fail(error, "scan record: an unknown change");
  }
  if(rc != 0 && error != NULL && error->message[0] != '\0') return rc;
  return rc != 0 ? ft_fail(error,
                           "scan record: out of memory or a frame "
                           "with no number")
                 : 0;
}

static qx_json* read_frames_list(const char* text, size_t length,
                                 ft_err* error) {
  qx_json* frames = qx_json_parse(text, length, error);
  if(frames != NULL && frames->type != QX_JSON_ARRAY) {
    qx_json_free(frames);
    ft_fail(error, "scan record: its frames are not a list");
    return NULL;
  }
  return frames;
}

static char* to_text_and_free(qx_json* value, int rc, ft_err* error) {
  char* text = rc == 0 && value != NULL ? qx_json_to_text(value) : NULL;
  qx_json_free(value);
  if(text == NULL && error != NULL && error->message[0] == '\0')
    ft_fail(error, "out of memory");
  return text;
}

char* qx_scan_record_change(const char* frames_json,
                            size_t frames_json_length_bytes,
                            const char* change_json,
                            size_t change_json_length_bytes, ft_err* error) {
  qx_json* frames =
    read_frames_list(frames_json, frames_json_length_bytes, error);
  if(frames == NULL) return NULL;
  qx_json* change = qx_json_parse(change_json, change_json_length_bytes, error);
  qx_json* result =
    parse_own_json_text("{\"frames\":[],\"gone\":[],\"film\":false}");
  int rc = change == NULL || result == NULL ? -1 : 0;
  if(error != NULL && rc == 0) error->message[0] = '\0';
  rc = rc ? rc : change_frames(frames, change, result, error);
  qx_json_free(change);
  if(rc == 0) {
    rc = qx_json_set(result, "frames", frames);
  } else {
    qx_json_free(frames);
  }
  return to_text_and_free(result, rc, error);
}

char* qx_scan_record_out(const char* args_json, size_t args_json_length_bytes,
                         ft_err* error) {
  static const char* const KEYS[] = {"libft", "emulsion", "paper",
                                     "cmyd",  "tone",     "rotate"};
  qx_json* args = qx_json_parse(args_json, args_json_length_bytes, error);
  qx_json* out = parse_own_json_text("{}");
  int rc = args == NULL || out == NULL ? -1 : 0;
  if(error != NULL && rc == 0) error->message[0] = '\0';
  const qx_json* base = qx_json_get(args, "base");
  rc =
    rc ? rc : qx_json_set(out, "file", new_joined_string("out/", base, ".jpg"));
  rc = rc ? rc
          : qx_json_set(out, "thumb",
                        new_joined_string("out/thumbs/", base, ".jpg"));
  for(size_t i = 0; rc == 0 && i < sizeof KEYS / sizeof *KEYS; i++)
    rc =
      set_copy_or_remove_when_missing(out, KEYS[i], qx_json_get(args, KEYS[i]));
  rc = rc ? rc : qx_json_set(out, "dust", qx_json_new_bool(false));
  rc = rc ? rc
          : set_copy_or_remove_when_missing(out, "detail",
                                            qx_json_get(args, "detail"));
  qx_json_free(args);
  return to_text_and_free(out, rc, error);
}

static void write_js_string_of_number(const qx_json* n, char* text,
                                      size_t text_capacity_bytes) {
  ft_text_buffer buffer = {text, text_capacity_bytes, 0};
  double number = number_or_nan(n);
  qx_json_write_js_number(number, &buffer);
}

static int decode_frame(const qx_json* entry, qx_json* read) {
  const qx_json* n = qx_json_get(entry, "n");
  char key[NUMBER_TEXT_BYTES];
  write_js_string_of_number(n, key, sizeof key);
  int rc = set_copy_or_remove_when_missing(qx_json_get(read, "dec"), key,
                                           qx_json_get(entry, "decision"));
  const qx_json* ppi = qx_json_get(entry, "ppi");
  if(ppi != NULL && ppi->type != QX_JSON_NULL)
    rc |= set_copy_or_remove_when_missing(qx_json_get(read, "ppi"), key, ppi);
  if(qx_json_is_js_truthy(qx_json_get(entry, "fastest")))
    rc |=
      qx_json_set(qx_json_get(read, "fastest"), key, qx_json_new_bool(true));
  bool is_dust_removed = qx_json_is_js_truthy(qx_json_get(entry, "dust"));
  rc |= qx_json_set(qx_json_get(read, "dust"), key,
                    qx_json_new_bool(is_dust_removed));
  const qx_json* detail = qx_json_get(entry, "detail");
  rc |= qx_json_set(qx_json_get(read, "detail"), key,
                    qx_json_is_object(detail) ? qx_json_new_copy(detail)
                                              : parse_own_json_text("{}"));
  const qx_json* raw = qx_json_get(entry, "raw");
  if(qx_json_is_js_truthy(raw)) {
    qx_json* row = parse_own_json_text("[]");
    const qx_json* parts[] = {qx_json_get(raw, "boot"),
                              qx_json_get(raw, "task"), n};
    for(size_t i = 0; row != NULL && i < 3; i++)
      rc |= append_keyless_item(
        row, parts[i] ? qx_json_new_copy(parts[i]) : qx_json_new_null());
    rc |= append_keyless_item(qx_json_get(read, "ledger"), row);
  }
  const qx_json* failed = qx_json_get(entry, "failed");
  if(failed == NULL || failed->type != QX_JSON_NULL) {
    rc |= append_copy_unless_missing(qx_json_get(read, "failed"), n);
  } else if(qx_json_is_js_truthy(raw)) {
    rc |= append_copy_unless_missing(qx_json_get(read, "landed"), n);
  }
  return rc;
}

char* qx_scan_record_decode(const char* frames_json,
                            size_t frames_json_length_bytes, ft_err* error) {
  qx_json* frames =
    read_frames_list(frames_json, frames_json_length_bytes, error);
  if(frames == NULL) return NULL;
  qx_json* read = parse_own_json_text(
    "{\"dec\":{},\"ppi\":{},\"fastest\":{},"
    "\"dust\":{},\"detail\":{},"
    "\"ledger\":[],\"failed\":[],\"landed\":[]}");
  int rc = read == NULL ? -1 : 0;
  for(const qx_json* e = frames->first; rc == 0 && e != NULL; e = e->next)
    rc = decode_frame(e, read);
  if(rc == 0) stable_sort_ascending_like_js(qx_json_get(read, "landed"), true);
  qx_json_free(frames);
  if(error != NULL) error->message[0] = '\0';
  return to_text_and_free(read, rc, error);
}

static void append_time_part(ft_text_buffer* buffer, const qx_json* part,
                             bool pad_to_2_digits) {
  char digits[NUMBER_TEXT_BYTES];
  write_js_string_of_number(part, digits, sizeof digits);
  if(pad_to_2_digits && strlen(digits) < 2) ft_append_text(buffer, "0");
  ft_append_text(buffer, digits);
}

char* qx_scan_record_new(const char* args_json, size_t args_json_length_bytes,
                         const char* libft_version, ft_err* error) {
  static const char* const SEPARATORS[TIME_PART_COUNT] = {"",  "-", "-",
                                                          "T", ":", ":"};
  static const char* const KEYS[] = {"ppi", "jpeg", "emulsion"};
  qx_json* args = qx_json_parse(args_json, args_json_length_bytes, error);
  qx_json* scan = parse_own_json_text(NEW_SCAN_RECORD);
  const qx_json* created = qx_json_get(args, "created");
  if(args == NULL ||
     scan == NULL ||
     created == NULL ||
     created->type != QX_JSON_ARRAY ||
     created->count != TIME_PART_COUNT) {
    if(args != NULL) ft_fail(error, "scan record: no time it was created");
    qx_json_free(args);
    return to_text_and_free(scan, -1, error);
  }
  if(error != NULL) error->message[0] = '\0';
  char created_text[TIME_PART_COUNT * (NUMBER_TEXT_BYTES + 1)];
  ft_text_buffer buffer = {created_text, sizeof created_text, 0};
  const qx_json* part = created->first;
  for(int i = 0; i < TIME_PART_COUNT; i++, part = part->next) {
    ft_append_text(&buffer, SEPARATORS[i]);
    append_time_part(&buffer, part, i > 0);
  }
  qx_json* versions = qx_json_get(scan, "versions");
  int rc =
    qx_json_set(scan, "created", new_joined_string(created_text, NULL, ""));
  rc |=
    qx_json_set(versions, "libft", new_joined_string(libft_version, NULL, ""));
  rc |= set_copy_or_remove_when_missing(versions, "sancho",
                                        qx_json_get(args, "sancho"));
  rc |= set_copy_or_remove_when_missing(qx_json_get(scan, "holder"), "choice",
                                        qx_json_get(args, "holder"));
  for(size_t i = 0; i < sizeof KEYS / sizeof *KEYS; i++)
    rc |= set_copy_or_remove_when_missing(scan, KEYS[i],
                                          qx_json_get(args, KEYS[i]));
  const qx_json* first_frame = qx_json_get(args, "first_frame");
  if(first_frame != NULL)
    rc |= qx_json_set(scan, "first_frame", qx_json_new_copy(first_frame));
  qx_json_free(args);
  return to_text_and_free(scan, rc, error);
}

static char* copy_text_lone_surrogates_replaced(const qx_json* value) {
  qx_json* copy = new_joined_string("", value, "");
  if(copy == NULL) return NULL;
  char* text = copy->string;
  for(size_t i = 0; i + 2 < copy->string_length; i++) {
    if((unsigned char)text[i] == 0xed &&
       ((unsigned char)text[i + 1] & 0xe0) == 0xa0) {
      memcpy(text + i, REPLACEMENT_CHARACTER_UTF8, 3);
      i += 2;
    }
  }
  copy->string = NULL;
  qx_json_free(copy);
  return text;
}

static int read_print_frame(const qx_json* entry,
                            qx_scan_record_print_frame* frame, ft_err* error) {
  const qx_json* cmyd = qx_json_get(entry, "cmyd");
  if(cmyd == NULL || cmyd->type != QX_JSON_ARRAY)
    return ft_fail(error, "scan record: a frame's cmyd is not a list");
  frame->frame_number = js_to_int32(qx_json_get(entry, "n"));
  const qx_json* click = cmyd->first;
  for(int i = 0; i < 4; i++) {
    frame->cmyd_clicks[i] = js_to_int32(click);
    if(click != NULL) click = click->next;
  }
  for(click = cmyd->first; click != NULL; click = click->next)
    if(click->type != QX_JSON_NUMBER || click->number != 0)
      frame->has_clicks = true;
  const qx_json* tone = qx_json_get(entry, "tone");
  if(tone != NULL && tone->type != QX_JSON_ARRAY)
    return ft_fail(error, "scan record: a frame's tone is not a list");
  const qx_json* slider = tone != NULL ? tone->first : NULL;
  for(uint32_t i = 0; i < 4 && slider != NULL; i++) {
    frame->tone[i] = js_to_int32(slider);
    slider = slider->next;
  }
  const qx_json* rotate = qx_json_get(entry, "rotate");
  frame->has_rotate = qx_json_is_js_truthy(rotate);
  frame->rotate_degrees = js_to_int32(rotate);
  const qx_json* name = qx_json_get(entry, "name");
  if(qx_json_is_js_truthy(name) && name->type == QX_JSON_STRING) {
    frame->name = copy_text_lone_surrogates_replaced(name);
    if(frame->name == NULL) return ft_fail(error, "out of memory");
  }
  const qx_json* paper = qx_json_get(entry, "paper");
  if(paper != NULL && paper->type == QX_JSON_STRING) {
    frame->paper_or_null_when_missing =
      copy_text_lone_surrogates_replaced(paper);
    if(frame->paper_or_null_when_missing == NULL)
      return ft_fail(error, "out of memory");
  }
  return 0;
}

int qx_scan_record_print_read(const char* record_json,
                              size_t record_json_length_bytes,
                              qx_scan_record_print* print, ft_err* error) {
  memset(print, 0, sizeof *print);
  qx_json* scan = qx_json_parse(record_json, record_json_length_bytes, error);
  if(scan == NULL) return -1;
  const qx_json* frames = qx_json_get(scan, "frames");
  const qx_json* emulsion = qx_json_get(scan, "emulsion");
  const qx_json* paper = qx_json_get(scan, "paper");
  int rc = frames != NULL && frames->type == QX_JSON_ARRAY
             ? 0
             : ft_fail(error, "scan record: its frames are not a list");
  if(rc == 0) {
    print->stock = copy_text_lone_surrogates_replaced(emulsion);
    if(qx_json_is_js_truthy(paper))
      print->paper_or_null_for_stock_print =
        copy_text_lone_surrogates_replaced(paper);
    print->frames = calloc(frames->count + 1, sizeof *print->frames);
    if(print->stock == NULL ||
       print->frames == NULL ||
       (qx_json_is_js_truthy(paper) &&
        print->paper_or_null_for_stock_print == NULL))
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
  for(size_t i = 0; print->frames != NULL && i < print->frame_count; i++) {
    free(print->frames[i].name);
    free(print->frames[i].paper_or_null_when_missing);
  }
  free(print->frames);
  free(print->stock);
  free(print->paper_or_null_for_stock_print);
  memset(print, 0, sizeof *print);
}
