/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qx_dust.h"

#include <math.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include "ft_text.h"
#include "qx_json.h"
#include "qx_net_gpu.h"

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
#define SAMPLE_BYTES 2
#define SAMPLE_VALUES 65536
#define SAMPLE_FULL_SCALE 65535.0
#define LEAST_TRANSMITTANCE 1e-5
#define SPARE_BYTES_A_BAND_WRITE_IN_WHOLE_U32S_READS_PAST (2 * SAMPLE_BYTES)
#define WORKGROUP_SIDE 16
#define OUT_SHADER_WORKGROUP_SIZE 256
#define GPU_BUFFER_ALIGN_BYTES 16
#define MOST_UNIFORM_WORDS 16
#define UNIFORM_WORD_BYTES 4
#define WEBGPU_DEFAULT_MIN_UNIFORM_BUFFER_OFFSET_ALIGNMENT 256
#define UNIFORM_SLOT_BYTES WEBGPU_DEFAULT_MIN_UNIFORM_BUFFER_OFFSET_ALIGNMENT
#define UNIFORM_BINDING_BYTES (MOST_UNIFORM_WORDS * UNIFORM_WORD_BYTES)
#define SLOTS_PER_STAGE 32
#define STAGE_UNIFORM_BYTES (SLOTS_PER_STAGE * UNIFORM_SLOT_BYTES)
#define STAGES 2
#define FLOATS_PER_VEC4 4
#define FLOAT_BYTES 4
#define LIFT_COUNT 2
#define SPOT_GROW_RADIUS 2
#define GATE_EDGE_GROW_RADIUS 1
#define WEIGHT_GROW_RADIUS 2
#define PREP_FIRST_MEDIAN_WORD 5
#define REPAIR_WORDS 8
#define GROW_RADIUS_WORD REPAIR_WORDS
#define GROW_ELLIPSE_WORD (REPAIR_WORDS + 1)
#define REPAIR_WITH_GROW_WORDS (REPAIR_WORDS + 2)
#define NETWORK_INPUT_COLOURS 3
#define REPAIR_COLOURS 3
#define CONVS_3X3 (QX_DUST_CONVS - QX_DUST_HEAD_CONVS)
#define MEASURED_PPI_COUNT (sizeof MEASURED_PPIS / sizeof MEASURED_PPIS[0])
#define COUNT_OF(array) (sizeof(array) / sizeof((array)[0]))
#define STATIC_ASSERT(condition, name) typedef char name[(condition) ? 1 : -1]
STATIC_ASSERT(UNIFORM_BINDING_BYTES <= UNIFORM_SLOT_BYTES,
              a_dispatchs_uniforms_fit_its_slot);

enum blur_axis { BLUR_ALONG_X = 0, BLUR_ALONG_Y = 1 };

enum buffer {
  BUFFER_INPUT,
  BUFFER_BLUR_BETWEEN_AXES,
  BUFFER_FIRST_CONV_OUT,
  BUFFER_BLOCK_OUT = BUFFER_FIRST_CONV_OUT + QX_DUST_LEVELS,
  BUFFER_POOLED_IN_FROM_LEVEL_1 = BUFFER_BLOCK_OUT + QX_DUST_LEVELS,
  BUFFER_BAND = BUFFER_POOLED_IN_FROM_LEVEL_1 + QX_DUST_LEVELS - 1,
  BUFFER_LIFT,
  BUFFER_SPOTS_THEN_EDGE = BUFFER_LIFT + LIFT_COUNT,
  BUFFER_FOUND_THEN_WEIGHT,
  BUFFER_GROWN,
  BUFFER_BLUR_PLANE_BETWEEN_AXES,
  BUFFER_LUMINANCE,
  BUFFER_CHROMA,
  BUFFER_CHROMA_BETWEEN_AXES,
  BUFFER_CHROMA_SMOOTHED,
  BUFFER_OUT,
  BUFFER_READ,
  BUFFER_UNIFORMS,
  BUFFER_COUNT,
  BUFFER_NETWORK_WEIGHTS = BUFFER_COUNT,
  BUFFER_NETWORK_KERNELS,
  BUFFER_ALL_COUNT
};

enum slot {
  SLOT_PREP,
  SLOT_BLUR_X,
  SLOT_BLUR_Y,
  SLOT_HEAD,
  SLOT_UNET = SLOT_HEAD + LIFT_COUNT,
  SLOT_TILE_END = SLOT_UNET + QX_DUST_LEVELS - 1 + CONVS_3X3,
  SLOT_ACCEPT = SLOTS_PER_STAGE,
  SLOT_SPOTS = SLOT_ACCEPT + LIFT_COUNT,
  SLOT_GROW,
  SLOT_EDGE_GROW,
  SLOT_EDGE_X,
  SLOT_EDGE_Y,
  SLOT_WEIGHT_GROW,
  SLOT_WEIGHT_X,
  SLOT_WEIGHT_Y,
  SLOT_LIFTED,
  SLOT_COLOUR_X = SLOT_LIFTED + LIFT_COUNT,
  SLOT_COLOUR_Y,
  SLOT_OUT,
  SLOT_END
};
STATIC_ASSERT(SLOT_TILE_END <= SLOTS_PER_STAGE &&
                SLOT_END <= STAGES * SLOTS_PER_STAGE,
              every_dispatch_has_its_own_uniform_slot);

