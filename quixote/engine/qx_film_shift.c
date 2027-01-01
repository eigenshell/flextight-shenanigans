/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qx_film_shift.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "ft_geom.h"
#include "ft_scan_request.h"
#include "qx_flat.h"
#include "qx_meta.h"

#define MM_PER_INCH 25.4
#define UM_PER_MM 1000.0
#define LINES_ROUNDING_MAY_MOVE_AN_EDGE 1
#define RGB 3
#define RAW_BYTES_PER_PIXEL 6
#define LINES_FLATTENED_AT_ONCE 32
#define SEARCH_ALONG_MM 4.0
#define SEARCH_ACROSS_PIXELS 10
#define ANOTHER_PLACE_ROWS 12
#define FINE_SIGMA_PIXELS 1
#define COARSE_SIGMA_PIXELS 8
#define SIGMAS_IN_A_KERNEL 4
#define KERNEL_PIXELS_MAX (2 * COARSE_SIGMA_PIXELS * SIGMAS_IN_A_KERNEL + 1)
#define EDGE_ROWS 3
#define EDGE_COLUMNS 6
#define PATCH_ROWS_MIN 24
#define PATCH_COLUMNS_MIN 100
#define TRANSMITTANCE_MIN 1e-3
#define TRANSMITTANCE_MAX 2.0

typedef struct picture {
  float* values;
  int64_t first_row, first_column;
  int64_t rows, columns;
} picture;

typedef struct place {
  int64_t rows_on, columns_on;
} place;

static double get_log_transmittance(double transmittance) {
  if(!(transmittance > TRANSMITTANCE_MIN)) return log(TRANSMITTANCE_MIN);
  return log(transmittance < TRANSMITTANCE_MAX ? transmittance
                                               : TRANSMITTANCE_MAX);
}

static int64_t mirror_into(int64_t at, int64_t count) {
  while(at < 0 || at >= count) at = at < 0 ? -at - 1 : 2 * count - at - 1;
  return at;
}

static void blur_one_way(const float* in, float* out, int64_t count,
                         int64_t stride, const float* kernel, int64_t reach) {
  for(int64_t at = 0; at < count; at++) {
    double sum = 0;
    for(int64_t k = -reach; k <= reach; k++)
      sum += kernel[k + reach] * in[mirror_into(at + k, count) * stride];
    out[at * stride] = (float)sum;
  }
}

static void blur(const picture* in, float* scratch, float* out, int sigma) {
  float kernel[KERNEL_PIXELS_MAX];
  int64_t reach = (int64_t)sigma * SIGMAS_IN_A_KERNEL;
  double total = 0;
  for(int64_t k = -reach; k <= reach; k++)
    total += exp(-(double)(k * k) / (2.0 * sigma * sigma));
  for(int64_t k = -reach; k <= reach; k++)
    kernel[k + reach] =
      (float)(exp(-(double)(k * k) / (2.0 * sigma * sigma)) / total);
  for(int64_t row = 0; row < in->rows; row++)
    blur_one_way(in->values + row * in->columns, scratch + row * in->columns,
                 in->columns, 1, kernel, reach);
  for(int64_t column = 0; column < in->columns; column++)
    blur_one_way(scratch + column, out + column, in->rows, in->columns, kernel,
                 reach);
}

static int32_t keep_only_the_detail(picture* p, ft_err* error) {
  size_t count = (size_t)(p->rows * p->columns);
  float* scratch = malloc(count * sizeof *scratch);
  float* fine = malloc(count * sizeof *fine);
  float* coarse = malloc(count * sizeof *coarse);
  bool is_out_of_memory = scratch == NULL || fine == NULL || coarse == NULL;
  if(is_out_of_memory == false) {
    blur(p, scratch, fine, FINE_SIGMA_PIXELS);
    blur(p, scratch, coarse, COARSE_SIGMA_PIXELS);
    for(size_t at = 0; at < count; at++) p->values[at] = fine[at] - coarse[at];
  }
  free(scratch);
  free(fine);
  free(coarse);
  return is_out_of_memory ? ft_fail(error, "out of memory") : 0;
}

