/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qx_cli_part.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define NO_CROP (-1)
#define SAMPLE_BYTES 2
#define COMPANDED_BITS 8
#define LINEAR_BITS 16
#define FIRST_BUFFER_BYTES 65536
#define SECONDS_PER_DAY 86400
#define WHY_A_SCAN_FAILS_WITHOUT_A_WORD "scan failed"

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

static void free_part(qx_cli_part* part) {
  free(part->header);
  free(part->cal);
  free(part->faul);
  memset(part, 0, sizeof *part);
}

const qx_cli_part* qx_cli_parts_calibration_of(const qx_cli_parts* parts,
                                               const qx_cli_part* part) {
  uint32_t from = part->cal_from_crop;
  if(from == 0 || from >= QX_CLI_PART_CROPS) return part;
  return &parts->parts[from];
}

static int32_t read_sample_encoding(qx_cli_parts* parts, qx_cli_part* part,
                                    ft_err* error) {
  uint32_t bits =
    qx_cli_record_header_number_or_0(part->header, part->header_length, "bits");
  char encoding[QX_CLI_RECORD_WORD_BYTES];
  qx_cli_record_header_word(part->header, part->header_length, "encoding",
                            encoding);
  if(bits == COMPANDED_BITS) {
    if(ftw_decode_table(parts->engine, encoding) != 0 ||
       ftw_out_len(parts->engine) != sizeof part->decode_table) {
      return ft_fail(error, "scan data: no decoder for encoding=%s", encoding);
    }
    memcpy(part->decode_table, ftw_out(parts->engine),
           sizeof part->decode_table);
    part->is_companded = true;
    return 0;
  }
  if(bits != 0 && bits != LINEAR_BITS) {
    return ft_fail(error, "scan data: bits=%u", (unsigned)bits);
  }
  return 0;
}

static int32_t take_faul(const qx_cli_parts* parts, qx_cli_part* part,
                         const uint8_t* table_or_null, size_t length,
                         ft_err* error) {
  static const ft_defects NO_MORE = {0};
  const ft_defects* more = parts->more_faulty_pixels_or_null != NULL
                             ? parts->more_faulty_pixels_or_null
                             : &NO_MORE;
  free(part->faul);
  part->faul = malloc(length + FT_FAULTY_TABLE_GROWS_AT_MOST_BYTES);
  if(part->faul == NULL) return ft_fail(error, "out of memory");
  uint32_t left_out =
    ft_add_defects_to_faulty_table((const char*)table_or_null, length, more,
                                   (char*)part->faul, &part->faul_length);
  if(left_out > 0) {
    fprintf(stderr,
            "qx: %u faulty pixels left out: a channel holds %d with the "
            "scanner's own\n",
            (unsigned)left_out, FT_FAULTY_PIXELS_PER_CHANNEL_MAX);
  }
  part->has_faul = true;
  return 0;
}

static int32_t take_header(qx_cli_parts* parts, const qx_cli_record* record,
                           ft_err* error) {
  const char* text = (const char*)record->body;
  uint32_t crop =
    qx_cli_record_header_number_or_0(text, record->length, "crop");
  if(crop >= QX_CLI_PART_CROPS) {
    return ft_fail(error, "scan data: crop=%u", (unsigned)crop);
  }
  qx_cli_part* part = &parts->parts[crop];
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
  parts->current_crop = (int32_t)crop;
  if(parts->more_faulty_pixels_or_null != NULL &&
     take_faul(parts, part, NULL, 0, error) != 0) {
    return -1;
  }
  return read_sample_encoding(parts, part, error);
}

static int32_t find_dark_offsets(qx_cli_parts* parts, qx_cli_part* part,
                                 ft_err* error) {
  const qx_cli_part* calibrated = qx_cli_parts_calibration_of(parts, part);
  if(ftw_dark_offsets(parts->engine, calibrated->cal, calibrated->cal_length,
                      (int)part->samples_per_line) != 0 ||
     ftw_out_len(parts->engine) != sizeof part->dark_offsets) {
    return ft_fail(error, "scan data: dark offsets: %s",
                   ftw_error(parts->engine));
  }
  const uint8_t* offsets = ftw_out(parts->engine);
  for(int32_t channel = 0; channel < FT_COMPANDING_RGB_CHANNELS; channel++) {
    part->dark_offsets[channel] =
      (uint16_t)(offsets[SAMPLE_BYTES * channel] |
                 offsets[SAMPLE_BYTES * channel + 1] << 8);
  }
  part->has_dark_offsets = true;
  return 0;
}

static int32_t take_window_line(qx_cli_parts* parts, const qx_cli_part* part,
                                const qx_cli_record* record, ft_err* error) {
  if(part->is_companded == false) {
    parts->window_line_bytes = record->length;
    return append_bytes(&parts->window_lines, &parts->window_lines_length,
                        &parts->window_lines_capacity, record->body,
                        record->length, error);
  }
  size_t decoded_bytes = (size_t)record->length * SAMPLE_BYTES;
  if(make_room(&parts->window_lines, parts->window_lines_length,
               &parts->window_lines_capacity, decoded_bytes, error) != 0) {
    return -1;
  }
  ft_decode_companded(record->body, record->length, part->decode_table,
                      part->dark_offsets,
                      parts->window_lines + parts->window_lines_length);
  parts->window_lines_length += decoded_bytes;
  parts->window_line_bytes = decoded_bytes;
  return 0;
}

