/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qx_writer.h"

#include <math.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include "ft_text.h"
#include "qx_json.h"
#include "qx_text.h"

#define WHY_THE_WINDOW_ENDED_EARLY "the window ended before its last row"
#define SANCHO_SAYS_THE_TASK_WAS_CLOSED "closed"
#define WHY_WHEN_CLOSED_IS_A_STOP "stopped"

#define FOR_EACH_MEMBER(m, list)                                           \
  for(const qx_json* m = (list) != NULL ? (list)->first : NULL; m != NULL; \
      m = m->next)

static bool is_number(const qx_json* value) {
  return value != NULL && value->type == QX_JSON_NUMBER;
}

static bool is_yes(const qx_json* object, const char* key) {
  return qx_json_is_js_truthy(qx_json_get(object, key));
}

static bool list_holds_number(const qx_json* list, double number) {
  FOR_EACH_MEMBER(m, list) {
    if(is_number(m) && m->number == number) return true;
  }
  return false;
}

static void write_comma_unless_first(bool* is_first, ft_text_buffer* out) {
  if(*is_first == false) ft_append_text(out, ",");
  *is_first = false;
}

static int32_t call_todo(const qx_json* in, ft_text_buffer* out) {
  const qx_json* written = qx_json_get(in, "written");
  bool is_first = true;
  ft_append_text(out, "[");
  FOR_EACH_MEMBER(frame, qx_json_get(in, "frames")) {
    if(is_number(frame) == false || list_holds_number(written, frame->number))
      continue;
    write_comma_unless_first(&is_first, out);
    qx_json_write_js_number(frame->number, out);
  }
  ft_append_text(out, "]");
  return 0;
}

static double whole_lines_per_chunk(double line_bytes) {
  double lines = floor(QX_WRITER_FEED_CHUNK_BYTES / line_bytes);
  return lines < 1 ? 1 : lines;
}

static int32_t call_chunk(const qx_json* in, ft_text_buffer* out,
                          ft_err* error) {
  const qx_json* line_bytes = qx_json_get(in, "line_bytes");
  if(is_number(line_bytes) == false ||
     line_bytes->number < 1 ||
     line_bytes->number != floor(line_bytes->number))
    return ft_fail(error, "writer: line_bytes must be a whole number above 0");
  ft_append_text(out, "{\"bytes\":");
  qx_json_write_js_whole(
    whole_lines_per_chunk(line_bytes->number) * line_bytes->number, out);
  ft_append_text(out, "}");
  return 0;
}

typedef enum frame_at_window_end {
  FRAME_SETTLED_ALREADY,
  FRAME_KEEPS_NOTHING,
  FRAME_KEEPS_ITS_DNG
} frame_at_window_end;

static frame_at_window_end classify_frame_at_window_end(const qx_json* frame) {
  if(is_yes(frame, "done") || is_yes(frame, "dead"))
    return FRAME_SETTLED_ALREADY;
  if(is_yes(frame, "dng_done") == false) return FRAME_KEEPS_NOTHING;
  return FRAME_KEEPS_ITS_DNG;
}

static int32_t call_end(const qx_json* in, ft_text_buffer* out) {
  bool is_first = true;
  ft_append_text(out, "[");
  FOR_EACH_MEMBER(frame, qx_json_get(in, "frames")) {
    write_comma_unless_first(&is_first, out);
    switch(classify_frame_at_window_end(frame)) {
      case FRAME_SETTLED_ALREADY:
        ft_append_text(out, "{\"act\":\"leave\"}");
        break;
      case FRAME_KEEPS_NOTHING:
        ft_append_text(
          out, "{\"act\":\"drop\",\"why\":\"" WHY_THE_WINDOW_ENDED_EARLY "\"}");
        break;
      case FRAME_KEEPS_ITS_DNG:
        ft_append_text(
          out,
          "{\"act\":\"keep_dng\",\"why\":\"" WHY_THE_WINDOW_ENDED_EARLY "\"}");
        break;
    }
  }
  ft_append_text(out, "]");
  return 0;
}

static bool is_every_frame_dead(const qx_json* frames) {
  FOR_EACH_MEMBER(frame, frames) {
    if(is_yes(frame, "dead") == false) return false;
  }
  return true;
}

static bool is_every_frame_begun_and_failed(const qx_json* in) {
  const qx_json* frames = qx_json_get(in, "frames");
  const qx_json* to_write = qx_json_get(in, "frames_to_write");
  size_t begun =
    frames != NULL && frames->type == QX_JSON_ARRAY ? frames->count : 0;
  return is_number(to_write) &&
         to_write->number == (double)begun &&
         is_every_frame_dead(frames);
}

static int32_t call_stop(const qx_json* in, ft_text_buffer* out) {
  bool stop = is_yes(in, "halted") == false &&
              is_yes(in, "open") &&
              is_every_frame_begun_and_failed(in);
  ft_append_text(out, stop ? "{\"stop\":true}" : "{\"stop\":false}");
  return 0;
}