static int32_t cut_from_preview(const qx_strip_view* strip, picture* p,
                                ft_err* error) {
  p->values = malloc((size_t)(p->rows * p->columns) * sizeof *p->values);
  if(p->values == NULL) return ft_fail(error, "out of memory");
  for(int64_t row = 0; row < p->rows; row++) {
    for(int64_t column = 0; column < p->columns; column++) {
      const float* rgb =
        strip->rows + ((p->first_row + row) * strip->pixels_per_line +
                       p->first_column +
                       column) *
                        RGB;
      double sum = 0;
      for(int c = 0; c < RGB; c++) sum += get_log_transmittance(rgb[c]);
      p->values[row * p->columns + column] = (float)(sum / RGB);
    }
  }
  return keep_only_the_detail(p, error);
}

typedef struct scan_grid {
  qx_flat flat;
  double first_line, ppi, mm_per_line_given;
  int64_t lines, row_spacing_lines;
} scan_grid;

static double get_along_mm(const scan_grid* grid, double lines_given) {
  return grid->first_line * MM_PER_INCH / grid->ppi +
         lines_given * grid->mm_per_line_given;
}

static double get_preview_row(const ft_axes* axes, double along_mm) {
  return (along_mm - axes->line_0_centre_along_mm) / axes->mm_per_line;
}

static int64_t get_preview_column(const qx_film_shift_question* question,
                                  const scan_grid* grid, int64_t pixel) {
  int32_t bin = (int32_t)grid->flat.bin;
  double ccd_pixel =
    ft_get_ccd_pixel_from_output(grid->flat.first_pixel, pixel, bin) +
    (bin - 1) / 2.0;
  double across_mm = ft_get_across_mm_from_ccd_pixel(
                       ccd_pixel, grid->ppi * bin, question->ccd_centre_pixel) -
                     ft_get_holder_across_offset_mm(question->holder);
  if(across_mm < question->frame->across_start_mm ||
     across_mm >
       question->frame->across_start_mm + question->frame->across_width_mm)
    return -1;
  const ft_axes* axes = question->strip->axes;
  return llround((across_mm - axes->pixel_0_centre_across_mm) /
                 axes->mm_per_pixel);
}

static void add_to_cells(const scan_grid* grid, const ft_axes* axes,
                         const float* rgb_lines, int64_t first_line,
                         int64_t lines, const int64_t* column_of_pixel,
                         const picture* p, double* sums, uint32_t* counts) {
  double spacing_mm = grid->row_spacing_lines * MM_PER_INCH / grid->ppi;
  for(int64_t line = 0; line < lines; line++) {
    double along_mm = get_along_mm(grid, (double)(first_line + line));
    for(int c = 0; c < RGB; c++) {
      double colour_along_mm = along_mm + (c - 1) * spacing_mm;
      int64_t row =
        llround(get_preview_row(axes, colour_along_mm)) - p->first_row;
      if(row < 0 || row >= p->rows) continue;
      const float* values = rgb_lines + line * grid->flat.pixels_per_line * RGB;
      for(int64_t pixel = 0; pixel < grid->flat.pixels_per_line; pixel++) {
        int64_t column = column_of_pixel[pixel] - p->first_column;
        if(column < 0 || column >= p->columns) continue;
        size_t cell = (size_t)((row * p->columns + column) * RGB + c);
        sums[cell] += values[pixel * RGB + c];
        counts[cell]++;
      }
    }
  }
}

static void find_the_scans_place_in_the_preview(
  const qx_film_shift_question* question, const scan_grid* grid,
  int64_t* column_of_pixel, picture* p) {
  const ft_axes* axes = question->strip->axes;
  double spacing_mm = grid->row_spacing_lines * MM_PER_INCH / grid->ppi;
  double first = get_preview_row(axes, get_along_mm(grid, 0) + spacing_mm);
  double last = get_preview_row(
    axes, get_along_mm(grid, (double)(grid->lines - 1)) - spacing_mm);
  p->first_row = (int64_t)ceil(first);
  p->rows = (int64_t)floor(last) - p->first_row + 1;
  int64_t low = INT64_MAX, high = -1;
  for(int64_t pixel = 0; pixel < grid->flat.pixels_per_line; pixel++) {
    int64_t column = get_preview_column(question, grid, pixel);
    column_of_pixel[pixel] = column;
    if(column < 0) continue;
    if(column < low) low = column;
    if(column > high) high = column;
  }
  p->first_column = low;
  p->columns = high < 0 ? 0 : high - low + 1;
}

