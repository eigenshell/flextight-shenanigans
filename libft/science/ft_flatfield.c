/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ft_flatfield.h"

#include <string.h>

#include "ft_endian.h"
#include "ft_geom.h"

#define SAMPLE_MAX_DN 65535.0f
#define MIN_SPAN_DN 1.0f
#define CHANNEL_MARKER_PIXEL 100
#define CHANNEL_MARKER_VALUE "0"
#define FAULTY_PIXEL_VALUE "+999"
#define NO_CHANNEL_YET -1
#define FARTHEST_FAULTY_PIXEL_BOUND 100000000

static bool is_bin_ok(uint32_t bin) {
  return bin == 1 || bin == 2 || bin == 3 || bin == 4 || bin == 6 || bin == 12;
}

static bool is_geometry_ok(uint32_t pixels, uint32_t bin) {
  return pixels > 0 &&
         pixels <= FT_FLATFIELD_WINDOW_PIXELS_MAX &&
         is_bin_ok(bin);
}

size_t ft_flatfield_core_bytes(uint32_t pixels, uint32_t bin) {
  if(is_geometry_ok(pixels, bin) == false) return 0;
  size_t values = (size_t)pixels * 3;
  size_t dark_and_gain_bytes = values * sizeof(float) * 2;
  size_t line_bytes = values * sizeof(uint16_t);
  return dark_and_gain_bytes + line_bytes;
}

size_t ft_flatfield_ring_bytes(uint32_t pixels, uint32_t bin) {
  if(is_geometry_ok(pixels, bin) == false) return 0;
  size_t row_spacing_lines = FT_CCD_ROW_SPACING_LINES_AT_BIN_1 / bin;
  size_t blue_and_green_rows = 2 * row_spacing_lines + row_spacing_lines;
  return blue_and_green_rows * pixels * sizeof(uint16_t);
}

static void zero_calibration_sums(ft_flatfield* flatfield) {
  size_t sums_bytes = (size_t)flatfield->values_per_line * sizeof(float);
  memset(flatfield->dark_sums, 0, sums_bytes);
  memset(flatfield->white_sums, 0, sums_bytes);
}

int32_t ft_flatfield_init(ft_flatfield* flatfield, void* core,
                          size_t core_bytes, void* ring, size_t ring_bytes,
                          uint32_t pixels, uint32_t bin, int32_t first_pixel,
                          ft_err* error) {
  if(is_geometry_ok(pixels, bin) == false) {
    ft_fail(error, "flatfield: bad geometry (%u px, bin %u)", (unsigned)pixels,
            (unsigned)bin);
    return -1;
  }
  size_t core_needed = ft_flatfield_core_bytes(pixels, bin);
  size_t ring_needed = ft_flatfield_ring_bytes(pixels, bin);
  if(core == NULL ||
     ring == NULL ||
     core_bytes < core_needed ||
     ring_bytes < ring_needed) {
    ft_fail(error, "flatfield: %lu + %lu B needed, %lu + %lu given",
            (unsigned long)core_needed, (unsigned long)ring_needed,
            (unsigned long)(core == NULL ? 0 : core_bytes),
            (unsigned long)(ring == NULL ? 0 : ring_bytes));
    return -1;
  }
  memset(flatfield, 0, sizeof *flatfield);
  flatfield->pixels = pixels;
  flatfield->bin = bin;
  flatfield->row_spacing_lines = FT_CCD_ROW_SPACING_LINES_AT_BIN_1 / bin;
  flatfield->window_first_pixel = first_pixel;
  flatfield->values_per_line = pixels * 3;
  uint8_t* at = core;
  flatfield->dark_sums = (float*)(void*)at;
  at += (size_t)flatfield->values_per_line * 4;
  flatfield->white_sums = (float*)(void*)at;
  at += (size_t)flatfield->values_per_line * 4;
  flatfield->held_line = (uint16_t*)(void*)at;
  flatfield->blue_ring = ring;
  flatfield->green_ring =
    flatfield->blue_ring + (size_t)2 * flatfield->row_spacing_lines * pixels;
  zero_calibration_sums(flatfield);
  return 0;
}

