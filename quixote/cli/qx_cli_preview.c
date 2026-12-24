/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _POSIX_C_SOURCE 200809L
#include "qx_cli_preview.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "qx_cli_engine.h"
#include "qx_json.h"
#include "qx_text.h"

#define LINES_FED_AT_ONCE_BYTES (4 * 1024 * 1024)
#define MS_PER_SECOND 1000
#define NS_PER_MS 1000000

typedef struct header_facts {
  const char* part_header;
  double preview_px;
} header_facts;

static int32_t engine_failure(const ftw* engine, const char* what,
                              ft_err* error) {
  return ft_fail(error, "%s: %s", what, ftw_error(engine));
}

static int32_t write_header_facts(const void* context, ft_text_buffer* buffer,
                                  ft_err* error) {
  (void)error;
  const header_facts* facts = context;
  ft_append_text(buffer, "{\"head\":");
  qx_json_write_string(facts->part_header, buffer);
  ft_append_text(buffer, ",\"px\":");
  qx_json_write_js_number(facts->preview_px, buffer);
  ft_append_text(buffer, "}");
  return 0;
}

char* qx_cli_preview_header_or_standard(ftw* engine, const char* part_header,
                                        ft_err* error) {
  header_facts facts = {part_header != NULL ? part_header : "",
                        (double)ftw_preview_px()};
  qx_json* answer =
    qx_cli_engine_rule(engine, "header", write_header_facts, &facts, error);
  if(answer == NULL) return NULL;
  const qx_json* header = qx_json_get(answer, "header");
  char* text = NULL;
  if(header == NULL || header->type != QX_JSON_STRING) {
    ft_fail(error, "scan rules: no header");
  } else {
    text = malloc(header->string_length + 1);
    if(text == NULL) {
      ft_fail(error, "out of memory");
    } else {
      memcpy(text, header->string, header->string_length + 1);
    }
  }
  qx_json_free(answer);
  return text;
}

static int32_t begin_stream(qx_cli_preview* preview, ft_err* error) {
  const qx_cli_part* window = qx_cli_parts_window_or_null(&preview->parts);
  if(window == NULL) return ft_fail(error, "preview frames: no header");
  const qx_cli_part* calibrated =
    qx_cli_parts_calibration_of(&preview->parts, window);
  if(calibrated->cal_length == 0) {
    return ft_fail(error, "preview frames: no calibration before the image");
  }
  if(preview->on_first_image != NULL) {
    preview->on_first_image(preview->first_image_context, &preview->parts,
                            window);
  }
  free(preview->header);
  preview->header =
    qx_cli_preview_header_or_standard(preview->engine, window->header, error);
  if(preview->header == NULL) return -1;
  if(ftw_stream_begin(
       preview->engine, (const unsigned short*)(const void*)calibrated->cal,
       calibrated->cal_length,
       window->has_faul ? (const char*)window->faul : NULL, window->faul_length,
       preview->header, strlen(preview->header), preview->holder,
       strlen(preview->holder), preview->is_slide ? 1 : 0,
       preview->first_frame) != 0) {
    return engine_failure(preview->engine, "preview frames", error);
  }
  preview->is_stream_begun = true;
  return 0;
}

static void hand_on_sealed_frames(qx_cli_preview* preview, int32_t sealed) {
  if(sealed <= 0) return;
  preview->frames_found += (uint32_t)sealed;
  if(preview->on_frames != NULL) {
    preview->on_frames(preview->frames_context,
                       (const char*)ftw_out(preview->engine),
                       ftw_out_len(preview->engine));
  }
}

int32_t qx_cli_preview_feed_waiting_lines(qx_cli_preview* preview,
                                          ft_err* error) {
  qx_cli_parts* parts = &preview->parts;
  if(parts->window_lines_length == 0) return 0;
  if(preview->is_stream_begun == false && begin_stream(preview, error) != 0) {
    return -1;
  }
  int32_t sealed = ftw_stream_feed(
    preview->engine, (const unsigned short*)(const void*)parts->window_lines,
    parts->window_lines_length);
  qx_cli_parts_forget_window_lines(parts);
  if(sealed < 0) {
    return engine_failure(preview->engine, "preview frames", error);
  }
  hand_on_sealed_frames(preview, sealed);
  return 0;
}

