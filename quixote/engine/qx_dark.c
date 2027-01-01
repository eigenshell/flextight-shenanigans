/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qx_dark.h"

#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include "ft_line_period.h"
#include "qx_meta.h"

#define BYTES_PER_PIXEL 6
#define OUT_OF_MEMORY "dark levels: out of memory"

static bool is_binned(const qx_dark_calibration* calibration) {
  return qx_meta_whole_number_or_minus1(calibration->part_header,
                                        calibration->part_header_bytes,
                                        "bin") != 1;
}

static int32_t measure(const qx_dark_calibration* calibration,
                       ft_dark_lines* lines, ft_err* error) {
  const char* header = calibration->part_header;
  size_t header_bytes = calibration->part_header_bytes;
  int64_t pixels = qx_meta_whole_number_or_minus1(header, header_bytes, "px");
  int64_t first_pixel =
    qx_meta_whole_number_or_minus1(header, header_bytes, "x");
  if(pixels < 1 ||
     pixels > FT_CCD_PIXELS_READ ||
     first_pixel < 0 ||
     first_pixel > FT_CCD_PIXELS_READ ||
     calibration->samples_bytes % ((size_t)pixels * BYTES_PER_PIXEL) != 0) {
    return ft_fail(error, "dark levels: the calibration does not fit its part");
  }
  ft_dark_workspace* workspace = malloc(sizeof *workspace);
  if(workspace == NULL) return ft_fail(error, OUT_OF_MEMORY);
  size_t line_count =
    calibration->samples_bytes / ((size_t)pixels * BYTES_PER_PIXEL);
  int32_t measured = ft_measure_dark_lines(
    lines, workspace, calibration->samples, (uint32_t)line_count,
    (uint32_t)pixels, (uint32_t)first_pixel, error);
  free(workspace);
  return measured;
}

static void append_measured(qx_dark_collector* collector,
                            qx_dark_measured* measured) {
  qx_dark_measured** end = &collector->oldest_or_null;
  while(*end != NULL) end = &(*end)->next;
  *end = measured;
  collector->count++;
}

int32_t qx_dark_collect(qx_dark_collector* collector,
                        const qx_dark_calibration* calibration, ft_err* error) {
  if(is_binned(calibration)) return 0;
  qx_dark_measured* measured = calloc(1, sizeof *measured);
  if(measured == NULL) return ft_fail(error, OUT_OF_MEMORY);
  ft_dark_lines* lines = &measured->lines;
  if(measure(calibration, lines, error) != 0) {
    free(measured);
    return -1;
  }
  const char* header = calibration->part_header;
  size_t header_bytes = calibration->part_header_bytes;
  int64_t crop = qx_meta_whole_number_or_minus1(header, header_bytes, "crop");
  lines->scan.boot = calibration->boot;
  lines->scan.task = calibration->task;
  lines->day_since_1970_or_0 = calibration->day_since_1970_or_0;
  lines->scan.crop_or_0_for_the_window = crop > 0 ? (uint32_t)crop : 0;
  lines->is_stock_line_time =
    qx_meta_whole_number_or_minus1(header, header_bytes, "line_period") ==
    FT_LINE_PERIOD_BYTE_STOCK;
  ft_parse_scanners_own_faulty_pixels(calibration->faulty_table,
                                      calibration->faulty_table_bytes,
                                      &lines->scanners_own);
  ft_parse_faulty_pixels(calibration->faulty_table,
                         calibration->faulty_table_bytes,
                         &lines->repaired_in_the_scan);
  append_measured(collector, measured);
  return 0;
}

void qx_dark_forget_oldest(qx_dark_collector* collector, uint32_t count) {
  for(uint32_t forgotten = 0;
      forgotten < count && collector->oldest_or_null != NULL; forgotten++) {
    qx_dark_measured* oldest = collector->oldest_or_null;
    collector->oldest_or_null = oldest->next;
    collector->count--;
    free(oldest);
  }
}

typedef struct kept_state {
  ft_dark_history history;
  ft_dark_workspace workspace;
  ft_faulty_list list;
  bool is_list_of_another_scanner;
  char history_of_another_or_empty[FT_SCANNER_ID_BYTES + 1];
  uint8_t bytes[FT_DARK_HISTORY_BYTES_MAX];
} kept_state;

