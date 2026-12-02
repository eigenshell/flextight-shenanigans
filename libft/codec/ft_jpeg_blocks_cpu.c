/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "ft_jpeg_blocks.h"

#define TEN_BIT_COUNTS 10

#define CONSTANT_FRACTION_BITS 13
#define PASS1_EXTRA_BITS 2
#define FIX_0_298631336 2446
#define FIX_0_390180644 3196
#define FIX_0_541196100 4433
#define FIX_0_765366865 6270
#define FIX_0_899976223 7373
#define FIX_1_175875602 9633
#define FIX_1_501321110 12299
#define FIX_1_847759065 15137
#define FIX_1_961570560 16069
#define FIX_2_053119869 16819
#define FIX_2_562915447 20995
#define FIX_3_072711026 25172
#define ROUNDED_SHIFT_RIGHT(value, bits) \
  (((value) + (INT64_C(1) << ((bits) - 1))) >> (bits))
enum { PASS_ROWS, PASS_COLUMNS };

static void transform_block_as_jfdctint(int64_t* level_shifted_samples) {
  int64_t* data = level_shifted_samples;
  for(uint32_t pass = PASS_ROWS; pass <= PASS_COLUMNS; pass++) {
    for(uint32_t line = 0; line < 8; line++) {
      int64_t* p = pass == PASS_COLUMNS ? data + line : data + line * 8;
      uint32_t neighbour_distance = pass == PASS_COLUMNS ? 8 : 1;
      uint32_t stride = neighbour_distance;
      uint32_t shift = pass == PASS_COLUMNS
                         ? CONSTANT_FRACTION_BITS + PASS1_EXTRA_BITS
                         : CONSTANT_FRACTION_BITS - PASS1_EXTRA_BITS;
      int64_t t0 = p[0] + p[7 * stride];
      int64_t t7 = p[0] - p[7 * stride];
      int64_t t1 = p[stride] + p[6 * stride];
      int64_t t6 = p[stride] - p[6 * stride];
      int64_t t2 = p[2 * stride] + p[5 * stride];
      int64_t t5 = p[2 * stride] - p[5 * stride];
      int64_t t3 = p[3 * stride] + p[4 * stride];
      int64_t t4 = p[3 * stride] - p[4 * stride];
      int64_t t10 = t0 + t3;
      int64_t t13 = t0 - t3;
      int64_t t11 = t1 + t2;
      int64_t t12 = t1 - t2;
      if(pass == PASS_COLUMNS) {
        p[0] = ROUNDED_SHIFT_RIGHT(t10 + t11, PASS1_EXTRA_BITS);
        p[4 * stride] = ROUNDED_SHIFT_RIGHT(t10 - t11, PASS1_EXTRA_BITS);
      } else {
        p[0] = (t10 + t11) * (1 << PASS1_EXTRA_BITS);
        p[4 * stride] = (t10 - t11) * (1 << PASS1_EXTRA_BITS);
      }
      int64_t z1 = (t12 + t13) * FIX_0_541196100;
      p[2 * stride] = ROUNDED_SHIFT_RIGHT(z1 + t13 * FIX_0_765366865, shift);
      p[6 * stride] = ROUNDED_SHIFT_RIGHT(z1 - t12 * FIX_1_847759065, shift);
      z1 = t4 + t7;
      int64_t z2 = t5 + t6;
      int64_t z3 = t4 + t6;
      int64_t z4 = t5 + t7;
      int64_t z5 = (z3 + z4) * FIX_1_175875602;
      t4 *= FIX_0_298631336;
      t5 *= FIX_2_053119869;
      t6 *= FIX_3_072711026;
      t7 *= FIX_1_501321110;
      z1 *= -FIX_0_899976223;
      z2 *= -FIX_2_562915447;
      z3 *= -FIX_1_961570560;
      z4 *= -FIX_0_390180644;
      z3 += z5;
      z4 += z5;
      p[7 * stride] = ROUNDED_SHIFT_RIGHT(t4 + z1 + z3, shift);
      p[5 * stride] = ROUNDED_SHIFT_RIGHT(t5 + z2 + z4, shift);
      p[3 * stride] = ROUNDED_SHIFT_RIGHT(t6 + z2 + z3, shift);
      p[stride] = ROUNDED_SHIFT_RIGHT(t7 + z1 + z4, shift);
    }
  }
}