enum pipeline {
  PIPELINE_PREP,
  PIPELINE_BLUR,
  PIPELINE_CONV,
  PIPELINE_POOL,
  PIPELINE_HEAD,
  PIPELINE_ACCEPT,
  PIPELINE_SPOTS,
  PIPELINE_DILATE,
  PIPELINE_LIFTED,
  PIPELINE_OUT
};

static const char* const PIPELINE_NAMES[] = {
  [PIPELINE_PREP] = "dust/prep",     [PIPELINE_BLUR] = "dust/blur",
  [PIPELINE_CONV] = "dust/conv",     [PIPELINE_POOL] = "dust/pool",
  [PIPELINE_HEAD] = "dust/head",     [PIPELINE_ACCEPT] = "dust/accept",
  [PIPELINE_SPOTS] = "dust/spots",   [PIPELINE_DILATE] = "dust/dilate",
  [PIPELINE_LIFTED] = "dust/lifted", [PIPELINE_OUT] = "dust/out",
};

#define MOST_STORAGE_BUFFERS 8
#define BINDING_COUNT_BITS 4
#define BINDING_COUNT_MASK ((1u << BINDING_COUNT_BITS) - 1)
#define BINDING(pipeline, storage_buffer_count) \
  ((pipeline) << BINDING_COUNT_BITS | (storage_buffer_count))

enum {
  INPUT = BUFFER_INPUT,
  BETWEEN = BUFFER_BLUR_BETWEEN_AXES,
  CONV_OUT = BUFFER_FIRST_CONV_OUT,
  BLOCK_OUT = BUFFER_BLOCK_OUT,
  POOLED = BUFFER_POOLED_IN_FROM_LEVEL_1 - 1,
  BAND = BUFFER_BAND,
  LIFT = BUFFER_LIFT,
  SPOTS_THEN_EDGE = BUFFER_SPOTS_THEN_EDGE,
  FOUND_THEN_WEIGHT = BUFFER_FOUND_THEN_WEIGHT,
  GROWN = BUFFER_GROWN,
  PLANE_BETWEEN = BUFFER_BLUR_PLANE_BETWEEN_AXES,
  LUMINANCE = BUFFER_LUMINANCE,
  CHROMA = BUFFER_CHROMA,
  CHROMA_BETWEEN = BUFFER_CHROMA_BETWEEN_AXES,
  CHROMA_SMOOTHED = BUFFER_CHROMA_SMOOTHED,
  WEIGHTS = BUFFER_NETWORK_WEIGHTS,
  KERNELS = BUFFER_NETWORK_KERNELS
};

/* clang-format off */
#define POOL(level) \
  BINDING(PIPELINE_POOL, 2), BLOCK_OUT + (level) - 1, POOLED + (level)
#define SECOND_CONV(level) \
  BINDING(PIPELINE_CONV, 4), CONV_OUT + (level), INPUT, WEIGHTS, BLOCK_OUT + (level)
#define DOWN_CONVS(level, from) \
  BINDING(PIPELINE_CONV, 4), from, INPUT, WEIGHTS, CONV_OUT + (level), \
  SECOND_CONV(level)
#define UP_CONVS(level) \
  BINDING(PIPELINE_CONV, 4), BLOCK_OUT + (level) + 1, BLOCK_OUT + (level), \
  WEIGHTS, CONV_OUT + (level), SECOND_CONV(level)

static const uint8_t STAGE_BINDINGS_IN_SLOT_ORDER[] = {
  BINDING(PIPELINE_PREP, 2), BAND, INPUT,
  BINDING(PIPELINE_BLUR, 3), INPUT, BETWEEN, KERNELS,
  BINDING(PIPELINE_BLUR, 3), BETWEEN, INPUT, KERNELS,
  BINDING(PIPELINE_HEAD, 3), BLOCK_OUT, WEIGHTS, LIFT,
  BINDING(PIPELINE_HEAD, 3), BLOCK_OUT, WEIGHTS, LIFT + 1,
  DOWN_CONVS(0, INPUT),
  POOL(1), DOWN_CONVS(1, POOLED + 1),
  POOL(2), DOWN_CONVS(2, POOLED + 2),
  POOL(3), DOWN_CONVS(3, POOLED + 3),
  POOL(4), DOWN_CONVS(4, POOLED + 4),
  UP_CONVS(3), UP_CONVS(2), UP_CONVS(1), UP_CONVS(0),
  BINDING(PIPELINE_ACCEPT, 2), LIFT, SPOTS_THEN_EDGE,
  BINDING(PIPELINE_ACCEPT, 2), LIFT + 1, SPOTS_THEN_EDGE,
  BINDING(PIPELINE_SPOTS, 2), SPOTS_THEN_EDGE, FOUND_THEN_WEIGHT,
  BINDING(PIPELINE_DILATE, 2), FOUND_THEN_WEIGHT, GROWN,
  BINDING(PIPELINE_DILATE, 2), GROWN, SPOTS_THEN_EDGE,
  BINDING(PIPELINE_BLUR, 3), SPOTS_THEN_EDGE, PLANE_BETWEEN, KERNELS,
  BINDING(PIPELINE_BLUR, 3), PLANE_BETWEEN, SPOTS_THEN_EDGE, KERNELS,
  BINDING(PIPELINE_DILATE, 2), GROWN, FOUND_THEN_WEIGHT,
  BINDING(PIPELINE_BLUR, 3), FOUND_THEN_WEIGHT, PLANE_BETWEEN, KERNELS,
  BINDING(PIPELINE_BLUR, 3), PLANE_BETWEEN, FOUND_THEN_WEIGHT, KERNELS,
  BINDING(PIPELINE_LIFTED, 6), LIFT, BAND, SPOTS_THEN_EDGE, GROWN, LUMINANCE, CHROMA,
  BINDING(PIPELINE_LIFTED, 6), LIFT + 1, BAND, SPOTS_THEN_EDGE, GROWN, LUMINANCE, CHROMA,
  BINDING(PIPELINE_BLUR, 3), CHROMA, CHROMA_BETWEEN, KERNELS,
  BINDING(PIPELINE_BLUR, 3), CHROMA_BETWEEN, CHROMA_SMOOTHED, KERNELS,
  BINDING(PIPELINE_OUT, 8), BAND, SPOTS_THEN_EDGE, GROWN, FOUND_THEN_WEIGHT,
    LUMINANCE, CHROMA, CHROMA_SMOOTHED, BUFFER_OUT,
};
/* clang-format on */

