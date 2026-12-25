/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ft_dark_history.h"

#include <math.h>
#include <string.h>

#include "ft_endian.h"
#include "ft_stats.h"

#define LIT_LINE_ABOVE_THE_DARKEST 3.0
#define LINES_LEFT_OUT_AT_EACH_END_OF_THE_DARK_ONES 4
#define DARK_LINES_MIN 40
#define NEIGHBOURS_REACH 8
#define NEAREST_NEIGHBOUR_USED 2
#define NEIGHBOURS (2 * (NEIGHBOURS_REACH - NEAREST_NEIGHBOUR_USED + 1))
#define FLICKER_TIMES_THE_USUAL_NOISE 5.0f
#define USUAL_NOISE_AT_LEAST 0.5f
#define WARM_PIXEL_ABOVE_NEIGHBOURS 20
#define WARM_PIXELS_THAT_SHOW_THE_DRIFT 25
#define DRIFT_COMPARABLE_MIN 0.25f
#define DRIFT_COMPARABLE_MAX 4.0f
#define STRAY_FROM_ITS_FIRST_LEVEL 3
#define SIGHTINGS_BELIEVED_OF_ONE_CALIBRATION FT_DEFECT_MAP_ENTRIES_MAX
#define LEVEL_KEPT_MAX 8191

#define MAGIC "DKH1"
#define MAGIC_BYTES 4
#define CODED_LEVEL_STEP_MAX 64
#define CODED_LEVEL_LOW_BITS_MAX 6
#define UNARY_ONES_OF_AN_ESCAPE 16
#define ESCAPED_LEVEL_BITS 14
#define ESCAPED_RUN_BITS 13
#define HEAD_BYTES_BEFORE_THE_COUNTS (MAGIC_BYTES + FT_SCANNER_ID_BYTES + 3 * 4)
#define STRAY_BYTES 8

typedef char a_run_of_unknown_levels_fits_its_bits
  [FT_CCD_PIXELS_READ < (1 << ESCAPED_RUN_BITS) ? 1 : -1];
typedef char a_zigzag_level_fits_its_bits
  [2 * LEVEL_KEPT_MAX < (1 << ESCAPED_LEVEL_BITS) ? 1 : -1];

void ft_begin_dark_history(ft_dark_history* history, const char* scanner_id) {
  memset(history, 0, sizeof *history);
  size_t length = strlen(scanner_id);
  if(length > FT_SCANNER_ID_BYTES) length = FT_SCANNER_ID_BYTES;
  memcpy(history->scanner_id_or_zeros, scanner_id, length);
  for(uint32_t channel = 0; channel < FT_DARK_CHANNELS; channel++) {
    for(uint32_t pixel = 0; pixel < FT_CCD_PIXELS_READ; pixel++) {
      history->first_level[channel][pixel] = FT_DARK_LEVEL_UNKNOWN;
    }
  }
}

static double get_line_mean(const uint16_t* line, uint32_t samples) {
  uint64_t sum = 0;
  for(uint32_t sample = 0; sample < samples; sample++) sum += line[sample];
  return (double)sum / samples;
}

typedef struct line_run {
  uint32_t first;
  uint32_t count;
} line_run;

static double find_darkest_line_mean(const uint16_t* calibration,
                                     uint32_t lines, uint32_t samples) {
  double darkest = get_line_mean(calibration, samples);
  for(uint32_t line = 1; line < lines; line++) {
    double mean = get_line_mean(calibration + (size_t)line * samples, samples);
    if(mean < darkest) darkest = mean;
  }
  return darkest;
}

static line_run find_longest_run_without_two_lit_lines_together(
  const uint16_t* calibration, uint32_t lines, uint32_t samples) {
  double darkest = find_darkest_line_mean(calibration, lines, samples);
  line_run longest = {0, 0};
  line_run current = {0, 0};
  bool is_line_before_lit = false;
  for(uint32_t line = 0; line < lines; line++) {
    double mean = get_line_mean(calibration + (size_t)line * samples, samples);
    bool is_lit = mean > darkest + LIT_LINE_ABOVE_THE_DARKEST;
    if(is_lit && is_line_before_lit) {
      current.first = line + 1;
      current.count = 0;
    } else {
      current.count++;
    }
    is_line_before_lit = is_lit;
    if(current.count > longest.count) longest = current;
  }
  return longest;
}