static void classify_held_line_and_add_to_its_sums(ft_flatfield* flatfield,
                                                   uint32_t index) {
  uint64_t sum = flatfield->calibration_line_sums[index];
  uint64_t range = flatfield->highest_line_sum - flatfield->lowest_line_sum;
  uint64_t floor = 50ull *
                   FT_FLATFIELD_DARK_BAND_FLOOR_DN_PER_VALUE *
                   flatfield->values_per_line;
  uint64_t dark_band = range > floor ? range : floor;
  ft_flatfield_line_class class = FT_FLATFIELD_LINE_NEITHER;
  if(range > floor && 50 * (flatfield->highest_line_sum - sum) < range) {
    class = FT_FLATFIELD_LINE_WHITE;
  }
  if(50 * (sum - flatfield->lowest_line_sum) < dark_band) {
    class = FT_FLATFIELD_LINE_DARK;
  }
  flatfield->calibration_line_classes[index] = (uint8_t)class;
  float* sums = NULL;
  switch(class) {
    case FT_FLATFIELD_LINE_DARK:
      sums = flatfield->dark_sums;
      flatfield->dark_count++;
      break;
    case FT_FLATFIELD_LINE_WHITE:
      sums = flatfield->white_sums;
      flatfield->white_count++;
      break;
    case FT_FLATFIELD_LINE_NEITHER:
      break;
  }
  if(sums == NULL) return;
  for(uint32_t i = 0; i < flatfield->values_per_line; i++) {
    sums[i] += (float)flatfield->held_line[i];
  }
}

int32_t ft_flatfield_calibration_line(ft_flatfield* flatfield,
                                      const uint8_t* line_le16,
                                      uint32_t length_bytes, ft_err* error) {
  if(flatfield->is_ready) {
    ft_fail(error, "calibration: already done");
    return -1;
  }
  if(length_bytes != flatfield->values_per_line * 2) {
    ft_fail(error, "calibration: a %u B line, not %u", (unsigned)length_bytes,
            (unsigned)(flatfield->values_per_line * 2));
    return -1;
  }
  uint32_t index = flatfield->calibration_lines_seen;
  if(index == FT_FLATFIELD_CALIBRATION_LINES_MAX) {
    ft_fail(error, "calibration: over %d lines",
            FT_FLATFIELD_CALIBRATION_LINES_MAX);
    return -1;
  }
  uint64_t sum = 0;
  for(uint32_t i = 0; i < flatfield->values_per_line; i++) {
    sum += ft_read_little_endian16(line_le16 + 2 * i);
  }
  flatfield->calibration_line_sums[index] = sum;
  if(index == 0 || sum < flatfield->lowest_line_sum) {
    flatfield->lowest_line_sum = sum;
  }
  if(index == 0 || sum > flatfield->highest_line_sum) {
    flatfield->highest_line_sum = sum;
  }
  if(index > 0) classify_held_line_and_add_to_its_sums(flatfield, index - 1);
  for(uint32_t i = 0; i < flatfield->values_per_line; i++) {
    flatfield->held_line[i] =
      (uint16_t)ft_read_little_endian16(line_le16 + 2 * i);
  }
  flatfield->calibration_lines_seen++;
  return 0;
}

int32_t ft_flatfield_calibration_done(ft_flatfield* flatfield, ft_err* error) {
  if(flatfield->is_ready) {
    ft_fail(error, "calibration: already done");
    return -1;
  }
  if(flatfield->calibration_lines_seen > 0) {
    classify_held_line_and_add_to_its_sums(
      flatfield, flatfield->calibration_lines_seen - 1);
  }
  if(flatfield->dark_count < FT_FLATFIELD_MIN_LINES_PER_REFERENCE ||
     flatfield->white_count < FT_FLATFIELD_MIN_LINES_PER_REFERENCE) {
    ft_fail(error, "calibration: %u dark / %u white lines",
            (unsigned)flatfield->dark_count, (unsigned)flatfield->white_count);
    return -1;
  }
  flatfield->dark = flatfield->dark_sums;
  flatfield->gain = flatfield->white_sums;
  flatfield->corrected_line = flatfield->held_line;
  for(uint32_t i = 0; i < flatfield->values_per_line; i++) {
    float dark = flatfield->dark_sums[i] / (float)flatfield->dark_count;
    float span =
      flatfield->white_sums[i] / (float)flatfield->white_count - dark;
    if(span < MIN_SPAN_DN) span = MIN_SPAN_DN;
    flatfield->dark[i] = dark;
    flatfield->gain[i] = SAMPLE_MAX_DN / span;
  }
  flatfield->dark_sums = NULL;
  flatfield->white_sums = NULL;
  flatfield->held_line = NULL;
  flatfield->is_ready = true;
  return 0;
}

