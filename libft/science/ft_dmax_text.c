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

/* the longest line read or written */
#define LINE_MAX_LENGTH 256

static const char HEADER[] =
  "# Dmax measured from the calibration lines (libft ft_dmax_cal.h),\n"
  "# one row per optical scale, oldest first:\n"
  "# scale dark_lines white_lines dark_r dark_g dark_b span_r span_g span_b"
  " sigma_r sigma_g sigma_b taken\n";

/* Whether a row's values make sense: what ft_measure_dmax could have
 * measured. */
static bool is_row_sane(const ft_dmax_measure* row) {
  if(isfinite(row->scale_ppi) == false || !(row->scale_ppi > 0)) return false;
  if(row->dark_lines < FT_NOISE_MIN_DARK) return false;
  if(row->white_lines < FT_NOISE_MIN_WHITE) return false;
  for(uint32_t channel = 0; channel < 3; channel++) {
    bool is_dark_sane =
      row->dark[channel] >= 0 && row->dark[channel] < FT_RAW_MAX;
    bool is_span_sane = row->span[channel] >= 1 &&
                        row->dark[channel] + row->span[channel] <= FT_RAW_MAX;
    bool is_sigma_sane = row->sigma[channel] > 0 &&
                         isfinite(row->sigma[channel]);
    if(is_dark_sane == false || is_span_sane == false ||
       is_sigma_sane == false) {
      return false;
    }
  }
  return true;
}

int32_t ft_parse_dmax_table(ft_dmax_table* table, const char* text,
                            size_t text_length, ft_err* error) {
  ft_dmax_table parsed;
  memset(&parsed, 0, sizeof parsed);
  uint32_t line_number = 0;
  uint32_t row_count = 0;
  size_t position = 0;

  while(position < text_length) {
    char line[LINE_MAX_LENGTH];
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
    if(*cursor == '#' || *cursor == '\0') continue;
    if(is_too_long) {
      return ft_fail(error, "dmax file line %u: too long",
                     (unsigned)line_number);
    }

    ft_dmax_measure row;
    memset(&row, 0, sizeof row);
    unsigned dark_lines = 0;
    unsigned white_lines = 0;
    char taken[FT_DMAX_TAKEN_MAX];
    /* %n stores how many characters sscanf used, to check nothing
     * follows the row */
    int used = 0;
    int read = sscanf(cursor,
                      "%lf %u %u %lf %lf %lf %lf %lf %lf %lf %lf %lf %31s %n",
                      &row.scale_ppi, &dark_lines, &white_lines, &row.dark[0],
                      &row.dark[1], &row.dark[2], &row.span[0], &row.span[1],
                      &row.span[2], &row.sigma[0], &row.sigma[1],
                      &row.sigma[2], taken, &used);
    if(read != 13 || cursor[used] != '\0') {
      return ft_fail(error, "dmax file line %u: expected scale, 2 line "
                     "counts, 9 numbers and a date", (unsigned)line_number);
    }
    row.dark_lines = dark_lines;
    row.white_lines = white_lines;
    if(is_row_sane(&row) == false) {
      return ft_fail(error, "dmax file line %u: values out of range",
                     (unsigned)line_number);
    }
    if(row_count == FT_DMAX_TABLE_MAX) {
      return ft_fail(error, "dmax file: more than %d rows",
                     FT_DMAX_TABLE_MAX);
    }
    row_count++;
    if(strcmp(taken, "-") != 0) memcpy(row.taken, taken, sizeof row.taken);
    for(uint32_t channel = 0; channel < 3; channel++) {
      row.dmax[channel] = log10(row.span[channel] / row.sigma[channel]);
    }
    ft_put_dmax_measure(&parsed, &row);
  }
  *table = parsed;
  return 0;
}

size_t ft_format_dmax_table(const ft_dmax_table* table, char* text,
                            size_t capacity) {
  ft_text_buffer buffer = {.text = text, .capacity = capacity, .length = 0};
  if(capacity > 0) text[0] = '\0';
  ft_append_text(&buffer, HEADER);
  for(uint32_t index = 0; index < table->count; index++) {
    const ft_dmax_measure* row = &table->rows[index];
    char line[LINE_MAX_LENGTH];
    snprintf(line, sizeof line,
             "%g %u %u %.2f %.2f %.2f %.2f %.2f %.2f %.3f %.3f %.3f %s\n",
             row->scale_ppi, (unsigned)row->dark_lines,
             (unsigned)row->white_lines, row->dark[0], row->dark[1],
             row->dark[2], row->span[0], row->span[1], row->span[2],
             row->sigma[0], row->sigma[1], row->sigma[2],
             row->taken[0] != '\0' ? row->taken : "-");
    ft_append_text(&buffer, line);
  }
  return buffer.length;
}