#define Y_FROM_RED 19595
#define Y_FROM_GREEN 38470
#define Y_FROM_BLUE 7471
#define CB_FROM_RED 11059
#define CB_FROM_GREEN 21709
#define CB_FROM_BLUE 32768
#define CR_FROM_RED 32768
#define CR_FROM_GREEN 27439
#define CR_FROM_BLUE 5329
#define COLOUR_FRACTION_BITS 16
#define ROUND_HALF 32768
#define ROUND_HALF_MINUS_EPSILON_SO_255_STAYS_255 32767
#define CHROMA_OFFSET (128 << 16)
#define LEVEL_SHIFT 128
#define DCT_OUTPUT_SCALE 8

static uint32_t get_column_repeating_last(uint32_t column, uint32_t width) {
  if(column >= width) return width - 1;
  return column;
}

static int32_t convert_to_ycbcr_component(uint32_t component, int32_t red,
                                          int32_t green, int32_t blue) {
  switch(component) {
    case FT_JPEG_COMPONENT_Y:
      return (Y_FROM_RED * red +
              Y_FROM_GREEN * green +
              Y_FROM_BLUE * blue +
              ROUND_HALF) >>
             COLOUR_FRACTION_BITS;
    case FT_JPEG_COMPONENT_CB:
      return (-CB_FROM_RED * red -
              CB_FROM_GREEN * green +
              CB_FROM_BLUE * blue +
              CHROMA_OFFSET +
              ROUND_HALF_MINUS_EPSILON_SO_255_STAYS_255) >>
             COLOUR_FRACTION_BITS;
    default:
      return (CR_FROM_RED * red -
              CR_FROM_GREEN * green -
              CR_FROM_BLUE * blue +
              CHROMA_OFFSET +
              ROUND_HALF_MINUS_EPSILON_SO_255_STAYS_255) >>
             COLOUR_FRACTION_BITS;
  }
}

static int32_t divide_rounding_half_away_from_zero(int64_t value,
                                                   int64_t divisor) {
  if(value < 0) return (int32_t)(-((-value + divisor / 2) / divisor));
  return (int32_t)((value + divisor / 2) / divisor);
}

#define DERING_OVERSHOOT_MAX 31
#define DERING_OVERSHOOT_PER_DC_STEP 2
#define SAMPLE_CEILING_AFTER_LEVEL_SHIFT 127
#define SAMPLE_FLOOR_NEGATED_AFTER_LEVEL_SHIFT 128

static double interpolate_catmull_rom(double before, double start, double end,
                                      double after, double position,
                                      double run_length) {
  double start_tangent = (end - before) * run_length;
  double end_tangent = (after - start) * run_length;
  double squared = position * position;
  double cubed = squared * position;
  return start * (2 * cubed - 3 * squared + 1) +
         end * (-2 * cubed + 3 * squared) +
         start_tangent * (cubed - 2 * squared + position) +
         end_tangent * (cubed - squared);
}

static int64_t get_zigzag_sample(const int64_t* samples, int32_t position) {
  if(position < 0) position = 0;
  if(position > 63) position = 63;
  return samples[FT_JPEG_NATURAL_INDEX_OF_ZIGZAG[position]];
}