static int64_t divide_rounding_down(int64_t numerator, int64_t denominator) {
  if(numerator >= 0) return numerator / denominator;
  return -((-numerator + denominator - 1) / denominator);
}

static bool is_bit(const uint8_t* bits, int32_t index) {
  return (bits[index >> 3] >> (index & 7)) & 1;
}

static void plan_channel_repairs(ft_flatfield* flatfield, uint32_t channel) {
  uint8_t bad_pixel_bitmap[(FT_FLATFIELD_WINDOW_PIXELS_MAX + 7) / 8];
  int32_t pixels = (int32_t)flatfield->pixels;
  memset(bad_pixel_bitmap, 0, sizeof bad_pixel_bitmap);
  for(uint32_t i = 0; i < flatfield->faulty_count[channel]; i++) {
    int64_t from_first = flatfield->faulty_ccd_pixels[channel][i] -
                         (int64_t)FT_CCD_PIXEL_AT_WINDOW_X_0;
    int64_t pixel = divide_rounding_down(from_first, flatfield->bin) -
                    flatfield->window_first_pixel;
    if(pixel >= 0 && pixel < pixels) {
      bad_pixel_bitmap[pixel >> 3] |= (uint8_t)(1u << (pixel & 7));
    }
  }
  flatfield->repair_count[channel] = 0;
  for(int32_t pixel = 0;
      pixel < pixels && flatfield->repair_count[channel] <
                          FT_FLATFIELD_FAULTY_PIXELS_PER_CHANNEL_MAX;
      pixel++) {
    if(is_bit(bad_pixel_bitmap, pixel) == false) continue;
    int32_t left = pixel - 1;
    int32_t right = pixel + 1;
    while(left >= 0 && is_bit(bad_pixel_bitmap, left)) left--;
    while(right < pixels && is_bit(bad_pixel_bitmap, right)) right++;
    if(right >= pixels) right = FT_FLATFIELD_NO_NEIGHBOUR;
    if(left < 0 && right < 0) continue;
    ft_flatfield_repair* repair =
      &flatfield->repairs[channel][flatfield->repair_count[channel]];
    repair->output_pixel = pixel;
    repair->left_good_pixel = left;
    repair->right_good_pixel = right;
    flatfield->repair_count[channel]++;
  }
}

static bool read_number_and_word(const char* line, long* number,
                                 char word[16]) {
  const char* at = line;
  while(*at == ' ' || *at == '\t') at++;
  bool is_negative = *at == '-';
  if(*at == '-' || *at == '+') at++;
  if(*at < '0' || *at > '9') return false;
  long value = 0;
  while(*at >= '0' && *at <= '9') {
    if(value < FARTHEST_FAULTY_PIXEL_BOUND) value = value * 10 + (*at - '0');
    at++;
  }
  *number = is_negative ? -value : value;
  while(*at == ' ' || *at == '\t') at++;
  size_t length = 0;
  while(
    at[length] != 0 && at[length] != ' ' && at[length] != '\t' && length < 15) {
    word[length] = at[length];
    length++;
  }
  word[length] = 0;
  return length > 0;
}

static void copy_line_cut_to_fit(const uint8_t* table, uint32_t length,
                                 uint32_t* position, char* line,
                                 size_t line_capacity) {
  size_t line_length = 0;
  while(*position < length &&
        table[*position] != '\n' &&
        table[*position] != '\r' &&
        table[*position] != 0) {
    if(line_length < line_capacity - 1) {
      line[line_length++] = (char)table[*position];
    }
    (*position)++;
  }
  (*position)++;
  line[line_length] = 0;
}

