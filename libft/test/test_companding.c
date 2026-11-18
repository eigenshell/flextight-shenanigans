/* SPDX-License-Identifier: GPL-2.0-or-later */
/* ft_companding (sqrt1): every sample's code against the spec's formula,
 * computed here (not read from the generated table); the decode table
 * as the centre of each code's samples; the round trip; the steps
 * against the CCD's measured noise (notes/protocol.md); and the dark
 * offsets from the calibration lines, with the round trip through them. */
#include <math.h>
#include <stdbool.h>
#include <stdint.h>

#include "ft_companding.h"
#include "test/ftest.h"

#define SAMPLE_COUNT (FT_COMPANDING_SAMPLE_MAX + 1)
/* The CCD's temporal noise (notes/protocol.md, "Temporal noise per
 * output pixel"): dark sigma 3.0 DN at about 310 DN; white variance about
 * 96 DN^2 at 2450 DN above dark. In between, shot noise: variance =
 * read^2 + slope x (sample - dark). */
#define DARK_DN 310.0
#define READ_NOISE_DN 3.0
#define SHOT_VARIANCE_PER_DN ((96.0 - 9.0) / 2450.0)
/* the lowest sample the scanner sends: its dark offset, about 300 */
#define DARK_FLOOR_DN 300

/* the spec's sqrt1 (notes/specs/2026-11-17-preview-8bit-design.md) */
static uint8_t spec_code(uint32_t sample) {
  return (uint8_t)floor(255.0 * sqrt(sample / 16383.0) + 0.5);
}

/* the CCD's noise (sigma, DN) at a sample value */
static double noise_dn(double sample) {
  double signal = sample > DARK_DN ? sample - DARK_DN : 0.0;
  return sqrt(READ_NOISE_DN * READ_NOISE_DN + SHOT_VARIANCE_PER_DN * signal);
}

