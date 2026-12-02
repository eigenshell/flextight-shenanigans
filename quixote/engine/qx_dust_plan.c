/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qx_dust_plan.h"

#include <math.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include "ft_text.h"
#include "qx_json.h"
#include "qx_text.h"

static const int32_t MEASURED_PPIS[] = {525,  1220, 1730, 2450, 3000,
                                        3460, 4000, 4800, 6300};
#define SCALE_ZERO_PPI 6300.0
#define SCALE_HALVINGS_PER_UNIT 4.0
#define TILE_WITH_CONTEXT_SIDE_PIXELS \
  (QX_DUST_TILE_SIDE_PIXELS + 2 * QX_DUST_TILE_CONTEXT_PIXELS)
#define CARRIED_ROWS (2 * QX_DUST_REPAIR_REACH_ROWS)
#define MOST_BAND_ROWS \
  (CARRIED_ROWS + QX_DUST_TILE_SIDE_PIXELS + QX_DUST_TILE_CONTEXT_PIXELS)
#define LIFT_ROWS (CARRIED_ROWS + QX_DUST_TILE_SIDE_PIXELS)
#define MOST_PLANE_ROWS (QX_DUST_SUB_BAND_ROWS + 2 * QX_DUST_REPAIR_REACH_ROWS)
#define FLOAT16_BYTES 2
#define LIFT_COLOUR_FLOAT16S 3
#define LIFT_SPARE_FLOAT16S 1
#define LIFT_PIXEL_BYTES \
  ((LIFT_COLOUR_FLOAT16S + LIFT_SPARE_FLOAT16S) * FLOAT16_BYTES)
#define SAMPLES_PER_PIXEL 3
#define WORKGROUP_SIDE 16
#define OUT_SHADER_WORKGROUP_SIZE 256
#define GPU_BUFFER_ALIGN_BYTES 16
#define MOST_UNIFORM_WORDS 16
#define FLOATS_PER_VEC4 4
#define LIFT_COUNT 2
#define SPOT_GROW_RADIUS 2
#define GATE_EDGE_GROW_RADIUS 1
#define WEIGHT_GROW_RADIUS 2

enum blur_axis { BLUR_ALONG_X = 0, BLUR_ALONG_Y = 1 };

typedef struct frame_plan {
  uint32_t columns;
  uint32_t rows;
  uint32_t scale_float32_bits;
  qx_dust_model network;
  qx_dust_kernel_span blur_kernels[QX_DUST_BLUR_COUNT];
  uint32_t ellipse_bits_by_radius[3];
} frame_plan;

static void write_like_js_string_of_number(double number,
                                           ft_text_buffer* buffer) {
  if(isnan(number)) {
    ft_append_text(buffer, "NaN");
  } else if(isinf(number)) {
    ft_append_text(buffer, number > 0 ? "Infinity" : "-Infinity");
  } else if(number == 0) {
    ft_append_text(buffer, "0");
  } else if(number == floor(number)) {
    qx_json_write_js_whole(number, buffer);
  } else {
    for(int digits = 1; digits <= 17; digits++) {
      char text[32];
      ft_text_buffer try_buffer = {text, sizeof text, 0};
      ft_append_format(&try_buffer, "%.*g", digits, number);
      if(strtod(text, NULL) == number || digits == 17) {
        ft_append_text(buffer, text);
        return;
      }
    }
  }
}

double qx_dust_measured_ppi_for_a_look(double scan_ppi, double wanted_ppi) {
  size_t count = sizeof MEASURED_PPIS / sizeof MEASURED_PPIS[0];
  double chosen = 0;
  for(size_t n = 0; n < count; n++) {
    double measured = MEASURED_PPIS[n];
    if(measured <= wanted_ppi && measured <= scan_ppi) chosen = measured;
  }
  if(chosen > 0) return chosen;
  if(MEASURED_PPIS[0] <= scan_ppi) return MEASURED_PPIS[0];
  return scan_ppi;
}

