/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ft_calib.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ft_geom.h"
#include "ft_noise_model.h"

#define MIN_LINES_PER_REFERENCE 10
#define MIN_SPAN_DN 1
#define CHANNEL_MARKER_PIXEL 100
#define CHANNEL_MARKER_VALUE "0"
#define FAULTY_PIXEL_VALUE "+999"
#define NO_CHANNEL_YET -1

int32_t ft_split_calibration(const uint16_t* calibration_raw, uint32_t lines,
                             uint32_t pixels, float* dark_reference_out,
                             float* white_reference_out, ft_err* error) {
  if(lines < 1 || pixels < 1) {
    return ft_fail(error, "calibration: bad dimensions");
  }
  size_t values_per_line = (size_t)pixels * 3;
  uint8_t* levels = malloc(lines);
  float* scratch = malloc(lines * sizeof *scratch);
  double* dark_sums = calloc(values_per_line, sizeof *dark_sums);
  double* white_sums = calloc(values_per_line, sizeof *white_sums);
  int32_t result = 0;

  if(levels == NULL ||
     scratch == NULL ||
     dark_sums == NULL ||
     white_sums == NULL) {
    result = ft_fail(error, "calibration: out of memory");
    goto cleanup;
  }
  ft_classify_calibration_lines(calibration_raw, lines, pixels, scratch,
                                levels);

  uint32_t dark_count = 0;
  uint32_t white_count = 0;
  for(size_t line = 0; line < lines; line++) {
    double* sums = NULL;
    switch((ft_calibration_line)levels[line]) {
      case FT_CALIBRATION_DARK:
        sums = dark_sums;
        dark_count++;
        break;
      case FT_CALIBRATION_WHITE:
        sums = white_sums;
        white_count++;
        break;
      case FT_CALIBRATION_NEITHER:
        break;
    }
    if(sums == NULL) continue;
    for(size_t index = 0; index < values_per_line; index++) {
      sums[index] += calibration_raw[line * values_per_line + index];
    }
  }
  if(dark_count < MIN_LINES_PER_REFERENCE ||
     white_count < MIN_LINES_PER_REFERENCE) {
    result = ft_fail(error, "calibration: %u dark / %u white lines",
                     (unsigned)dark_count, (unsigned)white_count);
    goto cleanup;
  }
  for(size_t index = 0; index < values_per_line; index++) {
    dark_reference_out[index] = (float)(dark_sums[index] / dark_count);
    white_reference_out[index] = (float)(white_sums[index] / white_count);
  }

cleanup:
  free(levels);
  free(scratch);
  free(dark_sums);
  free(white_sums);
  return result;
}

static size_t difference_sum_at(size_t half, size_t pixel, size_t pixels) {
  return (half * 2) * pixels + pixel;
}

static size_t squared_difference_sum_at(size_t half, size_t pixel,
                                        size_t pixels) {
  return (half * 2 + 1) * pixels + pixel;
}

static double unbiased_variance(double sum, double squares, double count) {
  return (squares - sum * sum / count) / (count - 1);
}