static uint16_t middle_of_three(uint16_t a, uint16_t b, uint16_t c) {
  uint16_t low = a < b ? a : b;
  uint16_t high = a < b ? b : a;
  if(c < low) return low;
  return c > high ? high : c;
}

static void measure_without_one_line_spikes(const uint16_t* first_dark_sample,
                                            uint32_t dark_lines,
                                            uint32_t samples_per_line,
                                            float* level_out,
                                            float* noise_out) {
  uint64_t sum = 0;
  uint64_t sum_of_squares = 0;
  uint32_t count = dark_lines - 2;
  const uint16_t* sample = first_dark_sample;
  for(uint32_t line = 0; line < count; line++) {
    uint32_t value = middle_of_three(sample[0], sample[samples_per_line],
                                     sample[2 * (size_t)samples_per_line]);
    sum += value;
    sum_of_squares += (uint64_t)value * value;
    sample += samples_per_line;
  }
  double level = (double)sum / count;
  double variance = (double)sum_of_squares / count - level * level;
  *level_out = (float)level;
  *noise_out = variance > 0 ? (float)sqrt(variance) : 0;
}

static float get_neighbours_level(const float* levels, uint32_t pixel) {
  float neighbours[NEIGHBOURS];
  uint32_t count = 0;
  for(uint32_t away = NEAREST_NEIGHBOUR_USED; away <= NEIGHBOURS_REACH;
      away++) {
    neighbours[count++] = levels[pixel - away];
    neighbours[count++] = levels[pixel + away];
  }
  float upper = ft_select_kth_float(neighbours, NEIGHBOURS, NEIGHBOURS / 2);
  float lower = ft_select_kth_float(neighbours, NEIGHBOURS, NEIGHBOURS / 2 - 1);
  return (upper + lower) / 2;
}

static float find_flicker_noise(ft_dark_workspace* workspace, uint32_t pixels) {
  memcpy(workspace->reordered, workspace->noise,
         pixels * sizeof *workspace->reordered);
  float usual = ft_select_kth_float(workspace->reordered, pixels, pixels / 2);
  if(usual < USUAL_NOISE_AT_LEAST) usual = USUAL_NOISE_AT_LEAST;
  return FLICKER_TIMES_THE_USUAL_NOISE * usual;
}

static void judge_channel(ft_dark_lines* dark, ft_dark_workspace* workspace,
                          uint32_t channel, uint32_t pixels,
                          uint32_t window_first_pixel) {
  float flicker_noise = find_flicker_noise(workspace, pixels);
  float* above = dark->above_neighbours[channel] + window_first_pixel;
  bool* is_flickering = dark->is_flickering[channel] + window_first_pixel;
  for(uint32_t pixel = NEIGHBOURS_REACH; pixel < pixels - NEIGHBOURS_REACH;
      pixel++) {
    above[pixel] =
      workspace->levels[pixel] - get_neighbours_level(workspace->levels, pixel);
    is_flickering[pixel] = workspace->noise[pixel] > flicker_noise;
  }
}

static void forget_levels(ft_dark_lines* dark) {
  dark->has_levels = false;
  memset(dark->is_flickering, 0, sizeof dark->is_flickering);
  for(uint32_t channel = 0; channel < FT_DARK_CHANNELS; channel++) {
    for(uint32_t pixel = 0; pixel < FT_CCD_PIXELS_READ; pixel++) {
      dark->above_neighbours[channel][pixel] = NAN;
    }
  }
}

int32_t ft_measure_dark_lines(ft_dark_lines* dark, ft_dark_workspace* workspace,
                              const uint16_t* calibration, uint32_t lines,
                              uint32_t pixels, uint32_t window_first_pixel,
                              ft_err* error) {
  forget_levels(dark);
  if(pixels <= 2 * NEIGHBOURS_REACH ||
     pixels > FT_CCD_PIXELS_READ ||
     window_first_pixel > FT_CCD_PIXELS_READ - pixels) {
    return ft_fail(error, "dark lines: %u pixels from %u are not a window",
                   (unsigned)pixels, (unsigned)window_first_pixel);
  }
  uint32_t samples = pixels * FT_DARK_CHANNELS;
  line_run run = {0, 0};
  if(lines > 0)
    run = find_longest_run_without_two_lit_lines_together(calibration, lines,
                                                          samples);
  uint32_t left_out = 2 * LINES_LEFT_OUT_AT_EACH_END_OF_THE_DARK_ONES;
  if(run.count < DARK_LINES_MIN + left_out) {
    return ft_fail(error, "dark lines: only %u of %u", (unsigned)run.count,
                   (unsigned)lines);
  }
  const uint16_t* first_dark_line =
    calibration +
    (size_t)(run.first + LINES_LEFT_OUT_AT_EACH_END_OF_THE_DARK_ONES) * samples;
  for(uint32_t channel = 0; channel < FT_DARK_CHANNELS; channel++) {
    for(uint32_t pixel = 0; pixel < pixels; pixel++) {
      measure_without_one_line_spikes(
        first_dark_line + pixel * FT_DARK_CHANNELS + channel,
        run.count - left_out, samples, &workspace->levels[pixel],
        &workspace->noise[pixel]);
    }
    judge_channel(dark, workspace, channel, pixels, window_first_pixel);
  }
  dark->has_levels = true;
  return 0;
}