int qx_dust_plan_check(int32_t frame_columns, int32_t frame_rows,
                       double scan_ppi, ft_err* error) {
  if(frame_columns < QX_DUST_SMALLEST_FRAME_SIDE_PIXELS ||
     frame_rows < QX_DUST_SMALLEST_FRAME_SIDE_PIXELS) {
    return ft_fail(error,
                   "a frame of %ld x %ld pixels is too small for dust "
                   "removal",
                   (long)frame_columns, (long)frame_rows);
  }
  size_t count = sizeof MEASURED_PPIS / sizeof MEASURED_PPIS[0];
  for(size_t n = 0; n < count; n++) {
    if(scan_ppi == MEASURED_PPIS[n]) return 0;
  }
  char text[160];
  ft_text_buffer refusal = {text, sizeof text, 0};
  ft_append_text(&refusal, "dust removal is not measured at ");
  write_like_js_string_of_number(scan_ppi, &refusal);
  ft_append_text(&refusal, " ppi (only ");
  for(size_t n = 0; n < count; n++) {
    ft_append_format(&refusal, "%s%ld", n > 0 ? ", " : "",
                     (long)MEASURED_PPIS[n]);
  }
  ft_append_text(&refusal, ")");
  return ft_fail(error, "%s", text);
}

static uint32_t smallest(uint32_t a, uint32_t b) { return a < b ? a : b; }

static uint32_t largest_frame_coordinate(int64_t a, int64_t b) {
  return (uint32_t)(a > b ? a : b);
}

static uint32_t sub_band_out_words(uint64_t sub_band_samples) {
  return (uint32_t)((sub_band_samples + 1) / 2);
}

static uint32_t float32_bits(float value) {
  uint32_t bits;
  memcpy(&bits, &value, sizeof value);
  return bits;
}

static uint32_t workgroups_covering(uint32_t count) {
  return (count + WORKGROUP_SIDE - 1) / WORKGROUP_SIDE;
}

static uint64_t gpu_buffer_size_bytes(uint64_t bytes) {
  uint64_t size = (bytes + GPU_BUFFER_ALIGN_BYTES - 1) /
                  GPU_BUFFER_ALIGN_BYTES *
                  GPU_BUFFER_ALIGN_BYTES;
  return size > GPU_BUFFER_ALIGN_BYTES ? size : GPU_BUFFER_ALIGN_BYTES;
}

static uint64_t bytes_of_16_bit_samples_in_whole_u32s(uint64_t sample_count) {
  return (sample_count + 1) / 2 * 4;
}

static void write_dispatch(ft_text_buffer* buffer, bool is_first_in_list,
                           const char* slot_name,
                           int32_t slot_number_or_negative,
                           const uint32_t workgroups[3],
                           const uint32_t* uniform_words, size_t word_count) {
  ft_append_format(buffer, "%s{\"slot\":\"%s", is_first_in_list ? "" : ",",
                   slot_name);
  if(slot_number_or_negative >= 0)
    ft_append_format(buffer, "%ld", (long)slot_number_or_negative);
  ft_append_format(buffer, "\",\"groups\":[%lu,%lu,%lu],\"words\":[",
                   (unsigned long)workgroups[0], (unsigned long)workgroups[1],
                   (unsigned long)workgroups[2]);
  for(size_t i = 0; i < word_count; i++) {
    ft_append_format(buffer, "%s%lu", i > 0 ? "," : "",
                     (unsigned long)uniform_words[i]);
  }
  ft_append_text(buffer, "]}");
}

static size_t blur_words(uint32_t* words, uint32_t width, uint32_t rows,
                         uint32_t planes, enum blur_axis axis,
                         uint32_t first_frame_row, uint32_t frame_rows,
                         const qx_dust_kernel_span* kernel,
                         uint32_t source_offset_floats,
                         uint32_t target_offset_floats) {
  const uint32_t values[] = {width,
                             rows,
                             planes,
                             (uint32_t)axis,
                             first_frame_row,
                             frame_rows,
                             kernel->radius_taps,
                             kernel->first_tap_index,
                             source_offset_floats,
                             target_offset_floats};
  memcpy(words, values, sizeof values);
  return sizeof values / sizeof values[0];
}

