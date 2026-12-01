/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "ft_atrous.h"
#include "ft_nr_backend.h"
#include "ft_nr_stream.h"
#include "test/ftest.h"

enum { WIDTH = 41 };

typedef struct sink_taken_rows {
  float* rows;
  uint32_t count, stop_at;
} sink_taken_rows;

static int32_t take(void* context, const float* row) {
  sink_taken_rows* t = context;
  if(t->count == t->stop_at) return -1;
  memcpy(t->rows + (size_t)t->count * WIDTH * 3, row,
         (size_t)WIDTH * 3 * sizeof(float));
  t->count++;
  return 0;
}

static void make_noisy_frame_over_a_ramp_and_an_edge(float* pixels,
                                                     uint32_t height) {
  uint32_t state = 12345;
  for(size_t index = 0; index < (size_t)WIDTH * height * 3; index++) {
    state = state * 1664525u + 1013904223u;
    size_t pixel = index / 3;
    double level = 0.05 +
                   0.6 * (double)(pixel % WIDTH) / WIDTH +
                   (pixel / WIDTH % 50 < 25 ? 0.2 : 0);
    pixels[index] = (float)(level + ((double)(state >> 8) / 16777216.0 - 0.5) *
                                      0.02 *
                                      (1 + index % 3));
  }
}

static const double PROFILE[6] = {1e-4, 2e-6, 1.2e-4, 3e-6, 1.5e-4, 4e-6};

static void check_stream_matches_whole_frame_reduction(uint32_t height,
                                                       double k,
                                                       double k_chroma) {
  size_t floats = (size_t)WIDTH * height * 3;
  float* in = malloc(floats * sizeof(float));
  float* whole = malloc(floats * sizeof(float));
  void* scratch = malloc(ft_get_noise_reduction_scratch_bytes(WIDTH, height));
  void* memory = malloc(ft_get_nr_stream_bytes(WIDTH));
  sink_taken_rows t = {malloc(floats * sizeof(float)), 0, UINT32_MAX};
  ft_nr_stream stream;
  make_noisy_frame_over_a_ramp_and_an_edge(in, height);
  memcpy(whole, in, floats * sizeof(float));
  ft_reduce_sensor_noise(whole, WIDTH, height, PROFILE, k, k_chroma, scratch);
  ft_begin_nr_stream(&stream, WIDTH, height, PROFILE, k, k_chroma, memory);
  for(uint32_t y = 0; y < height; y++) {
    CHECK(ft_push_nr_stream_row(&stream, in + (size_t)y * WIDTH * 3, take,
                                &t) == 0);
    CHECK(t.count <= y + 1);
  }
  CHECK(t.count == height);
  CHECK(memcmp(t.rows, whole, floats * sizeof(float)) == 0);
  if(height >= FT_ATROUS_MIN_SIDE && k > 0) {
    CHECK(memcmp(whole, in, floats * sizeof(float)));
  }
  CHECK(ft_push_nr_stream_row(&stream, in, take, &t) == -1);
  free(t.rows);
  free(memory);
  free(scratch);
  free(whole);
  free(in);
}

static void test_stream_matches_whole_frame_around_every_band_boundary(void) {
  const uint32_t heights[] = {1, 20, 33, 64, 128, 129, 190, 191, 400, 515};
  for(size_t i = 0; i < sizeof heights / sizeof heights[0]; i++) {
    check_stream_matches_whole_frame_reduction(heights[i], 1, 2);
  }
}

static void test_luma_only_chroma_only_and_neither(void) {
  check_stream_matches_whole_frame_reduction(300, 1.5, 0);
  check_stream_matches_whole_frame_reduction(300, 0, 2);
  check_stream_matches_whole_frame_reduction(300, 0, 0);
}

static void test_sink_stop_ends_the_stream_with_minus_1(void) {
  float* in = malloc((size_t)WIDTH * 300 * 3 * sizeof(float));
  void* memory = malloc(ft_get_nr_stream_bytes(WIDTH));
  sink_taken_rows t = {malloc((size_t)WIDTH * 300 * 3 * sizeof(float)), 0, 5};
  ft_nr_stream stream;
  int32_t result = 0;
  make_noisy_frame_over_a_ramp_and_an_edge(in, 300);
  ft_begin_nr_stream(&stream, WIDTH, 300, PROFILE, 1, 2, memory);
  for(uint32_t y = 0; y < 300 && result == 0; y++) {
    result =
      ft_push_nr_stream_row(&stream, in + (size_t)y * WIDTH * 3, take, &t);
  }
  CHECK(result == -1 && t.count == 5);
  free(t.rows);
  free(memory);
  free(in);
}

static void test_reach_is_two_taps_of_every_atrous_scale(void) {
  uint32_t reach = 0;
  for(uint32_t scale = 0; scale < FT_ATROUS_SCALES; scale++) {
    reach += 2u << scale;
  }
  CHECK(FT_NR_STREAM_REACH_ROWS == reach);
}

int main(void) {
  test_stream_matches_whole_frame_around_every_band_boundary();
  test_luma_only_chroma_only_and_neither();
  test_sink_stop_ends_the_stream_with_minus_1();
  test_reach_is_two_taps_of_every_atrous_scale();
  return TEST_DONE();
}