static bool is_in_defects(const ft_defects* defects, uint32_t channel,
                          int32_t ccd_pixel) {
  for(uint32_t index = 0; index < defects->count; index++) {
    if(defects->ccd_pixel[index] == ccd_pixel &&
       (defects->channel_bits[index] & (1u << channel)) != 0) {
      return true;
    }
  }
  return false;
}

static bool is_in_table(const ft_faulty_pixels* table, uint32_t channel,
                        int32_t ccd_pixel) {
  for(uint32_t index = 0; index < table->count_per_channel[channel]; index++) {
    if(table->ccd_pixels[channel][index] == ccd_pixel) return true;
  }
  return false;
}

static int32_t get_ccd_pixel(uint32_t window_pixel) {
  return (int32_t)window_pixel + FT_FAULTY_TABLE_PIXEL_AT_WINDOW_X_0;
}

typedef struct comparison {
  ft_dark_history* history;
  const ft_dark_lines* dark;
  const ft_faulty_list* listed;
  bool can_compare_levels;
  float drift;
} comparison;

static bool is_judged(const comparison* with, uint32_t channel,
                      uint32_t pixel) {
  int32_t ccd_pixel = get_ccd_pixel(pixel);
  return isnan(with->dark->above_neighbours[channel][pixel]) == 0 &&
         is_in_table(&with->dark->repaired_in_the_scan, channel, ccd_pixel) ==
           false &&
         is_in_table(&with->history->scanners_own, channel, ccd_pixel) ==
           false &&
         is_in_defects(&with->listed->added, channel, ccd_pixel) == false &&
         is_in_defects(&with->listed->ignored, channel, ccd_pixel) == false;
}

static ft_dark_stray* find_stray_or_null(ft_dark_history* history,
                                         uint32_t channel, uint32_t pixel) {
  for(uint32_t index = 0; index < history->stray_count; index++) {
    ft_dark_stray* stray = &history->strays[index];
    if(stray->window_pixel == pixel && stray->channel == channel) return stray;
  }
  return NULL;
}

typedef struct level_range {
  int32_t lowest;
  int32_t highest;
  bool is_known;
} level_range;

static level_range get_earlier_levels(const comparison* with, uint32_t channel,
                                      uint32_t pixel) {
  int32_t first = with->history->first_level[channel][pixel];
  level_range range = {first, first, first != FT_DARK_LEVEL_UNKNOWN};
  const ft_dark_stray* stray =
    find_stray_or_null(with->history, channel, pixel);
  if(stray != NULL && stray->lowest != FT_DARK_LEVEL_UNKNOWN) {
    range.lowest = stray->lowest;
    range.highest = stray->highest;
  }
  return range;
}

static float find_drift(const ft_dark_history* history,
                        const ft_dark_lines* dark,
                        ft_dark_workspace* workspace) {
  uint32_t count = 0;
  for(uint32_t channel = 0; channel < FT_DARK_CHANNELS; channel++) {
    for(uint32_t pixel = 0; pixel < FT_CCD_PIXELS_READ; pixel++) {
      int32_t first = history->first_level[channel][pixel];
      float above = dark->above_neighbours[channel][pixel];
      if(first < WARM_PIXEL_ABOVE_NEIGHBOURS || isnan(above)) continue;
      if(count == FT_CCD_PIXELS_READ) break;
      workspace->reordered[count++] = above / (float)first;
    }
  }
  if(count < WARM_PIXELS_THAT_SHOW_THE_DRIFT) return 1;
  return ft_select_kth_float(workspace->reordered, count, count / 2);
}

