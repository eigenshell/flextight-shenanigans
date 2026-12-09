/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qx_cli_preview.h"

#include <stdlib.h>
#include <string.h>

#define WINDOW_CROP 0
#define NO_CROP (-1)
#define SAMPLE_BYTES 2
#define COMPANDED_BITS 8
#define LINEAR_BITS 16
#define LINES_FED_AT_ONCE_BYTES (4 * 1024 * 1024)
#define FIRST_BUFFER_BYTES 65536

static int32_t engine_failure(const ftw* engine, const char* what,
                              ft_err* error) {
  return ft_fail(error, "%s: %s", what, ftw_error(engine));
}

static int32_t make_room(uint8_t** buffer, size_t length, size_t* capacity,
                         size_t count, ft_err* error) {
  if(length + count <= *capacity) return 0;
  size_t grown_capacity = *capacity == 0 ? FIRST_BUFFER_BYTES : *capacity;
  while(grown_capacity < length + count) grown_capacity *= 2;
  uint8_t* grown = realloc(*buffer, grown_capacity);
  if(grown == NULL) return ft_fail(error, "out of memory for scan data");
  *buffer = grown;
  *capacity = grown_capacity;
  return 0;
}

static int32_t append_bytes(uint8_t** buffer, size_t* length, size_t* capacity,
                            const uint8_t* bytes, size_t count, ft_err* error) {
  if(make_room(buffer, *length, capacity, count, error) != 0) return -1;
  memcpy(*buffer + *length, bytes, count);
  *length += count;
  return 0;
}

static void free_part(qx_cli_scan_part* part) {
  free(part->header);
  free(part->cal);
  free(part->faul);
  memset(part, 0, sizeof *part);
}

static const qx_cli_scan_part* part_holding_the_calibration(
  const qx_cli_preview* preview, const qx_cli_scan_part* part) {
  uint32_t from = part->cal_from_crop;
  if(from == 0 || from >= QX_CLI_PREVIEW_CROPS) return part;
  return &preview->parts[from];
}

static int32_t read_sample_encoding(qx_cli_preview* preview,
                                    qx_cli_scan_part* part, ft_err* error) {
  uint32_t bits =
    qx_cli_record_header_number_or_0(part->header, part->header_length, "bits");
  char encoding[QX_CLI_RECORD_WORD_BYTES];
  qx_cli_record_header_word(part->header, part->header_length, "encoding",
                            encoding);
  if(bits == COMPANDED_BITS) {
    if(ftw_decode_table(preview->engine, encoding) != 0 ||
       ftw_out_len(preview->engine) != sizeof part->decode_table) {
      return ft_fail(error, "scan data: no decoder for encoding=%s", encoding);
    }
    memcpy(part->decode_table, ftw_out(preview->engine),
           sizeof part->decode_table);
    part->is_companded = true;
    return 0;
  }
  if(bits != 0 && bits != LINEAR_BITS) {
    return ft_fail(error, "scan data: bits=%u", (unsigned)bits);
  }
  return 0;
}

static int32_t take_header(qx_cli_preview* preview, const qx_cli_record* record,
                           ft_err* error) {
  const char* text = (const char*)record->body;
  uint32_t crop =
    qx_cli_record_header_number_or_0(text, record->length, "crop");
  if(crop >= QX_CLI_PREVIEW_CROPS) {
    return ft_fail(error, "scan data: crop=%u", (unsigned)crop);
  }
  qx_cli_scan_part* part = &preview->parts[crop];
  free_part(part);
  part->is_seen = true;
  part->header = malloc((size_t)record->length + 1);
  if(part->header == NULL) return ft_fail(error, "out of memory");
  memcpy(part->header, record->body, record->length);
  part->header[record->length] = '\0';
  part->header_length = record->length;
  part->cal_from_crop =
    qx_cli_record_header_number_or_0(text, record->length, "cal_from");
  part->samples_per_line =
    qx_cli_record_header_number_or_0(text, record->length, "px") *
    FT_COMPANDING_RGB_CHANNELS;
  preview->current_crop = (int32_t)crop;
  return read_sample_encoding(preview, part, error);
}

static int32_t find_dark_offsets(qx_cli_preview* preview,
                                 qx_cli_scan_part* part, ft_err* error) {
  const qx_cli_scan_part* calibrated =
    part_holding_the_calibration(preview, part);
  if(ftw_dark_offsets(preview->engine, calibrated->cal, calibrated->cal_length,
                      (int)part->samples_per_line) != 0 ||
     ftw_out_len(preview->engine) != sizeof part->dark_offsets) {
    return engine_failure(preview->engine, "scan data: dark offsets", error);
  }
  const uint8_t* offsets = ftw_out(preview->engine);
  for(int32_t channel = 0; channel < FT_COMPANDING_RGB_CHANNELS; channel++) {
    part->dark_offsets[channel] =
      (uint16_t)(offsets[SAMPLE_BYTES * channel] |
                 offsets[SAMPLE_BYTES * channel + 1] << 8);
  }
  part->has_dark_offsets = true;
  return 0;
}

static bool has_line_starting(const char* header, const char* start) {
  size_t length = strlen(start);
  for(const char* line = header; line != NULL; line = strchr(line, '\n')) {
    if(*line == '\n') line++;
    if(strncmp(line, start, length) == 0) return true;
  }
  return false;
}

