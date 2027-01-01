/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qx_library_rules.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "ft_text.h"
#include "qx_json.h"
#include "qx_scan_place.h"
#include "qx_text.h"

#define FOR_EACH_MEMBER(m, list)                                           \
  for(const qx_json* m = (list) != NULL ? (list)->first : NULL; m != NULL; \
      m = m->next)

#define EXIF_ORIENTATIONS 8
#define PENDING "\"pending\""
#define SEEN_CHANGED_BY_A_LATER_WRITING_PASS "changed"

typedef struct canvas_turn {
  int8_t across_x;
  int8_t across_y;
  int8_t down_x;
  int8_t down_y;
  int8_t shift_x_widths;
  int8_t shift_x_heights;
  int8_t shift_y_widths;
  int8_t shift_y_heights;
} canvas_turn;

static const canvas_turn CANVAS_TURN_BY_EXIF_ORIENTATION[EXIF_ORIENTATIONS] = {
  {1, 0, 0, 1, 0, 0, 0, 0},   {-1, 0, 0, 1, 1, 0, 0, 0},
  {-1, 0, 0, -1, 1, 0, 0, 1}, {1, 0, 0, -1, 0, 0, 0, 1},
  {0, 1, 1, 0, 0, 0, 0, 0},   {0, 1, -1, 0, 0, 1, 0, 0},
  {0, -1, -1, 0, 0, 1, 1, 0}, {0, -1, 1, 0, 0, 0, 1, 0},
};

static bool is_number(const qx_json* value) {
  return value != NULL && value->type == QX_JSON_NUMBER;
}

static bool is_string(const qx_json* value) {
  return value != NULL && value->type == QX_JSON_STRING;
}

static bool is_same_string(const qx_json* a, const qx_json* b) {
  return is_string(a) &&
         is_string(b) &&
         a->string_length == b->string_length &&
         memcmp(a->string, b->string, a->string_length) == 0;
}

static bool is_same_number(const qx_json* a, const qx_json* b) {
  return is_number(a) && is_number(b) && a->number == b->number;
}

static bool ends_with_staged_write_suffix(const qx_json* name) {
  size_t suffix = sizeof QX_LIBRARY_RULES_STAGED_WRITE_SUFFIX - 1;
  return is_string(name) &&
         name->string_length >= suffix &&
         memcmp(name->string + name->string_length - suffix,
                QX_LIBRARY_RULES_STAGED_WRITE_SUFFIX, suffix) == 0;
}

static void write_comma_unless_first(bool* is_first, ft_text_buffer* out) {
  if(*is_first == false) ft_append_text(out, ",");
  *is_first = false;
}

static int32_t call_listed(const qx_json* in, ft_text_buffer* out) {
  bool is_first = true;
  ft_append_text(out, "{\"names\":[");
  FOR_EACH_MEMBER(name, qx_json_get(in, "names")) {
    if(is_string(name) == false || ends_with_staged_write_suffix(name))
      continue;
    write_comma_unless_first(&is_first, out);
    qx_json_write(name, out);
  }
  ft_append_text(out, "]}");
  return 0;
}

static int32_t call_missing(ft_text_buffer* out) {
  ft_append_text(out, "{\"state\":\"broken\",\"why\":");
  qx_json_write_string(QX_LIBRARY_RULES_NO_SCAN_JSON, out);
  ft_append_text(out, ",\"scan\":null}");
  return 0;
}

static int32_t call_sizes(ft_text_buffer* out) {
  ft_append_format(out,
                   "{\"render_band_rows\":%d,\"look_band_rows\":%d,"
                   "\"look_long_side_px\":%d}",
                   QX_LIBRARY_RULES_RENDER_BAND_ROWS,
                   QX_LIBRARY_RULES_LOOK_BAND_ROWS,
                   QX_LIBRARY_RULES_LOOK_LONG_SIDE_PX);
  return 0;
}

static qx_json* first_frame_numbered(const qx_json* scan, const qx_json* n) {
  FOR_EACH_MEMBER(entry, qx_json_get(scan, "frames")) {
    if(is_same_number(qx_json_get(entry, "n"), n)) return (qx_json*)entry;
  }
  return NULL;
}

