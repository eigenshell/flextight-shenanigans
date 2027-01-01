/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <math.h>
#include <stdint.h>
#include <string.h>

#include "ft_focus.h"
#include "ft_focus_sweep.h"
#include "ft_focus_text.h"
#include "test/ftest.h"

typedef struct picture {
  double peak_steps;
  double half_width_steps;
  double top_score;
  double score_far_out;
} picture;

static double score_of(const picture* p, int64_t offset) {
  double x = ((double)offset - p->peak_steps) / p->half_width_steps;
  return p->score_far_out + (p->top_score - p->score_far_out) * exp(-x * x);
}

static ft_focus_sweep begin_at(double scale_ppi) {
  ft_focus_sweep sweep;
  ft_err e;
  CHECK(ft_begin_focus_sweep(&sweep, &ft_lens_default, scale_ppi, &e) == 0);
  return sweep;
}

static ft_focus_sweep_verdict sweep_until_it_ends(ft_focus_sweep* sweep,
                                                  const picture* p) {
  for(;;) {
    ft_focus_sweep_verdict verdict = ft_judge_focus_sweep(sweep);
    if(verdict.outcome != FT_FOCUS_SWEEP_MEASURE) return verdict;
    CHECK(verdict.next_count > 0);
    if(verdict.next_count == 0) return verdict;
    for(uint32_t i = 0; i < verdict.next_count; i++) {
      int64_t offset = verdict.next_offsets_steps[i];
      ft_err e;
      CHECK(offset >= sweep->lowest_motor_offset_steps);
      CHECK(offset <= sweep->highest_motor_offset_steps);
      CHECK(ft_add_focus_sweep_crop(sweep, offset, score_of(p, offset), &e) ==
            0);
    }
  }
}

static void test_starts_with_nine_evenly_spaced_crops(void) {
  ft_focus_sweep sweep = begin_at(3000);
  ft_focus_sweep_verdict first = ft_judge_focus_sweep(&sweep);
  CHECK(first.outcome == FT_FOCUS_SWEEP_MEASURE);
  CHECK(first.next_count == 9);
  for(uint32_t i = 1; i < first.next_count; i++) {
    CHECK(first.next_offsets_steps[i] - first.next_offsets_steps[i - 1] ==
          sweep.crop_spacing_steps);
  }
}

static void test_finds_the_peak_at_every_scale(void) {
  static const double peaks[] = {-3900, -700, 0, 1234, 4100};
  for(uint32_t s = 0; s < FT_FOCUS_SWEEP_SCALE_COUNT; s++) {
    for(size_t i = 0; i < sizeof peaks / sizeof peaks[0]; i++) {
      ft_focus_sweep sweep = begin_at(FT_FOCUS_SWEEP_SCALES_ASCENDING_PPI[s]);
      picture p = {peaks[i], 2.0 * (double)sweep.crop_spacing_steps, 0.2, 0.01};
      ft_focus_sweep_verdict end = sweep_until_it_ends(&sweep, &p);
      CHECK(end.outcome == FT_FOCUS_SWEEP_FOUND);
      CHECK(fabs(end.peak_steps - peaks[i]) < 60);
    }
  }
}

static void test_goes_on_past_the_first_crops_toward_a_far_peak(void) {
  ft_focus_sweep sweep = begin_at(3000);
  picture p = {-9000, 4000, 0.2, 0.01};
  ft_focus_sweep_verdict end = sweep_until_it_ends(&sweep, &p);
  CHECK(end.outcome == FT_FOCUS_SWEEP_FOUND);
  CHECK(fabs(end.peak_steps + 9000) < 60);
  CHECK(sweep.crop_count > FT_FOCUS_SWEEP_FIRST_CROPS);
}

static void test_a_peak_past_the_motors_end_is_out_of_reach(void) {
  ft_focus_sweep sweep = begin_at(6300);
  picture p = {(double)sweep.highest_motor_offset_steps + 3000, 8000, 0.2,
               0.01};
  CHECK(sweep_until_it_ends(&sweep, &p).outcome == FT_FOCUS_SWEEP_OUT_OF_REACH);
}

