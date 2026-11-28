/* SPDX-License-Identifier: GPL-2.0-or-later */
/* ft_nr_stream: rows in one at a time, out in order, bit for bit
 * ft_reduce_sensor_noise over the whole frame: frames shorter than the
 * shrink takes (passed through), one band, a band and a row, many
 * bands, a frame ending inside a band's reach; k = 0 gives the rows back;
 * a sink's stop and a row past the frame are -1. */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "ft_nr.h"
#include "ft_nr_stream.h"
#include "test/ftest.h"

enum { WIDTH = 41 };

/* the rows the sink took */
typedef struct taken {
  float* rows;
  uint32_t count, stop_at;
} taken;

static int32_t take(void* context, const float* row) {
  taken* t = context;
  if(t->count == t->stop_at) return -1;
  memcpy(t->rows + (size_t)t->count * WIDTH * 3, row,
         (size_t)WIDTH * 3 * sizeof(float));
  t->count++;
  return 0;
}

/* a frame of shot and read noise over a ramp and an edge */
static void make_frame(float* pixels, uint32_t height) {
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

/* the stream over height rows against the whole frame's reduction */
static void check_height(uint32_t height, double k, double k_chroma) {
  size_t floats = (size_t)WIDTH * height * 3;
  float* in = malloc(floats * sizeof(float));
  float* whole = malloc(floats * sizeof(float));
  void* scratch = malloc(ft_get_noise_reduction_scratch_bytes(WIDTH, height));
  void* memory = malloc(ft_get_nr_stream_bytes(WIDTH));
  taken t = {malloc(floats * sizeof(float)), 0, UINT32_MAX};
  ft_nr_stream stream;
  make_frame(in, height);
  memcpy(whole, in, floats * sizeof(float));
  ft_reduce_sensor_noise(whole, WIDTH, height, PROFILE, k, k_chroma, scratch);
  ft_begin_nr_stream(&stream, WIDTH, height, PROFILE, k, k_chroma, memory);
  for(uint32_t y = 0; y < height; y++) {
    CHECK(ft_push_nr_stream_row(&stream, in + (size_t)y * WIDTH * 3, take,
                                &t) == 0);
    /* never more out than in, and nothing held back once all are in */
    CHECK(t.count <= y + 1);
  }
  CHECK(t.count == height);
  CHECK(memcmp(t.rows, whole, floats * sizeof(float)) == 0);
  /* the reduction did something, but where the shrink cannot run */
  if(height >= 33 && k > 0) CHECK(memcmp(whole, in, floats * sizeof(float)));
  /* a row past the frame */
  CHECK(ft_push_nr_stream_row(&stream, in, take, &t) == -1);
  free(t.rows);
  free(memory);
  free(scratch);
  free(whole);
  free(in);
}

int main(void) {
  /* under FT_ATROUS_MIN_SIDE: passed through; then one band, a band and
   * one row, a band and its reach, many bands, a last band in the reach */
  const uint32_t heights[] = {1, 20, 33, 64, 128, 129, 190, 191, 400, 515};
  for(size_t i = 0; i < sizeof heights / sizeof heights[0]; i++) {
    check_height(heights[i], 1, 2);
  }
  /* luminance only, chroma only, neither (rows back as they came) */
  check_height(300, 1.5, 0);
  check_height(300, 0, 2);
  check_height(300, 0, 0);
  /* a rejected step stops the stream: -1, nothing more out */
  {
    float* in = malloc((size_t)WIDTH * 300 * 3 * sizeof(float));
    void* memory = malloc(ft_get_nr_stream_bytes(WIDTH));
    taken t = {malloc((size_t)WIDTH * 300 * 3 * sizeof(float)), 0, 5};
    ft_nr_stream stream;
    int32_t result = 0;
    make_frame(in, 300);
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
  return TEST_DONE();
}
