/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "sc_flatfield.h"

#include <stdio.h>
#include <string.h>

#include "ft_endian.h"
#include "ft_geom.h"

/* the largest DN value: the gain's numerator */
#define SAMPLE_MAX 65535.0f
/* a reference range below 1 DN counts as 1 (ft_calib's MIN_SPAN) */
#define MIN_SPAN 1.0f
/* the Faul Pixs dump's channel marker: CCD pixel 100 with value 0 */
#define CHANNEL_MARKER_PIXEL 100

static bool is_bin_ok(uint32_t bin) {
  return bin == 1 || bin == 2 || bin == 3 || bin == 4 || bin == 6 || bin == 12;
}

static bool is_geometry_ok(uint32_t pixels, uint32_t bin) {
  return pixels > 0 && pixels <= SC_FLATFIELD_PIXELS_MAX && is_bin_ok(bin);
}

size_t sc_flatfield_core_bytes(uint32_t pixels, uint32_t bin) {
  if(is_geometry_ok(pixels, bin) == false) return 0;
  size_t values = (size_t)pixels * 3;
  /* dark, gain (float), the work line (u16) */
  return values * 4 * 2 + values * 2;
}

size_t sc_flatfield_ring_bytes(uint32_t pixels, uint32_t bin) {
  if(is_geometry_ok(pixels, bin) == false) return 0;
  size_t row_offset = FT_CCD_ROW_SPACING_LINES / bin;
  /* 2k blue + k green rows (u16) */
  return 3 * row_offset * pixels * 2;
}

int32_t sc_flatfield_init(sc_flatfield* flatfield, void* core,
                          size_t core_bytes, void* ring, size_t ring_bytes,
                          uint32_t pixels, uint32_t bin, int32_t first_pixel,
                          char reason[SC_REASON_MAX]) {
  if(is_geometry_ok(pixels, bin) == false) {
    snprintf(reason, SC_REASON_MAX, "flatfield: bad geometry (%u px, bin %u)",
             (unsigned)pixels, (unsigned)bin);
    return -1;
  }
  size_t core_needed = sc_flatfield_core_bytes(pixels, bin);
  size_t ring_needed = sc_flatfield_ring_bytes(pixels, bin);
  if(core == NULL ||
     ring == NULL ||
     core_bytes < core_needed ||
     ring_bytes < ring_needed) {
    snprintf(reason, SC_REASON_MAX,
             "flatfield: %zu + %zu B needed, %zu + %zu given", core_needed,
             ring_needed, core == NULL ? 0 : core_bytes,
             ring == NULL ? 0 : ring_bytes);
    return -1;
  }
  memset(flatfield, 0, sizeof *flatfield);
  flatfield->pixels = pixels;
  flatfield->bin = bin;
  flatfield->row_offset = FT_CCD_ROW_SPACING_LINES / bin;
  flatfield->first_pixel = first_pixel;
  flatfield->values = pixels * 3;
  uint8_t* at = core;
  flatfield->dark = (float*)(void*)at;
  at += (size_t)flatfield->values * 4;
  flatfield->gain = (float*)(void*)at;
  at += (size_t)flatfield->values * 4;
  flatfield->line = (uint16_t*)(void*)at;
  /* the ring: its own region (SRAM or PSRAM, the caller's seam) */
  flatfield->blue_ring = ring;
  flatfield->green_ring =
    flatfield->blue_ring + (size_t)2 * flatfield->row_offset * pixels;
  /* the sums start at 0 */
  memset(flatfield->dark, 0, (size_t)flatfield->values * 4 * 2);
  return 0;
}

/* The held line (in flatfield->line, sum sums[index]) classified against
 * lowest..highest, and added to its sums. */
static void decide(sc_flatfield* flatfield, uint32_t index) {
  uint64_t sum = flatfield->sums[index];
  uint64_t range = flatfield->highest - flatfield->lowest;
  uint64_t floor = 50ull * SC_DARK_FLOOR_DN * flatfield->values;
  uint64_t dark_band = range > floor ? range : floor;
  sc_line_class class = SC_LINE_NEITHER;
  /* white only once the lines span more than the dark floor: until a
   * lit line is seen, a dark line a few DN up is not white */
  if(range > floor && 50 * (flatfield->highest - sum) < range) {
    class = SC_LINE_WHITE;
  }
  /* last: dark wins over white, as ft's */
  if(50 * (sum - flatfield->lowest) < dark_band) class = SC_LINE_DARK;
  flatfield->classes[index] = (uint8_t)class;
  float* sums = NULL;
  switch(class) {
    case SC_LINE_DARK:
      sums = flatfield->dark;
      flatfield->dark_count++;
      break;
    case SC_LINE_WHITE:
      sums = flatfield->gain;
      flatfield->white_count++;
      break;
    case SC_LINE_NEITHER:
      break;
  }
  if(sums == NULL) return;
  for(uint32_t i = 0; i < flatfield->values; i++) {
    sums[i] += (float)flatfield->line[i];
  }
}