struct qx_dust {
  const qx_dust_network* network;
  uint32_t columns;
  uint32_t rows;
  uint32_t scale_float32_bits;
  uint32_t tile_rows;
  uint32_t next_tile_row;
  uint32_t rows_taken;
  uint8_t* held_samples;
  size_t held_capacity_bytes;
  uint32_t held_top_row;
  uint32_t held_row_count;
  uint32_t buffers[BUFFER_ALL_COUNT];
  uint32_t bind_groups[STAGES * SLOTS_PER_STAGE];
  uint8_t uniforms[STAGES * STAGE_UNIFORM_BYTES];
  uint32_t sample_histogram[SAMPLE_VALUES];
};

double qx_dust_measured_ppi_for_a_look(double scan_ppi, double wanted_ppi) {
  double chosen = 0;
  for(size_t n = 0; n < MEASURED_PPI_COUNT; n++) {
    double measured = MEASURED_PPIS[n];
    if(measured <= wanted_ppi && measured <= scan_ppi) chosen = measured;
  }
  if(chosen > 0) return chosen;
  if(MEASURED_PPIS[0] <= scan_ppi) return MEASURED_PPIS[0];
  return scan_ppi;
}

int qx_dust_check(int32_t frame_columns, int32_t frame_rows, double scan_ppi,
                  ft_err* error) {
  if(frame_columns < QX_DUST_SMALLEST_FRAME_SIDE_PIXELS ||
     frame_rows < QX_DUST_SMALLEST_FRAME_SIDE_PIXELS) {
    return ft_fail(error,
                   "a frame of %ld x %ld pixels is too small for dust "
                   "removal",
                   (long)frame_columns, (long)frame_rows);
  }
  for(size_t n = 0; n < MEASURED_PPI_COUNT; n++) {
    if(scan_ppi == MEASURED_PPIS[n]) return 0;
  }
  char text[160];
  ft_text_buffer refusal = {text, sizeof text, 0};
  ft_append_text(&refusal, "dust removal is not measured at ");
  qx_json_write_js_number(scan_ppi, &refusal);
  ft_append_text(&refusal, " ppi (only ");
  for(size_t n = 0; n < MEASURED_PPI_COUNT; n++) {
    ft_append_format(&refusal, "%s%ld", n > 0 ? ", " : "",
                     (long)MEASURED_PPIS[n]);
  }
  ft_append_text(&refusal, ")");
  return ft_fail(error, "%s", text);
}

static int refuse_without_a_gpu_buffer(size_t size_bytes, ft_err* error) {
  return ft_fail(error, "dust removal: the GPU gave no buffer of %lu bytes",
                 (unsigned long)size_bytes);
}

int qx_dust_network_open(const uint8_t* dust_bin, size_t length_bytes,
                         qx_dust_network* network, ft_err* error) {
  memset(network, 0, sizeof *network);
  qx_dust_model model;
  if(qx_dust_model_read(dust_bin, length_bytes, &model, error) != 0) return -1;
  float taps[QX_DUST_BLUR_TAPS_MOST];
  size_t tap_count =
    qx_dust_blur_kernels(network->blur_kernels, taps, QX_DUST_BLUR_TAPS_MOST);
  size_t weights_bytes = model.shader_float_count * FLOAT_BYTES;
  size_t kernels_bytes = (tap_count + FLOATS_PER_VEC4 - 1) /
                         FLOATS_PER_VEC4 *
                         GPU_BUFFER_ALIGN_BYTES;
  int rc = 0;
  network->weights_buffer =
    qx_net_gpu_buffer(weights_bytes, QX_NET_GPU_STORAGE | QX_NET_GPU_COPY_DST);
  if(network->weights_buffer == 0) {
    rc = refuse_without_a_gpu_buffer(weights_bytes, error);
  } else {
    qx_net_gpu_write(network->weights_buffer, 0,
                     model.malloced_shader_weights_and_biases, weights_bytes);
    network->kernels_buffer = qx_net_gpu_buffer(
      kernels_bytes, QX_NET_GPU_STORAGE | QX_NET_GPU_COPY_DST);
    if(network->kernels_buffer == 0) {
      rc = refuse_without_a_gpu_buffer(kernels_bytes, error);
    } else {
      qx_net_gpu_write(network->kernels_buffer, 0, taps,
                       tap_count * FLOAT_BYTES);
    }
  }
  qx_dust_model_free(&model);
  network->shapes_without_weights = model;
  for(int32_t r = 0; r < 3; r++)
    network->ellipse_bits_by_radius[r] = qx_dust_ellipse_bits_row_major(r);
  if(rc != 0) qx_dust_network_close(network);
  return rc;
}