static void write_copy_unless_missing(const char* key, const qx_json* value,
                                      ft_text_buffer* out) {
  if(value == NULL) return;
  ft_append_format(out, ",\"%s\":", key);
  qx_json_write(value, out);
}

static int32_t call_out(const qx_json* in, ft_text_buffer* out, ft_err* error) {
  const qx_json* scan = qx_json_get(in, "scan");
  const qx_json* entry = first_frame_numbered(scan, qx_json_get(in, "n"));
  if(entry == NULL) return ft_fail(error, "out: the frame is not in scan.json");
  ft_append_text(out, "{\"file\":");
  qx_json_write(qx_json_get(in, "file"), out);
  ft_append_text(out, ",\"thumb\":");
  qx_json_write(qx_json_get(in, "thumb"), out);
  ft_append_text(out, ",\"libft\":");
  qx_json_write(qx_json_get(in, "libft"), out);
  write_copy_unless_missing("emulsion", qx_json_get(scan, "emulsion"), out);
  write_copy_unless_missing("paper", qx_json_get(entry, "paper"), out);
  write_copy_unless_missing("cmyd", qx_json_get(entry, "cmyd"), out);
  write_copy_unless_missing("tone", qx_json_get(entry, "tone"), out);
  write_copy_unless_missing("rotate", qx_json_get(entry, "rotate"), out);
  write_copy_unless_missing("dust", qx_json_get(entry, "dust"), out);
  const qx_json* detail = qx_json_get(entry, "detail");
  ft_append_text(out, ",\"detail\":");
  if(qx_json_is_object(detail)) {
    qx_json_write(detail, out);
  } else {
    ft_append_text(out, "{}");
  }
  ft_append_text(out, "}");
  return 0;
}

typedef struct record_refusal {
  const qx_json* read;
  const qx_json* file;
  bool is_frame_gone;
} record_refusal;

static int32_t write_refusal_words(const void* context, ft_text_buffer* out,
                                   ft_err* error) {
  (void)error;
  const record_refusal* refusal = context;
  if(refusal->is_frame_gone) {
    ft_append_text(out, "the frame is no longer in scan.json: ");
  } else {
    ft_append_text(out, "scan.json ");
    qx_json_write_js_text(qx_json_get(refusal->read, "state"), out);
    ft_append_text(out, ": ");
    qx_json_write_js_text(qx_json_get(refusal->read, "why"), out);
    ft_append_text(out, ": ");
  }
  qx_json_write_js_text(refusal->file, out);
  ft_append_text(out, " not recorded");
  return 0;
}

static int32_t write_record_refusal(const record_refusal* refusal,
                                    ft_text_buffer* out, ft_err* error) {
  char* why = qx_write_into_new_text(write_refusal_words, refusal, error);
  if(why == NULL) return ft_fail(error, "out of memory");
  ft_append_text(out, "{\"why\":");
  qx_json_write_string(why, out);
  ft_append_text(out, ",\"scan\":null,\"change\":null}");
  free(why);
  return 0;
}

static int32_t append_item(qx_json* array, qx_json* owned_value) {
  if(owned_value == NULL) return -1;
  if(array->last == NULL) {
    array->first = owned_value;
  } else {
    array->last->next = owned_value;
  }
  array->last = owned_value;
  array->count++;
  return 0;
}

static int32_t keep_the_earlier_file(qx_json* entry, const qx_json* out) {
  const qx_json* earlier_file = qx_json_get(qx_json_get(entry, "out"), "file");
  if(qx_json_is_js_truthy(qx_json_get(entry, "out")) == false ||
     qx_json_is_js_truthy(earlier_file) == false ||
     is_same_string(earlier_file, qx_json_get(out, "file")))
    return 0;
  qx_json* earlier = qx_json_get(entry, "earlier");
  if(earlier == NULL || earlier->type != QX_JSON_ARRAY) {
    if(qx_json_set(entry, "earlier", qx_json_parse("[]", 2, NULL)) != 0)
      return -1;
    earlier = qx_json_get(entry, "earlier");
  }
  FOR_EACH_MEMBER(kept, earlier) {
    if(is_same_string(kept, earlier_file)) return 0;
  }
  return append_item(earlier, qx_json_new_copy(earlier_file));
}