static int32_t shrink_the_scan_to_the_preview(
  const qx_film_shift_question* question, const scan_grid* grid, picture* p,
  ft_err* error) {
  const qx_focus_raw_scan* scan = question->first_lines;
  size_t pixels = (size_t)grid->flat.pixels_per_line;
  int32_t status = -1;
  double* sums = NULL;
  uint32_t* counts = NULL;
  float* rgb_lines =
    malloc(LINES_FLATTENED_AT_ONCE * pixels * RGB * sizeof *rgb_lines);
  int64_t* column_of_pixel = malloc(pixels * sizeof *column_of_pixel);
  if(rgb_lines == NULL || column_of_pixel == NULL) goto out;
  find_the_scans_place_in_the_preview(question, grid, column_of_pixel, p);
  if(p->rows < PATCH_ROWS_MIN || p->columns < PATCH_COLUMNS_MIN) {
    status = 0;
    goto out;
  }
  size_t cells = (size_t)(p->rows * p->columns);
  sums = calloc(cells * RGB, sizeof *sums);
  counts = calloc(cells * RGB, sizeof *counts);
  p->values = malloc(cells * sizeof *p->values);
  if(sums == NULL || counts == NULL || p->values == NULL) goto out;
  for(int64_t line = 0; line < grid->lines; line += LINES_FLATTENED_AT_ONCE) {
    int64_t lines = grid->lines - line < LINES_FLATTENED_AT_ONCE
                      ? grid->lines - line
                      : LINES_FLATTENED_AT_ONCE;
    const uint16_t* raw = scan->raw + (size_t)line * pixels * RGB;
    if(qx_flat_flatten_lines(&grid->flat, raw, (size_t)lines, rgb_lines) != 0)
      goto out;
    add_to_cells(grid, question->strip->axes, rgb_lines, line, lines,
                 column_of_pixel, p, sums, counts);
  }
  for(size_t cell = 0; cell < cells; cell++) {
    double sum = 0;
    for(int c = 0; c < RGB; c++) {
      uint32_t count = counts[cell * RGB + c];
      sum += get_log_transmittance(count ? sums[cell * RGB + c] / count : 0);
    }
    p->values[cell] = (float)(sum / RGB);
  }
  status = keep_only_the_detail(p, NULL);
out:
  free(rgb_lines);
  free(column_of_pixel);
  free(sums);
  free(counts);
  return status == 0 ? 0 : ft_fail(error, "out of memory");
}

static double compare_at(const picture* scan, const picture* preview,
                         place moved) {
  double scan_sum = 0, preview_sum = 0, scan_squares = 0, preview_squares = 0;
  double products = 0;
  int64_t rows = scan->rows - 2 * EDGE_ROWS;
  int64_t columns = scan->columns - 2 * EDGE_COLUMNS;
  int64_t row_there =
    scan->first_row + EDGE_ROWS + moved.rows_on - preview->first_row;
  int64_t column_there = scan->first_column +
                         EDGE_COLUMNS +
                         moved.columns_on -
                         preview->first_column;
  bool is_inside = row_there >= 0 &&
                   row_there + rows <= preview->rows &&
                   column_there >= 0 &&
                   column_there + columns <= preview->columns;
  if(is_inside == false) return -1;
  for(int64_t row = 0; row < rows; row++) {
    const float* a =
      scan->values + (row + EDGE_ROWS) * scan->columns + EDGE_COLUMNS;
    const float* b =
      preview->values + (row + row_there) * preview->columns + column_there;
    for(int64_t column = 0; column < columns; column++) {
      scan_sum += a[column];
      preview_sum += b[column];
      scan_squares += a[column] * a[column];
      preview_squares += b[column] * b[column];
      products += a[column] * b[column];
    }
  }
  double count = (double)(rows * columns);
  double spread = (scan_squares - scan_sum * scan_sum / count) *
                  (preview_squares - preview_sum * preview_sum / count);
  if(!(spread > 0)) return -1;
  return (products - scan_sum * preview_sum / count) / sqrt(spread);
}

static double get_best_across(const picture* scan, const picture* preview,
                              int64_t rows_on, int64_t* columns_on) {
  double best = -1;
  for(int64_t on = -SEARCH_ACROSS_PIXELS; on <= SEARCH_ACROSS_PIXELS; on++) {
    double match = compare_at(scan, preview, (place){rows_on, on});
    if(match <= best) continue;
    best = match;
    *columns_on = on;
  }
  return best;
}

