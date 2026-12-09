/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <math.h>
#include <stdbool.h>
#include <stdint.h>

#include "ft_companding.h"
#include "test/ftest.h"

#define SAMPLE_COUNT (FT_COMPANDING_LARGEST_14_BIT_SAMPLE + 1)
#define MEASURED_CCD_DARK_DN 310.0
#define MEASURED_CCD_READ_NOISE_DN 3.0
#define MEASURED_CCD_WHITE_VARIANCE_DN2 96.0
#define MEASURED_CCD_WHITE_ABOVE_DARK_DN 2450.0
#define MEASURED_CCD_SHOT_VARIANCE_PER_DN \
  ((MEASURED_CCD_WHITE_VARIANCE_DN2 - 9.0) / MEASURED_CCD_WHITE_ABOVE_DARK_DN)
#define LOWEST_SAMPLE_SCANNER_SENDS_DN 300

static uint8_t samples_little_endian[2 * SAMPLE_COUNT];
static uint8_t plain_codes[SAMPLE_COUNT];
static uint32_t code_lowest_sample[FT_COMPANDING_CODES];
static uint32_t code_highest_sample[FT_COMPANDING_CODES];
static bool is_code_used[FT_COMPANDING_CODES];
static const uint16_t* decode;

static uint8_t sqrt1_code_from_formula(uint32_t sample) {
  return (uint8_t)floor(255.0 * sqrt(sample / 16383.0) + 0.5);
}

static double ccd_noise_sigma_dn(double sample_dn) {
  double signal =
    sample_dn > MEASURED_CCD_DARK_DN ? sample_dn - MEASURED_CCD_DARK_DN : 0.0;
  return sqrt(MEASURED_CCD_READ_NOISE_DN * MEASURED_CCD_READ_NOISE_DN +
              MEASURED_CCD_SHOT_VARIANCE_PER_DN * signal);
}

static double uniform_step_rms(double step) { return step / sqrt(12.0); }

static void write_sample_little_endian(uint8_t* bytes, uint32_t sample) {
  bytes[0] = (uint8_t)(sample & 0xff);
  bytes[1] = (uint8_t)(sample >> 8);
}

static void encode_every_sample_without_offsets(void) {
  for(uint32_t sample = 0; sample < SAMPLE_COUNT; sample++) {
    write_sample_little_endian(samples_little_endian + 2 * sample, sample);
  }
  const uint16_t no_offsets[FT_COMPANDING_RGB_CHANNELS] = {0, 0, 0};
  ft_encode_sqrt1(samples_little_endian, SAMPLE_COUNT, no_offsets, plain_codes);
}

static void test_every_sample_code_matches_formula(void) {
  for(uint32_t sample = 0; sample < SAMPLE_COUNT; sample++) {
    CHECK(plain_codes[sample] == sqrt1_code_from_formula(sample));
  }
}

static void test_sample_above_adc_range_gets_top_code(void) {
  const uint16_t no_offsets[FT_COMPANDING_RGB_CHANNELS] = {0, 0, 0};
  const uint8_t samples_16384_and_65535[4] = {0x00, 0x40, 0xff, 0xff};
  uint8_t over_codes[2];
  ft_encode_sqrt1(samples_16384_and_65535, 2, no_offsets, over_codes);
  CHECK(over_codes[0] == 255 && over_codes[1] == 255);
}

static void test_codes_never_go_down_so_each_code_is_one_run(void) {
  for(uint32_t sample = 0; sample < SAMPLE_COUNT; sample++) {
    uint8_t code = plain_codes[sample];
    CHECK(sample == 0 || code >= plain_codes[sample - 1]);
    if(is_code_used[code] == false) {
      is_code_used[code] = true;
      code_lowest_sample[code] = sample;
    }
    code_highest_sample[code] = sample;
  }
}

static void test_every_code_but_1_is_used(void) {
  for(uint32_t code = 0; code < FT_COMPANDING_CODES; code++) {
    CHECK(is_code_used[code] == (code != 1));
  }
}

static void test_decode_is_centre_of_code_samples(void) {
  decode = ft_find_decode_table(FT_COMPANDING_HEADER_ENCODING_SQRT1);
  CHECK(decode != NULL);
  CHECK(ft_find_decode_table("sqrt") == NULL);
  CHECK(ft_find_decode_table("linear") == NULL);
  CHECK(ft_find_decode_table(NULL) == NULL);
  for(uint32_t code = 0; code < FT_COMPANDING_CODES; code++) {
    if(is_code_used[code] == false) continue;
    uint32_t twice_centre =
      code_lowest_sample[code] + code_highest_sample[code];
    CHECK(2u * decode[code] == twice_centre ||
          2u * decode[code] == twice_centre + 1);
  }
  CHECK(decode[1] == 1);
  CHECK(decode[0] == 0);
  CHECK(code_lowest_sample[255] == 16319 && code_highest_sample[255] == 16383);
  CHECK(decode[255] == 16351);
}

static void test_round_trip_within_half_a_step(void) {
  for(uint32_t sample = 0; sample < SAMPLE_COUNT; sample++) {
    uint8_t code = plain_codes[sample];
    uint32_t value = decode[code];
    uint32_t step = code_highest_sample[code] - code_lowest_sample[code] + 1;
    uint32_t error = value > sample ? value - sample : sample - value;
    CHECK(2 * error <= step);
  }
}