static bool is_seen_faulty(const comparison* with, uint32_t channel,
                           uint32_t pixel) {
  if(with->dark->is_flickering[channel][pixel]) return true;
  if(with->can_compare_levels == false) return false;
  level_range earlier = get_earlier_levels(with, channel, pixel);
  if(earlier.is_known == false) return false;
  float above = with->dark->above_neighbours[channel][pixel];
  float from_lowest = above - with->drift * (float)earlier.lowest;
  float from_highest = with->drift * (float)earlier.highest - above;
  return from_lowest > FT_DARK_LEVEL_CHANGE_OF_A_SIGHTING ||
         from_highest > FT_DARK_LEVEL_CHANGE_OF_A_SIGHTING;
}

static uint32_t count_seen_faulty(const comparison* with) {
  uint32_t count = 0;
  for(uint32_t channel = 0; channel < FT_DARK_CHANNELS; channel++) {
    for(uint32_t pixel = 0; pixel < FT_CCD_PIXELS_READ; pixel++) {
      if(is_judged(with, channel, pixel) &&
         is_seen_faulty(with, channel, pixel)) {
        count++;
      }
    }
  }
  return count;
}

static ft_dark_stray* find_room_for_a_stray_or_null(ft_dark_history* history,
                                                    bool is_sighting) {
  if(history->stray_count < FT_DARK_STRAYS_MAX) {
    return &history->strays[history->stray_count++];
  }
  if(is_sighting == false) return NULL;
  for(uint32_t index = 0; index < history->stray_count; index++) {
    if(history->strays[index].sightings == 0) return &history->strays[index];
  }
  return NULL;
}

static ft_dark_stray* find_or_add_stray_or_null(const comparison* with,
                                                uint32_t channel,
                                                uint32_t pixel,
                                                bool is_sighting) {
  ft_dark_stray* stray = find_stray_or_null(with->history, channel, pixel);
  if(stray != NULL) return stray;
  level_range earlier = get_earlier_levels(with, channel, pixel);
  stray = find_room_for_a_stray_or_null(with->history, is_sighting);
  if(stray == NULL) return NULL;
  stray->channel = (uint8_t)channel;
  stray->sightings = 0;
  stray->window_pixel = (uint16_t)pixel;
  stray->lowest = (int16_t)earlier.lowest;
  stray->highest = (int16_t)earlier.highest;
  return stray;
}

static int16_t get_level_without_the_drift(const comparison* with,
                                           uint32_t channel, uint32_t pixel) {
  float above = with->dark->above_neighbours[channel][pixel];
  return (int16_t)lrintf(
    (float)ft_clamp(above / with->drift, -LEVEL_KEPT_MAX, LEVEL_KEPT_MAX));
}

static bool widen_the_stray(ft_dark_stray* stray, int16_t level) {
  if(stray->lowest == FT_DARK_LEVEL_UNKNOWN) {
    stray->lowest = stray->highest = level;
    return true;
  }
  bool is_wider = level < stray->lowest || level > stray->highest;
  if(level < stray->lowest) stray->lowest = level;
  if(level > stray->highest) stray->highest = level;
  return is_wider;
}

static bool remember_level(const comparison* with, uint32_t channel,
                           uint32_t pixel, bool is_sighting) {
  int16_t level = get_level_without_the_drift(with, channel, pixel);
  int16_t* first = &with->history->first_level[channel][pixel];
  bool is_new = *first == FT_DARK_LEVEL_UNKNOWN;
  if(is_new) *first = level;
  ft_dark_stray* stray = find_stray_or_null(with->history, channel, pixel);
  int32_t strayed = level > *first ? level - *first : *first - level;
  if(stray == NULL && strayed > STRAY_FROM_ITS_FIRST_LEVEL) {
    stray = find_or_add_stray_or_null(with, channel, pixel, is_sighting);
  }
  bool is_wider = stray != NULL && widen_the_stray(stray, level);
  return is_new || is_wider;
}

static bool remember_sighting(const comparison* with, uint32_t channel,
                              uint32_t pixel) {
  ft_dark_stray* stray = find_or_add_stray_or_null(with, channel, pixel, true);
  if(stray == NULL || stray->sightings >= FT_DARK_SIGHTINGS_TO_SUGGEST) {
    return false;
  }
  stray->sightings++;
  with->history->last_sighting = with->dark->scan;
  return true;
}

