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
#define FLICKER_SIZE_PER_NOISE 2
#define JUMPS_BELIEVED_OF_ONE_CALIBRATION FT_DEFECT_MAP_ENTRIES_MAX
#define LEVEL_KEPT_MAX 8191

#define MAGIC "DKH2"
#define MAGIC_WITH_LEVEL_RANGES "DKH1"
#define MAGIC_BYTES 4
#define CODED_LEVEL_STEP_MAX 64
#define CODED_LEVEL_LOW_BITS_MAX 6
#define UNARY_ONES_OF_AN_ESCAPE 16
#define ESCAPED_LEVEL_BITS 14
#define ESCAPED_RUN_BITS 13
#define HEAD_BYTES_BEFORE_THE_COUNTS (MAGIC_BYTES + FT_SCANNER_ID_BYTES + 3 * 4)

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
      history->settled_level[channel][pixel] = FT_DARK_LEVEL_UNKNOWN;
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
  float* flicker_size = dark->flicker_size_or_0[channel] + window_first_pixel;
  for(uint32_t pixel = NEIGHBOURS_REACH; pixel < pixels - NEIGHBOURS_REACH;
      pixel++) {
    above[pixel] =
      workspace->levels[pixel] - get_neighbours_level(workspace->levels, pixel);
    float noise = workspace->noise[pixel];
    flicker_size[pixel] =
      noise > flicker_noise ? FLICKER_SIZE_PER_NOISE * noise : 0;
  }
}