static void test_quantisation_noise_follows_ccd_noise_within_factor_2_3(void) {
  double worst = 0.0;
  double best = 1e9;
  for(uint32_t code = 0; code < FT_COMPANDING_CODES; code++) {
    if(is_code_used[code] == false ||
       code_lowest_sample[code] < LOWEST_SAMPLE_SCANNER_SENDS_DN) {
      continue;
    }
    double step =
      (double)(code_highest_sample[code] - code_lowest_sample[code] + 1);
    double ratio = uniform_step_rms(step) / ccd_noise_sigma_dn(decode[code]);
    if(ratio > worst) worst = ratio;
    if(ratio < best) best = ratio;
  }
  CHECK(worst <= 1.75);
  CHECK(best >= 0.75);
  CHECK(worst / best <= 2.3);
}

static void test_no_dark_line_gives_zero_offsets(void) {
  ft_companding_dark dark;
  uint16_t offsets[FT_COMPANDING_RGB_CHANNELS];
  ft_companding_dark_begin(&dark);
  ft_companding_dark_offsets(&dark, offsets);
  CHECK(offsets[0] == 0 && offsets[1] == 0 && offsets[2] == 0);
}

static void test_dark_offsets_ignore_lines_after_the_dark_lines(void) {
  ft_companding_dark dark;
  uint16_t offsets[FT_COMPANDING_RGB_CHANNELS];
  ft_companding_dark_begin(&dark);
  uint8_t two_pixel_line[2 * 6];
  for(uint32_t line_index = 0; line_index < 150; line_index++) {
    uint32_t values[6] = {320 - line_index % 10,      300, 400, 321,
                          line_index == 50 ? 5 : 300, 401};
    for(uint32_t index = 0; index < 6; index++) {
      uint32_t value =
        line_index < FT_COMPANDING_DARK_CALIBRATION_LINES ? values[index] : 2;
      write_sample_little_endian(two_pixel_line + 2 * index, value);
    }
    ft_companding_dark_take_line(&dark, two_pixel_line, 6);
  }
  ft_companding_dark_offsets(&dark, offsets);
  CHECK(dark.calibration_lines_taken == FT_COMPANDING_DARK_CALIBRATION_LINES);
  CHECK(offsets[0] == 311 - FT_COMPANDING_READ_NOISE_TAIL_MARGIN_DN);
  CHECK(offsets[1] == 0);
  CHECK(offsets[2] == 400 - FT_COMPANDING_READ_NOISE_TAIL_MARGIN_DN);
}

static void test_dark_offsets_from_fewer_lines_than_dark_lines(void) {
  ft_companding_dark dark;
  uint16_t offsets[FT_COMPANDING_RGB_CHANNELS];
  uint8_t two_pixel_line[2 * 6];
  ft_companding_dark_begin(&dark);
  for(uint32_t index = 0; index < 6; index++) {
    write_sample_little_endian(two_pixel_line + 2 * index, 330 + index);
  }
  ft_companding_dark_take_line(&dark, two_pixel_line, 6);
  ft_companding_dark_offsets(&dark, offsets);
  CHECK(offsets[0] == 322 && offsets[1] == 323 && offsets[2] == 324);
}

static void test_round_trip_with_dark_offsets_below_offset_is_code_0(void) {
  const uint16_t dark_offsets[FT_COMPANDING_RGB_CHANNELS] = {300, 310, 0};
  static uint8_t shifted_codes[SAMPLE_COUNT];
  ft_encode_sqrt1(samples_little_endian, SAMPLE_COUNT, dark_offsets,
                  shifted_codes);
  for(uint32_t sample = 0; sample < SAMPLE_COUNT; sample++) {
    uint32_t offset = dark_offsets[sample % FT_COMPANDING_RGB_CHANNELS];
    uint32_t above = sample > offset ? sample - offset : 0;
    uint8_t code = shifted_codes[sample];
    uint32_t value = decode[code] + offset;
    CHECK(code == sqrt1_code_from_formula(above));
    if(sample < offset) continue;
    uint32_t step = code_highest_sample[code] - code_lowest_sample[code] + 1;
    uint32_t error = value > sample ? value - sample : sample - value;
    CHECK(2 * error <= step);
  }
}

static void test_decode_adds_each_channels_offset_and_stops_at_65535(void) {
  const uint16_t offsets[FT_COMPANDING_RGB_CHANNELS] = {300, 310, 65000};
  const uint8_t codes[6] = {0, 128, 255, 255, 2, 0};
  uint8_t samples[2 * 6];
  ft_decode_companded(codes, 6, decode, offsets, samples);
  uint32_t want[6] = {300 + decode[0],   310 + decode[128], UINT16_MAX,
                      300 + decode[255], 310 + decode[2],   65000 + decode[0]};
  for(uint32_t index = 0; index < 6; index++) {
    uint32_t got =
      (uint32_t)samples[2 * index] | (uint32_t)samples[2 * index + 1] << 8;
    CHECK(got == want[index]);
  }
}

static void test_dark_calibration_lines_end_before_the_bin1_white_calibration(
  void) {
  CHECK(FT_COMPANDING_DARK_CALIBRATION_LINES <
        FT_SCANNER_BIN1_WHITE_CALIBRATION_FIRST_LINE);
}

int main(void) {
  encode_every_sample_without_offsets();
  test_every_sample_code_matches_formula();
  test_sample_above_adc_range_gets_top_code();
  test_codes_never_go_down_so_each_code_is_one_run();
  test_every_code_but_1_is_used();
  test_decode_is_centre_of_code_samples();
  test_round_trip_within_half_a_step();
  test_quantisation_noise_follows_ccd_noise_within_factor_2_3();
  test_no_dark_line_gives_zero_offsets();
  test_dark_offsets_ignore_lines_after_the_dark_lines();
  test_dark_offsets_from_fewer_lines_than_dark_lines();
  test_round_trip_with_dark_offsets_below_offset_is_code_0();
  test_decode_adds_each_channels_offset_and_stops_at_65535();
  test_dark_calibration_lines_end_before_the_bin1_white_calibration();
  return TEST_DONE();
}