static void overshoot_runs_at_ceiling_to_hide_ringing(int64_t* samples,
                                                      int64_t ceiling,
                                                      int32_t dc_step) {
  int64_t sum = 0;
  int64_t at_ceiling_count = 0;
  for(uint32_t index = 0; index < 64; index++) {
    sum += samples[index];
    if(samples[index] >= ceiling) at_ceiling_count++;
  }
  if(at_ceiling_count == 0 || at_ceiling_count == 64) return;
  int64_t overshoot = DERING_OVERSHOOT_PER_DC_STEP * (int64_t)dc_step;
  if(overshoot > DERING_OVERSHOOT_MAX) overshoot = DERING_OVERSHOOT_MAX;
  int64_t headroom_keeping_dc_in_range =
    (ceiling * 64 - sum) / at_ceiling_count;
  if(overshoot > headroom_keeping_dc_in_range) {
    overshoot = headroom_keeping_dc_in_range;
  }
  int64_t highest = ceiling + overshoot;
  int32_t position = 0;
  while(position < 64) {
    if(get_zigzag_sample(samples, position) < ceiling) {
      position++;
      continue;
    }
    int32_t start = position;
    while(position < 64 && get_zigzag_sample(samples, position) >= ceiling) {
      position++;
    }
    int32_t end = position;
    int64_t before = get_zigzag_sample(samples, start - 1);
    int64_t before_that = get_zigzag_sample(samples, start - 2);
    int64_t after = get_zigzag_sample(samples, end);
    int64_t after_that = get_zigzag_sample(samples, end + 1);
    int64_t start_slope = before - before_that;
    if(start_slope < ceiling - before) start_slope = ceiling - before;
    int64_t end_slope = after - after_that;
    if(end_slope < ceiling - after) end_slope = ceiling - after;
    if(start == 0) start_slope = end_slope;
    if(end == 64) end_slope = start_slope;
    int32_t run_length = end - start;
    double step = 1.0 / (run_length + 1);
    for(int32_t index = 0; index < run_length; index++) {
      double raised = ceil(interpolate_catmull_rom(
        (double)(ceiling - start_slope), (double)ceiling, (double)ceiling,
        (double)(ceiling - end_slope), step * (index + 1), run_length));
      int64_t value = (int64_t)raised;
      if(value > highest) value = highest;
      if(value < ceiling) value = ceiling;
      samples[FT_JPEG_NATURAL_INDEX_OF_ZIGZAG[start + index]] = value;
    }
  }
}

static void overshoot_clipped_runs_to_hide_ringing(int64_t* samples,
                                                   int32_t dc_step) {
  overshoot_runs_at_ceiling_to_hide_ringing(
    samples, SAMPLE_CEILING_AFTER_LEVEL_SHIFT, dc_step);
  for(uint32_t index = 0; index < 64; index++) samples[index] = -samples[index];
  overshoot_runs_at_ceiling_to_hide_ringing(
    samples, SAMPLE_FLOOR_NEGATED_AFTER_LEVEL_SHIFT, dc_step);
  for(uint32_t index = 0; index < 64; index++) samples[index] = -samples[index];
}

#define TRELLIS_LAMBDA_NUMERATOR 27554.493735033717
#define TRELLIS_LAMBDA_TEXTURE_KNEE 92681.90002368316
#define LARGEST_AC_MAGNITUDE_IN_TEN_BITS 1023
#define NO_PATH (-1)
#define BLOCK_START 0

#define LARGEST_AC_RATE_SAVING_BITS 26.0

typedef struct trellis_candidate {
  int32_t value;
  uint32_t bit_count;
  double distortion;
} trellis_candidate;

typedef struct trellis_node {
  double cost;
  int32_t previous;
  int32_t value;
} trellis_node;

typedef double ac_rate_bits_by_zero_run_and_bit_count[64][TEN_BIT_COUNTS + 1];