static int32_t begin_stream(qx_cli_preview* preview,
                            const qx_cli_scan_part* part, ft_err* error) {
  const qx_cli_scan_part* calibrated =
    part_holding_the_calibration(preview, part);
  if(calibrated->cal_length == 0) {
    return ft_fail(error, "preview frames: no calibration before the image");
  }
  if(has_line_starting(part->header, "px=") == false ||
     has_line_starting(part->header, "x=") == false ||
     has_line_starting(part->header, "bin=") == false) {
    return ft_fail(error,
                   "preview frames: the preview's header has no px, x "
                   "or bin");
  }
  if(ftw_stream_begin(
       preview->engine, (const unsigned short*)(const void*)calibrated->cal,
       calibrated->cal_length, part->has_faul ? (const char*)part->faul : NULL,
       part->faul_length, part->header, part->header_length,
       preview->is_slide ? 1 : 0) != 0) {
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
  if(preview->lines_length == 0) return 0;
  int32_t sealed = ftw_stream_feed(
    preview->engine, (const unsigned short*)(const void*)preview->lines,
    preview->lines_length);
  preview->lines_length = 0;
  if(sealed < 0)
    return engine_failure(preview->engine, "preview frames", error);
  hand_on_sealed_frames(preview, sealed);
  return 0;
}

static int32_t take_window_line(qx_cli_preview* preview,
                                const qx_cli_scan_part* part,
                                const qx_cli_record* record, ft_err* error) {
  if(preview->is_stream_begun == false &&
     begin_stream(preview, part, error) != 0) {
    return -1;
  }
  if(part->is_companded == false) {
    if(append_bytes(&preview->lines, &preview->lines_length,
                    &preview->lines_capacity, record->body, record->length,
                    error) != 0) {
      return -1;
    }
  } else {
    size_t decoded_bytes = (size_t)record->length * SAMPLE_BYTES;
    if(make_room(&preview->lines, preview->lines_length,
                 &preview->lines_capacity, decoded_bytes, error) != 0) {
      return -1;
    }
    ft_decode_companded(record->body, record->length, part->decode_table,
                        part->dark_offsets,
                        preview->lines + preview->lines_length);
    preview->lines_length += decoded_bytes;
  }
  if(preview->lines_length < LINES_FED_AT_ONCE_BYTES) return 0;
  return qx_cli_preview_feed_waiting_lines(preview, error);
}

static int32_t take_image(qx_cli_preview* preview, const qx_cli_record* record,
                          ft_err* error) {
  if(preview->current_crop == NO_CROP) return 0;
  qx_cli_scan_part* part = &preview->parts[preview->current_crop];
  if(part->is_companded &&
     part->has_dark_offsets == false &&
     find_dark_offsets(preview, part, error) != 0) {
    return -1;
  }
  if(preview->current_crop != WINDOW_CROP) return 0;
  return take_window_line(preview, part, record, error);
}

static int32_t take_end(qx_cli_preview* preview, const qx_cli_record* record,
                        ft_err* error) {
  if(qx_cli_record_ends_task_data(record) == false) return 0;
  free(preview->end_text);
  preview->end_text = malloc((size_t)record->length + 1);
  if(preview->end_text == NULL) return ft_fail(error, "out of memory");
  memcpy(preview->end_text, record->body, record->length);
  preview->end_text[record->length] = '\0';
  preview->is_ended = true;
  return 0;
}

void qx_cli_preview_begin(qx_cli_preview* preview, ftw* engine, bool is_slide,
                          qx_cli_preview_frames_function* on_frames,
                          void* frames_context) {
  memset(preview, 0, sizeof *preview);
  preview->engine = engine;
  preview->is_slide = is_slide;
  preview->current_crop = NO_CROP;
  preview->on_frames = on_frames;
  preview->frames_context = frames_context;
}

int32_t qx_cli_preview_take(qx_cli_preview* preview,
                            const qx_cli_record* record, ft_err* error) {
  qx_cli_scan_part* part = preview->current_crop == NO_CROP
                             ? NULL
                             : &preview->parts[preview->current_crop];
  switch((qx_cli_record_type)record->type) {
    case QX_CLI_RECORD_HEADER:
      if(qx_cli_preview_feed_waiting_lines(preview, error) != 0) return -1;
      return take_header(preview, record, error);
    case QX_CLI_RECORD_CAL:
      if(part == NULL) return 0;
      return append_bytes(&part->cal, &part->cal_length, &part->cal_capacity,
                          record->body, record->length, error);
    case QX_CLI_RECORD_FAUL:
      if(part == NULL) return 0;
      free(part->faul);
      part->faul = malloc(record->length == 0 ? 1 : record->length);
      if(part->faul == NULL) return ft_fail(error, "out of memory");
      memcpy(part->faul, record->body, record->length);
      part->faul_length = record->length;
      part->has_faul = true;
      return 0;
    case QX_CLI_RECORD_IMAGE:
      return take_image(preview, record, error);
    case QX_CLI_RECORD_END:
      if(qx_cli_preview_feed_waiting_lines(preview, error) != 0) return -1;
      return take_end(preview, record, error);
    case QX_CLI_RECORD_ERROR:
      if(record->length == 0) return ft_fail(error, "scan failed");
      return ft_fail(error, "%.*s", (int)record->length,
                     (const char*)record->body);
  }
  return 0;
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
  for(int32_t crop = 0; crop < QX_CLI_PREVIEW_CROPS; crop++) {
    free_part(&preview->parts[crop]);
  }
  free(preview->lines);
  free(preview->end_text);
  preview->lines = NULL;
  preview->end_text = NULL;
}