static void forget_levels(ft_dark_lines* dark) {
  dark->has_levels = false;
  memset(dark->flicker_size_or_0, 0, sizeof dark->flicker_size_or_0);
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

static float find_drift(const ft_dark_history* history,
                        const ft_dark_lines* dark,
                        ft_dark_workspace* workspace) {
  uint32_t count = 0;
  for(uint32_t channel = 0; channel < FT_DARK_CHANNELS; channel++) {
    for(uint32_t pixel = 0; pixel < FT_CCD_PIXELS_READ; pixel++) {
      int32_t settled = history->settled_level[channel][pixel];
      float above = dark->above_neighbours[channel][pixel];
      if(settled < WARM_PIXEL_ABOVE_NEIGHBOURS || isnan(above)) continue;
      if(count == FT_CCD_PIXELS_READ) break;
      workspace->reordered[count++] = above / (float)settled;
    }
  }
  if(count < WARM_PIXELS_THAT_SHOW_THE_DRIFT) return 1;
  return ft_select_kth_float(workspace->reordered, count, count / 2);
}

static float get_level_change_or_0(const comparison* with, uint32_t channel,
                                   uint32_t pixel) {
  int16_t settled = with->history->settled_level[channel][pixel];
  if(with->can_compare_levels == false || settled == FT_DARK_LEVEL_UNKNOWN) {
    return 0;
  }
  float above = with->dark->above_neighbours[channel][pixel];
  float change = fabsf(above - with->drift * (float)settled);
  return change > FT_DARK_LEVEL_CHANGE_OF_A_JUMP ? change : 0;
}

static float get_jump_or_0(const comparison* with, uint32_t channel,
                           uint32_t pixel) {
  return fmaxf(get_level_change_or_0(with, channel, pixel),
               with->dark->flicker_size_or_0[channel][pixel]);
}

static uint32_t count_jumps(const comparison* with) {
  uint32_t count = 0;
  for(uint32_t channel = 0; channel < FT_DARK_CHANNELS; channel++) {
    for(uint32_t pixel = 0; pixel < FT_CCD_PIXELS_READ; pixel++) {
      if(is_judged(with, channel, pixel) &&
         get_jump_or_0(with, channel, pixel) > 0) {
        count++;
      }
    }
  }
  return count;
}

static ft_dark_jumper* find_jumper_or_null(ft_dark_history* history,
                                           uint32_t channel, uint32_t pixel) {
  for(uint32_t index = 0; index < history->jumper_count; index++) {
    ft_dark_jumper* jumper = &history->jumpers[index];
    if(jumper->window_pixel == pixel && jumper->channel == channel) {
      return jumper;
    }
  }
  return NULL;
}

static ft_dark_jumper* find_room_for_a_jumper_or_null(
  ft_dark_history* history) {
  if(history->jumper_count < FT_DARK_JUMPERS_MAX) {
    return &history->jumpers[history->jumper_count++];
  }
  for(uint32_t index = 0; index < history->jumper_count; index++) {
    ft_dark_jumper* jumper = &history->jumpers[index];
    if(jumper->jumps < FT_DARK_JUMPS_TO_SUGGEST) return jumper;
  }
  return NULL;
}

static bool remember_jump(const comparison* with, uint32_t channel,
                          uint32_t pixel, float jump) {
  ft_dark_jumper* jumper = find_jumper_or_null(with->history, channel, pixel);
  if(jumper == NULL) {
    jumper = find_room_for_a_jumper_or_null(with->history);
    if(jumper == NULL) return false;
    *jumper = (ft_dark_jumper){.channel = (uint8_t)channel,
                               .window_pixel = (uint16_t)pixel};
  }
  if(jumper->jumps < UINT8_MAX) jumper->jumps++;
  uint16_t size = (uint16_t)lrintf(fminf(jump, UINT16_MAX));
  if(size > jumper->largest_jump) jumper->largest_jump = size;
  jumper->last_day_since_1970_or_0 = with->dark->day_since_1970_or_0;
  with->history->last_scan_with_a_jump = with->dark->scan;
  return true;
}

static bool settle_level(const comparison* with, uint32_t channel,
                         uint32_t pixel) {
  int16_t* settled = &with->history->settled_level[channel][pixel];
  bool is_settled = *settled != FT_DARK_LEVEL_UNKNOWN &&
                    get_level_change_or_0(with, channel, pixel) == 0;
  if(with->can_compare_levels == false || is_settled) return false;
  float above = with->dark->above_neighbours[channel][pixel];
  *settled = (int16_t)lrintf(
    (float)ft_clamp(above / with->drift, -LEVEL_KEPT_MAX, LEVEL_KEPT_MAX));
  return true;
}

static bool remember_every_pixel(const comparison* with) {
  bool is_changed = false;
  for(uint32_t channel = 0; channel < FT_DARK_CHANNELS; channel++) {
    for(uint32_t pixel = 0; pixel < FT_CCD_PIXELS_READ; pixel++) {
      if(is_judged(with, channel, pixel) == false) continue;
      float jump = get_jump_or_0(with, channel, pixel);
      if(jump > 0 && remember_jump(with, channel, pixel, jump)) {
        is_changed = true;
      }
      if(settle_level(with, channel, pixel)) is_changed = true;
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
  const ft_dark_scan* last = &history->last_scan_with_a_jump;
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
  if(count_jumps(&with) > JUMPS_BELIEVED_OF_ONE_CALIBRATION) {
    return is_changed;
  }
  return remember_every_pixel(&with) || is_changed;
}

static void suggest_pixel(ft_suggested_pixels* suggested,
                          const ft_suggested_pixel* pixel) {
  uint32_t place = 0;
  while(place < suggested->count &&
        suggested->pixels[place].ccd_pixel < pixel->ccd_pixel) {
    place++;
  }
  ft_suggested_pixel* at = &suggested->pixels[place];
  if(place < suggested->count && at->ccd_pixel == pixel->ccd_pixel) {
    at->channel_bits |= pixel->channel_bits;
    if(pixel->jumps > at->jumps) at->jumps = pixel->jumps;
    if(pixel->largest_jump > at->largest_jump) {
      at->largest_jump = pixel->largest_jump;
    }
    if(pixel->last_day_since_1970_or_0 > at->last_day_since_1970_or_0) {
      at->last_day_since_1970_or_0 = pixel->last_day_since_1970_or_0;
    }
    return;
  }
  memmove(at + 1, at, (suggested->count - place) * sizeof *at);
  *at = *pixel;
  suggested->count++;
}

void ft_suggest_faulty_pixels(const ft_dark_history* history,
                              const ft_faulty_list* listed,
                              ft_suggested_pixels* suggested_out) {
  suggested_out->count = 0;
  for(uint32_t index = 0; index < history->jumper_count; index++) {
    const ft_dark_jumper* jumper = &history->jumpers[index];
    int32_t ccd_pixel = get_ccd_pixel(jumper->window_pixel);
    if(jumper->jumps < FT_DARK_JUMPS_TO_SUGGEST ||
       is_in_table(&history->scanners_own, jumper->channel, ccd_pixel) ||
       is_in_defects(&listed->added, jumper->channel, ccd_pixel) ||
       is_in_defects(&listed->ignored, jumper->channel, ccd_pixel)) {
      continue;
    }
    ft_suggested_pixel pixel = {ccd_pixel, (uint8_t)(1u << jumper->channel),
                                jumper->jumps, jumper->largest_jump,
                                jumper->last_day_since_1970_or_0};
    suggest_pixel(suggested_out, &pixel);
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
    const int16_t* levels = history->settled_level[channel];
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
  at = put_little_endian32(at, history->last_scan_with_a_jump.boot);
  at = put_little_endian32(at, history->last_scan_with_a_jump.task);
  return put_little_endian32(
    at, history->last_scan_with_a_jump.crop_or_0_for_the_window);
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

static uint8_t* put_jumpers(uint8_t* at, const ft_dark_history* history) {
  *at++ = (uint8_t)history->jumper_count;
  for(uint32_t index = 0; index < history->jumper_count; index++) {
    const ft_dark_jumper* jumper = &history->jumpers[index];
    *at++ = jumper->channel;
    *at++ = jumper->jumps;
    at = put_little_endian16(at, jumper->window_pixel);
    at = put_little_endian16(at, jumper->largest_jump);
    at = put_little_endian16(at, jumper->last_day_since_1970_or_0);
  }
  return at;
}

int32_t ft_write_dark_history(const ft_dark_history* history,
                              uint8_t bytes_out[FT_DARK_HISTORY_BYTES_MAX],
                              size_t* length_out, ft_err* error) {
  memset(bytes_out, 0, FT_DARK_HISTORY_BYTES_MAX);
  uint8_t* at = put_head(bytes_out, history);
  at = put_table(at, &history->scanners_own);
  at = put_jumpers(at, history);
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
         (memcmp(bytes, MAGIC, MAGIC_BYTES) == 0 ||
          memcmp(bytes, MAGIC_WITH_LEVEL_RANGES, MAGIC_BYTES) == 0);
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

static bool are_jumpers_taken(byte_reader* reader, ft_dark_history* history) {
  uint32_t count = take_bits(reader, 8);
  if(count > FT_DARK_JUMPERS_MAX) return false;
  history->jumper_count = count;
  for(uint32_t index = 0; index < count; index++) {
    ft_dark_jumper* jumper = &history->jumpers[index];
    jumper->channel = (uint8_t)take_bits(reader, 8);
    jumper->jumps = (uint8_t)take_bits(reader, 8);
    jumper->window_pixel = (uint16_t)take_little_endian16(reader);
    jumper->largest_jump = (uint16_t)take_little_endian16(reader);
    jumper->last_day_since_1970_or_0 = (uint16_t)take_little_endian16(reader);
    if(jumper->channel >= FT_DARK_CHANNELS ||
       jumper->window_pixel >= FT_CCD_PIXELS_READ) {
      return false;
    }
  }
  return true;
}

static void turn_level_ranges_into_single_jumps(ft_dark_history* history) {
  uint32_t kept = 0;
  for(uint32_t index = 0; index < history->jumper_count; index++) {
    ft_dark_jumper jumper = history->jumpers[index];
    int16_t lowest = (int16_t)jumper.largest_jump;
    int16_t highest = (int16_t)jumper.last_day_since_1970_or_0;
    bool is_range_known = lowest != FT_DARK_LEVEL_UNKNOWN && highest >= lowest;
    int32_t range = is_range_known ? highest - lowest : 0;
    if(range > FT_DARK_LEVEL_CHANGE_OF_A_JUMP) {
      history->settled_level[jumper.channel][jumper.window_pixel] =
        FT_DARK_LEVEL_UNKNOWN;
    }
    if(jumper.jumps == 0) continue;
    jumper.jumps = 1;
    jumper.largest_jump = (uint16_t)range;
    jumper.last_day_since_1970_or_0 = FT_DARK_DAY_UNKNOWN;
    history->jumpers[kept++] = jumper;
  }
  history->jumper_count = kept;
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
  history->last_scan_with_a_jump.boot = take_little_endian32(&reader);
  history->last_scan_with_a_jump.task = take_little_endian32(&reader);
  history->last_scan_with_a_jump.crop_or_0_for_the_window =
    take_little_endian32(&reader);
  level_code code;
  bool is_taken = is_table_taken(&reader, &history->scanners_own) &&
                  are_jumpers_taken(&reader, history) &&
                  is_level_code_taken(&reader, &code) &&
                  are_levels_taken(&reader, code, history->settled_level[0]) &&
                  are_levels_taken(&reader, code, history->settled_level[1]) &&
                  are_levels_taken(&reader, code, history->settled_level[2]);
  if(is_taken && memcmp(bytes, MAGIC_WITH_LEVEL_RANGES, MAGIC_BYTES) == 0) {
    turn_level_ranges_into_single_jumps(history);
  }
  return is_taken;
}

int32_t ft_read_dark_history(ft_dark_history* history, const uint8_t* bytes,
                             size_t length, ft_err* error) {
  if(is_history_taken(history, bytes, length)) return 0;
  return ft_fail(error, "dark history: damaged, or from another version");
}
