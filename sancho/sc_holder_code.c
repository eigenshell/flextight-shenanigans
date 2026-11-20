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

/* bytes per pixel in a line: red, green, blue, 16 bits each, low byte
 * first; green is the second */
#define PIXEL_BYTES 6
#define GREEN_OFFSET 2
/* the calibration's dark lines come first, then the white ones */
#define DARK_LINES 200

/* The lines the lead adds, without the lead: never below 0. */
static int64_t remove_lead(int64_t lines) {
  if(lines <= FT_HOLDER_CODE_LEAD_LINES) return 0;
  return lines - FT_HOLDER_CODE_LEAD_LINES;
}

/* The descriptor as the stock preview has it: the drum position and
 * lines ft_extend_preview_for_holder_code moved, back. */
static void restore_descriptor(uint8_t descriptor[SC_WINDOW_LENGTH]) {
  uint32_t drum_steps =
    ft_read_big_endian32(descriptor, FT_DESCRIPTOR_DRUM_OFFSET);
  uint32_t lines = ft_read_big_endian32(descriptor, FT_DESCRIPTOR_LINES_OFFSET);
  ft_write_big_endian32(descriptor, FT_DESCRIPTOR_DRUM_OFFSET,
                        drum_steps + FT_HOLDER_CODE_DRUM_STEPS);
  /* safe: the extended window has the lead lines on top */
  ft_write_big_endian32(descriptor, FT_DESCRIPTOR_LINES_OFFSET,
                        lines - FT_HOLDER_CODE_LEAD_LINES);
}

/* The scan's geometry without the lead. A window the scan never set
 * (zeroed: it failed before the SetWindow) has no lead to take off. */
static void restore_result(sc_scan_result* result) {
  uint32_t window_lines =
    ft_read_big_endian32(result->window, FT_DESCRIPTOR_LINES_OFFSET);
  if(window_lines >= FT_HOLDER_CODE_LEAD_LINES) {
    restore_descriptor(result->window);
  }
  if(result->window_lines > FT_HOLDER_CODE_LEAD_LINES) {
    result->window_lines -= FT_HOLDER_CODE_LEAD_LINES;
  }
  result->wanted_lines = remove_lead(result->wanted_lines);
  result->kept_lines = remove_lead(result->kept_lines);
}

/* Copies a line's green into filter->green. */
static void read_green(sc_holder_code_filter* filter, const uint8_t* line) {
  for(uint32_t pixel = 0; pixel < filter->pixel_count; pixel++) {
    filter->green[pixel] = (uint16_t)ft_read_little_endian16(
      line + pixel * PIXEL_BYTES + GREEN_OFFSET);
  }
}

static int32_t begin_scan(void* context, const uint8_t* descriptor,
                          const sc_scan_result* result) {
  sc_holder_code_filter* filter = context;
  if(filter->downstream->scan_begin == NULL) return 0;
  uint8_t stock_descriptor[SC_WINDOW_LENGTH];
  memcpy(stock_descriptor, descriptor, sizeof stock_descriptor);
  restore_descriptor(stock_descriptor);
  sc_scan_result stock_result = *result;
  restore_result(&stock_result);
  return filter->downstream->scan_begin(filter->downstream->context,
                                        stock_descriptor, &stock_result);
}

static void take_faulty_pixels(void* context, const uint8_t* table,
                               uint32_t length) {
  sc_holder_code_filter* filter = context;
  if(filter->downstream->faulty_pixels == NULL) return;
  filter->downstream->faulty_pixels(filter->downstream->context, table, length);
}

static int32_t begin_calibration(void* context) {
  sc_holder_code_filter* filter = context;
  if(filter->downstream->calibration_begin == NULL) return 0;
  return filter->downstream->calibration_begin(filter->downstream->context);
}

/* Adds the line's green to the dark or the white sums, then passes it
 * on. */
static int32_t take_calibration_line(void* context, const uint8_t* line,
                                     uint32_t length) {
  sc_holder_code_filter* filter = context;
  uint32_t pixel_count = length / PIXEL_BYTES;
  if(filter->calibration_lines == 0) filter->pixel_count = pixel_count;
  /* a line of another width, or wider than the buffers: not read */
  if(pixel_count != filter->pixel_count ||
     pixel_count > FT_PREVIEW_PIXEL_COUNT) {
    filter->pixel_count = 0;
  }
  if(filter->pixel_count > 0) {
    read_green(filter, line);
    uint32_t* sums = filter->calibration_lines < DARK_LINES
                       ? filter->dark_sums
                       : filter->white_sums;
    for(uint32_t pixel = 0; pixel < filter->pixel_count; pixel++) {
      sums[pixel] += filter->green[pixel];
    }
  }
  filter->calibration_lines++;
  if(filter->downstream->calibration_line == NULL) return 0;
  return filter->downstream->calibration_line(filter->downstream->context, line,
                                              length);
}