static kept_state* read_kept_state_or_null(const qx_dark_stored* stored,
                                           ft_err* error) {
  kept_state* kept = calloc(1, sizeof *kept);
  if(kept == NULL) {
    ft_fail(error, OUT_OF_MEMORY);
    return NULL;
  }
  const char* connected = stored->connected_scanner_id_or_empty;
  if(ft_parse_faulty_list(stored->faulty_list, stored->faulty_list_bytes,
                          &kept->list, error) != 0) {
    free(kept);
    return NULL;
  }
  kept->is_list_of_another_scanner =
    ft_is_faulty_list_of_another_scanner(&kept->list, connected);
  bool is_ignored_by_another =
    kept->list.scanner_id_or_empty[0] != '\0' &&
    connected[0] != '\0' &&
    strcmp(kept->list.scanner_id_or_empty, connected) != 0;
  if(is_ignored_by_another) kept->list.ignored.count = 0;
  ft_err damaged;
  if(ft_read_dark_history(&kept->history, stored->history,
                          stored->history_bytes, &damaged) != 0) {
    ft_begin_dark_history(&kept->history, connected);
    return kept;
  }
  const char* owner = kept->history.scanner_id_or_zeros;
  if(connected[0] != '\0' && strcmp(owner, connected) != 0) {
    memcpy(kept->history_of_another_or_empty, owner,
           sizeof kept->history_of_another_or_empty);
    ft_begin_dark_history(&kept->history, connected);
  }
  return kept;
}

static int32_t fold_every_calibration(const qx_dark_collector* collector,
                                      kept_state* kept, qx_out* out,
                                      ft_err* error) {
  bool is_changed = false;
  for(const qx_dark_measured* measured = collector->oldest_or_null;
      measured != NULL; measured = measured->next) {
    if(ft_remember_dark_lines(&kept->history, &measured->lines,
                              &kept->workspace, &kept->list)) {
      is_changed = true;
    }
  }
  if(is_changed == false) return 0;
  size_t length = 0;
  if(ft_write_dark_history(&kept->history, kept->bytes, &length, error) != 0) {
    return -1;
  }
  return qx_out_append_bytes(out, kept->bytes, length, error);
}

int32_t qx_dark_fold_into_history(const qx_dark_collector* collector,
                                  const qx_dark_stored* stored, qx_out* out,
                                  ft_err* error) {
  qx_out_clear(out);
  if(stored->connected_scanner_id_or_empty[0] == '\0') return 0;
  kept_state* kept = read_kept_state_or_null(stored, error);
  if(kept == NULL) return -1;
  int32_t folded = 0;
  if(kept->is_list_of_another_scanner == false) {
    folded = fold_every_calibration(collector, kept, out, error);
  }
  free(kept);
  return folded;
}

static int32_t begin_pixel(qx_out* json, bool is_first, int32_t ccd_pixel,
                           uint8_t channel_bits, ft_err* error) {
  return qx_out_append_format(
    json, error, "%s{\"pixel\":%d,\"channels\":\"%s%s%s\"", is_first ? "" : ",",
    (int)ccd_pixel, (channel_bits & FT_DEFECT_RED) != 0 ? "r" : "",
    (channel_bits & FT_DEFECT_GREEN) != 0 ? "g" : "",
    (channel_bits & FT_DEFECT_BLUE) != 0 ? "b" : "");
}

static int32_t write_pixel(qx_out* json, bool is_first, int32_t ccd_pixel,
                           uint8_t channel_bits, ft_err* error) {
  if(begin_pixel(json, is_first, ccd_pixel, channel_bits, error) != 0) {
    return -1;
  }
  return qx_out_append_format(json, error, "}");
}

static int32_t write_suggested(qx_out* json,
                               const ft_suggested_pixels* suggested,
                               ft_err* error) {
  if(qx_out_append_format(json, error, ",\"suggested\":[") != 0) return -1;
  for(uint32_t index = 0; index < suggested->count; index++) {
    const ft_suggested_pixel* pixel = &suggested->pixels[index];
    if(begin_pixel(json, index == 0, pixel->ccd_pixel, pixel->channel_bits,
                   error) != 0 ||
       qx_out_append_format(
         json, error, ",\"jumps\":%u,\"largest\":%u,\"day\":%u}",
         (unsigned)pixel->jumps, (unsigned)pixel->largest_jump,
         (unsigned)pixel->last_day_since_1970_or_0) != 0) {
      return -1;
    }
  }
  return qx_out_append_format(json, error, "]");
}

static int32_t write_pixels(qx_out* json, const char* key,
                            const ft_defects* pixels, ft_err* error) {
  if(qx_out_append_format(json, error, ",\"%s\":[", key) != 0) return -1;
  bool is_first = true;
  for(uint32_t index = 0; index < pixels->count; index++) {
    int32_t ccd_pixel = pixels->ccd_pixel[index];
    uint8_t channel_bits = 0;
    bool is_written_already = false;
    for(uint32_t other = 0; other < pixels->count; other++) {
      if(pixels->ccd_pixel[other] != ccd_pixel) continue;
      if(other < index) is_written_already = true;
      channel_bits |= pixels->channel_bits[other];
    }
    if(is_written_already) continue;
    if(write_pixel(json, is_first, ccd_pixel, channel_bits, error) != 0) {
      return -1;
    }
    is_first = false;
  }
  return qx_out_append_format(json, error, "]");
}