static bool remember_every_pixel(const comparison* with) {
  bool is_changed = false;
  for(uint32_t channel = 0; channel < FT_DARK_CHANNELS; channel++) {
    for(uint32_t pixel = 0; pixel < FT_CCD_PIXELS_READ; pixel++) {
      if(is_judged(with, channel, pixel) == false) continue;
      bool is_sighting = is_seen_faulty(with, channel, pixel);
      if(is_sighting && remember_sighting(with, channel, pixel)) {
        is_changed = true;
      }
      if(with->can_compare_levels &&
         remember_level(with, channel, pixel, is_sighting)) {
        is_changed = true;
      }
    }
  }
  return is_changed;
}

static uint32_t get_place_of_the_crop_in_its_task(const ft_dark_scan* scan) {
  bool is_window_scanned_last = scan->crop_or_0_for_the_window == 0;
  return is_window_scanned_last ? UINT32_MAX : scan->crop_or_0_for_the_window;
}

static bool is_counted_already(const ft_dark_history* history,
                               const ft_dark_scan* scan) {
  const ft_dark_scan* last = &history->last_sighting;
  if(last->task == 0 || scan->boot != last->boot) return false;
  if(scan->task != last->task) return scan->task < last->task;
  return get_place_of_the_crop_in_its_task(scan) <=
         get_place_of_the_crop_in_its_task(last);
}

static bool is_same_table(const ft_faulty_pixels* a,
                          const ft_faulty_pixels* b) {
  for(uint32_t channel = 0; channel < FT_DARK_CHANNELS; channel++) {
    uint32_t count = a->count_per_channel[channel];
    if(count != b->count_per_channel[channel]) return false;
    if(memcmp(a->ccd_pixels[channel], b->ccd_pixels[channel],
              count * sizeof a->ccd_pixels[channel][0]) != 0) {
      return false;
    }
  }
  return true;
}

static bool is_table_empty(const ft_faulty_pixels* table) {
  return table->count_per_channel[0] == 0 &&
         table->count_per_channel[1] == 0 &&
         table->count_per_channel[2] == 0;
}

static bool remember_table(ft_dark_history* history,
                           const ft_faulty_pixels* scanners_own) {
  if(is_table_empty(scanners_own) ||
     is_same_table(&history->scanners_own, scanners_own)) {
    return false;
  }
  history->scanners_own = *scanners_own;
  return true;
}

bool ft_remember_dark_lines(ft_dark_history* history, const ft_dark_lines* dark,
                            ft_dark_workspace* workspace,
                            const ft_faulty_list* listed) {
  bool is_changed = remember_table(history, &dark->scanners_own);
  if(dark->has_levels == false || is_counted_already(history, &dark->scan)) {
    return is_changed;
  }
  comparison with = {history, dark, listed, dark->is_stock_line_time, 1};
  if(with.can_compare_levels) with.drift = find_drift(history, dark, workspace);
  if(!(with.drift >= DRIFT_COMPARABLE_MIN &&
       with.drift <= DRIFT_COMPARABLE_MAX)) {
    return is_changed;
  }
  if(count_seen_faulty(&with) > SIGHTINGS_BELIEVED_OF_ONE_CALIBRATION) {
    return is_changed;
  }
  return remember_every_pixel(&with) || is_changed;
}

static void suggest_pixel(ft_defects* suggested, int32_t ccd_pixel,
                          uint8_t channel_bit) {
  uint32_t place = 0;
  while(place < suggested->count && suggested->ccd_pixel[place] < ccd_pixel) {
    place++;
  }
  if(place < suggested->count && suggested->ccd_pixel[place] == ccd_pixel) {
    suggested->channel_bits[place] |= channel_bit;
    return;
  }
  if(suggested->count == FT_DEFECT_MAP_ENTRIES_MAX) return;
  for(uint32_t index = suggested->count; index > place; index--) {
    suggested->ccd_pixel[index] = suggested->ccd_pixel[index - 1];
    suggested->channel_bits[index] = suggested->channel_bits[index - 1];
  }
  suggested->ccd_pixel[place] = ccd_pixel;
  suggested->channel_bits[place] = channel_bit;
  suggested->count++;
}

