/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ft_dmax_text.h"

#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "ft_noise_model.h"
#include "ft_text.h"

#define LONGEST_LINE_BYTES 256
#define CLIPPING_WHITE_MARK "# clipping white "

static const char HEADER[] =
  "# Dmax measured from the calibration lines (libft ft_dmax_cal.h),\n"
  "# one row per optical scale, oldest first:\n"
  "# scale dark_lines white_lines dark_r dark_g dark_b span_r span_g span_b"
  " sigma_r sigma_g sigma_b taken\n";

static bool could_ft_measure_dmax_have_measured(const ft_dmax_measure* row) {
  if(ft_is_positive_and_finite(row->optical_scale_ppi) == false) return false;
  if(row->dark_lines < FT_NOISE_MIN_DARK_LINES) return false;
  if(row->white_lines < FT_NOISE_MIN_WHITE_LINES) return false;
  for(uint32_t channel = 0; channel < 3; channel++) {
    bool is_dark_sane = row->mean_dark_dn[channel] >= 0 &&
                        row->mean_dark_dn[channel] < FT_ADC_RAW_MAX;
    bool is_span_sane =
      row->mean_white_minus_dark_dn[channel] >= 1 &&
      row->mean_dark_dn[channel] + row->mean_white_minus_dark_dn[channel] <=
        FT_ADC_RAW_MAX;
    bool is_sigma_sane = row->read_noise_sigma_dn[channel] > 0 &&
                         isfinite(row->read_noise_sigma_dn[channel]);
    if(is_dark_sane == false ||
       is_span_sane == false ||
       is_sigma_sane == false) {
      return false;
    }
  }
  return true;
}

static void take_clipping_white(const char* comment, ft_clipping_white* white) {
  size_t mark_length = strlen(CLIPPING_WHITE_MARK);
  if(strncmp(comment, CLIPPING_WHITE_MARK, mark_length) != 0) return;
  ft_clipping_white read;
  memset(&read, 0, sizeof read);
  const char* at =
    ft_after_number_or_null(comment + mark_length, &read.dn_or_0);
  if(at != NULL) at = ft_after_number_or_null(at, &read.dn_or_0_for_that_strip);
  if(at == NULL) return;
  char rest_of_line[LONGEST_LINE_BYTES];
  snprintf(rest_of_line, sizeof rest_of_line, "%s", at);
  const char* strip = ft_trim(rest_of_line);
  size_t strip_length = strlen(strip);
  if(strip_length == 0 || strip_length >= sizeof read.learned_on_strip) return;
  memcpy(read.learned_on_strip, strip, strip_length);
  if(read.dn_or_0 >= 0 &&
     isfinite(read.dn_or_0) &&
     read.dn_or_0_for_that_strip >= 0 &&
     isfinite(read.dn_or_0_for_that_strip))
    *white = read;
}

