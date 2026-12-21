/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "sc_holder_code.h"

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "ft_endian.h"
#include "ft_holder_code.h"
#include "ft_preview.h"
#include "sc_commands.h"
#include "sc_run.h"

#define RGB16_PIXEL_BYTES 6
#define GREEN_BYTE_OFFSET_IN_PIXEL 2
#define DARK_LINES_BEFORE_WHITE 200

static int64_t lines_without_lead(int64_t lines, uint32_t lead_lines) {
  if(lines <= lead_lines) return 0;
  return lines - lead_lines;
}

static void restore_stock_preview_descriptor(
  uint8_t descriptor_with_lead[SC_SET_WINDOW_DESCRIPTOR_BYTES],
  uint32_t lead_lines) {
  uint32_t drum_steps =
    ft_read_big_endian32(descriptor_with_lead, FT_SET_WINDOW_DRUM_BE32_OFFSET);
  uint32_t lines_with_lead =
    ft_read_big_endian32(descriptor_with_lead, FT_SET_WINDOW_LINES_BE32_OFFSET);
  ft_write_big_endian32(descriptor_with_lead, FT_SET_WINDOW_DRUM_BE32_OFFSET,
                        drum_steps + FT_HOLDER_CODE_PREVIEW_EARLIER_STEPS);
  ft_write_big_endian32(descriptor_with_lead, FT_SET_WINDOW_LINES_BE32_OFFSET,
                        lines_with_lead - lead_lines);
}

static void restore_stock_preview_result(sc_scan_result* result,
                                         uint32_t lead_lines) {
  uint32_t window_lines = ft_read_big_endian32(
    result->descriptor_after_set_window, FT_SET_WINDOW_LINES_BE32_OFFSET);
  bool is_window_set_with_lead = window_lines >= lead_lines;
  if(is_window_set_with_lead) {
    restore_stock_preview_descriptor(result->descriptor_after_set_window,
                                     lead_lines);
  }
  if(result->window_lines > lead_lines) result->window_lines -= lead_lines;
  result->wanted_lines_after_cap =
    lines_without_lead(result->wanted_lines_after_cap, lead_lines);
  result->kept_lines = lines_without_lead(result->kept_lines, lead_lines);
}

static void read_green(sc_holder_code_filter* filter, const uint8_t* line) {
  for(uint32_t pixel = 0; pixel < filter->readable_pixels_per_line; pixel++) {
    filter->line_green[pixel] = (uint16_t)ft_read_little_endian16(
      line + pixel * RGB16_PIXEL_BYTES + GREEN_BYTE_OFFSET_IN_PIXEL);
  }
}

static int32_t begin_scan(void* context, const uint8_t* descriptor,
                          const sc_scan_result* result) {
  sc_holder_code_filter* filter = context;
  if(filter->stock_preview_sinks->scan_begin == NULL) return 0;
  uint8_t stock_descriptor[SC_SET_WINDOW_DESCRIPTOR_BYTES];
  memcpy(stock_descriptor, descriptor, sizeof stock_descriptor);
  restore_stock_preview_descriptor(stock_descriptor, filter->lead_lines);
  sc_scan_result stock_result = *result;
  restore_stock_preview_result(&stock_result, filter->lead_lines);
  stock_result.previewed_holder_id_or_null =
    filter->previewed_holder_id_or_null;
  return filter->stock_preview_sinks->scan_begin(
    filter->stock_preview_sinks->context, stock_descriptor, &stock_result);
}

static void take_faulty_pixels(void* context, const uint8_t* table,
                               uint32_t length) {
  sc_holder_code_filter* filter = context;
  if(filter->stock_preview_sinks->faulty_pixels == NULL) return;
  filter->stock_preview_sinks->faulty_pixels(
    filter->stock_preview_sinks->context, table, length);
}

static int32_t begin_calibration(void* context) {
  sc_holder_code_filter* filter = context;
  if(filter->stock_preview_sinks->calibration_begin == NULL) return 0;
  return filter->stock_preview_sinks->calibration_begin(
    filter->stock_preview_sinks->context);
}

static int32_t take_calibration_line(void* context, const uint8_t* line,
                                     uint32_t length) {
  sc_holder_code_filter* filter = context;
  uint32_t pixel_count = length / RGB16_PIXEL_BYTES;
  if(filter->calibration_lines_seen == 0)
    filter->readable_pixels_per_line = pixel_count;
  bool is_line_unreadable = pixel_count != filter->readable_pixels_per_line ||
                            pixel_count > FT_PREVIEW_PIXEL_COUNT;
  if(is_line_unreadable) {
    filter->readable_pixels_per_line = 0;
  }
  if(filter->readable_pixels_per_line > 0) {
    read_green(filter, line);
    uint32_t* sums = filter->calibration_lines_seen < DARK_LINES_BEFORE_WHITE
                       ? filter->dark_green_sums
                       : filter->white_green_sums;
    for(uint32_t pixel = 0; pixel < filter->readable_pixels_per_line; pixel++) {
      sums[pixel] += filter->line_green[pixel];
    }
  }
  filter->calibration_lines_seen++;
  if(filter->stock_preview_sinks->calibration_line == NULL) return 0;
  return filter->stock_preview_sinks->calibration_line(
    filter->stock_preview_sinks->context, line, length);
}