int32_t ft_measure_neighbour_difference_noise(
  const uint16_t* calibration, uint32_t lines, uint32_t pixels,
  uint32_t channel, const float* dark, const float* white, float* dark_pairs,
  float* white_pairs, ft_err* error) {
  if(channel > 2)
    return ft_fail(error, "calibration: no channel %u", (unsigned)channel);
  size_t values_per_line = (size_t)pixels * 3;
  double* pair_sums = calloc((size_t)pixels * 4, sizeof *pair_sums);
  double* inverse_spans = malloc((size_t)pixels * sizeof *inverse_spans);
  size_t lines_at_least_1 = lines > 0 ? lines : 1;
  uint8_t* levels = malloc(lines_at_least_1);
  float* scratch = malloc(lines_at_least_1 * sizeof *scratch);
  int32_t result = -1;

  if(pair_sums == NULL ||
     inverse_spans == NULL ||
     levels == NULL ||
     scratch == NULL) {
    ft_fail(error, "calibration: out of memory");
    goto cleanup;
  }
  for(size_t pixel = 0; pixel < pixels; pixel++) {
    size_t at = pixel * 3 + channel;
    double span = white[at] - dark[at];
    inverse_spans[pixel] = 1.0 / (span < MIN_SPAN_DN ? MIN_SPAN_DN : span);
  }
  ft_classify_calibration_lines(calibration, lines, pixels, scratch, levels);

  uint32_t counts[2] = {0, 0};
  for(size_t line = 0; line < lines; line++) {
    size_t half;
    switch((ft_calibration_line)levels[line]) {
      case FT_CALIBRATION_DARK:
        half = FT_CALIBRATION_DARK;
        break;
      case FT_CALIBRATION_WHITE:
        half = FT_CALIBRATION_WHITE;
        break;
      case FT_CALIBRATION_NEITHER:
      default:
        continue;
    }
    counts[half]++;
    const uint16_t* values = calibration + line * values_per_line;
    for(size_t pixel = 0; pixel + 1 < pixels; pixel++) {
      size_t value_index = pixel * 3 + channel;
      size_t next_pixel_value_index = value_index + 3;
      double difference =
        values[next_pixel_value_index] * inverse_spans[pixel + 1] -
        values[value_index] * inverse_spans[pixel];
      pair_sums[difference_sum_at(half, pixel, pixels)] += difference;
      pair_sums[squared_difference_sum_at(half, pixel, pixels)] +=
        difference * difference;
    }
  }
  if(counts[0] < MIN_LINES_PER_REFERENCE ||
     counts[1] < MIN_LINES_PER_REFERENCE) {
    ft_fail(error, "calibration: %u dark / %u white lines", (unsigned)counts[0],
            (unsigned)counts[1]);
    goto cleanup;
  }
  for(size_t pixel = 0; pixel < pixels; pixel++) {
    float* out[2] = {dark_pairs, white_pairs};
    for(size_t half = 0; half < 2; half++) {
      double n = counts[half];
      double sum = pair_sums[difference_sum_at(half, pixel, pixels)];
      double squares =
        pair_sums[squared_difference_sum_at(half, pixel, pixels)];
      double variance = unbiased_variance(sum, squares, n);
      out[half][pixel] =
        pixel + 1 < pixels && variance > 0 ? (float)variance : 0.0f;
    }
  }
  result = 0;

cleanup:
  free(pair_sums);
  free(inverse_spans);
  free(levels);
  free(scratch);
  return result;
}

void ft_apply_flat_field(const uint16_t* raw, uint32_t lines, uint32_t pixels,
                         const float* dark_reference,
                         const float* white_reference,
                         float* transmittance_out) {
  size_t values_per_line = (size_t)pixels * 3;
  for(size_t line = 0; line < lines; line++) {
    for(size_t index = 0; index < values_per_line; index++) {
      size_t at = line * values_per_line + index;
      float span = white_reference[index] - dark_reference[index];
      if(span < MIN_SPAN_DN) span = MIN_SPAN_DN;
      float value = (raw[at] - dark_reference[index]) / span;
      if(value < 0) value = 0;
      if(value > 1) value = 1;
      transmittance_out[at] = value;
    }
  }
}

static size_t copy_line_cut_to_fit(const char* text, size_t text_length,
                                   size_t* position, char* line,
                                   size_t line_capacity) {
  size_t line_length = 0;
  while(*position < text_length &&
        text[*position] != '\n' &&
        text[*position] != '\r' &&
        text[*position] != '\0') {
    if(line_length < line_capacity - 1) {
      line[line_length] = text[*position];
      line_length++;
    }
    (*position)++;
  }
  (*position)++;
  line[line_length] = '\0';
  return line_length;
}

uint32_t ft_parse_faulty_pixels(const char* faul_pixs_text,
                                size_t text_length_bytes,
                                ft_faulty_pixels* faulty_out) {
  int32_t channel = NO_CHANNEL_YET;
  bool is_header = true;
  size_t position = 0;
  uint32_t* count = faulty_out->count_per_channel;
  count[0] = 0;
  count[1] = 0;
  count[2] = 0;

  while(position < text_length_bytes) {
    char line[64];
    copy_line_cut_to_fit(faul_pixs_text, text_length_bytes, &position, line,
                         sizeof line);
    if(is_header) {
      is_header = false;
      continue;
    }

    long pixel;
    char value[16];
    if(sscanf(line, " %ld %15s", &pixel, value) != 2) continue;
    if(pixel == CHANNEL_MARKER_PIXEL &&
       strcmp(value, CHANNEL_MARKER_VALUE) == 0) {
      channel++;
      continue;
    }
    bool is_faulty =
      channel >= 0 && channel < 3 && strcmp(value, FAULTY_PIXEL_VALUE) == 0;
    if(is_faulty && count[channel] < FT_FAULTY_PIXELS_PER_CHANNEL_MAX) {
      faulty_out->ccd_pixels[channel][count[channel]] = (int32_t)pixel;
      count[channel]++;
    }
  }
  return count[0] + count[1] + count[2];
}