static size_t conv_3x3_words(uint32_t* words, const qx_dust_model* network,
                             int conv_index, uint32_t width, uint32_t height,
                             bool is_first_of_up_block_reading_level_below,
                             int level, uint32_t below_width,
                             uint32_t below_height) {
  const qx_dust_conv_shape* shape = &network->conv_shapes[conv_index];
  uint32_t weights_offset_vec4s =
    network->weights_offset_floats[conv_index] / FLOATS_PER_VEC4;
  uint32_t biases_offset_floats = network->biases_offset_floats[conv_index];
  const uint32_t FOLLOWED_BY_RELU = 1;
  if(is_first_of_up_block_reading_level_below) {
    const uint32_t values[] = {width,
                               height,
                               network->channels_per_level[level + 1],
                               network->channels_per_level[level],
                               shape->output_channels,
                               weights_offset_vec4s,
                               biases_offset_floats,
                               FOLLOWED_BY_RELU,
                               below_width,
                               below_height,
                               1};
    memcpy(words, values, sizeof values);
    return sizeof values / sizeof values[0];
  }
  const uint32_t values[] = {width,
                             height,
                             shape->input_channels,
                             0,
                             shape->output_channels,
                             weights_offset_vec4s,
                             biases_offset_floats,
                             FOLLOWED_BY_RELU,
                             0,
                             0,
                             0};
  memcpy(words, values, sizeof values);
  return sizeof values / sizeof values[0];
}