static void end_calibration(void* context) {
  sc_holder_code_filter* filter = context;
  uint32_t white_lines =
    filter->calibration_lines_seen > DARK_LINES_BEFORE_WHITE
      ? filter->calibration_lines_seen - DARK_LINES_BEFORE_WHITE
      : 0;
  bool has_dark_and_white_lines =
    filter->calibration_lines_seen > DARK_LINES_BEFORE_WHITE;
  if(has_dark_and_white_lines == false) filter->readable_pixels_per_line = 0;
  for(uint32_t pixel = 0; pixel < filter->readable_pixels_per_line; pixel++) {
    filter->dark_green_means[pixel] =
      (uint16_t)(filter->dark_green_sums[pixel] / DARK_LINES_BEFORE_WHITE);
    filter->white_green_means[pixel] =
      (uint16_t)(filter->white_green_sums[pixel] / white_lines);
  }
  if(filter->stock_preview_sinks->calibration_end == NULL) return;
  filter->stock_preview_sinks->calibration_end(
    filter->stock_preview_sinks->context);
}

static int32_t begin_image(void* context, int64_t lines,
                           uint16_t block_length) {
  sc_holder_code_filter* filter = context;
  if(filter->stock_preview_sinks->image_begin == NULL) return 0;
  return filter->stock_preview_sinks->image_begin(
    filter->stock_preview_sinks->context,
    lines_without_lead(lines, filter->lead_lines), block_length);
}

static int32_t take_image_line(void* context, const uint8_t* line,
                               uint32_t length) {
  sc_holder_code_filter* filter = context;
  int64_t index = filter->image_lines_seen;
  filter->image_lines_seen++;
  bool is_lead_line = index < filter->lead_lines;
  if(is_lead_line == false) {
    if(filter->stock_preview_sinks->image_line == NULL) return 0;
    return filter->stock_preview_sinks->image_line(
      filter->stock_preview_sinks->context, line, length);
  }
  if(filter->readable_pixels_per_line == 0 ||
     length / RGB16_PIXEL_BYTES != filter->readable_pixels_per_line) {
    return 0;
  }
  read_green(filter, line);
  uint16_t code = 0;
  bool found = ft_read_holder_code_line(
    filter->line_green, filter->dark_green_means, filter->white_green_means,
    filter->readable_pixels_per_line, filter->output_ppi_across, &code);
  ft_count_holder_code_line(&filter->lead_line_votes, found, code);
  return 0;
}

static void end_image(void* context, int64_t kept, int64_t wanted,
                      uint16_t block_length) {
  sc_holder_code_filter* filter = context;
  if(filter->stock_preview_sinks->image_end == NULL) return;
  filter->stock_preview_sinks->image_end(
    filter->stock_preview_sinks->context,
    lines_without_lead(kept, filter->lead_lines),
    lines_without_lead(wanted, filter->lead_lines), block_length);
}

void sc_start_holder_code_filter(sc_holder_code_filter* filter,
                                 const sc_scan_sinks* downstream_outliving_scan,
                                 double ppi) {
  memset(filter, 0, sizeof *filter);
  filter->stock_preview_sinks = downstream_outliving_scan;
  filter->output_ppi_across = ppi;
  filter->lead_lines = (uint32_t)ft_get_holder_code_lead_lines(ppi);
  sc_scan_sinks* sinks = &filter->sinks;
  sinks->context = filter;
  sinks->scan_begin = begin_scan;
  sinks->faulty_pixels = take_faulty_pixels;
  sinks->calibration_begin = begin_calibration;
  sinks->calibration_line = take_calibration_line;
  sinks->calibration_end = end_calibration;
  sinks->image_begin = begin_image;
  sinks->image_line = take_image_line;
  sinks->image_end = end_image;
  sinks->hook = downstream_outliving_scan->hook;
}

void sc_start_lead_only_holder_code_filter(sc_holder_code_filter* filter,
                                           double ppi) {
  static const sc_scan_sinks NOTHING_DOWNSTREAM;
  sc_start_holder_code_filter(filter, &NOTHING_DOWNSTREAM, ppi);
}

void sc_finish_holder_code_filter(const sc_holder_code_filter* filter,
                                  sc_scan_result* result) {
  restore_stock_preview_result(result, filter->lead_lines);
  uint16_t code = 0;
  result->holder_code_or_0 = 0;
  result->holder_code_outcome =
    ft_get_holder_code_outcome(&filter->lead_line_votes, &code);
  if(result->holder_code_outcome == FT_HOLDER_CODE_FOUND) {
    result->holder_code_or_0 = code;
  }
}