static void tabulate_ac_rate_bits(const uint32_t* ac_code_bits_by_symbol,
                                  ac_rate_bits_by_zero_run_and_bit_count rate) {
  for(uint32_t zero_run = 0; zero_run < 64; zero_run++) {
    for(uint32_t bits = 1; bits <= TEN_BIT_COUNTS; bits++) {
      rate[zero_run][bits] =
        (zero_run / 16) * ac_code_bits_by_symbol[FT_JPEG_SYMBOL_SIXTEEN_ZEROS] +
        ac_code_bits_by_symbol[ft_make_jpeg_ac_symbol(zero_run % 16, bits)] +
        bits;
    }
  }
}

static void quantise_by_rate_distortion_trellis(
  const int32_t* quantisation, const uint32_t* ac_code_bits_by_symbol,
  ac_rate_bits_by_zero_run_and_bit_count rate_bits, const int64_t* transformed,
  int16_t coefficients_natural_order[64]) {
  memset(coefficients_natural_order, 0,
         64 * sizeof *coefficients_natural_order);
  coefficients_natural_order[0] = (int16_t)divide_rounding_half_away_from_zero(
    transformed[0], (int64_t)quantisation[0] * DCT_OUTPUT_SCALE);
  double ac_energy_unscaled = 0;
  for(uint32_t index = 1; index < 64; index++) {
    double unscaled = (double)transformed[index] / DCT_OUTPUT_SCALE;
    ac_energy_unscaled += unscaled * unscaled;
  }
  double lambda = TRELLIS_LAMBDA_NUMERATOR /
                  (TRELLIS_LAMBDA_TEXTURE_KNEE + ac_energy_unscaled / 63);
  trellis_node nodes[64];
  double zeroed_distortion_through[64];
  nodes[BLOCK_START] = (trellis_node){0, NO_PATH, 0};
  zeroed_distortion_through[BLOCK_START] = 0;
  for(int32_t position = 1; position < 64; position++) {
    uint32_t natural = FT_JPEG_NATURAL_INDEX_OF_ZIGZAG[position];
    double magnitude = fabs((double)transformed[natural]);
    double step = (double)quantisation[natural] * DCT_OUTPUT_SCALE;
    double weight =
      lambda / ((double)quantisation[natural] * quantisation[natural]);
    zeroed_distortion_through[position] =
      zeroed_distortion_through[position - 1] + magnitude * magnitude * weight;
    nodes[position] = (trellis_node){HUGE_VAL, NO_PATH, 0};
    int32_t rounded = (int32_t)((magnitude + step / 2) / step);
    if(rounded == 0) continue;
    if(rounded > LARGEST_AC_MAGNITUDE_IN_TEN_BITS) {
      rounded = LARGEST_AC_MAGNITUDE_IN_TEN_BITS;
    }
    trellis_candidate candidates[TEN_BIT_COUNTS];
    uint32_t candidate_count = 0;
    for(uint32_t bits = ft_count_jpeg_magnitude_bits(rounded); bits >= 1;
        bits--) {
      int32_t value = candidate_count == 0 ? rounded : (1 << bits) - 1;
      double error = magnitude - value * step;
      double distortion = error * error * weight;
      bool cannot_win_on_rate =
        candidate_count > 0 &&
        distortion >= candidates[0].distortion + LARGEST_AC_RATE_SAVING_BITS;
      if(cannot_win_on_rate) break;
      candidates[candidate_count++] =
        (trellis_candidate){value, bits, distortion};
    }
    for(int32_t previous = position - 1; previous >= BLOCK_START; previous--) {
      if(nodes[previous].previous == NO_PATH && previous != BLOCK_START) {
        continue;
      }
      double zeroed_between = zeroed_distortion_through[position - 1] -
                              zeroed_distortion_through[previous];
      bool can_only_grow_from_here_back =
        zeroed_between >= nodes[position].cost;
      if(can_only_grow_from_here_back) break;
      double reaching = nodes[previous].cost + zeroed_between;
      const double* rate_after_run = rate_bits[position - previous - 1];
      for(uint32_t index = 0; index < candidate_count; index++) {
        const trellis_candidate* candidate = &candidates[index];
        double cost = reaching +
                      candidate->distortion +
                      rate_after_run[candidate->bit_count];
        if(cost < nodes[position].cost) {
          nodes[position] = (trellis_node){cost, previous, candidate->value};
        }
      }
    }
  }
  int32_t best_last = BLOCK_START;
  double best_total = HUGE_VAL;
  for(int32_t last = BLOCK_START; last < 64; last++) {
    if(last != BLOCK_START && nodes[last].previous == NO_PATH) continue;
    double total = nodes[last].cost +
                   zeroed_distortion_through[63] -
                   zeroed_distortion_through[last];
    if(last < 63) total += ac_code_bits_by_symbol[FT_JPEG_SYMBOL_END_OF_BLOCK];
    if(total < best_total) {
      best_total = total;
      best_last = last;
    }
  }
  for(int32_t position = best_last; position != BLOCK_START;
      position = nodes[position].previous) {
    uint32_t natural = FT_JPEG_NATURAL_INDEX_OF_ZIGZAG[position];
    int32_t value = nodes[position].value;
    coefficients_natural_order[natural] =
      (int16_t)(transformed[natural] < 0 ? -value : value);
  }
}