static void write_tile(const frame_plan* plan, ft_text_buffer* buffer,
                       uint32_t tile_top_row, uint32_t tile_end_row,
                       uint32_t band_and_lift_top_row,
                       uint32_t tile_left_column, uint32_t lift_index,
                       bool is_first) {
  uint32_t band_top = band_and_lift_top_row;
  uint32_t left = tile_left_column;
  uint32_t context_top = largest_frame_coordinate(
    (int64_t)tile_top_row - QX_DUST_TILE_CONTEXT_PIXELS, 0);
  uint32_t context_bottom =
    smallest(plan->rows, tile_end_row + QX_DUST_TILE_CONTEXT_PIXELS);
  uint32_t context_left =
    largest_frame_coordinate((int64_t)left - QX_DUST_TILE_CONTEXT_PIXELS, 0);
  uint32_t context_right =
    smallest(plan->columns,
             left + QX_DUST_TILE_SIDE_PIXELS + QX_DUST_TILE_CONTEXT_PIXELS);
  uint32_t width = context_right - context_left;
  uint32_t height = context_bottom - context_top;
  uint32_t own_columns =
    smallest(QX_DUST_TILE_SIDE_PIXELS, plan->columns - left);
  uint32_t level_widths[QX_DUST_LEVELS];
  uint32_t level_heights[QX_DUST_LEVELS];
  level_widths[0] = width;
  level_heights[0] = height;
  for(int k = 1; k < QX_DUST_LEVELS; k++) {
    level_widths[k] = level_widths[k - 1] >> 1;
    level_heights[k] = level_heights[k - 1] >> 1;
  }
  const qx_dust_model* network = &plan->network;
  ft_append_format(buffer, "%s{\"median\":[%lu,%lu,%lu,%lu],\"dispatches\":[",
                   is_first ? "" : ",", (unsigned long)context_top,
                   (unsigned long)context_bottom, (unsigned long)context_left,
                   (unsigned long)context_right);
  uint32_t words[MOST_UNIFORM_WORDS];
  uint32_t groups[3] = {workgroups_covering(width), workgroups_covering(height),
                        1};
  const uint32_t MEDIAN_FILLED_IN_BY_PAGE = 0;
  const uint32_t prep[] = {plan->columns,
                           context_left,
                           context_top - band_top,
                           width,
                           height,
                           MEDIAN_FILLED_IN_BY_PAGE,
                           MEDIAN_FILLED_IN_BY_PAGE,
                           MEDIAN_FILLED_IN_BY_PAGE,
                           plan->scale_float32_bits};
  write_dispatch(buffer, true, "prep", -1, groups, prep,
                 sizeof prep / sizeof prep[0]);
  const qx_dust_kernel_span* input =
    &plan->blur_kernels[QX_DUST_BLUR_NETWORK_INPUT];
  size_t count =
    blur_words(words, width, height, 3, BLUR_ALONG_X, 0, height, input, 0, 0);
  write_dispatch(buffer, false, "blurX", -1, groups, words, count);
  count = blur_words(words, width, height, 3, BLUR_ALONG_Y, 0, height, input, 0,
                     3 * width * height);
  write_dispatch(buffer, false, "blurY", -1, groups, words, count);
  int n = 0;
  for(int k = 0; k < QX_DUST_LEVELS; k++) {
    if(k > 0) {
      const uint32_t pool[] = {level_widths[k], level_heights[k],
                               level_widths[k - 1], level_heights[k - 1]};
      const uint32_t pool_groups[3] = {workgroups_covering(level_widths[k]),
                                       workgroups_covering(level_heights[k]),
                                       network->channels_per_level[k - 1]};
      write_dispatch(buffer, false, "pool", k, pool_groups, pool, 4);
    }
    const uint32_t conv_groups[3] = {
      workgroups_covering(level_widths[k]),
      workgroups_covering(level_heights[k]),
      network->channels_per_level[k] / WORKGROUP_SIDE};
    for(int q = 0; q < 2; q++, n++) {
      count = conv_3x3_words(words, network, n, level_widths[k],
                             level_heights[k], false, k, 0, 0);
      write_dispatch(buffer, false, "conv", n, conv_groups, words, count);
    }
  }
  for(int k = QX_DUST_LEVELS - 2; k >= 0; k--) {
    const uint32_t conv_groups[3] = {
      workgroups_covering(level_widths[k]),
      workgroups_covering(level_heights[k]),
      network->channels_per_level[k] / WORKGROUP_SIDE};
    for(int q = 0; q < 2; q++, n++) {
      count =
        conv_3x3_words(words, network, n, level_widths[k], level_heights[k],
                       q == 0, k, level_widths[k + 1], level_heights[k + 1]);
      write_dispatch(buffer, false, "conv", n, conv_groups, words, count);
    }
  }
  const uint32_t head_weights_offset_floats = network->weights_offset_floats[n];
  const uint32_t head[] = {width,
                           height,
                           left - context_left,
                           tile_top_row - context_top,
                           own_columns,
                           tile_end_row - tile_top_row,
                           plan->columns,
                           left,
                           tile_top_row - band_top,
                           head_weights_offset_floats,
                           network->biases_offset_floats[n]};
  const uint32_t head_groups[3] = {
    workgroups_covering(own_columns),
    workgroups_covering(tile_end_row - tile_top_row), 1};
  write_dispatch(buffer, false, "head", (int32_t)lift_index, head_groups, head,
                 sizeof head / sizeof head[0]);
  ft_append_text(buffer, "]}");
}

static size_t add_grow_words(uint32_t* words, size_t repair_word_count,
                             uint32_t grow_radius, uint32_t ellipse_bits) {
  words[repair_word_count] = grow_radius;
  words[repair_word_count + 1] = ellipse_bits;
  return repair_word_count + 2;
}