static void write_text_or_empty(const qx_json* value, ft_text_buffer* out) {
  if(value != NULL && value->type == QX_JSON_STRING) {
    qx_json_write_string_bytes(value->string, value->string_length, out);
  } else {
    qx_json_write_string("", out);
  }
}

static int32_t call_fail(const qx_json* in, ft_text_buffer* out) {
  const qx_json* said = qx_json_get(in, "said");
  bool is_closed = is_yes(in, "stop_pressed") ||
                   qx_json_string_is(said, SANCHO_SAYS_THE_TASK_WAS_CLOSED);
  ft_append_text(out, "{\"why\":");
  if(is_closed) {
    qx_json_write_string(WHY_WHEN_CLOSED_IS_A_STOP, out);
  } else {
    write_text_or_empty(said, out);
  }
  ft_append_text(out, is_closed ? ",\"short\":false}" : ",\"short\":true}");
  return 0;
}

static int32_t write_frames_not_written_and_why(const void* context,
                                                ft_text_buffer* out,
                                                ft_err* error) {
  (void)error;
  const qx_json* in = context;
  const qx_json* frames = qx_json_get(in, "frames");
  const qx_json* why = qx_json_get(in, "why");
  size_t count =
    frames != NULL && frames->type == QX_JSON_ARRAY ? frames->count : 0;
  ft_append_text(out, count > 1 ? "frames " : "frame ");
  bool is_first = true;
  FOR_EACH_MEMBER(frame, frames) {
    if(is_first == false) ft_append_text(out, ", ");
    is_first = false;
    if(is_number(frame)) qx_json_write_js_number(frame->number, out);
  }
  ft_append_text(out, ": not written: ");
  if(why != NULL && why->type == QX_JSON_STRING)
    ft_append_text(out, why->string);
  return 0;
}

static bool is_nothing_begun_and_not_stopped(const qx_json* in) {
  const qx_json* begun = qx_json_get(in, "begun");
  bool is_any_begun = begun != NULL && begun->first != NULL;
  bool is_stopped =
    qx_json_string_is(qx_json_get(in, "why"), WHY_WHEN_CLOSED_IS_A_STOP);
  return is_any_begun == false && is_stopped == false;
}

static int32_t call_not_written(const qx_json* in, ft_text_buffer* out,
                                ft_err* error) {
  const qx_json* begun = qx_json_get(in, "begun");
  bool is_first = true;
  ft_append_text(out, "{\"failed\":[");
  if(is_yes(in, "short")) {
    FOR_EACH_MEMBER(frame, qx_json_get(in, "todo")) {
      if(is_number(frame) == false || list_holds_number(begun, frame->number))
        continue;
      write_comma_unless_first(&is_first, out);
      qx_json_write_js_number(frame->number, out);
    }
  }
  ft_append_text(out, "],\"say\":");
  if(is_nothing_begun_and_not_stopped(in) == false) {
    ft_append_text(out, "\"\"}");
    return 0;
  }
  char* say =
    qx_write_into_new_text(write_frames_not_written_and_why, in, error);
  if(say == NULL) return -1;
  qx_json_write_string(say, out);
  free(say);
  ft_append_text(out, "}");
  return 0;
}

typedef enum call_kind {
  CALL_TODO,
  CALL_CHUNK,
  CALL_END,
  CALL_STOP,
  CALL_FAIL,
  CALL_NOT_WRITTEN,
  CALL_COUNT
} call_kind;

static const char* const CALL_NAMES[CALL_COUNT] = {
  "todo", "chunk", "end", "stop", "fail", "not_written",
};

typedef struct writer_call {
  call_kind kind;
  const qx_json* in;
} writer_call;

static int32_t write_call(const void* context, ft_text_buffer* out,
                          ft_err* error) {
  const writer_call* call = context;
  switch(call->kind) {
    case CALL_TODO:
      return call_todo(call->in, out);
    case CALL_CHUNK:
      return call_chunk(call->in, out, error);
    case CALL_END:
      return call_end(call->in, out);
    case CALL_STOP:
      return call_stop(call->in, out);
    case CALL_FAIL:
      return call_fail(call->in, out);
    case CALL_NOT_WRITTEN:
      return call_not_written(call->in, out, error);
    case CALL_COUNT:
      break;
  }
  return -1;
}

char* qx_writer(const char* call_name, const char* writer_json,
                size_t writer_json_bytes, ft_err* error) {
  if(error != NULL) error->message[0] = 0;
  size_t kind = 0;
  while(kind < CALL_COUNT && strcmp(CALL_NAMES[kind], call_name) != 0) kind++;
  if(kind == CALL_COUNT) {
    ft_fail(error, "no writer call %s", call_name);
    return NULL;
  }
  qx_json* in = qx_json_parse(writer_json, writer_json_bytes, error);
  if(in == NULL) return NULL;
  writer_call run = {(call_kind)kind, in};
  char* said = qx_write_into_new_text(write_call, &run, error);
  if(said == NULL && error != NULL && error->message[0] == 0)
    ft_fail(error, "out of memory");
  qx_json_free(in);
  return said;
}