static void test_blank_film_has_no_texture(void) {
  picture even = {0, 2000, 0.1, 0.099}, faint = {0, 2000, 0.01, 0.001};
  ft_focus_sweep sweep = begin_at(3000);
  CHECK(sweep_until_it_ends(&sweep, &even).outcome ==
        FT_FOCUS_SWEEP_NO_TEXTURE);
  sweep = begin_at(3000);
  CHECK(sweep_until_it_ends(&sweep, &faint).outcome ==
        FT_FOCUS_SWEEP_NO_TEXTURE);
}

static void test_refuses_an_unmeasured_crop_and_an_offset_twice(void) {
  ft_focus_sweep sweep = begin_at(3000);
  ft_err e;
  CHECK(ft_add_focus_sweep_crop(&sweep, 0, NAN, &e) == -1);
  CHECK(ft_add_focus_sweep_crop(&sweep, 0, 0.1, &e) == 0);
  CHECK(ft_add_focus_sweep_crop(&sweep, 0, 0.1, &e) == -1);
  CHECK(sweep.crop_count == 1);
}

static void test_corrected_lens_moves_by_the_measured_peaks_everywhere(void) {
  static const double peaks[FT_FOCUS_SWEEP_SCALE_COUNT] = {-3000, 600, 1500};
  static const double scales[] = {1200, 1500, 2000, 2250, 3000, 4650, 6300};
  static const double moved[] = {-3000, -3000, -1800, -1200, 600, 1050, 1500};
  ft_lens lens = ft_lens_default;
  ft_err e;
  CHECK(ft_correct_lens(&lens, peaks, &e) == 0);
  CHECK(lens.correction_count == ft_lens_default.correction_count);
  for(size_t i = 0; i < sizeof scales / sizeof scales[0]; i++) {
    double change = ft_get_lens_correction(&lens, scales[i]) -
                    ft_get_lens_correction(&ft_lens_default, scales[i]);
    CHECK(fabs(change - moved[i]) < 1e-6);
  }
}

static void test_a_correction_out_of_range_leaves_the_lens_alone(void) {
  static const double peaks[FT_FOCUS_SWEEP_SCALE_COUNT] = {-60000, 0, 0};
  ft_lens lens = ft_lens_default;
  ft_err e;
  CHECK(ft_correct_lens(&lens, peaks, &e) == -1);
  CHECK(memcmp(&lens, &ft_lens_default, sizeof lens) == 0);
}

static void test_a_written_lens_reads_back_the_same(void) {
  static const double peaks[FT_FOCUS_SWEEP_SCALE_COUNT] = {-812.25, 33.5, 90};
  ft_lens lens = ft_lens_default, read;
  ft_err e;
  char text[2048], short_text[40];
  lens.ccd_focal_length_steps_or_0_same_as_lens = 318000.5;
  lens.ccd_centre_pixel = 3951;
  CHECK(ft_correct_lens(&lens, peaks, &e) == 0);
  size_t length = ft_write_lens(&lens, text, sizeof text);
  CHECK(length < sizeof text);
  CHECK(ft_parse_lens(&read, text, length, &e) == 0);
  CHECK(read.film_steps == lens.film_steps);
  CHECK(read.image_distance_offset_steps == lens.image_distance_offset_steps);
  CHECK(read.focal_length_steps == lens.focal_length_steps);
  CHECK(read.pixel_pitch_inches == lens.pixel_pitch_inches);
  CHECK(read.ccd_focal_length_steps_or_0_same_as_lens == 318000.5);
  CHECK(read.ccd_centre_pixel == 3951);
  CHECK(read.correction_count == lens.correction_count);
  for(uint32_t i = 0; i < lens.correction_count; i++) {
    CHECK(read.correction_scale_ppi[i] == lens.correction_scale_ppi[i]);
    CHECK(read.correction_tandem_steps[i] == lens.correction_tandem_steps[i]);
  }
  CHECK(ft_write_lens(&lens, short_text, sizeof short_text) >=
        sizeof short_text);
}

int main(void) {
  test_starts_with_nine_evenly_spaced_crops();
  test_finds_the_peak_at_every_scale();
  test_goes_on_past_the_first_crops_toward_a_far_peak();
  test_a_peak_past_the_motors_end_is_out_of_reach();
  test_blank_film_has_no_texture();
  test_refuses_an_unmeasured_crop_and_an_offset_twice();
  test_corrected_lens_moves_by_the_measured_peaks_everywhere();
  test_a_correction_out_of_range_leaves_the_lens_alone();
  test_a_written_lens_reads_back_the_same();
  return TEST_DONE();
}