static int64_t divide_rounding_toward_minus_infinity(int64_t numerator,
                                                     int64_t denominator) {
  if(numerator >= 0) return numerator / denominator;
  return -((-numerator + denominator - 1) / denominator);
}

int32_t ft_repair_faulty_pixels(float* transmittance_in_place, uint32_t lines,
                                uint32_t pixels, const ft_faulty_pixels* faulty,
                                int32_t window_first_output_pixel,
                                uint32_t bin) {
  if(bin < 1 || pixels < 1) return -1;
  uint8_t* is_output_pixel_faulty = malloc(pixels);
  if(is_output_pixel_faulty == NULL) return -1;

  for(uint32_t channel = 0; channel < 3; channel++) {
    memset(is_output_pixel_faulty, 0, pixels);
    for(uint32_t index = 0; index < faulty->count_per_channel[channel];
        index++) {
      int64_t from_first = faulty->ccd_pixels[channel][index] -
                           (int64_t)FT_CCD_PIXEL_AT_WINDOW_X_0;
      int64_t output_pixel =
        divide_rounding_toward_minus_infinity(from_first, bin) -
        window_first_output_pixel;
      if(output_pixel >= 0 && output_pixel < pixels) {
        is_output_pixel_faulty[output_pixel] = 1;
      }
    }

    for(int64_t pixel = 0; pixel < pixels; pixel++) {
      if(is_output_pixel_faulty[pixel] == 0) continue;
      int64_t nearest_good_left = pixel - 1;
      int64_t nearest_good_right = pixel + 1;
      while(nearest_good_left >= 0 &&
            is_output_pixel_faulty[nearest_good_left] == 1) {
        nearest_good_left--;
      }
      while(nearest_good_right < pixels &&
            is_output_pixel_faulty[nearest_good_right] == 1) {
        nearest_good_right++;
      }
      bool has_left = nearest_good_left >= 0;
      bool has_right = nearest_good_right < pixels;
      if(has_left == false && has_right == false) continue;

      for(size_t line = 0; line < lines; line++) {
        float* row = transmittance_in_place + line * pixels * 3;
        float value;
        if(has_left == false) {
          value = row[nearest_good_right * 3 + channel];
        } else if(has_right == false) {
          value = row[nearest_good_left * 3 + channel];
        } else {
          float weight = (float)(pixel - nearest_good_left) /
                         (nearest_good_right - nearest_good_left);
          value = (1 - weight) * row[nearest_good_left * 3 + channel] +
                  weight * row[nearest_good_right * 3 + channel];
        }
        row[pixel * 3 + channel] = value;
      }
    }
  }
  free(is_output_pixel_faulty);
  return 0;
}

uint32_t ft_align_rgb_rows(float* transmittance, uint32_t lines,
                           uint32_t pixels, uint32_t row_spacing_lines) {
  size_t values_per_line = (size_t)pixels * 3;
  if(row_spacing_lines == 0 || lines <= 2 * row_spacing_lines) return lines;
  uint32_t aligned_lines = lines - 2 * row_spacing_lines;
  for(size_t line = 0; line < aligned_lines; line++) {
    float* out = transmittance + line * values_per_line;
    const float* red_source =
      transmittance + (line + 2 * row_spacing_lines) * values_per_line;
    const float* green_source =
      transmittance + (line + row_spacing_lines) * values_per_line;
    for(size_t pixel = 0; pixel < pixels; pixel++) {
      out[pixel * 3 + 0] = red_source[pixel * 3 + 0];
      out[pixel * 3 + 1] = green_source[pixel * 3 + 1];
    }
  }
  return aligned_lines;
}