int32_t ft_parse_dmax_table(ft_dmax_table* table_replaced_or_untouched,
                            const char* dmax_txt, size_t text_length,
                            ft_err* error) {
  const char* text = dmax_txt;
  ft_dmax_table parsed;
  memset(&parsed, 0, sizeof parsed);
  uint32_t line_number = 0;
  uint32_t row_count = 0;
  size_t position = 0;

  while(position < text_length) {
    char line[LONGEST_LINE_BYTES];
    const char* line_start = text + position;
    const char* newline = memchr(line_start, '\n', text_length - position);
    size_t line_length =
      newline != NULL ? (size_t)(newline - line_start) : text_length - position;
    position += line_length + (newline != NULL ? 1 : 0);
    line_number++;

    bool is_too_long = line_length >= sizeof line - 1;
    size_t copy_length = is_too_long ? sizeof line - 1 : line_length;
    memcpy(line, line_start, copy_length);
    line[copy_length] = '\0';
    const char* cursor = line;
    while(ft_is_space(*cursor)) cursor++;
    if(*cursor == '#') take_clipping_white(cursor, &parsed.clipping_white);
    if(*cursor == '#' || *cursor == '\0') continue;
    if(is_too_long) {
      return ft_fail(error, "dmax file line %u: too long",
                     (unsigned)line_number);
    }

    ft_dmax_measure row;
    memset(&row, 0, sizeof row);
    unsigned dark_lines = 0;
    unsigned white_lines = 0;
    char taken[FT_DMAX_TAKEN_TEXT_BYTES];
    const char* at = ft_after_number_or_null(cursor, &row.optical_scale_ppi);
    if(at != NULL) at = ft_after_unsigned_or_null(at, &dark_lines);
    if(at != NULL) at = ft_after_unsigned_or_null(at, &white_lines);
    double* numbers[] = {
      &row.mean_dark_dn[0],
      &row.mean_dark_dn[1],
      &row.mean_dark_dn[2],
      &row.mean_white_minus_dark_dn[0],
      &row.mean_white_minus_dark_dn[1],
      &row.mean_white_minus_dark_dn[2],
      &row.read_noise_sigma_dn[0],
      &row.read_noise_sigma_dn[1],
      &row.read_noise_sigma_dn[2],
    };
    for(size_t n = 0; n < sizeof numbers / sizeof numbers[0] && at != NULL; n++)
      at = ft_after_number_or_null(at, numbers[n]);
    if(at != NULL) at = ft_after_word_or_null(at, taken, sizeof taken);
    if(!ft_is_the_end(at)) {
      return ft_fail(error,
                     "dmax file line %u: expected scale, 2 line "
                     "counts, 9 numbers and a date",
                     (unsigned)line_number);
    }
    row.dark_lines = dark_lines;
    row.white_lines = white_lines;
    if(could_ft_measure_dmax_have_measured(&row) == false) {
      return ft_fail(error, "dmax file line %u: values out of range",
                     (unsigned)line_number);
    }
    if(row_count == FT_DMAX_TABLE_ROWS_MAX) {
      return ft_fail(error, "dmax file: more than %d rows",
                     FT_DMAX_TABLE_ROWS_MAX);
    }
    row_count++;
    if(strcmp(taken, "-") != 0)
      memcpy(row.taken_text_or_empty, taken, sizeof row.taken_text_or_empty);
    for(uint32_t channel = 0; channel < 3; channel++) {
      row.dmax[channel] = log10(row.mean_white_minus_dark_dn[channel] /
                                row.read_noise_sigma_dn[channel]);
    }
    ft_put_dmax_measure(&parsed, &row);
  }
  *table_replaced_or_untouched = parsed;
  return 0;
}

size_t ft_format_dmax_table(const ft_dmax_table* table, char* dmax_txt_out,
                            size_t capacity) {
  char* text = dmax_txt_out;
  ft_text_buffer buffer = {.text = text, .capacity = capacity, .length = 0};
  if(capacity > 0) text[0] = '\0';
  ft_append_text(&buffer, HEADER);
  for(uint32_t index = 0; index < table->count; index++) {
    const ft_dmax_measure* row = &table->rows[index];
    char line[LONGEST_LINE_BYTES];
    snprintf(
      line, sizeof line,
      "%g %u %u %.2f %.2f %.2f %.2f %.2f %.2f %.3f %.3f %.3f %s\n",
      row->optical_scale_ppi, (unsigned)row->dark_lines,
      (unsigned)row->white_lines, row->mean_dark_dn[0], row->mean_dark_dn[1],
      row->mean_dark_dn[2], row->mean_white_minus_dark_dn[0],
      row->mean_white_minus_dark_dn[1], row->mean_white_minus_dark_dn[2],
      row->read_noise_sigma_dn[0], row->read_noise_sigma_dn[1],
      row->read_noise_sigma_dn[2],
      row->taken_text_or_empty[0] != '\0' ? row->taken_text_or_empty : "-");
    ft_append_text(&buffer, line);
  }
  const ft_clipping_white* white = &table->clipping_white;
  if(white->dn_or_0 > 0 || white->dn_or_0_for_that_strip > 0) {
    char line[LONGEST_LINE_BYTES];
    snprintf(line, sizeof line, CLIPPING_WHITE_MARK "%.0f %.0f %s\n",
             white->dn_or_0, white->dn_or_0_for_that_strip,
             white->learned_on_strip);
    ft_append_text(&buffer, line);
  }
  return buffer.length;
}