static void check_dark_lines(const qx_cli_parts* parts, qx_cli_part* part) {
  if(parts->is_dark_to_check == false ||
     part->is_dark_checked ||
     part->cal_length == 0) {
    return;
  }
  part->is_dark_checked = true;
  if(ftw_dark_collect(
       parts->engine, (const unsigned short*)(const void*)part->cal,
       part->cal_length, part->header, part->header_length,
       (const char*)part->faul, part->faul_length, (int)parts->boot,
       (int)parts->task_id, (int)(time(NULL) / SECONDS_PER_DAY)) != 0) {
    fprintf(stderr, "qx: dark lines not checked: %s\n",
            ftw_error(parts->engine));
  }
}

static int32_t take_image(qx_cli_parts* parts, const qx_cli_record* record,
                          ft_err* error) {
  if(parts->current_crop == NO_CROP) return 0;
  qx_cli_part* part = &parts->parts[parts->current_crop];
  check_dark_lines(parts, part);
  if(part->is_companded &&
     part->has_dark_offsets == false &&
     find_dark_offsets(parts, part, error) != 0) {
    return -1;
  }
  if(parts->current_crop != parts->lines_crop) return 0;
  return take_window_line(parts, part, record, error);
}

static int32_t take_end(qx_cli_parts* parts, const qx_cli_record* record,
                        ft_err* error) {
  if(qx_cli_record_ends_task_data(record) == false) return 0;
  free(parts->end_text);
  parts->end_text = malloc((size_t)record->length + 1);
  if(parts->end_text == NULL) return ft_fail(error, "out of memory");
  memcpy(parts->end_text, record->body, record->length);
  parts->end_text[record->length] = '\0';
  parts->is_ended = true;
  return 0;
}

static void take_error(qx_cli_parts* parts, const qx_cli_record* record) {
  parts->is_failed = true;
  if(record->length == 0) {
    ft_fail(&parts->failed_why, WHY_A_SCAN_FAILS_WITHOUT_A_WORD);
  } else {
    ft_fail(&parts->failed_why, "%.*s", (int)record->length,
            (const char*)record->body);
  }
}

void qx_cli_parts_begin(qx_cli_parts* parts, ftw* engine) {
  memset(parts, 0, sizeof *parts);
  parts->engine = engine;
  parts->current_crop = NO_CROP;
  parts->lines_crop = QX_CLI_PART_WINDOW_CROP;
}

void qx_cli_parts_repair_too(qx_cli_parts* parts,
                             const ft_defects* more_faulty_pixels_or_null) {
  parts->more_faulty_pixels_or_null = more_faulty_pixels_or_null;
}

void qx_cli_parts_check_dark_lines_of_new_scan(qx_cli_parts* parts,
                                               uint32_t boot,
                                               uint32_t task_id) {
  parts->is_dark_to_check = true;
  parts->boot = boot;
  parts->task_id = task_id;
}

void qx_cli_parts_keep_lines_of(qx_cli_parts* parts, int32_t crop) {
  parts->lines_crop = crop;
}

bool qx_cli_parts_record_needs_lines_fed_first(const qx_cli_record* record) {
  return record->type == QX_CLI_RECORD_HEADER ||
         record->type == QX_CLI_RECORD_END;
}

int32_t qx_cli_parts_take(qx_cli_parts* parts, const qx_cli_record* record,
                          ft_err* error) {
  qx_cli_part* part =
    parts->current_crop == NO_CROP ? NULL : &parts->parts[parts->current_crop];
  switch((qx_cli_record_type)record->type) {
    case QX_CLI_RECORD_HEADER:
      return take_header(parts, record, error);
    case QX_CLI_RECORD_CAL:
      if(part == NULL) return 0;
      return append_bytes(&part->cal, &part->cal_length, &part->cal_capacity,
                          record->body, record->length, error);
    case QX_CLI_RECORD_FAUL:
      if(part == NULL) return 0;
      return take_faul(parts, part, record->body, record->length, error);
    case QX_CLI_RECORD_IMAGE:
      return take_image(parts, record, error);
    case QX_CLI_RECORD_END:
      return take_end(parts, record, error);
    case QX_CLI_RECORD_ERROR:
      take_error(parts, record);
      return 0;
  }
  return 0;
}

const qx_cli_part* qx_cli_parts_window_or_null(const qx_cli_parts* parts) {
  const qx_cli_part* window = &parts->parts[QX_CLI_PART_WINDOW_CROP];
  return window->is_seen ? window : NULL;
}

void qx_cli_parts_forget_window_lines(qx_cli_parts* parts) {
  parts->window_lines_length = 0;
}

void qx_cli_parts_free(qx_cli_parts* parts) {
  for(int32_t crop = 0; crop < QX_CLI_PART_CROPS; crop++) {
    free_part(&parts->parts[crop]);
  }
  free(parts->window_lines);
  free(parts->end_text);
  parts->window_lines = NULL;
  parts->end_text = NULL;
}