int32_t sc_flatfield_calibration_line(sc_flatfield* flatfield,
                                      const uint8_t* line, uint32_t length,
                                      char reason[SC_REASON_MAX]) {
  if(length != flatfield->values * 2) {
    snprintf(reason, SC_REASON_MAX, "calibration: a %u B line, not %u",
             (unsigned)length, (unsigned)(flatfield->values * 2));
    return -1;
  }
  uint32_t index = flatfield->calibration_count;
  if(index == SC_CALIBRATION_LINES_MAX) {
    snprintf(reason, SC_REASON_MAX, "calibration: over %d lines",
             SC_CALIBRATION_LINES_MAX);
    return -1;
  }
  uint64_t sum = 0;
  for(uint32_t i = 0; i < flatfield->values; i++) {
    sum += ft_read_little_endian16(line + 2 * i);
  }
  flatfield->sums[index] = sum;
  if(index == 0 || sum < flatfield->lowest) flatfield->lowest = sum;
  if(index == 0 || sum > flatfield->highest) flatfield->highest = sum;
  /* the line before this one, now that this one is seen */
  if(index > 0) decide(flatfield, index - 1);
  for(uint32_t i = 0; i < flatfield->values; i++) {
    flatfield->line[i] = (uint16_t)ft_read_little_endian16(line + 2 * i);
  }
  flatfield->calibration_count++;
  return 0;
}

int32_t sc_flatfield_calibration_done(sc_flatfield* flatfield,
                                      char reason[SC_REASON_MAX]) {
  if(flatfield->calibration_count > 0) {
    decide(flatfield, flatfield->calibration_count - 1);
  }
  if(flatfield->dark_count < SC_CALIBRATION_MIN_LINES ||
     flatfield->white_count < SC_CALIBRATION_MIN_LINES) {
    snprintf(reason, SC_REASON_MAX, "calibration: %u dark / %u white lines",
             (unsigned)flatfield->dark_count, (unsigned)flatfield->white_count);
    return -1;
  }
  for(uint32_t i = 0; i < flatfield->values; i++) {
    float dark = flatfield->dark[i] / (float)flatfield->dark_count;
    float span = flatfield->gain[i] / (float)flatfield->white_count - dark;
    if(span < MIN_SPAN) span = MIN_SPAN;
    flatfield->dark[i] = dark;
    flatfield->gain[i] = SAMPLE_MAX / span;
  }
  flatfield->is_ready = true;
  return 0;
}

/* Integer division rounding down (ft_calib's divide_rounding_down). */
static int64_t divide_down(int64_t numerator, int64_t denominator) {
  if(numerator >= 0) return numerator / denominator;
  return -((-numerator + denominator - 1) / denominator);
}

static bool is_bit(const uint8_t* bits, int32_t index) {
  return (bits[index >> 3] >> (index & 7)) & 1;
}

/* The repairs of one channel: each faulty CCD pixel's output pixel in
 * this window, with its nearest good neighbours (ft_repair_faulty_pixels'
 * rule). The bad pixels are a bitmap: 1.25 KB of stack at the widest
 * line. */
static void plan_repairs(sc_flatfield* flatfield, uint32_t channel) {
  uint8_t is_bad[(SC_FLATFIELD_PIXELS_MAX + 7) / 8];
  int32_t pixels = (int32_t)flatfield->pixels;
  memset(is_bad, 0, sizeof is_bad);
  for(uint32_t i = 0; i < flatfield->faulty_count[channel]; i++) {
    int64_t from_first =
      flatfield->faulty[channel][i] - (int64_t)FT_CCD_FIRST_PIXEL;
    int64_t pixel =
      divide_down(from_first, flatfield->bin) - flatfield->first_pixel;
    if(pixel >= 0 && pixel < pixels) {
      is_bad[pixel >> 3] |= (uint8_t)(1u << (pixel & 7));
    }
  }
  flatfield->repair_count[channel] = 0;
  for(int32_t pixel = 0; pixel < pixels; pixel++) {
    if(is_bit(is_bad, pixel) == false) continue;
    int32_t left = pixel - 1;
    int32_t right = pixel + 1;
    while(left >= 0 && is_bit(is_bad, left)) left--;
    while(right < pixels && is_bit(is_bad, right)) right++;
    if(right >= pixels) right = -1;
    if(left < 0 && right < 0) continue;
    /* safe: at most SC_FAULTY_MAX bad pixels per channel */
    sc_repair* repair =
      &flatfield->repairs[channel][flatfield->repair_count[channel]];
    repair->pixel = pixel;
    repair->left = left;
    repair->right = right;
    flatfield->repair_count[channel]++;
  }
}