static void write_sub_band(const frame_plan* plan, ft_text_buffer* buffer,
                           uint32_t from_row, uint32_t end_row,
                           uint32_t band_and_lift_top_row, uint32_t lift_index,
                           bool is_first) {
  uint32_t from = from_row;
  uint32_t to = end_row;
  uint32_t band_top = band_and_lift_top_row;
  uint32_t width = plan->columns;
  uint32_t frame_rows = plan->rows;
  uint32_t sub_top =
    largest_frame_coordinate((int64_t)from - QX_DUST_REPAIR_REACH_ROWS, 0);
  uint32_t rows =
    smallest(frame_rows, to + QX_DUST_REPAIR_REACH_ROWS) - sub_top;
  uint64_t samples = (uint64_t)(to - from) * width * SAMPLES_PER_PIXEL;
  uint32_t out_words = sub_band_out_words(samples);
  ft_append_format(buffer, "%s{\"read\":%lu,\"bytes\":%llu,\"dispatches\":[",
                   is_first ? "" : ",", (unsigned long)out_words * 4,
                   (unsigned long long)samples * 2);
  const uint32_t lift_top_row = band_top;
  const uint32_t repair_words[] = {width,        rows,     sub_top, frame_rows,
                                   lift_top_row, band_top, from,    to - from};
  size_t repair_word_count = sizeof repair_words / sizeof repair_words[0];
  uint32_t words[MOST_UNIFORM_WORDS];
  memcpy(words, repair_words, sizeof repair_words);
  const uint32_t groups[3] = {workgroups_covering(width),
                              workgroups_covering(rows), 1};
  write_dispatch(buffer, true, "accept", (int32_t)lift_index, groups,
                 repair_words, repair_word_count);
  write_dispatch(buffer, false, "spots", -1, groups, repair_words,
                 repair_word_count);
  size_t grow_count =
    add_grow_words(words, repair_word_count, SPOT_GROW_RADIUS,
                   plan->ellipse_bits_by_radius[SPOT_GROW_RADIUS]);
  write_dispatch(buffer, false, "grow", -1, groups, words, grow_count);
  grow_count =
    add_grow_words(words, repair_word_count, GATE_EDGE_GROW_RADIUS,
                   plan->ellipse_bits_by_radius[GATE_EDGE_GROW_RADIUS]);
  write_dispatch(buffer, false, "edgeGrow", -1, groups, words, grow_count);
  uint32_t blur[MOST_UNIFORM_WORDS];
  const qx_dust_kernel_span* gate = &plan->blur_kernels[QX_DUST_BLUR_GATE_EDGE];
  const qx_dust_kernel_span* weight =
    &plan->blur_kernels[QX_DUST_BLUR_COLOUR_WEIGHT_EDGE];
  const qx_dust_kernel_span* colour =
    &plan->blur_kernels[QX_DUST_BLUR_COLOUR_SMOOTHING];
  size_t count = blur_words(blur, width, rows, 1, BLUR_ALONG_X, sub_top,
                            frame_rows, gate, 0, 0);
  write_dispatch(buffer, false, "edgeX", -1, groups, blur, count);
  blur_words(blur, width, rows, 1, BLUR_ALONG_Y, sub_top, frame_rows, gate, 0,
             0);
  write_dispatch(buffer, false, "edgeY", -1, groups, blur, count);
  grow_count = add_grow_words(words, repair_word_count, WEIGHT_GROW_RADIUS,
                              plan->ellipse_bits_by_radius[WEIGHT_GROW_RADIUS]);
  write_dispatch(buffer, false, "weightGrow", -1, groups, words, grow_count);
  blur_words(blur, width, rows, 1, BLUR_ALONG_X, sub_top, frame_rows, weight, 0,
             0);
  write_dispatch(buffer, false, "weightX", -1, groups, blur, count);
  blur_words(blur, width, rows, 1, BLUR_ALONG_Y, sub_top, frame_rows, weight, 0,
             0);
  write_dispatch(buffer, false, "weightY", -1, groups, blur, count);
  write_dispatch(buffer, false, "lifted", (int32_t)lift_index, groups,
                 repair_words, repair_word_count);
  blur_words(blur, width, rows, 3, BLUR_ALONG_X, sub_top, frame_rows, colour, 0,
             0);
  write_dispatch(buffer, false, "colourX", -1, groups, blur, count);
  blur_words(blur, width, rows, 3, BLUR_ALONG_Y, sub_top, frame_rows, colour, 0,
             0);
  write_dispatch(buffer, false, "colourY", -1, groups, blur, count);
  const uint32_t out_groups[3] = {
    (out_words + OUT_SHADER_WORKGROUP_SIZE - 1) / OUT_SHADER_WORKGROUP_SIZE, 1,
    1};
  write_dispatch(buffer, false, "out", -1, out_groups, repair_words,
                 repair_word_count);
  ft_append_text(buffer, "]}");
}