static int32_t fill_raw_size_unless_known(qx_json* entry,
                                          const qx_json* raw_size) {
  qx_json* raw = qx_json_get(entry, "raw");
  if(qx_json_is_js_truthy(raw) == false || qx_json_is_object(raw) == false)
    return 0;
  const qx_json* known = qx_json_get(raw, "columns");
  if(known != NULL && known->type != QX_JSON_NULL) return 0;
  qx_json* columns = qx_json_new_copy(qx_json_get(raw_size, "columns"));
  qx_json* rows = qx_json_new_copy(qx_json_get(raw_size, "rows"));
  if(columns == NULL) columns = qx_json_new_null();
  if(rows == NULL) rows = qx_json_new_null();
  int32_t set = qx_json_set(raw, "columns", columns);
  return set | qx_json_set(raw, "rows", rows);
}

static int32_t call_record(qx_json* in, ft_text_buffer* out, ft_err* error) {
  qx_json* read = qx_json_get(in, "read");
  const qx_json* n = qx_json_get(in, "n");
  const qx_json* record = qx_json_get(in, "out");
  if(qx_json_is_object(record) == false)
    return ft_fail(error, "record: out is not an object");
  record_refusal refusal = {read, qx_json_get(record, "file"), false};
  if(qx_json_string_is(qx_json_get(read, "state"), "ok") == false)
    return write_record_refusal(&refusal, out, error);
  qx_json* scan = qx_json_get(read, "scan");
  qx_json* entry = first_frame_numbered(scan, n);
  if(entry == NULL) {
    refusal.is_frame_gone = true;
    return write_record_refusal(&refusal, out, error);
  }
  bool review_holds = qx_json_is_js_truthy(qx_json_get(in, "review_holds"));
  if(keep_the_earlier_file(entry, record) != 0 ||
     qx_json_set(entry, "out", qx_json_new_copy(record)) != 0 ||
     (review_holds == false &&
      fill_raw_size_unless_known(entry, qx_json_get(in, "raw")) != 0))
    return ft_fail(error, "out of memory");
  ft_append_text(out, "{\"why\":\"\",\"scan\":");
  qx_json_write(scan, out);
  ft_append_text(out, ",\"change\":");
  if(review_holds) {
    ft_append_text(out, "{\"op\":\"out\",\"n\":");
    qx_json_write(n, out);
    ft_append_text(out, ",\"out\":");
    qx_json_write(record, out);
    ft_append_text(out, ",\"existing\":true,\"keeps_the_older_jpeg\":true}");
  } else {
    ft_append_text(out, "null");
  }
  ft_append_text(out, "}");
  return 0;
}

static double number_or_zero(const qx_json* value) {
  return is_number(value) ? value->number : 0;
}

static bool is_exif_orientation(const qx_json* value) {
  return is_number(value) &&
         value->number >= 1 &&
         value->number <= EXIF_ORIENTATIONS &&
         value->number == (double)(int32_t)value->number;
}

static int32_t call_turn(const qx_json* in, ft_text_buffer* out) {
  const qx_json* orientation = qx_json_get(in, "orientation");
  const canvas_turn* turn =
    &CANVAS_TURN_BY_EXIF_ORIENTATION[is_exif_orientation(orientation)
                                       ? (int32_t)orientation->number - 1
                                       : 0];
  double width = number_or_zero(qx_json_get(in, "width"));
  double height = number_or_zero(qx_json_get(in, "height"));
  ft_append_format(out, "{\"transform\":[%d,%d,%d,%d,", turn->across_x,
                   turn->across_y, turn->down_x, turn->down_y);
  qx_json_write_js_number(
    turn->shift_x_widths * width + turn->shift_x_heights * height, out);
  ft_append_text(out, ",");
  qx_json_write_js_number(
    turn->shift_y_widths * width + turn->shift_y_heights * height, out);
  ft_append_text(out, "]}");
  return 0;
}