static void release_unless_none(uint32_t* id) {
  if(*id != 0) qx_net_gpu_release(*id);
  *id = 0;
}

void qx_dust_network_close(qx_dust_network* network) {
  release_unless_none(&network->weights_buffer);
  release_unless_none(&network->kernels_buffer);
}

static uint32_t smallest(uint32_t a, uint32_t b) { return a < b ? a : b; }

static uint32_t minus_or_zero(uint32_t coordinate, uint32_t back) {
  return coordinate > back ? coordinate - back : 0;
}

static uint32_t sub_band_out_words(size_t sub_band_samples) {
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

static size_t gpu_buffer_size_bytes(size_t bytes) {
  size_t size = (bytes + GPU_BUFFER_ALIGN_BYTES - 1) /
                GPU_BUFFER_ALIGN_BYTES *
                GPU_BUFFER_ALIGN_BYTES;
  return (size_t)(size > GPU_BUFFER_ALIGN_BYTES ? size
                                                : GPU_BUFFER_ALIGN_BYTES);
}

static size_t bytes_of_16_bit_samples_in_whole_u32s(size_t sample_count) {
  return (sample_count + 1) / 2 * 4;
}

static size_t row_bytes(const qx_dust* dust) {
  return (size_t)dust->columns * SAMPLES_PER_PIXEL * SAMPLE_BYTES;
}

static void dispatch(qx_dust* dust, enum slot to, const uint32_t groups[3],
                     const uint32_t* uniform_words, size_t word_count) {
  memcpy(dust->uniforms + (size_t)to * UNIFORM_SLOT_BYTES, uniform_words,
         word_count * UNIFORM_WORD_BYTES);
  qx_net_gpu_dispatch(dust->bind_groups[to], groups[0], groups[1], groups[2]);
}

static void dispatch_blur_pair(qx_dust* dust, enum slot along_x,
                               const uint32_t groups[3], uint32_t width,
                               uint32_t rows, uint32_t planes,
                               uint32_t first_frame_row, uint32_t frame_rows,
                               qx_dust_blur blur,
                               uint32_t along_y_target_offset_floats) {
  const qx_dust_kernel_span* kernel = &dust->network->blur_kernels[blur];
  for(uint32_t axis = BLUR_ALONG_X; axis <= BLUR_ALONG_Y; axis++) {
    const uint32_t values[] = {
      width,
      rows,
      planes,
      axis,
      first_frame_row,
      frame_rows,
      kernel->radius_taps,
      kernel->first_tap_index,
      0,
      axis == BLUR_ALONG_Y ? along_y_target_offset_floats : 0};
    dispatch(dust, along_x + axis, groups, values, COUNT_OF(values));
  }
}

static void dispatch_conv_3x3(qx_dust* dust, enum slot slot, int conv_index,
                              int level,
                              const uint32_t level_widths[QX_DUST_LEVELS],
                              const uint32_t level_heights[QX_DUST_LEVELS],
                              bool is_first_of_up_block_reading_level_below) {
  const qx_dust_model* network = &dust->network->shapes_without_weights;
  const qx_dust_conv_shape* shape = &network->conv_shapes[conv_index];
  const uint32_t FOLLOWED_BY_RELU = 1;
  const uint32_t groups[3] = {
    workgroups_covering(level_widths[level]),
    workgroups_covering(level_heights[level]),
    network->channels_per_level[level] / WORKGROUP_SIDE};
  uint32_t up = is_first_of_up_block_reading_level_below ? 1 : 0;
  uint32_t skip_channels = up * network->channels_per_level[level];
  const uint32_t values[] = {
    level_widths[level],
    level_heights[level],
    shape->input_channels - skip_channels,
    skip_channels,
    shape->output_channels,
    network->weights_offset_floats[conv_index] / FLOATS_PER_VEC4,
    network->biases_offset_floats[conv_index],
    FOLLOWED_BY_RELU,
    up * level_widths[level + up],
    up * level_heights[level + up],
    up};
  dispatch(dust, slot, groups, values, COUNT_OF(values));
}

static double density_of_sample(int32_t sample) {
  float transmittance = (float)(sample / SAMPLE_FULL_SCALE);
  return (float)-log10(fmax(transmittance, LEAST_TRANSMITTANCE));
}

static void median_densities_from_sample_histograms(
  qx_dust* dust, uint32_t top_row, uint32_t end_row, uint32_t left_column,
  uint32_t end_column, uint32_t median_bits[NETWORK_INPUT_COLOURS]) {
  for(uint32_t colour = 0; colour < NETWORK_INPUT_COLOURS; colour++) {
    uint32_t* histogram = dust->sample_histogram;
    memset(histogram, 0, sizeof dust->sample_histogram);
    size_t pixel_bytes = SAMPLES_PER_PIXEL * SAMPLE_BYTES;
    for(uint32_t y = top_row; y < end_row; y++) {
      const uint8_t* sample = dust->held_samples +
                              (y - dust->held_top_row) * row_bytes(dust) +
                              left_column * pixel_bytes +
                              colour * SAMPLE_BYTES;
      for(uint32_t x = left_column; x < end_column; x++, sample += pixel_bytes)
        histogram[sample[0] | sample[1] << 8]++;
    }
    uint32_t count = (end_row - top_row) * (end_column - left_column);
    uint32_t lower_middle_rank = (count - 1) >> 1;
    uint32_t upper_middle_rank = count >> 1;
    uint32_t seen = 0;
    int32_t lower = -1;
    int32_t upper = -1;
    for(int32_t value = 0; value < SAMPLE_VALUES && upper < 0; value++) {
      seen += histogram[value];
      if(lower < 0 && seen > lower_middle_rank) lower = value;
      if(seen > upper_middle_rank) upper = value;
    }
    median_bits[colour] = float32_bits(
      (float)((density_of_sample(lower) + density_of_sample(upper)) / 2));
  }
}

static void run_tile(qx_dust* dust, uint32_t tile_top_row,
                     uint32_t tile_end_row, uint32_t band_and_lift_top_row,
                     uint32_t tile_left_column, uint32_t lift_index) {
  uint32_t context_top =
    minus_or_zero(tile_top_row, QX_DUST_TILE_CONTEXT_PIXELS);
  uint32_t context_bottom =
    smallest(dust->rows, tile_end_row + QX_DUST_TILE_CONTEXT_PIXELS);
  uint32_t context_left =
    minus_or_zero(tile_left_column, QX_DUST_TILE_CONTEXT_PIXELS);
  uint32_t context_right = smallest(
    dust->columns,
    tile_left_column + QX_DUST_TILE_SIDE_PIXELS + QX_DUST_TILE_CONTEXT_PIXELS);
  uint32_t width = context_right - context_left;
  uint32_t height = context_bottom - context_top;
  uint32_t own_columns =
    smallest(QX_DUST_TILE_SIDE_PIXELS, dust->columns - tile_left_column);
  uint32_t level_widths[QX_DUST_LEVELS];
  uint32_t level_heights[QX_DUST_LEVELS];
  level_widths[0] = width;
  level_heights[0] = height;
  for(int k = 1; k < QX_DUST_LEVELS; k++) {
    level_widths[k] = level_widths[k - 1] >> 1;
    level_heights[k] = level_heights[k - 1] >> 1;
  }
  const qx_dust_network* network = dust->network;
  uint32_t groups[3] = {workgroups_covering(width), workgroups_covering(height),
                        1};
  uint32_t prep[] = {dust->columns,
                     context_left,
                     context_top - band_and_lift_top_row,
                     width,
                     height,
                     0,
                     0,
                     0,
                     dust->scale_float32_bits};
  median_densities_from_sample_histograms(dust, context_top, context_bottom,
                                          context_left, context_right,
                                          &prep[PREP_FIRST_MEDIAN_WORD]);
  dispatch(dust, SLOT_PREP, groups, prep, COUNT_OF(prep));
  dispatch_blur_pair(
    dust, SLOT_BLUR_X, groups, width, height, NETWORK_INPUT_COLOURS, 0, height,
    QX_DUST_BLUR_NETWORK_INPUT, NETWORK_INPUT_COLOURS * width * height);
  const qx_dust_model* shapes = &network->shapes_without_weights;
  int n = 0;
  enum slot slot = SLOT_UNET;
  for(int k = 0; k < QX_DUST_LEVELS; k++) {
    if(k > 0) {
      const uint32_t pool[] = {level_widths[k], level_heights[k],
                               level_widths[k - 1], level_heights[k - 1]};
      const uint32_t pool_groups[3] = {workgroups_covering(level_widths[k]),
                                       workgroups_covering(level_heights[k]),
                                       shapes->channels_per_level[k - 1]};
      dispatch(dust, slot++, pool_groups, pool, COUNT_OF(pool));
    }
    for(int q = 0; q < 2; q++, n++)
      dispatch_conv_3x3(dust, slot++, n, k, level_widths, level_heights, false);
  }
  for(int k = QX_DUST_LEVELS - 2; k >= 0; k--) {
    for(int q = 0; q < 2; q++, n++)
      dispatch_conv_3x3(dust, slot++, n, k, level_widths, level_heights,
                        q == 0);
  }
  const uint32_t head[] = {width,
                           height,
                           tile_left_column - context_left,
                           tile_top_row - context_top,
                           own_columns,
                           tile_end_row - tile_top_row,
                           dust->columns,
                           tile_left_column,
                           tile_top_row - band_and_lift_top_row,
                           shapes->weights_offset_floats[n],
                           shapes->biases_offset_floats[n]};
  const uint32_t head_groups[3] = {
    workgroups_covering(own_columns),
    workgroups_covering(tile_end_row - tile_top_row), 1};
  dispatch(dust, SLOT_HEAD + lift_index, head_groups, head, COUNT_OF(head));
  qx_net_gpu_write(dust->buffers[BUFFER_UNIFORMS], 0, dust->uniforms,
                   STAGE_UNIFORM_BYTES);
  qx_net_gpu_submit();
}

static int run_sub_band(qx_dust* dust, uint32_t from_row, uint32_t end_row,
                        uint32_t band_and_lift_top_row, uint32_t lift_index,
                        qx_out* finished_rows, ft_err* error) {
  uint32_t width = dust->columns;
  uint32_t frame_rows = dust->rows;
  uint32_t sub_top = minus_or_zero(from_row, QX_DUST_REPAIR_REACH_ROWS);
  uint32_t rows =
    smallest(frame_rows, end_row + QX_DUST_REPAIR_REACH_ROWS) - sub_top;
  size_t samples = (size_t)(end_row - from_row) * width * SAMPLES_PER_PIXEL;
  uint32_t out_words = sub_band_out_words(samples);
  size_t read_bytes = (size_t)out_words * 4;
  const uint32_t* ellipse_bits = dust->network->ellipse_bits_by_radius;
  uint32_t repair_words[REPAIR_WITH_GROW_WORDS] = {width,
                                                   rows,
                                                   sub_top,
                                                   frame_rows,
                                                   band_and_lift_top_row,
                                                   band_and_lift_top_row,
                                                   from_row,
                                                   end_row - from_row};
  size_t repair_word_count = REPAIR_WORDS;
  const uint32_t groups[3] = {workgroups_covering(width),
                              workgroups_covering(rows), 1};
  dispatch(dust, SLOT_ACCEPT + lift_index, groups, repair_words,
           repair_word_count);
  dispatch(dust, SLOT_SPOTS, groups, repair_words, repair_word_count);
  repair_words[GROW_RADIUS_WORD] = SPOT_GROW_RADIUS;
  repair_words[GROW_ELLIPSE_WORD] = ellipse_bits[SPOT_GROW_RADIUS];
  dispatch(dust, SLOT_GROW, groups, repair_words, REPAIR_WITH_GROW_WORDS);
  repair_words[GROW_RADIUS_WORD] = GATE_EDGE_GROW_RADIUS;
  repair_words[GROW_ELLIPSE_WORD] = ellipse_bits[GATE_EDGE_GROW_RADIUS];
  dispatch(dust, SLOT_EDGE_GROW, groups, repair_words, REPAIR_WITH_GROW_WORDS);
  dispatch_blur_pair(dust, SLOT_EDGE_X, groups, width, rows, 1, sub_top,
                     frame_rows, QX_DUST_BLUR_GATE_EDGE, 0);
  repair_words[GROW_RADIUS_WORD] = WEIGHT_GROW_RADIUS;
  repair_words[GROW_ELLIPSE_WORD] = ellipse_bits[WEIGHT_GROW_RADIUS];
  dispatch(dust, SLOT_WEIGHT_GROW, groups, repair_words,
           REPAIR_WITH_GROW_WORDS);
  dispatch_blur_pair(dust, SLOT_WEIGHT_X, groups, width, rows, 1, sub_top,
                     frame_rows, QX_DUST_BLUR_COLOUR_WEIGHT_EDGE, 0);
  dispatch(dust, SLOT_LIFTED + lift_index, groups, repair_words,
           repair_word_count);
  dispatch_blur_pair(dust, SLOT_COLOUR_X, groups, width, rows, REPAIR_COLOURS,
                     sub_top, frame_rows, QX_DUST_BLUR_COLOUR_SMOOTHING, 0);
  const uint32_t out_groups[3] = {
    (out_words + OUT_SHADER_WORKGROUP_SIZE - 1) / OUT_SHADER_WORKGROUP_SIZE, 1,
    1};
  dispatch(dust, SLOT_OUT, out_groups, repair_words, repair_word_count);
  qx_net_gpu_write(dust->buffers[BUFFER_UNIFORMS], STAGE_UNIFORM_BYTES,
                   dust->uniforms + STAGE_UNIFORM_BYTES, STAGE_UNIFORM_BYTES);
  qx_net_gpu_copy(dust->buffers[BUFFER_OUT], 0, dust->buffers[BUFFER_READ], 0,
                  read_bytes);
  qx_net_gpu_submit();
  if(qx_out_reserve_more(finished_rows, read_bytes, error) != 0) return -1;
  if(qx_net_gpu_read(dust->buffers[BUFFER_READ], read_bytes,
                     finished_rows->bytes + finished_rows->length) != 0)
    return ft_fail(error, "dust removal: the GPU gave no repaired rows");
  finished_rows->length += (size_t)samples * SAMPLE_BYTES;
  return 0;
}

static int run_tile_row(qx_dust* dust, uint32_t tile_row_index,
                        qx_out* finished_rows, ft_err* error) {
  uint32_t frame_rows = dust->rows;
  uint32_t tile_top = tile_row_index * QX_DUST_TILE_SIDE_PIXELS;
  uint32_t tile_end = smallest(frame_rows, tile_top + QX_DUST_TILE_SIDE_PIXELS);
  uint32_t band_top = minus_or_zero(tile_top, CARRIED_ROWS);
  uint32_t band_end =
    smallest(frame_rows, tile_end + QX_DUST_TILE_CONTEXT_PIXELS);
  size_t samples =
    (size_t)(band_end - band_top) * dust->columns * SAMPLES_PER_PIXEL;
  uint32_t lift_index = tile_row_index % LIFT_COUNT;
  qx_net_gpu_write(
    dust->buffers[BUFFER_BAND], 0,
    dust->held_samples + (band_top - dust->held_top_row) * row_bytes(dust),
    (size_t)(samples + (samples & 1)) * SAMPLE_BYTES);
  if(tile_top > band_top) {
    uint32_t above_band_top =
      minus_or_zero(tile_top, QX_DUST_TILE_SIDE_PIXELS + CARRIED_ROWS);
    size_t pixel_bytes = (size_t)dust->columns * LIFT_PIXEL_BYTES;
    qx_net_gpu_copy(dust->buffers[BUFFER_LIFT + 1 - lift_index],
                    (band_top - above_band_top) * pixel_bytes,
                    dust->buffers[BUFFER_LIFT + lift_index], 0,
                    (tile_top - band_top) * pixel_bytes);
    qx_net_gpu_submit();
  }
  for(uint32_t left = 0; left < dust->columns;
      left += QX_DUST_TILE_SIDE_PIXELS) {
    run_tile(dust, tile_top, tile_end, band_top, left, lift_index);
  }
  uint32_t first_finished_row =
    tile_row_index > 0 ? tile_top - QX_DUST_REPAIR_REACH_ROWS : 0;
  uint32_t end_finished_row = tile_row_index + 1 == dust->tile_rows
                                ? frame_rows
                                : tile_end - QX_DUST_REPAIR_REACH_ROWS;
  for(uint32_t from = first_finished_row; from < end_finished_row;
      from += QX_DUST_SUB_BAND_ROWS) {
    if(run_sub_band(dust, from,
                    smallest(end_finished_row, from + QX_DUST_SUB_BAND_ROWS),
                    band_top, lift_index, finished_rows, error) != 0)
      return -1;
  }
  return 0;
}

static uint32_t rows_a_tile_row_waits_for(const qx_dust* dust,
                                          uint32_t tile_row_index) {
  return smallest(dust->rows, tile_row_index * QX_DUST_TILE_SIDE_PIXELS +
                                QX_DUST_TILE_SIDE_PIXELS +
                                QX_DUST_TILE_CONTEXT_PIXELS);
}

static uint32_t first_row_the_next_tile_row_reads(uint32_t tile_row_index) {
  return minus_or_zero((tile_row_index + 1) * QX_DUST_TILE_SIDE_PIXELS,
                       CARRIED_ROWS);
}

static void set_level_sizes(qx_dust* dust, size_t sizes[BUFFER_COUNT]) {
  const qx_dust_model* shapes = &dust->network->shapes_without_weights;
  for(int k = 0; k < QX_DUST_LEVELS; k++) {
    size_t side = TILE_WITH_CONTEXT_SIDE_PIXELS >> k;
    size_t level_bytes =
      shapes->channels_per_level[k] * side * side * FLOAT_BYTES;
    sizes[BUFFER_FIRST_CONV_OUT + k] = level_bytes;
    sizes[BUFFER_BLOCK_OUT + k] = level_bytes;
    if(k > 0) {
      sizes[BUFFER_POOLED_IN_FROM_LEVEL_1 + k - 1] =
        shapes->channels_per_level[k - 1] * side * side * FLOAT_BYTES;
    }
  }
}

static int create_buffers(qx_dust* dust, ft_err* error) {
  size_t span = TILE_WITH_CONTEXT_SIDE_PIXELS;
  size_t row_samples = (size_t)dust->columns * SAMPLES_PER_PIXEL;
  size_t plane_bytes = MOST_PLANE_ROWS * (size_t)dust->columns * FLOAT_BYTES;
  size_t sizes[BUFFER_COUNT];
  uint32_t usages[BUFFER_COUNT];
  for(int which = 0; which < BUFFER_COUNT; which++) {
    sizes[which] = plane_bytes;
    usages[which] = QX_NET_GPU_STORAGE;
  }
  sizes[BUFFER_INPUT] = QX_DUST_INPUT_PLANES * span * span * FLOAT_BYTES;
  sizes[BUFFER_BLUR_BETWEEN_AXES] =
    NETWORK_INPUT_COLOURS * span * span * FLOAT_BYTES;
  set_level_sizes(dust, sizes);
  sizes[BUFFER_BAND] =
    bytes_of_16_bit_samples_in_whole_u32s(MOST_BAND_ROWS * row_samples);
  usages[BUFFER_BAND] |= QX_NET_GPU_COPY_DST;
  for(int lift = BUFFER_LIFT; lift < BUFFER_LIFT + LIFT_COUNT; lift++) {
    sizes[lift] = LIFT_ROWS * (size_t)dust->columns * LIFT_PIXEL_BYTES;
    usages[lift] |= QX_NET_GPU_COPY_SRC | QX_NET_GPU_COPY_DST;
  }
  for(int planes = BUFFER_CHROMA; planes <= BUFFER_CHROMA_SMOOTHED; planes++)
    sizes[planes] = REPAIR_COLOURS * plane_bytes;
  sizes[BUFFER_OUT] =
    bytes_of_16_bit_samples_in_whole_u32s(QX_DUST_SUB_BAND_ROWS * row_samples);
  usages[BUFFER_OUT] |= QX_NET_GPU_COPY_SRC;
  sizes[BUFFER_READ] = sizes[BUFFER_OUT];
  usages[BUFFER_READ] = QX_NET_GPU_MAP_READ | QX_NET_GPU_COPY_DST;
  sizes[BUFFER_UNIFORMS] = sizeof dust->uniforms;
  usages[BUFFER_UNIFORMS] = QX_NET_GPU_UNIFORM | QX_NET_GPU_COPY_DST;
  for(int which = 0; which < BUFFER_COUNT; which++) {
    size_t size = gpu_buffer_size_bytes(sizes[which]);
    dust->buffers[which] = qx_net_gpu_buffer(size, usages[which]);
    if(dust->buffers[which] == 0)
      return refuse_without_a_gpu_buffer(size, error);
  }
  dust->buffers[BUFFER_NETWORK_WEIGHTS] = dust->network->weights_buffer;
  dust->buffers[BUFFER_NETWORK_KERNELS] = dust->network->kernels_buffer;
  return 0;
}

static void bind_stages(qx_dust* dust) {
  size_t at = 0;
  for(uint32_t slot = 0; slot < SLOT_END; slot++) {
    if(slot == SLOT_TILE_END) slot = SLOT_ACCEPT;
    uint8_t binding = STAGE_BINDINGS_IN_SLOT_ORDER[at++];
    uint32_t count = binding & BINDING_COUNT_MASK;
    uint32_t storage_buffers[MOST_STORAGE_BUFFERS];
    for(uint32_t n = 0; n < count; n++)
      storage_buffers[n] = dust->buffers[STAGE_BINDINGS_IN_SLOT_ORDER[at++]];
    dust->bind_groups[slot] = qx_net_gpu_bind(
      PIPELINE_NAMES[binding >> BINDING_COUNT_BITS],
      dust->buffers[BUFFER_UNIFORMS], (size_t)slot * UNIFORM_SLOT_BYTES,
      UNIFORM_BINDING_BYTES, storage_buffers, count);
  }
}

qx_dust* qx_dust_begin(const qx_dust_network* network, int32_t frame_columns,
                       int32_t frame_rows, double scan_ppi, ft_err* error) {
  if(network->weights_buffer == 0) {
    ft_fail(error, "dust removal: the network is not on the GPU");
    return NULL;
  }
  if(qx_dust_check(frame_columns, frame_rows, scan_ppi, error) != 0)
    return NULL;
  qx_dust* dust = calloc(1, sizeof *dust);
  if(dust == NULL) {
    ft_fail(error, "out of memory");
    return NULL;
  }
  dust->network = network;
  dust->columns = (uint32_t)frame_columns;
  dust->rows = (uint32_t)frame_rows;
  dust->tile_rows =
    (dust->rows + QX_DUST_TILE_SIDE_PIXELS - 1) / QX_DUST_TILE_SIDE_PIXELS;
  float scale =
    (float)(log2(SCALE_ZERO_PPI / scan_ppi) / SCALE_HALVINGS_PER_UNIT);
  dust->scale_float32_bits = float32_bits(scale);
  if(create_buffers(dust, error) != 0) {
    qx_dust_free(dust);
    return NULL;
  }
  bind_stages(dust);
  return dust;
}

static int hold(qx_dust* dust, const uint8_t* rows, size_t length_bytes,
                ft_err* error) {
  size_t held_bytes = dust->held_row_count * row_bytes(dust);
  size_t need = held_bytes +
                length_bytes +
                SPARE_BYTES_A_BAND_WRITE_IN_WHOLE_U32S_READS_PAST;
  if(need > dust->held_capacity_bytes) {
    size_t grown_bytes = dust->held_capacity_bytes * 2;
    if(grown_bytes < need) grown_bytes = need;
    uint8_t* grown = realloc(dust->held_samples, grown_bytes);
    if(grown == NULL) return ft_fail(error, "out of memory");
    dust->held_samples = grown;
    dust->held_capacity_bytes = grown_bytes;
  }
  memcpy(dust->held_samples + held_bytes, rows, length_bytes);
  memset(dust->held_samples + held_bytes + length_bytes, 0,
         SPARE_BYTES_A_BAND_WRITE_IN_WHOLE_U32S_READS_PAST);
  dust->held_row_count += (uint32_t)(length_bytes / row_bytes(dust));
  return 0;
}

static void drop_rows_above(qx_dust* dust, uint32_t top_row) {
  if(top_row <= dust->held_top_row) return;
  uint32_t dropped = top_row - dust->held_top_row;
  if(dropped > dust->held_row_count) dropped = dust->held_row_count;
  memmove(dust->held_samples, dust->held_samples + dropped * row_bytes(dust),
          (dust->held_row_count - dropped) * row_bytes(dust));
  dust->held_row_count -= dropped;
  dust->held_top_row = top_row;
}

static int refuse_a_closed_cleaner(ft_err* error) {
  return ft_fail(error, "dust removal: this frame's cleaner is closed");
}

int qx_dust_push(qx_dust* dust, const uint8_t* little_endian_rgb16_rows,
                 size_t length_bytes, qx_out* finished_rows, ft_err* error) {
  if(dust == NULL) return refuse_a_closed_cleaner(error);
  if(length_bytes % row_bytes(dust) != 0)
    return ft_fail(error, "dust removal: not whole rows");
  if(length_bytes / row_bytes(dust) > dust->rows - dust->rows_taken) {
    return ft_fail(error, "dust removal: more than the frame's %lu rows",
                   (unsigned long)dust->rows);
  }
  if(hold(dust, little_endian_rgb16_rows, length_bytes, error) != 0) return -1;
  dust->rows_taken += (uint32_t)(length_bytes / row_bytes(dust));
  while(dust->next_tile_row < dust->tile_rows &&
        dust->rows_taken >=
          rows_a_tile_row_waits_for(dust, dust->next_tile_row)) {
    uint32_t row = dust->next_tile_row;
    if(run_tile_row(dust, row, finished_rows, error) != 0) return -1;
    dust->next_tile_row++;
    drop_rows_above(dust, first_row_the_next_tile_row_reads(row));
  }
  return 0;
}

int qx_dust_end(const qx_dust* dust, ft_err* error) {
  if(dust == NULL) return refuse_a_closed_cleaner(error);
  if(dust->rows_taken == dust->rows) return 0;
  return ft_fail(error, "dust removal: the frame ended at row %lu of %lu",
                 (unsigned long)dust->rows_taken, (unsigned long)dust->rows);
}

void qx_dust_free(qx_dust* dust) {
  if(dust == NULL) return;
  for(size_t slot = 0; slot < COUNT_OF(dust->bind_groups); slot++)
    release_unless_none(&dust->bind_groups[slot]);
  for(int which = 0; which < BUFFER_COUNT; which++)
    release_unless_none(&dust->buffers[which]);
  free(dust->held_samples);
  free(dust);
}