void ft_suggest_faulty_pixels(const ft_dark_history* history,
                              const ft_faulty_list* listed,
                              ft_defects* suggested_out) {
  suggested_out->count = 0;
  for(uint32_t index = 0; index < history->stray_count; index++) {
    const ft_dark_stray* stray = &history->strays[index];
    int32_t ccd_pixel = get_ccd_pixel(stray->window_pixel);
    if(stray->sightings < FT_DARK_SIGHTINGS_TO_SUGGEST ||
       is_in_table(&history->scanners_own, stray->channel, ccd_pixel) ||
       is_in_defects(&listed->added, stray->channel, ccd_pixel) ||
       is_in_defects(&listed->ignored, stray->channel, ccd_pixel)) {
      continue;
    }
    suggest_pixel(suggested_out, ccd_pixel, (uint8_t)(1u << stray->channel));
  }
}

typedef struct bit_writer {
  uint8_t* bytes_or_null_to_count;
  size_t bit_count;
} bit_writer;

static void put_bits(bit_writer* writer, uint32_t value, uint32_t count) {
  for(uint32_t bit = count; bit > 0; bit--) {
    if(writer->bytes_or_null_to_count != NULL) {
      uint8_t* byte = &writer->bytes_or_null_to_count[writer->bit_count / 8];
      uint32_t place = 7 - writer->bit_count % 8;
      *byte = (uint8_t)(*byte | (((value >> (bit - 1)) & 1u) << place));
    }
    writer->bit_count++;
  }
}

static void put_ones(bit_writer* writer, uint32_t count) {
  put_bits(writer, (1u << count) - 1, count);
}

static uint32_t fold_sign_into_the_lowest_bit(int32_t value) {
  return value < 0 ? (uint32_t)(-value) * 2 - 1 : (uint32_t)value * 2;
}

static int32_t unfold_sign_from_the_lowest_bit(uint32_t folded) {
  return (folded & 1) != 0 ? -(int32_t)((folded + 1) / 2)
                           : (int32_t)(folded / 2);
}

typedef struct level_code {
  uint32_t step;
  uint32_t low_bits;
} level_code;

static int32_t divide_by_step_rounding(int32_t level, uint32_t step) {
  int32_t half = (int32_t)step / 2;
  int32_t shifted = level < 0 ? level - half : level + half;
  return shifted / (int32_t)step;
}

static void put_level(bit_writer* writer, int32_t level, level_code code) {
  uint32_t folded =
    fold_sign_into_the_lowest_bit(divide_by_step_rounding(level, code.step));
  uint32_t ones = folded >> code.low_bits;
  if(ones >= UNARY_ONES_OF_AN_ESCAPE) {
    put_ones(writer, UNARY_ONES_OF_AN_ESCAPE);
    put_bits(writer, 0, 1);
    put_bits(writer, folded, ESCAPED_LEVEL_BITS);
    return;
  }
  put_ones(writer, ones);
  put_bits(writer, 0, 1);
  put_bits(writer, folded & ((1u << code.low_bits) - 1), code.low_bits);
}

static void put_unknown_run(bit_writer* writer, uint32_t length) {
  put_ones(writer, UNARY_ONES_OF_AN_ESCAPE);
  put_bits(writer, 1, 1);
  put_bits(writer, length, ESCAPED_RUN_BITS);
}

static size_t put_levels(const ft_dark_history* history, level_code code,
                         uint8_t* zeroed_bytes_or_null_to_count) {
  bit_writer writer = {zeroed_bytes_or_null_to_count, 0};
  for(uint32_t channel = 0; channel < FT_DARK_CHANNELS; channel++) {
    const int16_t* levels = history->first_level[channel];
    for(uint32_t pixel = 0; pixel < FT_CCD_PIXELS_READ;) {
      if(levels[pixel] != FT_DARK_LEVEL_UNKNOWN) {
        put_level(&writer, levels[pixel], code);
        pixel++;
        continue;
      }
      uint32_t run = 0;
      while(pixel + run < FT_CCD_PIXELS_READ &&
            levels[pixel + run] == FT_DARK_LEVEL_UNKNOWN) {
        run++;
      }
      put_unknown_run(&writer, run);
      pixel += run;
    }
  }
  return (writer.bit_count + 7) / 8;
}

static level_code find_finest_code_that_fits(const ft_dark_history* history,
                                             size_t room_bytes) {
  level_code found = {0, 0};
  for(uint32_t step = 1; step <= CODED_LEVEL_STEP_MAX && found.step == 0;
      step *= 2) {
    size_t shortest = room_bytes + 1;
    for(uint32_t low_bits = 0; low_bits <= CODED_LEVEL_LOW_BITS_MAX;
        low_bits++) {
      level_code code = {step, low_bits};
      size_t length = put_levels(history, code, NULL);
      if(length >= shortest) continue;
      shortest = length;
      found = code;
    }
  }
  return found;
}