static void end_calibration(void* context) {
  sc_holder_code_filter* filter = context;
  if(filter->downstream->calibration_end == NULL) return;
  filter->downstream->calibration_end(filter->downstream->context);
}

/* The calibration's means, then the caller's step. */
static int32_t finish_calibration(void* context) {
  sc_holder_code_filter* filter = context;
  uint32_t white_lines = filter->calibration_lines > DARK_LINES
                           ? filter->calibration_lines - DARK_LINES
                           : 0;
  /* without both kinds of line nothing can be classified */
  if(filter->calibration_lines <= DARK_LINES) filter->pixel_count = 0;
  for(uint32_t pixel = 0; pixel < filter->pixel_count; pixel++) {
    filter->dark[pixel] = (uint16_t)(filter->dark_sums[pixel] / DARK_LINES);
    filter->white[pixel] = (uint16_t)(filter->white_sums[pixel] / white_lines);
  }
  if(filter->downstream->calibration_done == NULL) return 0;
  return filter->downstream->calibration_done(filter->downstream->context);
}

static int32_t begin_image(void* context, int64_t lines,
                           uint16_t block_length) {
  sc_holder_code_filter* filter = context;
  if(filter->downstream->image_begin == NULL) return 0;
  return filter->downstream->image_begin(filter->downstream->context,
                                         remove_lead(lines), block_length);
}

/* A lead line is read for the code and kept back; every later line goes
 * on. */
static int32_t take_image_line(void* context, const uint8_t* line,
                               uint32_t length) {
  sc_holder_code_filter* filter = context;
  int64_t index = filter->image_lines;
  filter->image_lines++;
  if(index >= FT_HOLDER_CODE_LEAD_LINES) {
    if(filter->downstream->image_line == NULL) return 0;
    return filter->downstream->image_line(filter->downstream->context, line,
                                          length);
  }
  if(filter->pixel_count == 0 || length / PIXEL_BYTES != filter->pixel_count) {
    return 0;
  }
  read_green(filter, line);
  uint16_t code = 0;
  bool found =
    ft_read_holder_code_line(filter->green, filter->dark, filter->white,
                             filter->pixel_count, filter->ppi, &code);
  ft_count_holder_code_line(&filter->votes, found, code);
  return 0;
}

static void end_image(void* context, int64_t kept, int64_t wanted,
                      uint16_t block_length) {
  sc_holder_code_filter* filter = context;
  if(filter->downstream->image_end == NULL) return;
  filter->downstream->image_end(filter->downstream->context, remove_lead(kept),
                                remove_lead(wanted), block_length);
}

static void report_image(void* context, int64_t kept, int64_t total,
                         bool failed, bool is_full_line) {
  sc_holder_code_filter* filter = context;
  filter->downstream->report(filter->downstream->report_context, kept, total,
                             failed, is_full_line);
}

static void report_calibration(void* context, int64_t kept, int64_t total,
                               bool failed, bool is_full_line) {
  sc_holder_code_filter* filter = context;
  filter->downstream->calibration_report(filter->downstream->report_context,
                                         kept, total, failed, is_full_line);
}

void sc_start_holder_code_filter(sc_holder_code_filter* filter,
                                 const sc_scan_sinks* downstream, double ppi) {
  memset(filter, 0, sizeof *filter);
  filter->downstream = downstream;
  filter->ppi = ppi;
  sc_scan_sinks* sinks = &filter->sinks;
  sinks->context = filter;
  sinks->report_context = filter;
  sinks->scan_begin = begin_scan;
  sinks->faulty_pixels = take_faulty_pixels;
  sinks->calibration_begin = begin_calibration;
  sinks->calibration_line = take_calibration_line;
  sinks->calibration_end = end_calibration;
  sinks->calibration_done = finish_calibration;
  sinks->image_begin = begin_image;
  sinks->image_line = take_image_line;
  sinks->image_end = end_image;
  /* the reports are optional: NULL stays NULL */
  if(downstream->report != NULL) sinks->report = report_image;
  if(downstream->calibration_report != NULL) {
    sinks->calibration_report = report_calibration;
  }
  sinks->probe = downstream->probe;
}

void sc_finish_holder_code_filter(const sc_holder_code_filter* filter,
                                  sc_scan_result* result) {
  restore_result(result);
  uint16_t code = 0;
  result->holder_code = 0;
  result->holder_code_outcome =
    ft_get_holder_code_outcome(&filter->votes, &code);
  if(result->holder_code_outcome == FT_HOLDER_CODE_FOUND) {
    result->holder_code = code;
  }
}