static void write_tile_row(const frame_plan* plan, ft_text_buffer* buffer,
                           uint32_t tile_row_index, uint32_t tile_row_count) {
  uint32_t row = tile_row_index;
  uint32_t frame_rows = plan->rows;
  uint32_t row_samples = plan->columns * SAMPLES_PER_PIXEL;
  uint32_t tile_top = row * QX_DUST_TILE_SIDE_PIXELS;
  uint32_t tile_end = smallest(frame_rows, tile_top + QX_DUST_TILE_SIDE_PIXELS);
  uint32_t band_top =
    largest_frame_coordinate((int64_t)tile_top - CARRIED_ROWS, 0);
  uint32_t band_end =
    smallest(frame_rows, tile_end + QX_DUST_TILE_CONTEXT_PIXELS);
  uint64_t samples = (uint64_t)(band_end - band_top) * row_samples;
  uint32_t ready_rows =
    smallest(frame_rows,
             tile_top + QX_DUST_TILE_SIDE_PIXELS + QX_DUST_TILE_CONTEXT_PIXELS);
  uint32_t next_band_top_row = largest_frame_coordinate(
    (int64_t)(row + 1) * QX_DUST_TILE_SIDE_PIXELS - CARRIED_ROWS, 0);
  uint32_t lift_index = row % LIFT_COUNT;
  ft_append_format(buffer,
                   "%s{\"ready\":%lu,\"keep\":%lu,\"top\":%lu,"
                   "\"samples\":%llu,\"lift\":%lu,\"carry\":",
                   row > 0 ? "," : "", (unsigned long)ready_rows,
                   (unsigned long)next_band_top_row, (unsigned long)band_top,
                   (unsigned long long)(samples + (samples & 1)),
                   (unsigned long)lift_index);
  if(tile_top > band_top) {
    uint32_t above_band_top = largest_frame_coordinate(
      (int64_t)tile_top - QX_DUST_TILE_SIDE_PIXELS - CARRIED_ROWS, 0);
    uint64_t pixel_bytes = (uint64_t)plan->columns * LIFT_PIXEL_BYTES;
    ft_append_format(
      buffer, "[%llu,%llu]",
      (unsigned long long)((band_top - above_band_top) * pixel_bytes),
      (unsigned long long)((tile_top - band_top) * pixel_bytes));
  } else {
    ft_append_text(buffer, "null");
  }
  ft_append_text(buffer, ",\"tiles\":[");
  for(uint32_t left = 0; left < plan->columns;
      left += QX_DUST_TILE_SIDE_PIXELS) {
    write_tile(plan, buffer, tile_top, tile_end, band_top, left, lift_index,
               left == 0);
  }
  ft_append_text(buffer, "],\"subs\":[");
  uint32_t first_finished_row =
    row > 0 ? tile_top - QX_DUST_REPAIR_REACH_ROWS : 0;
  uint32_t end_finished_row = row + 1 == tile_row_count
                                ? frame_rows
                                : tile_end - QX_DUST_REPAIR_REACH_ROWS;
  for(uint32_t from = first_finished_row; from < end_finished_row;
      from += QX_DUST_SUB_BAND_ROWS) {
    write_sub_band(plan, buffer, from,
                   smallest(end_finished_row, from + QX_DUST_SUB_BAND_ROWS),
                   band_top, lift_index, from == first_finished_row);
  }
  ft_append_text(buffer, "]}");
}