static uint8_t* put_little_endian16(uint8_t* at, uint32_t value) {
  ft_write_little_endian16(at, value);
  return at + 2;
}

static uint8_t* put_little_endian32(uint8_t* at, uint32_t value) {
  ft_write_little_endian32(at, value);
  return at + 4;
}

static uint8_t* put_head(uint8_t* at, const ft_dark_history* history) {
  memcpy(at, MAGIC, MAGIC_BYTES);
  at += MAGIC_BYTES;
  memcpy(at, history->scanner_id_or_zeros, FT_SCANNER_ID_BYTES);
  at += FT_SCANNER_ID_BYTES;
  at = put_little_endian32(at, history->last_sighting.boot);
  at = put_little_endian32(at, history->last_sighting.task);
  return put_little_endian32(at,
                             history->last_sighting.crop_or_0_for_the_window);
}

static uint8_t* put_table(uint8_t* at, const ft_faulty_pixels* table) {
  for(uint32_t channel = 0; channel < FT_DARK_CHANNELS; channel++) {
    uint32_t count = table->count_per_channel[channel];
    *at++ = (uint8_t)count;
    for(uint32_t index = 0; index < count; index++) {
      at = put_little_endian16(at, (uint32_t)table->ccd_pixels[channel][index]);
    }
  }
  return at;
}

static uint8_t* put_strays(uint8_t* at, const ft_dark_history* history) {
  *at++ = (uint8_t)history->stray_count;
  for(uint32_t index = 0; index < history->stray_count; index++) {
    const ft_dark_stray* stray = &history->strays[index];
    *at++ = stray->channel;
    *at++ = stray->sightings;
    at = put_little_endian16(at, stray->window_pixel);
    at = put_little_endian16(at, (uint16_t)stray->lowest);
    at = put_little_endian16(at, (uint16_t)stray->highest);
  }
  return at;
}

int32_t ft_write_dark_history(const ft_dark_history* history,
                              uint8_t bytes_out[FT_DARK_HISTORY_BYTES_MAX],
                              size_t* length_out, ft_err* error) {
  memset(bytes_out, 0, FT_DARK_HISTORY_BYTES_MAX);
  uint8_t* at = put_head(bytes_out, history);
  at = put_table(at, &history->scanners_own);
  at = put_strays(at, history);
  size_t head_length = (size_t)(at - bytes_out) + 2;
  level_code code = find_finest_code_that_fits(
    history, FT_DARK_HISTORY_BYTES_MAX - head_length);
  if(code.step == 0) return ft_fail(error, "dark history: too long to store");
  *at++ = (uint8_t)code.step;
  *at++ = (uint8_t)code.low_bits;
  *length_out = head_length + put_levels(history, code, at);
  return 0;
}

bool ft_is_dark_history(const uint8_t* bytes, size_t length) {
  return length >= HEAD_BYTES_BEFORE_THE_COUNTS &&
         length <= FT_DARK_HISTORY_BYTES_MAX &&
         memcmp(bytes, MAGIC, MAGIC_BYTES) == 0;
}

typedef struct byte_reader {
  const uint8_t* bytes;
  size_t length;
  size_t bit;
  bool is_past_the_end;
} byte_reader;

static uint32_t take_bits(byte_reader* reader, uint32_t count) {
  if(count > reader->length * 8 - reader->bit) {
    reader->is_past_the_end = true;
    reader->bit = reader->length * 8;
    return 0;
  }
  uint32_t value = 0;
  for(uint32_t taken = 0; taken < count; taken++) {
    uint32_t byte = reader->bytes[reader->bit / 8];
    value = (value << 1) | ((byte >> (7 - reader->bit % 8)) & 1u);
    reader->bit++;
  }
  return value;
}

static uint32_t take_little_endian16(byte_reader* reader) {
  uint32_t low = take_bits(reader, 8);
  return low | take_bits(reader, 8) << 8;
}

static uint32_t take_little_endian32(byte_reader* reader) {
  uint32_t low = take_little_endian16(reader);
  return low | take_little_endian16(reader) << 16;
}