int main(void) {
  /* every sample 0..16383, little-endian, as an IMAGE line holds them */
  static uint8_t samples[2 * SAMPLE_COUNT];
  static uint8_t codes[SAMPLE_COUNT];
  for(uint32_t sample = 0; sample < SAMPLE_COUNT; sample++) {
    /* the low byte first, then the high byte (little-endian) */
    samples[2 * sample] = (uint8_t)(sample & 0xff);
    samples[2 * sample + 1] = (uint8_t)(sample >> 8);
  }
  /* no offsets: the plain table, sample by sample */
  const uint16_t no_offsets[FT_COMPANDING_CHANNELS] = {0, 0, 0};
  ft_encode_sqrt1(samples, SAMPLE_COUNT, no_offsets, codes);

  /* 1. every sample's code is the spec's */
  for(uint32_t sample = 0; sample < SAMPLE_COUNT; sample++) {
    CHECK(codes[sample] == spec_code(sample));
  }
  /* above the ADC's range (16384, 65535): the top code */
  const uint8_t over[4] = {0x00, 0x40, 0xff, 0xff};
  uint8_t over_codes[2];
  ft_encode_sqrt1(over, 2, no_offsets, over_codes);
  CHECK(over_codes[0] == 255 && over_codes[1] == 255);

  /* 2. codes never go down, so each code's samples are one run */
  uint32_t lowest[FT_COMPANDING_CODES];
  uint32_t highest[FT_COMPANDING_CODES];
  bool is_used[FT_COMPANDING_CODES] = {false};
  for(uint32_t sample = 0; sample < SAMPLE_COUNT; sample++) {
    uint8_t code = codes[sample];
    CHECK(sample == 0 || code >= codes[sample - 1]);
    if(is_used[code] == false) {
      is_used[code] = true;
      lowest[code] = sample;
    }
    highest[code] = sample;
  }
  /* every code but 1 is used (sample 0 -> 0, sample 1 -> 2) */
  for(uint32_t code = 0; code < FT_COMPANDING_CODES; code++) {
    CHECK(is_used[code] == (code != 1));
  }

  /* 3. the decode table: the centre of each code's samples */
  const uint16_t* decode = ft_find_decode_table(FT_COMPANDING_SQRT1);
  CHECK(decode != NULL);
  CHECK(ft_find_decode_table("sqrt") == NULL);
  CHECK(ft_find_decode_table("linear") == NULL);
  CHECK(ft_find_decode_table(NULL) == NULL);
  for(uint32_t code = 0; code < FT_COMPANDING_CODES; code++) {
    if(is_used[code] == false) continue;
    uint32_t twice_centre = lowest[code] + highest[code];
    CHECK(2u * decode[code] == twice_centre ||
          2u * decode[code] == twice_centre + 1);
  }
  CHECK(decode[1] == 1);
  CHECK(decode[0] == 0);
  CHECK(lowest[255] == 16319 && highest[255] == 16383);
  CHECK(decode[255] == 16351);

  /* 4. the round trip (ft_decode_sqrt1): within half the code's step */
  static uint8_t back[2 * SAMPLE_COUNT];
  ft_decode_sqrt1(codes, SAMPLE_COUNT, no_offsets, back);
  for(uint32_t sample = 0; sample < SAMPLE_COUNT; sample++) {
    /* the high byte shifted up 8 bits, OR the low byte */
    uint32_t value = (uint32_t)back[2 * sample] |
                     ((uint32_t)back[2 * sample + 1] << 8);
    uint8_t code = codes[sample];
    uint32_t step = highest[code] - lowest[code] + 1;
    uint32_t error = value > sample ? value - sample : sample - value;
    CHECK(value == decode[code]);
    CHECK(2 * error <= step);
  }

  /* 5. the steps against the CCD's noise, at every level the scanner
   * sends. The quantisation noise is a step's RMS, step / sqrt(12). It
   * is 0.78 .. 1.73 x the CCD's own noise (worst at the dark level,
   * where only read noise is left; 1.54 near full scale): not below it,
   * which 256 codes over 14 bits cannot be (about 340 codes would), but
   * following it: the ratio stays within a factor 2.3 over the whole
   * range. A top-8-bits shift (64 DN steps) would be 6.2 x the noise at
   * the dark level. Plan 2026-11-17-preview-8bit, decision 7. */
  double worst = 0.0;
  double best = 1e9;
  for(uint32_t code = 0; code < FT_COMPANDING_CODES; code++) {
    if(is_used[code] == false || lowest[code] < DARK_FLOOR_DN) continue;
    double step = (double)(highest[code] - lowest[code] + 1);
    double ratio = step / sqrt(12.0) / noise_dn(decode[code]);
    if(ratio > worst) worst = ratio;
    if(ratio < best) best = ratio;
  }
  CHECK(worst <= 1.75);
  CHECK(best >= 0.75);
  CHECK(worst / best <= 2.3);

  /* 6. the dark offsets: per channel the lowest sample of the first
   * FT_COMPANDING_DARK_LINES calibration lines, minus the margin */
  ft_companding_dark dark;
  uint16_t offsets[FT_COMPANDING_CHANNELS];
  ft_companding_dark_begin(&dark);
  ft_companding_dark_offsets(&dark, offsets);
  /* no line: all 0 */
  CHECK(offsets[0] == 0 && offsets[1] == 0 && offsets[2] == 0);
  /* two pixels a line: R, G, B, R, G, B */
  uint8_t line[2 * 6];
  for(uint32_t line_index = 0; line_index < 150; line_index++) {
    /* R from 320 down to 311, G at 300 and once 5, B at 400; after
     * the dark lines everything at 2 (must be ignored) */
    uint32_t values[6] = {320 - line_index % 10, 300, 400,
                          321, line_index == 50 ? 5 : 300, 401};
    for(uint32_t index = 0; index < 6; index++) {
      uint32_t value = line_index < FT_COMPANDING_DARK_LINES
                         ? values[index]
                         : 2;
      line[2 * index] = (uint8_t)(value & 0xff);
      line[2 * index + 1] = (uint8_t)(value >> 8);
    }
    ft_companding_dark_take_line(&dark, line, 6);
  }
  ft_companding_dark_offsets(&dark, offsets);
  CHECK(dark.line_count == FT_COMPANDING_DARK_LINES);
  /* R: 311 - 8; G: 5, below the margin, floors at 0; B: 400 - 8 */
  CHECK(offsets[0] == 311 - FT_COMPANDING_DARK_MARGIN);
  CHECK(offsets[1] == 0);
  CHECK(offsets[2] == 400 - FT_COMPANDING_DARK_MARGIN);
  /* fewer lines than FT_COMPANDING_DARK_LINES: the ones that came */
  ft_companding_dark_begin(&dark);
  for(uint32_t index = 0; index < 6; index++) {
    uint32_t value = 330 + index;
    line[2 * index] = (uint8_t)(value & 0xff);
    line[2 * index + 1] = (uint8_t)(value >> 8);
  }
  ft_companding_dark_take_line(&dark, line, 6);
  ft_companding_dark_offsets(&dark, offsets);
  CHECK(offsets[0] == 322 && offsets[1] == 323 && offsets[2] == 324);

  /* 7. the round trip with offsets (R 300, G 310, B 0): every sample
   * value in every channel, within half its code's step after the
   * shift; below a channel's offset, code 0 (decodes to the offset) */
  const uint16_t dark_offsets[FT_COMPANDING_CHANNELS] = {300, 310, 0};
  static uint8_t shifted_codes[SAMPLE_COUNT];
  static uint8_t shifted_back[2 * SAMPLE_COUNT];
  ft_encode_sqrt1(samples, SAMPLE_COUNT, dark_offsets, shifted_codes);
  ft_decode_sqrt1(shifted_codes, SAMPLE_COUNT, dark_offsets, shifted_back);
  for(uint32_t sample = 0; sample < SAMPLE_COUNT; sample++) {
    uint32_t offset = dark_offsets[sample % FT_COMPANDING_CHANNELS];
    uint32_t value = (uint32_t)shifted_back[2 * sample] |
                     ((uint32_t)shifted_back[2 * sample + 1] << 8);
    uint32_t above = sample > offset ? sample - offset : 0;
    uint8_t code = shifted_codes[sample];
    CHECK(code == spec_code(above));
    CHECK(value == decode[code] + offset);
    if(sample < offset) continue;
    uint32_t step = highest[code] - lowest[code] + 1;
    uint32_t error = value > sample ? value - sample : sample - value;
    CHECK(2 * error <= step);
  }
  /* the top: 16383 above the offset clamps to the top code; the decode
   * stays within 16 bits */
  const uint16_t high_offsets[FT_COMPANDING_CHANNELS] = {65000, 0, 0};
  const uint8_t top_code[1] = {255};
  uint8_t top_back[2];
  ft_decode_sqrt1(top_code, 1, high_offsets, top_back);
  CHECK(top_back[0] == 0xff && top_back[1] == 0xff);
  return TEST_DONE();
}