static double get_rows_past_the_best(const picture* scan,
                                     const picture* preview, place best,
                                     double match) {
  double before =
    compare_at(scan, preview, (place){best.rows_on - 1, best.columns_on});
  double after =
    compare_at(scan, preview, (place){best.rows_on + 1, best.columns_on});
  double bend = before - 2 * match + after;
  return bend < 0 ? 0.5 * (before - after) / bend : 0;
}

static int32_t find_the_scan_in_the_preview(
  const qx_film_shift_question* question, const picture* scan,
  qx_film_shift* found, ft_err* error) {
  double mm_per_row = question->strip->axes->mm_per_line;
  int64_t middle = -llround(question->last_shift_mm / mm_per_row);
  int64_t reach = (int64_t)ceil(SEARCH_ALONG_MM / mm_per_row);
  int64_t margin = COARSE_SIGMA_PIXELS * SIGMAS_IN_A_KERNEL;
  int64_t low = scan->first_row + middle - reach - margin;
  int64_t high = scan->first_row + scan->rows + middle + reach + margin;
  if(low < 0) low = 0;
  if(high > question->strip->row_count) high = question->strip->row_count;
  if(high - low < scan->rows) return 0;
  picture preview = {NULL, low, 0, high - low,
                     question->strip->pixels_per_line};
  double* match_at_row = malloc((size_t)(2 * reach + 1) * sizeof *match_at_row);
  int32_t status = match_at_row == NULL
                     ? ft_fail(error, "out of memory")
                     : cut_from_preview(question->strip, &preview, error);
  if(status == 0) {
    place best = {middle, 0};
    found->match = found->next_best_match = -1;
    for(int64_t k = 0; k <= 2 * reach; k++) {
      int64_t columns_on = 0;
      int64_t rows_on = middle - reach + k;
      match_at_row[k] = get_best_across(scan, &preview, rows_on, &columns_on);
      if(match_at_row[k] <= found->match) continue;
      found->match = match_at_row[k];
      best = (place){rows_on, columns_on};
    }
    for(int64_t k = 0; k <= 2 * reach; k++) {
      bool is_another_place =
        llabs(middle - reach + k - best.rows_on) > ANOTHER_PLACE_ROWS;
      if(is_another_place && match_at_row[k] > found->next_best_match)
        found->next_best_match = match_at_row[k];
    }
    found->is_measured =
      found->match >= QX_FILM_SHIFT_MATCH_MIN &&
      found->match - found->next_best_match >= QX_FILM_SHIFT_LEAD_MIN;
    if(found->is_measured) {
      double change_mm =
        -(best.rows_on +
          get_rows_past_the_best(scan, &preview, best, found->match)) *
          mm_per_row -
        question->last_shift_mm;
      if(change_mm > QX_FILM_SHIFT_CHANGE_MAX_MM)
        change_mm = QX_FILM_SHIFT_CHANGE_MAX_MM;
      if(change_mm < -QX_FILM_SHIFT_CHANGE_MAX_MM)
        change_mm = -QX_FILM_SHIFT_CHANGE_MAX_MM;
      found->shift_mm = question->last_shift_mm + change_mm;
    }
  }
  free(match_at_row);
  free(preview.values);
  return status;
}

static int32_t read_scan_grid(const qx_film_shift_question* question,
                              scan_grid* grid, ft_err* error) {
  const qx_focus_raw_scan* scan = question->first_lines;
  qx_flat_read_meta(&grid->flat, scan->meta, scan->meta_length);
  grid->ppi = qx_meta_number_or_minus1(scan->meta, scan->meta_length, "ppi");
  grid->first_line =
    qx_meta_number_or_minus1(scan->meta, scan->meta_length, "y");
  if(grid->flat.pixels_per_line < 1 ||
     grid->flat.pixels_per_line > FT_CCD_PIXELS_READ ||
     grid->flat.first_pixel < 0 ||
     grid->flat.bin < 1 ||
     grid->flat.bin > FT_CCD_ROW_SPACING_LINES_AT_BIN_1 ||
     !(grid->ppi > 0) ||
     !(grid->first_line >= 0) ||
     question->scan_lines_per_line_given < 1 ||
     scan->raw == NULL ||
     scan->calibration == NULL)
    return ft_fail(error, "film shift: the scan's lines cannot be read");
  size_t line_bytes = (size_t)grid->flat.pixels_per_line * RAW_BYTES_PER_PIXEL;
  grid->lines = (int64_t)(scan->raw_bytes / line_bytes);
  grid->row_spacing_lines = FT_CCD_ROW_SPACING_LINES_AT_BIN_1 / grid->flat.bin;
  grid->mm_per_line_given =
    question->scan_lines_per_line_given * MM_PER_INCH / grid->ppi;
  return qx_flat_begin(&grid->flat, scan->calibration,
                       scan->calibration_bytes / line_bytes, scan->faulty_text,
                       scan->faulty_text_length, error);
}