void qx_cli_preview_begin(qx_cli_preview* preview, ftw* engine, bool is_slide,
                          int32_t first_frame,
                          qx_cli_preview_frames_function* on_frames,
                          void* frames_context) {
  memset(preview, 0, sizeof *preview);
  preview->engine = engine;
  preview->is_slide = is_slide;
  preview->first_frame = first_frame;
  qx_cli_parts_begin(&preview->parts, engine);
  preview->on_frames = on_frames;
  preview->frames_context = frames_context;
}

void qx_cli_preview_set_holder(qx_cli_preview* preview, const char* holder) {
  snprintf(preview->holder, sizeof preview->holder, "%s", holder);
}

void qx_cli_preview_on_first_image(qx_cli_preview* preview,
                                   qx_cli_preview_part_function* on_part,
                                   void* context) {
  preview->on_first_image = on_part;
  preview->first_image_context = context;
}

int32_t qx_cli_preview_take(qx_cli_preview* preview,
                            const qx_cli_record* record, ft_err* error) {
  if(qx_cli_parts_record_needs_lines_fed_first(record) &&
     qx_cli_preview_feed_waiting_lines(preview, error) != 0) {
    return -1;
  }
  if(qx_cli_parts_take(&preview->parts, record, error) != 0) return -1;
  if(preview->parts.is_failed) {
    return ft_fail(error, "%s", preview->parts.failed_why.message);
  }
  if(preview->parts.window_lines_length < LINES_FED_AT_ONCE_BYTES) return 0;
  return qx_cli_preview_feed_waiting_lines(preview, error);
}

bool qx_cli_preview_is_ended(const qx_cli_preview* preview) {
  return preview->parts.is_ended;
}

const char* qx_cli_preview_end_text(const qx_cli_preview* preview) {
  return preview->parts.end_text != NULL ? preview->parts.end_text : "";
}

int32_t qx_cli_preview_end(qx_cli_preview* preview, ft_err* error) {
  if(qx_cli_preview_feed_waiting_lines(preview, error) != 0) return -1;
  if(preview->is_stream_begun == false) {
    return ft_fail(error, "preview frames: no image lines");
  }
  int32_t sealed = ftw_stream_end(preview->engine);
  if(sealed < 0) return engine_failure(preview->engine, "preview", error);
  hand_on_sealed_frames(preview, sealed);
  return 0;
}

void qx_cli_preview_free(qx_cli_preview* preview) {
  qx_cli_parts_free(&preview->parts);
  free(preview->header);
  preview->header = NULL;
}

static void wait_ms(uint32_t milliseconds) {
  struct timespec pause = {(time_t)(milliseconds / MS_PER_SECOND),
                           (long)(milliseconds % MS_PER_SECOND) * NS_PER_MS};
  while(nanosleep(&pause, &pause) != 0 && errno == EINTR) {
  }
}

static qx_cli_replay_step take_into_the_preview(void* context,
                                                const qx_cli_record* record,
                                                ft_err* error) {
  qx_cli_preview* preview = context;
  if(record->type == QX_CLI_RECORD_IMAGE &&
     preview->is_stream_begun == false &&
     preview->test_stall_before_the_image_ms > 0) {
    wait_ms(preview->test_stall_before_the_image_ms);
    preview->test_stall_before_the_image_ms = 0;
  }
  if(qx_cli_preview_take(preview, record, error) != 0) {
    return QX_CLI_REPLAY_BROKEN;
  }
  return preview->parts.is_ended ? QX_CLI_REPLAY_ENOUGH : QX_CLI_REPLAY_MORE;
}

static qx_cli_replay_step feed_the_preview(void* context, ft_err* error) {
  return qx_cli_preview_feed_waiting_lines(context, error) == 0
           ? QX_CLI_REPLAY_MORE
           : QX_CLI_REPLAY_BROKEN;
}

qx_cli_replay_outcome qx_cli_preview_replay(qx_cli_preview* preview,
                                            qx_cli_spool* live_or_null,
                                            const char* path,
                                            qx_cli_stop_flag* stop_or_null,
                                            ft_err* error) {
  qx_cli_replay_source source = {live_or_null,     path,
                                 stop_or_null,     take_into_the_preview,
                                 feed_the_preview, preview};
  return qx_cli_replay(&source, error);
}