static void quantise_block(const uint8_t* rgb_rows, uint32_t width,
                           uint32_t block_row, uint32_t block_x,
                           uint32_t component,
                           const ft_jpeg_block_tables* tables,
                           ac_rate_bits_by_zero_run_and_bit_count rate_bits,
                           int16_t coefficients_natural_order[64]) {
  int64_t data[64];
  uint32_t table = ft_get_jpeg_table_of_component(component);
  const int32_t* quantisation = tables->quantisation_natural_order[table];
  for(uint32_t y = 0; y < 8; y++) {
    const uint8_t* row =
      rgb_rows + ((size_t)block_row * 8 + y) * (size_t)width * 3;
    for(uint32_t x = 0; x < 8; x++) {
      uint32_t column = get_column_repeating_last(block_x * 8 + x, width);
      const uint8_t* pixel = row + column * 3;
      int32_t value =
        convert_to_ycbcr_component(component, pixel[0], pixel[1], pixel[2]);
      data[y * 8 + x] = value - LEVEL_SHIFT;
    }
  }
  overshoot_clipped_runs_to_hide_ringing(data, quantisation[0]);
  transform_block_as_jfdctint(data);
  quantise_by_rate_distortion_trellis(
    quantisation, tables->ac_code_bits_by_symbol[table], rate_bits, data,
    coefficients_natural_order);
}

void ft_quantise_jpeg_blocks(const uint8_t* rgb_rows_bottom_row_repeated,
                             uint32_t width, uint32_t block_rows,
                             const ft_jpeg_block_tables* tables,
                             int16_t* coefficients_by_block_then_component) {
  ac_rate_bits_by_zero_run_and_bit_count rate_bits[FT_JPEG_TABLE_COUNT];
  for(uint32_t table = 0; table < FT_JPEG_TABLE_COUNT; table++) {
    tabulate_ac_rate_bits(tables->ac_code_bits_by_symbol[table],
                          rate_bits[table]);
  }
  uint32_t blocks_across = (width + 7) / 8;
  int16_t* next = coefficients_by_block_then_component;
  for(uint32_t block_row = 0; block_row < block_rows; block_row++) {
    for(uint32_t block_x = 0; block_x < blocks_across; block_x++) {
      for(uint32_t component = 0; component < FT_JPEG_COMPONENTS; component++) {
        quantise_block(
          rgb_rows_bottom_row_repeated, width, block_row, block_x, component,
          tables, rate_bits[ft_get_jpeg_table_of_component(component)], next);
        next += FT_JPEG_BLOCK_COEFFICIENTS;
      }
    }
  }
}