static void write_buffers(const frame_plan* plan, ft_text_buffer* buffer) {
  const qx_dust_model* network = &plan->network;
  uint64_t row_samples = (uint64_t)plan->columns * SAMPLES_PER_PIXEL;
  uint64_t columns = plan->columns;
  ft_append_format(
    buffer, "\"buffers\":{\"input\":%llu,\"blur\":%llu",
    (unsigned long long)gpu_buffer_size_bytes((uint64_t)QX_DUST_INPUT_PLANES *
                                              TILE_WITH_CONTEXT_SIDE_PIXELS *
                                              TILE_WITH_CONTEXT_SIDE_PIXELS *
                                              4),
    (unsigned long long)gpu_buffer_size_bytes((uint64_t)3 *
                                              TILE_WITH_CONTEXT_SIDE_PIXELS *
                                              TILE_WITH_CONTEXT_SIDE_PIXELS *
                                              4));
  const char* names[] = {"conv", "block"};
  for(int part = 0; part < 2; part++) {
    ft_append_format(buffer, ",\"%s\":[", names[part]);
    for(int k = 0; k < QX_DUST_LEVELS; k++) {
      uint64_t side = TILE_WITH_CONTEXT_SIDE_PIXELS >> k;
      ft_append_format(buffer, "%s%llu", k > 0 ? "," : "",
                       (unsigned long long)gpu_buffer_size_bytes(
                         network->channels_per_level[k] * side * side * 4));
    }
    ft_append_text(buffer, "]");
  }
  ft_append_text(buffer, ",\"pool\":[");
  for(int k = 1; k < QX_DUST_LEVELS; k++) {
    uint64_t side = TILE_WITH_CONTEXT_SIDE_PIXELS >> k;
    ft_append_format(buffer, "%s%llu", k > 1 ? "," : "",
                     (unsigned long long)gpu_buffer_size_bytes(
                       network->channels_per_level[k - 1] * side * side * 4));
  }
  ft_append_format(
    buffer,
    "],\"band\":%llu,\"lift\":%llu,\"plane\":%llu,\"planes3\":%llu,"
    "\"out\":%llu}",
    (unsigned long long)gpu_buffer_size_bytes(
      bytes_of_16_bit_samples_in_whole_u32s(MOST_BAND_ROWS * row_samples)),
    (unsigned long long)gpu_buffer_size_bytes(
      LIFT_ROWS * columns * LIFT_PIXEL_BYTES),
    (unsigned long long)gpu_buffer_size_bytes(MOST_PLANE_ROWS * columns * 4),
    (unsigned long long)gpu_buffer_size_bytes(
      3 * MOST_PLANE_ROWS * columns * 4),
    (unsigned long long)gpu_buffer_size_bytes(
      bytes_of_16_bit_samples_in_whole_u32s(QX_DUST_SUB_BAND_ROWS *
                                            row_samples)));
}

static int32_t write_plan(const void* context, ft_text_buffer* buffer,
                          ft_err* error) {
  (void)error;
  const frame_plan* plan = context;
  ft_append_text(buffer, "{");
  write_buffers(plan, buffer);
  ft_append_text(buffer, ",\"rows\":[");
  uint32_t row_count =
    (plan->rows + QX_DUST_TILE_SIDE_PIXELS - 1) / QX_DUST_TILE_SIDE_PIXELS;
  for(uint32_t row = 0; row < row_count; row++) {
    write_tile_row(plan, buffer, row, row_count);
  }
  ft_append_text(buffer, "]}");
  return 0;
}

char* qx_dust_plan(int32_t frame_columns, int32_t frame_rows, double scan_ppi,
                   const uint32_t channels_per_level[QX_DUST_LEVELS],
                   ft_err* error) {
  if(qx_dust_plan_check(frame_columns, frame_rows, scan_ppi, error) != 0)
    return NULL;
  frame_plan plan;
  memset(&plan, 0, sizeof plan);
  plan.columns = (uint32_t)frame_columns;
  plan.rows = (uint32_t)frame_rows;
  float scale =
    (float)(log2(SCALE_ZERO_PPI / scan_ppi) / SCALE_HALVINGS_PER_UNIT);
  plan.scale_float32_bits = float32_bits(scale);
  qx_dust_model_place_convs(channels_per_level, &plan.network);
  qx_dust_place_blur_kernels(plan.blur_kernels);
  for(int32_t r = 0; r < 3; r++)
    plan.ellipse_bits_by_radius[r] = qx_dust_ellipse_bits_row_major(r);
  return qx_write_into_new_text(write_plan, &plan, error);
}
