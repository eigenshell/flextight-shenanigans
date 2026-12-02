/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "ft_calib.h"
#include "fuzz_require.h"

#define CALIBRATION_PIXELS_MAX 64
#define CHANNELS 3

static void parse_faulty_pixels(const char* text, size_t length) {
  ft_faulty_pixels faulty;
  memset(&faulty, 0, sizeof faulty);
  uint32_t count = ft_parse_faulty_pixels(text, length, &faulty);
  uint32_t total = 0;
  for(int channel = 0; channel < CHANNELS; channel++) {
    fuzz_require(
      faulty.count_per_channel[channel] <= FT_FAULTY_PIXELS_PER_CHANNEL_MAX,
      "a channel keeps no more faulty pixels than it has room for");
    total += faulty.count_per_channel[channel];
  }
  fuzz_require(count == total, "the count returned is the count kept");
}

static void split_calibration(const uint8_t* data, size_t size) {
  uint32_t pixels = 1 + data[0] % CALIBRATION_PIXELS_MAX;
  size_t samples = (size - 1) / sizeof(uint16_t);
  uint32_t lines = (uint32_t)(samples / ((size_t)pixels * CHANNELS));
  if(lines == 0) return;
  size_t used = (size_t)lines * pixels * CHANNELS;
  uint16_t* raw = malloc(used * sizeof *raw);
  float* dark = malloc((size_t)pixels * CHANNELS * sizeof *dark);
  float* white = malloc((size_t)pixels * CHANNELS * sizeof *white);
  if(raw == NULL || dark == NULL || white == NULL) abort();
  memcpy(raw, data + 1, used * sizeof *raw);
  ft_err error;
  memset(&error, 0, sizeof error);
  if(ft_split_calibration(raw, lines, pixels, dark, white, &error) != 0) {
    fuzz_require(error.message[0] != 0, "a refused calibration says why");
  }
  free(white);
  free(dark);
  free(raw);
}

int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  if(size < 2) return 0;
  if((data[0] & 0x80) != 0) {
    parse_faulty_pixels((const char*)data + 1, size - 1);
  } else {
    split_calibration(data, size);
  }
  return 0;
}