static bool is_table_taken(byte_reader* reader, ft_faulty_pixels* table) {
  for(uint32_t channel = 0; channel < FT_DARK_CHANNELS; channel++) {
    uint32_t count = take_bits(reader, 8);
    if(count > FT_FAULTY_PIXELS_PER_CHANNEL_MAX) return false;
    table->count_per_channel[channel] = count;
    for(uint32_t index = 0; index < count; index++) {
      table->ccd_pixels[channel][index] = (int32_t)take_little_endian16(reader);
    }
  }
  return true;
}

static bool are_strays_taken(byte_reader* reader, ft_dark_history* history) {
  uint32_t count = take_bits(reader, 8);
  if(count > FT_DARK_STRAYS_MAX) return false;
  history->stray_count = count;
  for(uint32_t index = 0; index < count; index++) {
    ft_dark_stray* stray = &history->strays[index];
    stray->channel = (uint8_t)take_bits(reader, 8);
    stray->sightings = (uint8_t)take_bits(reader, 8);
    stray->window_pixel = (uint16_t)take_little_endian16(reader);
    stray->lowest = (int16_t)take_little_endian16(reader);
    stray->highest = (int16_t)take_little_endian16(reader);
    if(stray->channel >= FT_DARK_CHANNELS ||
       stray->window_pixel >= FT_CCD_PIXELS_READ) {
      return false;
    }
  }
  return true;
}

static uint32_t count_ones_up_to_an_escape(byte_reader* reader) {
  uint32_t ones = 0;
  while(ones < UNARY_ONES_OF_AN_ESCAPE && take_bits(reader, 1) == 1) ones++;
  return ones;
}

static bool is_level_code_taken(byte_reader* reader, level_code* code) {
  code->step = take_bits(reader, 8);
  code->low_bits = take_bits(reader, 8);
  return code->step >= 1 &&
         code->step <= CODED_LEVEL_STEP_MAX &&
         code->low_bits <= CODED_LEVEL_LOW_BITS_MAX;
}

static bool are_levels_taken(byte_reader* reader, level_code code,
                             int16_t* levels) {
  uint32_t pixel = 0;
  while(pixel < FT_CCD_PIXELS_READ && reader->is_past_the_end == false) {
    uint32_t ones = count_ones_up_to_an_escape(reader);
    uint32_t folded = 0;
    if(ones < UNARY_ONES_OF_AN_ESCAPE) {
      folded = ones << code.low_bits | take_bits(reader, code.low_bits);
    } else if(take_bits(reader, 1) == 0) {
      folded = take_bits(reader, ESCAPED_LEVEL_BITS);
    } else {
      uint32_t run = take_bits(reader, ESCAPED_RUN_BITS);
      if(run < 1 || run > FT_CCD_PIXELS_READ - pixel) return false;
      pixel += run;
      continue;
    }
    int32_t level =
      unfold_sign_from_the_lowest_bit(folded) * (int32_t)code.step;
    levels[pixel] = (int16_t)ft_clamp(level, -LEVEL_KEPT_MAX, LEVEL_KEPT_MAX);
    pixel++;
  }
  return reader->is_past_the_end == false;
}

static bool is_history_taken(ft_dark_history* history, const uint8_t* bytes,
                             size_t length) {
  if(ft_is_dark_history(bytes, length) == false) return false;
  char scanner_id[FT_SCANNER_ID_BYTES + 1] = "";
  memcpy(scanner_id, bytes + MAGIC_BYTES, FT_SCANNER_ID_BYTES);
  ft_begin_dark_history(history, scanner_id);
  byte_reader reader = {bytes, length, 8 * (MAGIC_BYTES + FT_SCANNER_ID_BYTES),
                        false};
  history->last_sighting.boot = take_little_endian32(&reader);
  history->last_sighting.task = take_little_endian32(&reader);
  history->last_sighting.crop_or_0_for_the_window =
    take_little_endian32(&reader);
  level_code code;
  return is_table_taken(&reader, &history->scanners_own) &&
         are_strays_taken(&reader, history) &&
         is_level_code_taken(&reader, &code) &&
         are_levels_taken(&reader, code, history->first_level[0]) &&
         are_levels_taken(&reader, code, history->first_level[1]) &&
         are_levels_taken(&reader, code, history->first_level[2]);
}

int32_t ft_read_dark_history(ft_dark_history* history, const uint8_t* bytes,
                             size_t length, ft_err* error) {
  if(is_history_taken(history, bytes, length)) return 0;
  return ft_fail(error, "dark history: damaged, or from another version");
}