uint32_t ft_flatfield_faulty_pixels(ft_flatfield* flatfield,
                                    const uint8_t* faul_pixs_text,
                                    uint32_t length_bytes) {
  int32_t channel = NO_CHANNEL_YET;
  bool is_header = true;
  uint32_t position = 0;
  memset(flatfield->faulty_count, 0, sizeof flatfield->faulty_count);
  while(position < length_bytes) {
    char line[64];
    copy_line_cut_to_fit(faul_pixs_text, length_bytes, &position, line,
                         sizeof line);
    if(is_header) {
      is_header = false;
      continue;
    }
    long pixel;
    char word[16];
    if(read_number_and_word(line, &pixel, word) == false) continue;
    if(pixel == CHANNEL_MARKER_PIXEL &&
       strcmp(word, CHANNEL_MARKER_VALUE) == 0) {
      channel++;
      continue;
    }
    bool is_faulty =
      channel >= 0 && channel < 3 && strcmp(word, FAULTY_PIXEL_VALUE) == 0;
    if(is_faulty && flatfield->faulty_count[channel] <
                      FT_FLATFIELD_FAULTY_PIXELS_PER_CHANNEL_MAX) {
      flatfield
        ->faulty_ccd_pixels[channel][flatfield->faulty_count[channel]++] =
        (int32_t)pixel;
    }
  }
  for(uint32_t c = 0; c < 3; c++) plan_channel_repairs(flatfield, c);
  return flatfield->faulty_count[0] +
         flatfield->faulty_count[1] +
         flatfield->faulty_count[2];
}

static uint16_t round_to_clamped_u16_sample(float value) {
  if(value <= 0) return 0;
  if(value >= SAMPLE_MAX_DN) return 65535;
  return (uint16_t)(value + 0.5f);
}

static void repair_line_in_u16(ft_flatfield* flatfield, uint16_t* out) {
  for(uint32_t c = 0; c < 3; c++) {
    for(uint32_t r = 0; r < flatfield->repair_count[c]; r++) {
      const ft_flatfield_repair* repair = &flatfield->repairs[c][r];
      float value;
      if(repair->left_good_pixel < 0) {
        value = out[repair->right_good_pixel * 3 + c];
      } else if(repair->right_good_pixel < 0) {
        value = out[repair->left_good_pixel * 3 + c];
      } else {
        float weight =
          (float)(repair->output_pixel - repair->left_good_pixel) /
          (float)(repair->right_good_pixel - repair->left_good_pixel);
        value = (1 - weight) * out[repair->left_good_pixel * 3 + c] +
                weight * out[repair->right_good_pixel * 3 + c];
      }
      out[repair->output_pixel * 3 + c] = round_to_clamped_u16_sample(value);
    }
  }
}

static void swap_green_and_blue_through_their_rings(ft_flatfield* flatfield,
                                                    uint16_t* out,
                                                    uint64_t index) {
  uint32_t k = flatfield->row_spacing_lines;
  uint16_t* green =
    flatfield->green_ring + (size_t)(index % k) * flatfield->pixels;
  uint16_t* blue =
    flatfield->blue_ring + (size_t)(index % (2 * k)) * flatfield->pixels;
  for(uint32_t p = 0; p < flatfield->pixels; p++) {
    uint16_t held = green[p];
    green[p] = out[p * 3 + 1];
    out[p * 3 + 1] = held;
    held = blue[p];
    blue[p] = out[p * 3 + 2];
    out[p * 3 + 2] = held;
  }
}

int32_t ft_flatfield_image_line(ft_flatfield* flatfield,
                                const uint8_t* line_le16, uint32_t length_bytes,
                                ft_err* error) {
  if(flatfield->is_ready == false) {
    ft_fail(error, "image: no calibration");
    return -1;
  }
  if(length_bytes != flatfield->values_per_line * 2) {
    ft_fail(error, "image: a %u B line, not %u", (unsigned)length_bytes,
            (unsigned)(flatfield->values_per_line * 2));
    return -1;
  }
  uint16_t* out = flatfield->corrected_line;
  for(uint32_t i = 0; i < flatfield->values_per_line; i++) {
    float raw = (float)ft_read_little_endian16(line_le16 + 2 * i);
    out[i] = round_to_clamped_u16_sample((raw - flatfield->dark[i]) *
                                         flatfield->gain[i]);
  }
  repair_line_in_u16(flatfield, out);
  uint64_t index = flatfield->image_lines_corrected++;
  uint32_t k = flatfield->row_spacing_lines;
  swap_green_and_blue_through_their_rings(flatfield, out, index);
  return index >= 2 * (uint64_t)k ? 1 : 0;
}