int32_t qx_film_shift_measure(const qx_film_shift_question* question,
                              qx_film_shift* found, ft_err* error_or_null) {
  scan_grid grid;
  picture scan = {NULL, 0, 0, 0, 0};
  memset(&grid, 0, sizeof grid);
  *found = (qx_film_shift){0, 0, false, question->last_shift_mm};
  if(question->strip->rows == NULL || question->strip->row_count == 0) return 0;
  if(read_scan_grid(question, &grid, error_or_null) != 0) return -1;
  int32_t status =
    shrink_the_scan_to_the_preview(question, &grid, &scan, error_or_null);
  if(status == 0 && scan.values != NULL)
    status =
      find_the_scan_in_the_preview(question, &scan, found, error_or_null);
  free(scan.values);
  qx_flat_free(&grid.flat);
  return status;
}

static double get_shift_inside_the_holder(const ft_job_frame* frame,
                                          const ft_holder* holder,
                                          double shift_mm) {
  double room_before_mm = frame->along_start_mm;
  double room_after_mm =
    holder->end_mm - frame->along_start_mm - frame->along_length_mm;
  if(shift_mm < 0) return fmin(0, fmax(shift_mm, -room_before_mm));
  return fmax(0, fmin(shift_mm, room_after_mm));
}

void qx_film_shift_move_frames(ft_job* job, const ft_holder* holder,
                               double shift_mm) {
  for(uint32_t index = 0; index < job->frame_count; index++) {
    ft_job_frame* frame = &job->frames[index];
    frame->along_start_mm +=
      get_shift_inside_the_holder(frame, holder, shift_mm);
  }
}

static void keep_only_these_frames(ft_job* job, const int* frame_numbers,
                                   int32_t frame_count) {
  for(uint32_t index = 0; index < job->frame_count; index++) {
    ft_job_frame* frame = &job->frames[index];
    frame->is_included = false;
    for(int32_t k = 0; k < frame_count; k++) {
      if((int32_t)frame->number == frame_numbers[k]) frame->is_included = true;
    }
    frame->scan_or_0 = frame->is_included ? 1 : 0;
  }
}

double qx_film_shift_of_a_scan(const ft_job* planned, const ft_holder* holder,
                               const int* frame_numbers, int32_t frame_count,
                               const char* scan_header, size_t header_length) {
  static ft_job scanned;
  ft_crop_request window;
  double ppi = qx_meta_number_or_minus1(scan_header, header_length, "ppi");
  double first_line = qx_meta_number_or_minus1(scan_header, header_length, "y");
  double lines = qx_meta_number_or_minus1(scan_header, header_length, "lines");
  scanned = *planned;
  keep_only_these_frames(&scanned, frame_numbers, frame_count);
  if(!(ppi > 0) ||
     !(first_line >= 0) ||
     !(lines > 0) ||
     ft_make_scan_request(&scanned, holder, 1, FT_DEFAULT_CCD_CENTRE_PIXEL,
                          &window) != 0)
    return 0;
  bool is_start_held_at_the_holder_start =
    first_line == 0 || llround(window.y_mm * UM_PER_MM) == 0;
  double edge_line = first_line;
  double edge_mm = window.y_mm;
  if(is_start_held_at_the_holder_start) {
    edge_line += lines;
    edge_mm += window.h_mm;
  }
  int64_t planned_line =
    ft_get_window_pixels_from_um(llround(edge_mm * UM_PER_MM), llround(ppi));
  if(fabs(edge_line - (double)planned_line) <= LINES_ROUNDING_MAY_MOVE_AN_EDGE)
    return 0;
  return edge_line * MM_PER_INCH / ppi - edge_mm;
}