static int32_t call_leave(qx_json* in, ft_text_buffer* out, ft_err* error) {
  qx_json* scan = qx_json_get(in, "scan");
  if(qx_json_is_object(scan) == false)
    return ft_fail(error, "leave: scan is not an object");
  FOR_EACH_MEMBER(member, qx_json_get(scan, "frames")) {
    qx_json* entry = (qx_json*)member;
    bool is_left_unscanned =
      qx_json_string_is(qx_json_get(entry, "decision"), "confirmed") &&
      qx_json_is_js_truthy(qx_json_get(entry, "raw")) == false;
    if(is_left_unscanned == false) continue;
    qx_json* pending = qx_json_parse(PENDING, sizeof PENDING - 1, NULL);
    if(qx_json_set(entry, "decision", pending) != 0 ||
       qx_json_set(entry, "failed", qx_json_new_null()) != 0 ||
       qx_json_set(in, SEEN_CHANGED_BY_A_LATER_WRITING_PASS,
                   qx_json_new_bool(true)) != 0)
      return ft_fail(error, "out of memory");
  }
  const qx_json* changed =
    qx_json_get(in, SEEN_CHANGED_BY_A_LATER_WRITING_PASS);
  ft_append_text(out, "{\"scan\":");
  qx_json_write(scan, out);
  ft_append_format(out, ",\"changed\":%s}",
                   qx_json_is_js_truthy(changed) ? "true" : "false");
  return 0;
}

typedef enum call_kind {
  CALL_LISTED,
  CALL_MISSING,
  CALL_SIZES,
  CALL_OUT,
  CALL_RECORD,
  CALL_TURN,
  CALL_PLACE,
  CALL_PREVIEWS,
  CALL_NEXT,
  CALL_FIRST_FRAME,
  CALL_NEXT_NUMBER,
  CALL_NUMBER_FREE,
  CALL_LEAVE,
  CALL_EMPTY,
  CALL_COUNT
} call_kind;

static const char* const CALL_NAMES[CALL_COUNT] = {
  "listed",      "missing",     "sizes",    "out",   "record",
  "turn",        "place",       "previews", "next",  "first_frame",
  "next_number", "number_free", "leave",    "empty",
};

static int32_t write_call(const void* context, ft_text_buffer* out,
                          ft_err* error) {
  const qx_json_call* call = context;
  switch((call_kind)call->kind) {
    case CALL_LISTED:
      return call_listed(call->in, out);
    case CALL_MISSING:
      return call_missing(out);
    case CALL_SIZES:
      return call_sizes(out);
    case CALL_OUT:
      return call_out(call->in, out, error);
    case CALL_RECORD:
      return call_record(call->in, out, error);
    case CALL_TURN:
      return call_turn(call->in, out);
    case CALL_PLACE:
      return qx_scan_place_write_place(call->in, out, error);
    case CALL_PREVIEWS:
      return qx_scan_place_write_previews(call->in, out, error);
    case CALL_NEXT:
      return qx_scan_place_write_next(call->in, out, error);
    case CALL_FIRST_FRAME:
      return qx_scan_place_write_first_frame(call->in, out, error);
    case CALL_NEXT_NUMBER:
      return qx_scan_place_write_next_number(call->in, out, error);
    case CALL_NUMBER_FREE:
      return qx_scan_place_write_is_number_free(call->in, out, error);
    case CALL_LEAVE:
      return call_leave(call->in, out, error);
    case CALL_EMPTY:
      return qx_scan_place_write_empty(call->in, out, error);
    case CALL_COUNT:
      break;
  }
  return -1;
}

char* qx_library_rules(const char* call_name, const char* facts_json,
                       size_t facts_json_bytes, ft_err* error) {
  return qx_json_run_call(CALL_NAMES, CALL_COUNT, "library rule", call_name,
                          facts_json, facts_json_bytes, write_call, error);
}