static uint8_t get_channels_in_the_table(const ft_faulty_pixels* table,
                                         int32_t ccd_pixel) {
  uint8_t bits = 0;
  for(uint32_t channel = 0; channel < FT_DARK_CHANNELS; channel++) {
    for(uint32_t index = 0; index < table->count_per_channel[channel];
        index++) {
      if(table->ccd_pixels[channel][index] == ccd_pixel) {
        bits |= (uint8_t)(1u << channel);
      }
    }
  }
  return bits;
}

static bool is_next_pixel_found(const ft_faulty_pixels* table,
                                int32_t* ccd_pixel) {
  int32_t next = INT32_MAX;
  for(uint32_t channel = 0; channel < FT_DARK_CHANNELS; channel++) {
    for(uint32_t index = 0; index < table->count_per_channel[channel];
        index++) {
      int32_t candidate = table->ccd_pixels[channel][index];
      if(candidate > *ccd_pixel && candidate < next) next = candidate;
    }
  }
  *ccd_pixel = next;
  return next != INT32_MAX;
}

static int32_t write_the_scanners_own(qx_out* json,
                                      const ft_faulty_pixels* table,
                                      ft_err* error) {
  if(qx_out_append_format(json, error, ",\"own\":[") != 0) return -1;
  int32_t ccd_pixel = -1;
  for(bool is_first = true; is_next_pixel_found(table, &ccd_pixel);
      is_first = false) {
    if(write_pixel(json, is_first, ccd_pixel,
                   get_channels_in_the_table(table, ccd_pixel), error) != 0) {
      return -1;
    }
  }
  return qx_out_append_format(json, error, "]");
}

static int32_t write_scanner(qx_out* json, const char* key,
                             const char* id_or_empty, ft_err* error) {
  if(id_or_empty[0] == '\0') {
    return qx_out_append_format(json, error, "\"%s\":null", key);
  }
  if(qx_out_append_format(json, error, "\"%s\":", key) != 0) return -1;
  return qx_out_append_json_string(json, id_or_empty, error);
}

static int32_t write_state(const qx_dark_stored* stored, const kept_state* kept,
                           qx_out* json, ft_err* error) {
  ft_suggested_pixels suggested;
  suggested.count = 0;
  if(kept->is_list_of_another_scanner == false) {
    ft_suggest_faulty_pixels(&kept->history, &kept->list, &suggested);
  }
  if(qx_out_append_format(json, error, "{") != 0 ||
     write_scanner(json, "scanner", stored->connected_scanner_id_or_empty,
                   error) != 0 ||
     qx_out_append_format(json, error, ",") != 0 ||
     write_scanner(
       json, "list_of_another",
       kept->is_list_of_another_scanner ? kept->list.scanner_id_or_empty : "",
       error) != 0 ||
     qx_out_append_format(json, error, ",") != 0 ||
     write_scanner(json, "history_of_another",
                   kept->history_of_another_or_empty, error) != 0 ||
     write_pixels(json, "added", &kept->list.added, error) != 0 ||
     write_the_scanners_own(json, &kept->history.scanners_own, error) != 0 ||
     write_suggested(json, &suggested, error) != 0) {
    return -1;
  }
  return qx_out_append_format(json, error, "}");
}

int32_t qx_dark_write_setup_state(const qx_dark_stored* stored, qx_out* json,
                                  ft_err* error) {
  qx_out_clear(json);
  kept_state* kept = read_kept_state_or_null(stored, error);
  if(kept == NULL) return -1;
  int32_t written = write_state(stored, kept, json, error);
  free(kept);
  return written;
}

int32_t qx_dark_change_list(const qx_dark_stored* stored,
                            const ft_faulty_list_change* change, qx_out* text,
                            ft_err* error) {
  qx_out_clear(text);
  ft_faulty_list_text* changed = malloc(sizeof *changed);
  if(changed == NULL) return ft_fail(error, OUT_OF_MEMORY);
  int32_t result = ft_change_faulty_list(
    stored->faulty_list, stored->faulty_list_bytes,
    stored->connected_scanner_id_or_empty, change, changed, error);
  if(result == 0) {
    result = qx_out_append_bytes(text, changed->text, changed->length, error);
  }
  free(changed);
  return result;
}