/* One text line's number and word (ft's sscanf " %ld %15s"). false when
 * the line has not both. */
static bool read_entry(const char* line, long* number, char word[16]) {
  const char* at = line;
  while(*at == ' ' || *at == '\t') at++;
  bool is_negative = *at == '-';
  if(*at == '-' || *at == '+') at++;
  if(*at < '0' || *at > '9') return false;
  long value = 0;
  while(*at >= '0' && *at <= '9') {
    /* a longer number stops growing: no faulty pixel is that far out */
    if(value < 100000000) value = value * 10 + (*at - '0');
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

uint32_t sc_flatfield_faulty_pixels(sc_flatfield* flatfield,
                                    const uint8_t* table, uint32_t length) {
  /* the channel the entries belong to; -1 before the first marker */
  int32_t channel = -1;
  bool is_header = true;
  uint32_t position = 0;
  memset(flatfield->faulty_count, 0, sizeof flatfield->faulty_count);
  while(position < length) {
    /* one line; a longer one is cut at 63 characters (ft's) */
    char line[64];
    size_t line_length = 0;
    while(position < length &&
          table[position] != '\n' &&
          table[position] != '\r' &&
          table[position] != 0) {
      if(line_length < sizeof line - 1) {
        line[line_length++] = (char)table[position];
      }
      position++;
    }
    position++;
    line[line_length] = 0;
    if(is_header) {
      is_header = false;
      continue;
    }
    long pixel;
    char word[16];
    if(read_entry(line, &pixel, word) == false) continue;
    if(pixel == CHANNEL_MARKER_PIXEL && strcmp(word, "0") == 0) {
      channel++;
      continue;
    }
    bool is_faulty = channel >= 0 && channel < 3 && strcmp(word, "+999") == 0;
    if(is_faulty && flatfield->faulty_count[channel] < SC_FAULTY_MAX) {
      flatfield->faulty[channel][flatfield->faulty_count[channel]++] =
        (int32_t)pixel;
    }
  }
  for(uint32_t c = 0; c < 3; c++) plan_repairs(flatfield, c);
  return flatfield->faulty_count[0] +
         flatfield->faulty_count[1] +
         flatfield->faulty_count[2];
}

/* value to u16: clamped, rounded to the nearest (ft_quantise_dng_sample) */
static uint16_t to_sample(float value) {
  if(value <= 0) return 0;
  if(value >= SAMPLE_MAX) return 65535;
  return (uint16_t)(value + 0.5f);
}

/* The repairs of every channel, on the corrected line. They interpolate
 * the u16 values; ft interpolates the transmittance before quantising:
 * at most 1 DN apart. */
static void repair_line(sc_flatfield* flatfield, uint16_t* out) {
  for(uint32_t c = 0; c < 3; c++) {
    for(uint32_t r = 0; r < flatfield->repair_count[c]; r++) {
      const sc_repair* repair = &flatfield->repairs[c][r];
      float value;
      if(repair->left < 0) {
        value = out[repair->right * 3 + c];
      } else if(repair->right < 0) {
        value = out[repair->left * 3 + c];
      } else {
        float weight = (float)(repair->pixel - repair->left) /
                       (float)(repair->right - repair->left);
        value = (1 - weight) * out[repair->left * 3 + c] +
                weight * out[repair->right * 3 + c];
      }
      out[repair->pixel * 3 + c] = to_sample(value);
    }
  }
}

int32_t sc_flatfield_image_line(sc_flatfield* flatfield, const uint8_t* line,
                                uint32_t length, char reason[SC_REASON_MAX]) {
  if(flatfield->is_ready == false) {
    snprintf(reason, SC_REASON_MAX, "image: no calibration");
    return -1;
  }
  if(length != flatfield->values * 2) {
    snprintf(reason, SC_REASON_MAX, "image: a %u B line, not %u",
             (unsigned)length, (unsigned)(flatfield->values * 2));
    return -1;
  }
  uint16_t* out = flatfield->line;
  for(uint32_t i = 0; i < flatfield->values; i++) {
    float raw = (float)ft_read_little_endian16(line + 2 * i);
    out[i] = to_sample((raw - flatfield->dark[i]) * flatfield->gain[i]);
  }
  repair_line(flatfield, out);
  /* the rings: this line's green and blue go in, the ones k and 2k lines
   * back come out into the line (output l - 2k = red of l, green of
   * l - k, blue of l - 2k: ft_align_rgb_rows) */
  uint64_t index = flatfield->image_lines++;
  uint32_t k = flatfield->row_offset;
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
  return index >= 2 * (uint64_t)k ? 1 : 0;
}
