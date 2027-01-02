/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "ft_holder.h"
#include "ft_stream_detect.h"
#include "test/ftest.h"
#include "test/holders_from_repo.h"
#include "test/synth.h"

static ft_frame_rules rules_24x217;
static const char* fed_holder_id = "24x217";

static ft_stream_frame frames[FT_MAX_FRAMES_PER_STRIP];
static int frame_count, used_grid, sealed_at_end_count;
static float base[3];
static int has_base;
static float* preview;
static synth_scene* scene;

static void axes(const synth_spec* s, ft_axes* ax) {
  ax->line_0_centre_along_mm = 0;
  ax->mm_per_line = s->y_mm_per_line;
  ax->pixel_0_centre_across_mm = s->x_mm_at_pixel_0;
  ax->mm_per_pixel = s->x_mm_per_px;
}

static void feed_one_line_a_call(const synth_spec* s, const float* t,
                                 int should_end_the_strip) {
  static ft_stream_detector d;
  ft_axes ax;
  ft_err e;
  ft_frame_rules rules;
  long l, row = (long)s->px * 3;
  int got = 0, before;
  axes(s, &ax);
  CHECK(ft_find_frame_rules(fed_holder_id, &rules));
  CHECK(ft_init_stream_detector(&d, &ax, s->px, s->film,
                                ft_find_holder(fed_holder_id), &rules,
                                &e) == 0);
  for(l = 0; l < s->lines; l++) {
    got += ft_detect_stream_line(&d, t + l * row);
    CHECK(got == (int)d.frame_count);
  }
  before = d.frame_count;
  if(should_end_the_strip) got += ft_end_stream_detection(&d);
  CHECK(got == (int)d.frame_count);
  frame_count = d.frame_count;
  sealed_at_end_count = d.frame_count - before;
  memcpy(frames, d.frames, sizeof frames);
  used_grid = d.is_any_frame_from_grid;
  has_base = ft_get_stream_base(&d, base);
  ft_free_stream_detector(&d);
}

static void default_strip_at_a_third_of_the_pixels(synth_spec* s,
                                                   ft_film film) {
  synth_default(s, film);
  s->px /= 3;
  s->x_mm_per_px *= 3;
}

static void stop_soon_after_the_last_frame(synth_spec* s) {
  const double enough_bare_film_to_seal_a_frame_mm = 12;
  double last_frame_end_mm = 0;
  for(int i = 0; i < s->nframes; i++)
    last_frame_end_mm = fmax(last_frame_end_mm, s->fr[i].y0 + s->fr[i].len);
  s->lines = (int)fmin(
    s->lines, (last_frame_end_mm + enough_bare_film_to_seal_a_frame_mm) /
                s->y_mm_per_line);
}

static void run_whole_strip(synth_spec* s) {
  free(preview);
  if(scene == NULL || !synth_is_scene_of(scene, s)) {
    synth_free_scene(scene);
    scene = synth_new_scene(s);
    CHECK(scene != NULL);
  }
  stop_soon_after_the_last_frame(s);
  preview = synth_malloc_preview(s, scene);
  CHECK(preview != NULL);
  feed_one_line_a_call(s, preview, 1);
}

static void expect_types(const char* full_half_partial_letters) {
  const char* want = full_half_partial_letters;
  int i;
  CHECK(frame_count == (int)strlen(want));
  for(i = 0; want[i]; i++) {
    ft_frame_type t = want[i] == 'F'   ? FT_FRAME_FULL
                      : want[i] == 'H' ? FT_FRAME_HALF
                                       : FT_FRAME_PARTIAL;
    CHECK(frames[i].type == t);
    CHECK((int)frames[i].index == i + 1);
  }
}

static void expect_padded_box(int i, double y0, double len, const synth_spec* s,
                              double tol) {
  CHECK_NEAR(frames[i].along_start_mm, y0 - FT_STREAM_DETECT_PAD_MM, tol);
  CHECK_NEAR(frames[i].along_end_mm, y0 + len + FT_STREAM_DETECT_PAD_MM, tol);
  CHECK_NEAR(frames[i].across_start_mm,
             s->image_across_start_mm - FT_STREAM_DETECT_PAD_MM, tol);
  CHECK_NEAR(frames[i].across_end_mm,
             s->image_across_end_mm + FT_STREAM_DETECT_PAD_MM, tol);
}

static void test_both_holders_have_frame_rules_and_their_bands_nest(void) {
  const char* ids[] = {"24x217", "3x6x6"};
  ft_frame_rules rules;
  CHECK(!ft_find_frame_rules("6x17", &rules));
  CHECK(!ft_find_frame_rules(NULL, &rules));
  for(int i = 0; i < 2; i++) {
    CHECK(ft_find_frame_rules(ids[i], &rules));
    CHECK(rules.image_start_mm > 0 &&
          rules.image_start_mm < rules.classify_start_mm &&
          rules.classify_start_mm + 15 < rules.classify_end_mm &&
          rules.classify_end_mm < rules.image_end_mm &&
          rules.image_end_mm < ft_find_holder(ids[i])->width_mm);
  }
}

static void default_6cm(synth_spec* s, ft_film film) {
  default_strip_at_a_third_of_the_pixels(s, film);
  s->lines = 1979;
  s->y_mm_per_line = 25.4 / 266.6667;
  s->x_mm_per_px = 3 * 25.4 / 266.6667;
  s->x_mm_at_pixel_0 = -1.686;
  s->film_along_start_mm = 2;
  s->film_along_end_mm = 186;
  s->film_across_start_mm = -8;
  s->film_across_end_mm = 66;
  s->image_across_start_mm = 1.5;
  s->image_across_end_mm = 57;
  s->holder_window_across_start_mm_or_0 = 0.87;
  s->holder_window_across_end_mm_or_0 = 57.81;
}

static void run_6cm_strip(synth_spec* s) {
  fed_holder_id = "3x6x6";
  run_whole_strip(s);
  fed_holder_id = "24x217";
}

static void test_6cm_frames_of_each_length_are_found_whole(void) {
  const struct {
    double length_mm, first_mm, pitch_mm;
    int count;
  } strips[] = {
    {41.5, 4, 45, 4}, {56, 4, 61, 3}, {69.5, 4, 74, 2}, {84, 4, 90, 2}};
  const char* wanted[] = {"FFFF", "FFF", "FF", "FF"};
  for(int k = 0; k < 4; k++) {
    synth_spec s;
    default_6cm(&s, FT_FILM_NEGATIVE);
    for(int i = 0; i < strips[k].count; i++)
      synth_add(&s, strips[k].first_mm + strips[k].pitch_mm * i,
                strips[k].length_mm, 0);
    run_6cm_strip(&s);
    expect_types(wanted[k]);
    for(int i = 0; i < strips[k].count; i++)
      expect_padded_box(i, strips[k].first_mm + strips[k].pitch_mm * i,
                        strips[k].length_mm, &s, 0.4);
    CHECK(!used_grid);
  }
}

static void test_6cm_slide_frames_are_found(void) {
  synth_spec s;
  default_6cm(&s, FT_FILM_SLIDE);
  for(int i = 0; i < 3; i++) synth_add(&s, 4 + 61.0 * i, 56, 0);
  run_6cm_strip(&s);
  expect_types("FFF");
  for(int i = 0; i < 3; i++) expect_padded_box(i, 4 + 61.0 * i, 56, &s, 0.4);
}

static void test_tilted_grainy_6cm_frames_keep_their_whole_image(void) {
  synth_spec s;
  default_6cm(&s, FT_FILM_NEGATIVE);
  s.multiplicative_grain_fraction = 0.02;
  s.additive_noise_sigma = 0.002;
  s.box_blur_radius_mm = 0.1;
  s.tilt_deg = 0.4;
  for(int i = 0; i < 3; i++) synth_add(&s, 4 + 61.0 * i, 56, 0);
  run_6cm_strip(&s);
  expect_types("FFF");
  for(int i = 0; i < 3; i++) {
    CHECK(frames[i].along_start_mm <= 4 + 61.0 * i);
    CHECK(frames[i].along_end_mm >= 60 + 61.0 * i);
    CHECK(frames[i].across_start_mm <= 1.5);
    CHECK(frames[i].across_end_mm >= 57);
  }
}

static void test_touching_6x6_frames_are_cut_at_56_mm_and_unsure(void) {
  synth_spec s;
  default_6cm(&s, FT_FILM_NEGATIVE);
  for(int i = 0; i < 3; i++) synth_add(&s, 4 + 56.0 * i, 56, 0);
  run_6cm_strip(&s);
  expect_types("FFF");
  for(int i = 0; i < 3; i++) {
    CHECK_NEAR(frames[i].along_start_mm, 4 + 56.0 * i - FT_STREAM_DETECT_PAD_MM,
               0.2);
    CHECK_NEAR(frames[i].along_end_mm, 60 + 56.0 * i + FT_STREAM_DETECT_PAD_MM,
               0.2);
  }
  CHECK(frames[0].is_from_grid && frames[1].is_from_grid);
}

static void test_narrow_6cm_dip_that_ends_no_frame_length_is_not_a_gap(void) {
  synth_spec s;
  default_6cm(&s, FT_FILM_NEGATIVE);
  synth_add(&s, 4, 56, 0);
  synth_add(&s, 60, 56, 0);
  synth_add(&s, 116, 56, 0);
  s.base_like_patch_count = 1;
  s.base_like_patches[0].y0 = 4 + 62;
  s.base_like_patches[0].y1 = 4 + 62.35;
  s.base_like_patches[0].x0 = 0;
  s.base_like_patches[0].x1 = 60;
  run_6cm_strip(&s);
  CHECK(frame_count == 3);
  CHECK(frames[0].is_from_grid && frames[0].type == FT_FRAME_FULL);
  CHECK_NEAR(frames[0].along_end_mm, 60 + FT_STREAM_DETECT_PAD_MM, 0.2);
}

static void test_6cm_frame_cut_by_the_film_end_is_partial(void) {
  synth_spec s;
  default_6cm(&s, FT_FILM_NEGATIVE);
  s.film_along_end_mm = 150;
  for(int i = 0; i < 3; i++) synth_add(&s, 4 + 61.0 * i, 56, 0);
  run_6cm_strip(&s);
  expect_types("FFp");
}

static void test_six_full_colour_negative_frames(void) {
  synth_spec s;
  int i;
  default_strip_at_a_third_of_the_pixels(&s, FT_FILM_NEGATIVE);
  for(i = 0; i < 6; i++) synth_add(&s, 4 + 38.0 * i, 36, 0);
  run_whole_strip(&s);
  expect_types("FFFFFF");
  for(i = 0; i < 6; i++) {
    expect_padded_box(i, 4 + 38.0 * i, 36, &s, 0.15);
    CHECK(!frames[i].is_from_grid);
  }
  CHECK(!used_grid && sealed_at_end_count == 0);
  CHECK(has_base);
  CHECK_NEAR(base[0], 0.62, 0.01);
  CHECK_NEAR(base[1], 0.40, 0.01);
  CHECK_NEAR(base[2], 0.25, 0.01);
}

static void test_frames_with_grain_noise_blur_and_tilt_where_real_strips_lie(
  void) {
  double at[2] = {2.1, 4.6};
  double tilt_along_mm = 24 * tan(0.3 * 3.141592653589793 / 180);
  synth_spec s;
  int i, k;
  CHECK(tilt_along_mm < 0.13);
  for(k = 0; k < 2; k++) {
    bool has_every_pixel_of_a_real_preview = k == 0;
    if(has_every_pixel_of_a_real_preview)
      synth_default(&s, FT_FILM_NEGATIVE);
    else
      default_strip_at_a_third_of_the_pixels(&s, FT_FILM_NEGATIVE);
    s.image_across_start_mm = at[k];
    s.image_across_end_mm = at[k] + 24;
    s.film_across_start_mm = at[k] - 5.5;
    s.film_across_end_mm = at[k] + 29.5;
    s.multiplicative_grain_fraction = 0.02;
    s.additive_noise_sigma = 0.002;
    s.box_blur_radius_mm = 0.1;
    s.tilt_deg = 0.3;
    for(i = 0; i < 6; i++) synth_add(&s, 4 + 38.0 * i, 36, 0);
    run_whole_strip(&s);
    expect_types("FFFFFF");
    for(i = 0; i < 6; i++) {
      CHECK(frames[i].along_start_mm <=
            4 + 38.0 * i - FT_STREAM_DETECT_PAD_MM + 0.1);
      CHECK(frames[i].along_end_mm >=
            40 + 38.0 * i + FT_STREAM_DETECT_PAD_MM - 0.1);
      CHECK(frames[i].along_end_mm - frames[i].along_start_mm <
            36 + 2 * FT_STREAM_DETECT_PAD_MM + 0.6);
      CHECK_NEAR(frames[i].across_start_mm,
                 s.image_across_start_mm - FT_STREAM_DETECT_PAD_MM, 0.3);
      CHECK_NEAR(frames[i].across_end_mm,
                 s.image_across_end_mm + FT_STREAM_DETECT_PAD_MM, 0.3);
    }
  }
}

static void test_twelve_half_frames_with_1_mm_gaps_stay_in_the_holder(void) {
  const ft_holder* h = ft_find_holder("24x217");
  synth_spec s;
  int i;
  default_strip_at_a_third_of_the_pixels(&s, FT_FILM_NEGATIVE);
  for(i = 0; i < 12; i++) synth_add(&s, 4 + 19.0 * i, 18, 0);
  run_whole_strip(&s);
  expect_types("HHHHHHHHHHHH");
  for(i = 0; i < 11; i++) expect_padded_box(i, 4 + 19.0 * i, 18, &s, 0.15);
  CHECK(frames[11].along_end_mm <= h->end_mm);
  CHECK_NEAR(frames[11].along_end_mm, 231.319, 1e-3);
}

static void test_full_and_half_frames_mixed_on_one_strip(void) {
  synth_spec s;
  default_strip_at_a_third_of_the_pixels(&s, FT_FILM_NEGATIVE);
  synth_add(&s, 4, 36, 0);
  synth_add(&s, 42, 18, 0);
  synth_add(&s, 62, 18, 0);
  synth_add(&s, 82, 36, 0);
  synth_add(&s, 120, 36, 0);
  synth_add(&s, 158, 18, 0);
  synth_add(&s, 178, 36, 0);
  run_whole_strip(&s);
  expect_types("FHHFFHF");
  expect_padded_box(2, 62, 18, &s, 0.15);
  expect_padded_box(6, 178, 36, &s, 0.15);
}

static void test_touching_frames_are_cut_by_the_grid_from_the_last_gap(void) {
  synth_spec s;
  int i;
  default_strip_at_a_third_of_the_pixels(&s, FT_FILM_NEGATIVE);
  for(i = 0; i < 6; i++) synth_add(&s, 4 + 36.0 * i, 36, 0);
  run_whole_strip(&s);
  expect_types("FFFFFF");
  CHECK(used_grid);
  for(i = 0; i < 6; i++) {
    CHECK_NEAR(frames[i].along_start_mm, 4 + 36.0 * i - FT_STREAM_DETECT_PAD_MM,
               0.15);
    CHECK_NEAR(frames[i].along_end_mm, 40 + 36.0 * i + FT_STREAM_DETECT_PAD_MM,
               0.15);
  }
  for(i = 0; i < 5; i++) CHECK(frames[i].is_from_grid);
  CHECK(frames[5].is_from_grid == 0);
}

static void test_base_like_dip_shorter_than_a_gap_stays_one_full_frame(void) {
  synth_spec s;
  int i;
  default_strip_at_a_third_of_the_pixels(&s, FT_FILM_NEGATIVE);
  for(i = 0; i < 6; i++) synth_add(&s, 4 + 38.0 * i, 36, 0);
  s.base_like_patch_count = 1;
  s.base_like_patches[0].y0 = 42 + 18;
  s.base_like_patches[0].y1 = 42 + 18.2;
  s.base_like_patches[0].x0 = 0;
  s.base_like_patches[0].x1 = 40;
  run_whole_strip(&s);
  expect_types("FFFFFF");
  expect_padded_box(1, 42, 36, &s, 0.15);
}

static void set_line(const synth_spec* s, int line, float transmittance) {
  for(int sample = 0; sample < s->px * 3; sample++) {
    preview[(long)line * s->px * 3 + sample] = transmittance;
  }
}

static void test_half_lit_line_before_the_film_is_not_its_base(void) {
  synth_spec s;
  default_strip_at_a_third_of_the_pixels(&s, FT_FILM_NEGATIVE);
  s.is_holder_open_outside_film = 1;
  for(int i = 0; i < 5; i++) synth_add(&s, 6 + 38.0 * i, 36, 0);
  run_whole_strip(&s);
  for(int line = 0; line < 20; line++) set_line(&s, line, 0.0005f);
  set_line(&s, 20, 0.77f);
  feed_one_line_a_call(&s, preview, 1);
  expect_types("FFFFF");
  CHECK(!used_grid);
  for(int i = 0; i < 5; i++) expect_padded_box(i, 6 + 38.0 * i, 36, &s, 0.15);
  for(int k = 0; k < 3; k++) {
    CHECK_NEAR(base[k], s.base_transmittance[k], 0.01);
  }
}

static void test_half_lit_line_after_a_film_piece_keeps_the_known_base(void) {
  synth_spec s;
  default_strip_at_a_third_of_the_pixels(&s, FT_FILM_NEGATIVE);
  for(int i = 0; i < 2; i++) synth_add(&s, 6 + 38.0 * i, 36, 0);
  s.open_gap_between_pieces_count = 1;
  s.open_gaps_between_pieces[0].y0 = 82;
  s.open_gaps_between_pieces[0].y1 = 90;
  for(int i = 0; i < 3; i++) synth_add(&s, 92 + 38.0 * i, 36, 0);
  run_whole_strip(&s);
  set_line(&s, (int)ceil(82 / s.y_mm_per_line) - 1, 0.77f);
  feed_one_line_a_call(&s, preview, 1);
  expect_types("FFFFF");
  CHECK(!used_grid);
  for(int k = 0; k < 3; k++) {
    CHECK_NEAR(base[k], s.base_transmittance[k], 0.01);
  }
}

static void add_light_leak_over_a_tenth_of_a_gap(synth_spec* s, double y0,
                                                 double y1) {
  int leak = s->dense_light_leak_count;
  s->dense_light_leaks[leak].y0 = y0;
  s->dense_light_leaks[leak].y1 = y1;
  s->dense_light_leaks[leak].x0 = 7;
  s->dense_light_leaks[leak].x1 = 9;
  s->dense_light_leak_count++;
}

static void expect_five_frames_cut_at_their_gaps(const synth_spec* s) {
  expect_types("FFFFF");
  CHECK(!used_grid);
  for(int i = 0; i < 5; i++) {
    CHECK(!frames[i].is_from_grid);
    expect_padded_box(i, s->fr[i].y0, s->fr[i].len, s, 0.15);
  }
}

static void test_gap_with_a_light_leak_in_it_still_parts_two_frames(void) {
  synth_spec s;
  default_strip_at_a_third_of_the_pixels(&s, FT_FILM_NEGATIVE);
  for(int i = 0; i < 5; i++) synth_add(&s, 6 + 37.3 * i, 36, 0);
  add_light_leak_over_a_tenth_of_a_gap(&s, 6 + 37.3 + 36, 6 + 37.3 * 2);
  run_whole_strip(&s);
  expect_five_frames_cut_at_their_gaps(&s);
}

static void test_gap_of_5_lines_still_parts_two_frames(void) {
  synth_spec s;
  default_strip_at_a_third_of_the_pixels(&s, FT_FILM_NEGATIVE);
  double narrow_gap_mm = 5 * s.y_mm_per_line;
  synth_add(&s, 6, 36, 0);
  synth_add(&s, 44, 36.5, 0);
  synth_add(&s, 80.5 + narrow_gap_mm, 36.5, 0);
  synth_add(&s, 120, 36, 0);
  synth_add(&s, 158, 36, 0);
  run_whole_strip(&s);
  expect_five_frames_cut_at_their_gaps(&s);
}

static void test_leaky_gap_and_then_a_narrow_gap_part_their_frames(void) {
  synth_spec s;
  default_strip_at_a_third_of_the_pixels(&s, FT_FILM_NEGATIVE);
  double narrow_gap_mm = 5 * s.y_mm_per_line;
  synth_add(&s, 6, 36, 0);
  synth_add(&s, 44, 36.5, 0);
  synth_add(&s, 81.8, 36.5, 0);
  synth_add(&s, 118.3 + narrow_gap_mm, 36.5, 0);
  synth_add(&s, 157, 36, 0);
  add_light_leak_over_a_tenth_of_a_gap(&s, 80.5, 81.8);
  run_whole_strip(&s);
  expect_five_frames_cut_at_their_gaps(&s);
}

static void test_2_base_like_lines_in_touching_frames_are_not_a_gap(void) {
  synth_spec s;
  default_strip_at_a_third_of_the_pixels(&s, FT_FILM_NEGATIVE);
  for(int i = 0; i < 6; i++) synth_add(&s, 4 + 36.0 * i, 36, 0);
  s.base_like_patch_count = 1;
  s.base_like_patches[0].y0 = 4 + 34;
  s.base_like_patches[0].y1 = 4 + 34 + 2 * s.y_mm_per_line;
  s.base_like_patches[0].x0 = 0;
  s.base_like_patches[0].x1 = 40;
  run_whole_strip(&s);
  expect_types("FFFFFF");
  CHECK(frames[0].is_from_grid);
  CHECK_NEAR(frames[0].along_end_mm, 40 + FT_STREAM_DETECT_PAD_MM, 0.15);
}

static void test_slide_with_dark_gaps_and_a_dark_leader(void) {
  synth_spec s;
  int i;
  default_strip_at_a_third_of_the_pixels(&s, FT_FILM_SLIDE);
  for(i = 0; i < 6; i++) synth_add(&s, 4 + 38.0 * i, 36, 0);
  run_whole_strip(&s);
  expect_types("FFFFFF");
  for(i = 0; i < 6; i++) expect_padded_box(i, 4 + 38.0 * i, 36, &s, 0.15);
  CHECK(has_base);
  CHECK_NEAR(base[0], 0.003, 0.001);
}

static void test_frames_cut_by_the_film_start_and_end_are_partial(void) {
  synth_spec s;
  default_strip_at_a_third_of_the_pixels(&s, FT_FILM_NEGATIVE);
  s.film_along_start_mm = 10;
  s.film_along_end_mm = 200;
  synth_add(&s, 0, 30, 0);
  synth_add(&s, 32, 36, 0);
  synth_add(&s, 70, 36, 0);
  synth_add(&s, 108, 36, 0);
  synth_add(&s, 146, 36, 0);
  synth_add(&s, 184, 36, 0);
  run_whole_strip(&s);
  expect_types("pFFFFp");
  CHECK_NEAR(frames[0].along_start_mm,
             s.film_along_start_mm - FT_STREAM_DETECT_PAD_MM, 0.15);
  CHECK_NEAR(frames[0].along_end_mm, 30 + FT_STREAM_DETECT_PAD_MM, 0.15);
  CHECK_NEAR(frames[5].along_start_mm, 184 - FT_STREAM_DETECT_PAD_MM, 0.15);
  CHECK_NEAR(frames[5].along_end_mm,
             s.film_along_end_mm + FT_STREAM_DETECT_PAD_MM, 0.15);
}

static void test_frame_cut_0_5_mm_short_by_the_film_end_is_still_full(void) {
  synth_spec s;
  int i;
  default_strip_at_a_third_of_the_pixels(&s, FT_FILM_NEGATIVE);
  s.is_holder_open_outside_film = 1;
  s.film_along_start_mm = 20;
  s.film_along_end_mm = 208.5;
  for(i = 0; i < 5; i++) synth_add(&s, 21 + 38.0 * i, 36, 0);
  run_whole_strip(&s);
  expect_types("FFFFF");
  for(i = 0; i < 4; i++) expect_padded_box(i, 21 + 38.0 * i, 36, &s, 0.15);
  CHECK_NEAR(frames[4].along_end_mm, 208.5 + FT_STREAM_DETECT_PAD_MM, 0.15);
}

static void test_thin_leader_and_edge_after_a_thin_gap_are_not_frame(void) {
  synth_spec s;
  int i;
  default_strip_at_a_third_of_the_pixels(&s, FT_FILM_NEGATIVE);
  s.is_holder_open_outside_film = 1;
  s.film_along_start_mm = 20;
  s.film_along_end_mm = 209.6;
  for(i = 0; i < 5; i++) synth_add(&s, 20.3 + 38.0 * i, 36, 0);
  synth_add(&s, 208.6, 1.0, 0);
  run_whole_strip(&s);
  expect_types("FFFFF");
  for(i = 0; i < 5; i++) expect_padded_box(i, 20.3 + 38.0 * i, 36, &s, 0.15);
}

static void test_open_run_is_sealed_only_by_the_strip_end(void) {
  synth_spec s;
  int i;
  default_strip_at_a_third_of_the_pixels(&s, FT_FILM_NEGATIVE);
  s.film_along_end_mm = 240;
  for(i = 0; i < 5; i++) synth_add(&s, 4 + 38.0 * i, 36, 0);
  synth_add(&s, 194, 40, 0);
  run_whole_strip(&s);
  expect_types("FFFFFp");
  CHECK(sealed_at_end_count == 1);
  feed_one_line_a_call(&s, preview, 0);
  CHECK(frame_count == 5);
}

static void test_no_sprocket_holes_in_view_gives_the_same_frames(void) {
  synth_spec s;
  int i;
  default_strip_at_a_third_of_the_pixels(&s, FT_FILM_NEGATIVE);
  s.film_across_start_mm = -6;
  s.film_across_end_mm = 36;
  for(i = 0; i < 6; i++) synth_add(&s, 4 + 38.0 * i, 36, 0);
  run_whole_strip(&s);
  expect_types("FFFFFF");
  for(i = 0; i < 6; i++) expect_padded_box(i, 4 + 38.0 * i, 36, &s, 0.15);
}

static void test_blank_frame_between_frames_is_gap(void) {
  synth_spec s;
  int i;
  default_strip_at_a_third_of_the_pixels(&s, FT_FILM_NEGATIVE);
  for(i = 0; i < 6; i++) synth_add(&s, 4 + 38.0 * i, 36, i == 2);
  run_whole_strip(&s);
  expect_types("FFFFF");
  expect_padded_box(2, 4 + 38.0 * 3, 36, &s, 0.15);
  CHECK(frames[2].index == 3);
}

static void set_first_half_frame_starting_under_the_holder(synth_spec* s) {
  default_strip_at_a_third_of_the_pixels(s, FT_FILM_NEGATIVE);
  s->multiplicative_grain_fraction = 0.02;
  s->additive_noise_sigma = 0.002;
  for(int i = 0; i < 4; i++) synth_add(s, 2 + 19.3 * i, 18, 0);
}

static void set_first_half_frame_cut_to_8_6_mm(synth_spec* s) {
  default_strip_at_a_third_of_the_pixels(s, FT_FILM_NEGATIVE);
  synth_add(s, 3 + 8.6 - 18, 18, 0);
  for(int i = 0; i < 3; i++) synth_add(s, 3 + 8.6 + 1.3 + 19.3 * i, 18, 0);
}

static void add_faint_area(synth_spec* s, double y0, double y1) {
  s->faint_areas[s->faint_area_count].y0 = y0;
  s->faint_areas[s->faint_area_count].y1 = y1;
  s->faint_areas[s->faint_area_count].x0 = -10;
  s->faint_areas[s->faint_area_count].x1 = 40;
  s->faint_area_count++;
}

static void test_first_frame_with_a_faint_rest_is_found_whole(void) {
  const double faint_from_mm[] = {7, 11, 16};
  for(int k = 0; k < 3; k++) {
    synth_spec s;
    set_first_half_frame_starting_under_the_holder(&s);
    add_faint_area(&s, faint_from_mm[k], 20);
    run_whole_strip(&s);
    expect_types("HHHH");
    CHECK_NEAR(frames[0].along_start_mm, 3 - FT_STREAM_DETECT_PAD_MM, 0.15);
    CHECK_NEAR(frames[0].along_end_mm, 20 + FT_STREAM_DETECT_PAD_MM, 0.3);
    CHECK_NEAR(frames[0].across_start_mm,
               s.image_across_start_mm - FT_STREAM_DETECT_PAD_MM, 0.3);
    CHECK_NEAR(frames[0].across_end_mm,
               s.image_across_end_mm + FT_STREAM_DETECT_PAD_MM, 0.3);
    CHECK(!used_grid);
  }
}

static void test_faint_side_of_a_faint_frame_is_inside_its_window(void) {
  synth_spec s;
  set_first_half_frame_starting_under_the_holder(&s);
  add_faint_area(&s, 11, 20);
  add_faint_area(&s, 2, 20);
  s.faint_areas[1].x0 = 23;
  run_whole_strip(&s);
  expect_types("HHHH");
  CHECK_NEAR(frames[0].across_start_mm,
             s.image_across_start_mm - FT_STREAM_DETECT_PAD_MM, 0.3);
  CHECK_NEAR(frames[0].across_end_mm,
             s.image_across_end_mm + FT_STREAM_DETECT_PAD_MM, 0.3);
}

static void test_short_dense_patch_in_a_faint_frame_stays_one_frame(void) {
  synth_spec s;
  set_first_half_frame_starting_under_the_holder(&s);
  add_faint_area(&s, 7, 10);
  add_faint_area(&s, 12, 20);
  run_whole_strip(&s);
  expect_types("HHHH");
  CHECK_NEAR(frames[0].along_end_mm, 20 + FT_STREAM_DETECT_PAD_MM, 0.3);
}

static void test_full_frame_with_a_faint_rest_is_found_whole(void) {
  synth_spec s;
  default_strip_at_a_third_of_the_pixels(&s, FT_FILM_NEGATIVE);
  for(int i = 0; i < 4; i++) synth_add(&s, 4 + 38.0 * i, 36, 0);
  add_faint_area(&s, 54, 78);
  run_whole_strip(&s);
  expect_types("FFFF");
  expect_padded_box(1, 42, 36, &s, 0.3);
}

static void test_first_frame_cut_by_the_film_start_stays_partial(void) {
  for(int k = 0; k < 2; k++) {
    synth_spec s;
    set_first_half_frame_cut_to_8_6_mm(&s);
    if(k == 1) add_faint_area(&s, 9, 11.6);
    run_whole_strip(&s);
    expect_types("pHHH");
    CHECK_NEAR(frames[0].along_start_mm, 3 - FT_STREAM_DETECT_PAD_MM, 0.15);
    CHECK(frames[0].along_end_mm <= 11.6 + FT_STREAM_DETECT_PAD_MM + 0.15);
    for(int i = 0; i < 3; i++)
      expect_padded_box(i + 1, 12.9 + 19.3 * i, 18, &s, 0.15);
  }
}

static void test_cut_frame_is_not_joined_to_the_next_over_a_marked_gap(void) {
  const double gap_start_mm = 18.8, next_frame_mm = 20.1;
  synth_spec s;
  default_strip_at_a_third_of_the_pixels(&s, FT_FILM_NEGATIVE);
  synth_add(&s, 0, next_frame_mm, 0);
  add_faint_area(&s, gap_start_mm, next_frame_mm);
  for(int i = 0; i < 3; i++) synth_add(&s, next_frame_mm + 19.3 * i, 18, 0);
  run_whole_strip(&s);
  expect_types("pHHH");
  CHECK_NEAR(frames[0].along_end_mm, gap_start_mm + FT_STREAM_DETECT_PAD_MM,
             0.15);
  expect_padded_box(1, next_frame_mm, 18, &s, 0.15);
}

static void test_two_faint_halves_over_a_marked_gap_stay_two_frames(void) {
  synth_spec s;
  default_strip_at_a_third_of_the_pixels(&s, FT_FILM_NEGATIVE);
  synth_add(&s, 4, 37.3, 0);
  add_faint_area(&s, 14, 23.3);
  add_faint_area(&s, 33.3, 41.3);
  run_whole_strip(&s);
  expect_types("pH");
  CHECK_NEAR(frames[0].along_end_mm, 14 + FT_STREAM_DETECT_PAD_MM, 0.15);
  expect_padded_box(1, 23.3, 18, &s, 0.3);
}

static void test_faint_frame_after_a_cut_frame_is_found_whole(void) {
  synth_spec s;
  default_strip_at_a_third_of_the_pixels(&s, FT_FILM_NEGATIVE);
  synth_add(&s, 3, 26.9, 0);
  add_faint_area(&s, 10.6, 11.9);
  add_faint_area(&s, 20, 29.9);
  run_whole_strip(&s);
  expect_types("pH");
  CHECK_NEAR(frames[0].along_end_mm, 10.6 + FT_STREAM_DETECT_PAD_MM, 0.15);
  expect_padded_box(1, 11.9, 18, &s, 0.3);
}

static void test_haze_with_no_frame_length_in_reach_changes_no_frame(void) {
  synth_spec s;
  default_strip_at_a_third_of_the_pixels(&s, FT_FILM_NEGATIVE);
  synth_add(&s, 4, 70, 0);
  synth_add(&s, 76, 36, 0);
  add_faint_area(&s, 14, 74);
  run_whole_strip(&s);
  expect_types("pF");
  CHECK_NEAR(frames[0].along_end_mm, 14 + FT_STREAM_DETECT_PAD_MM, 0.15);
  expect_padded_box(1, 76, 36, &s, 0.15);
}

static void test_held_partial_is_handed_over_when_the_strip_ends(void) {
  synth_spec s;
  default_strip_at_a_third_of_the_pixels(&s, FT_FILM_NEGATIVE);
  s.film_along_end_mm = 240;
  synth_add(&s, 210, 40, 0);
  add_faint_area(&s, 220, 240);
  run_whole_strip(&s);
  expect_types("p");
  CHECK(sealed_at_end_count == 1);
  s.film_along_end_mm = 230;
  run_whole_strip(&s);
  expect_types("p");
  CHECK(sealed_at_end_count == 0);
}

static void set_half_frames_with_a_gap_before_each(synth_spec* s) {
  default_strip_at_a_third_of_the_pixels(s, FT_FILM_NEGATIVE);
  s->multiplicative_grain_fraction = 0.02;
  s->additive_noise_sigma = 0.002;
  for(int i = 0; i < 4; i++) synth_add(s, 5 + 19.3 * i, 18, 0);
}

static void test_frame_with_a_faint_start_is_found_whole(void) {
  const double faint_mm[] = {3, 5, 9, 13};
  for(int k = 0; k < 4; k++) {
    synth_spec s;
    set_half_frames_with_a_gap_before_each(&s);
    add_faint_area(&s, 24.3, 24.3 + faint_mm[k]);
    run_whole_strip(&s);
    expect_types("HHHH");
    for(int i = 0; i < 4; i++) expect_padded_box(i, 5 + 19.3 * i, 18, &s, 0.3);
    CHECK(!used_grid);
  }
}

static void test_faint_start_almost_as_even_as_the_gap_is_found(void) {
  const double density_ranges[] = {0.04, 0.05, 0.06};
  for(int k = 0; k < 3; k++) {
    synth_spec s;
    set_half_frames_with_a_gap_before_each(&s);
    s.multiplicative_grain_fraction = 0.01;
    s.additive_noise_sigma = 0.001;
    s.faint_density_range_or_0_for_default = density_ranges[k];
    add_faint_area(&s, 24.3, 24.3 + 5);
    run_whole_strip(&s);
    expect_types("HHHH");
    CHECK_NEAR(frames[1].along_start_mm, 24.3 - FT_STREAM_DETECT_PAD_MM, 0.3);
  }
}

static void test_first_frame_with_a_faint_start_is_found_whole(void) {
  synth_spec s;
  set_half_frames_with_a_gap_before_each(&s);
  add_faint_area(&s, 5, 10);
  run_whole_strip(&s);
  expect_types("HHHH");
  expect_padded_box(0, 5, 18, &s, 0.3);
}

static void test_faint_side_of_a_faint_start_is_inside_its_window(void) {
  synth_spec s;
  set_half_frames_with_a_gap_before_each(&s);
  add_faint_area(&s, 24.3, 31);
  add_faint_area(&s, 24.3, 42.3);
  s.faint_areas[1].x0 = 23;
  run_whole_strip(&s);
  expect_types("HHHH");
  expect_padded_box(1, 24.3, 18, &s, 0.3);
}

static void test_short_dense_patch_in_a_faint_start_stays_one_frame(void) {
  const double patch_end_mm[] = {28.3, 29.5};
  for(int k = 0; k < 2; k++) {
    synth_spec s;
    set_half_frames_with_a_gap_before_each(&s);
    add_faint_area(&s, 24.3, 27);
    add_faint_area(&s, patch_end_mm[k], 35);
    run_whole_strip(&s);
    expect_types("HHHH");
    expect_padded_box(1, 24.3, 18, &s, 0.3);
  }
}

static void test_frame_faint_at_both_ends_is_found_whole(void) {
  synth_spec s;
  set_half_frames_with_a_gap_before_each(&s);
  add_faint_area(&s, 24.3, 29);
  add_faint_area(&s, 37, 42.3);
  run_whole_strip(&s);
  expect_types("HHHH");
  expect_padded_box(1, 24.3, 18, &s, 0.3);
}

static void test_full_frame_with_a_faint_start_is_found_whole(void) {
  synth_spec s;
  default_strip_at_a_third_of_the_pixels(&s, FT_FILM_NEGATIVE);
  for(int i = 0; i < 4; i++) synth_add(&s, 4 + 38.0 * i, 36, 0);
  add_faint_area(&s, 42, 54);
  run_whole_strip(&s);
  expect_types("FFFF");
  expect_padded_box(1, 42, 36, &s, 0.3);
}

static void test_short_frame_after_a_clean_gap_keeps_its_window(void) {
  synth_spec s;
  default_strip_at_a_third_of_the_pixels(&s, FT_FILM_NEGATIVE);
  synth_add(&s, 5, 18, 0);
  synth_add(&s, 28, 13, 0);
  synth_add(&s, 43, 18, 0);
  run_whole_strip(&s);
  expect_types("HpH");
  expect_padded_box(1, 28, 13, &s, 0.15);
}

static void test_haze_before_a_frame_that_gives_no_frame_length_is_left_out(
  void) {
  synth_spec s;
  default_strip_at_a_third_of_the_pixels(&s, FT_FILM_NEGATIVE);
  synth_add(&s, 5, 18, 0);
  synth_add(&s, 24.3, 27, 0);
  synth_add(&s, 53, 18, 0);
  add_faint_area(&s, 24.3, 38.3);
  run_whole_strip(&s);
  expect_types("HpH");
  expect_padded_box(0, 5, 18, &s, 0.15);
  expect_padded_box(1, 38.3, 13, &s, 0.15);
}

static void test_faint_start_with_no_clean_gap_before_it_stays_left_out(void) {
  synth_spec s;
  default_strip_at_a_third_of_the_pixels(&s, FT_FILM_NEGATIVE);
  synth_add(&s, 5, 18, 0);
  synth_add(&s, 23, 18, 0);
  synth_add(&s, 42.3, 18, 0);
  add_faint_area(&s, 23, 28);
  run_whole_strip(&s);
  expect_types("HpH");
  expect_padded_box(0, 5, 18, &s, 0.15);
  expect_padded_box(1, 28, 13, &s, 0.15);
}

static void test_faint_start_before_a_break_in_the_film_stays_left_out(void) {
  synth_spec s;
  default_strip_at_a_third_of_the_pixels(&s, FT_FILM_NEGATIVE);
  synth_add(&s, 5, 18, 0);
  synth_add(&s, 24.3, 18, 0);
  synth_add(&s, 43.6, 18, 0);
  add_faint_area(&s, 24.3, 29.3);
  s.open_gap_between_pieces_count = 1;
  s.open_gaps_between_pieces[0].y0 = 27;
  s.open_gaps_between_pieces[0].y1 = 28;
  run_whole_strip(&s);
  expect_types("HpH");
  CHECK_NEAR(frames[1].along_start_mm, 29.3 - FT_STREAM_DETECT_PAD_MM, 0.15);
}

static void test_last_frame_with_a_faint_start_is_found_whole(void) {
  const double faint_from_mm[] = {24.3, 26.3};
  for(int k = 0; k < 2; k++) {
    synth_spec s;
    default_strip_at_a_third_of_the_pixels(&s, FT_FILM_NEGATIVE);
    s.film_along_end_mm = 42;
    synth_add(&s, 5, 18, 0);
    synth_add(&s, 24.3, 18, 0);
    add_faint_area(&s, faint_from_mm[k], 32);
    run_whole_strip(&s);
    expect_types("HH");
    CHECK_NEAR(frames[1].along_start_mm, 24.3 - FT_STREAM_DETECT_PAD_MM, 0.3);
    CHECK_NEAR(frames[1].along_end_mm, 42 + FT_STREAM_DETECT_PAD_MM, 0.15);
  }
}

static void test_last_frame_with_a_faint_start_cut_short_keeps_its_window(
  void) {
  synth_spec s;
  default_strip_at_a_third_of_the_pixels(&s, FT_FILM_NEGATIVE);
  s.film_along_end_mm = 38;
  synth_add(&s, 5, 18, 0);
  synth_add(&s, 24.3, 18, 0);
  add_faint_area(&s, 24.3, 29.3);
  run_whole_strip(&s);
  expect_types("Hp");
  CHECK_NEAR(frames[1].along_start_mm, 29.3 - FT_STREAM_DETECT_PAD_MM, 0.15);
}

static void test_no_pixels_no_holder_or_band_off_the_line_is_refused(void) {
  static ft_stream_detector d;
  const ft_holder* h = ft_find_holder("24x217");
  synth_spec s;
  ft_axes ax;
  ft_err e;
  default_strip_at_a_third_of_the_pixels(&s, FT_FILM_NEGATIVE);
  axes(&s, &ax);
  CHECK(ft_init_stream_detector(&d, &ax, 0, FT_FILM_NEGATIVE, h, &rules_24x217,
                                &e) == -1);
  CHECK(ft_init_stream_detector(&d, &ax, 666, FT_FILM_NEGATIVE, NULL,
                                &rules_24x217, &e) == -1);
  ax.pixel_0_centre_across_mm = 100;
  CHECK(ft_init_stream_detector(&d, &ax, 666, FT_FILM_NEGATIVE, h,
                                &rules_24x217, &e) == -1);
}

static void test_no_base_before_any_film_line_leaves_the_base_untouched(void) {
  static ft_stream_detector d;
  const ft_holder* h = ft_find_holder("24x217");
  synth_spec s;
  ft_axes ax;
  ft_err e;
  float untouched[3] = {7, 8, 9};
  default_strip_at_a_third_of_the_pixels(&s, FT_FILM_NEGATIVE);
  axes(&s, &ax);
  CHECK(ft_init_stream_detector(&d, &ax, s.px, FT_FILM_NEGATIVE, h,
                                &rules_24x217, &e) == 0);
  CHECK(ft_get_stream_base(&d, untouched) == false);
  CHECK(untouched[0] == 7 && untouched[1] == 8 && untouched[2] == 9);
  ft_free_stream_detector(&d);
}

static void test_layout_to_job_clamps_windows_and_base_into_the_job_range(
  void) {
  const ft_holder* h = ft_find_holder("24x217");
  static ft_layout layout;
  static ft_job job;
  memset(&layout, 0, sizeof layout);
  layout.base_transmittance[0] = 1.2f;
  layout.base_transmittance[1] = 0;
  layout.base_transmittance[2] = 0.1f;
  layout.frame_count = 1;
  layout.frames[0].index = 4;
  layout.frames[0].type = FT_FRAME_PARTIAL;
  layout.frames[0].along_start_mm = h->end_mm - 10;
  layout.frames[0].along_end_mm = h->end_mm + 5;
  layout.frames[0].across_start_mm = -1;
  layout.frames[0].across_end_mm = h->width_mm + 1;
  layout.frames[0].is_detection_unsure = true;
  ft_convert_layout_to_job(&layout, h, FT_FILM_NEGATIVE, 2000, &job);
  CHECK(job.has_film_base);
  CHECK(job.base_or_slide_black_density[0] == 0);
  CHECK(job.base_or_slide_black_density[1] == 4.5);
  CHECK_NEAR(job.base_or_slide_black_density[2], 1, 1e-6);
  CHECK(job.frame_count == 1);
  CHECK(job.frames[0].number == 4 && job.frames[0].is_included);
  CHECK(job.frames[0].is_detection_unsure && job.frames[0].output_ppi == 2000);
  CHECK_NEAR(job.frames[0].along_start_mm, h->end_mm - 10, 1e-9);
  CHECK_NEAR(job.frames[0].along_length_mm, 10, 1e-9);
  CHECK(job.frames[0].across_start_mm == 0);
  CHECK_NEAR(job.frames[0].across_width_mm, h->width_mm, 1e-9);
}

int main(void) {
  load_repo_holders();
  CHECK(ft_find_frame_rules("24x217", &rules_24x217));
  test_both_holders_have_frame_rules_and_their_bands_nest();
  test_6cm_frames_of_each_length_are_found_whole();
  test_6cm_slide_frames_are_found();
  test_tilted_grainy_6cm_frames_keep_their_whole_image();
  test_touching_6x6_frames_are_cut_at_56_mm_and_unsure();
  test_narrow_6cm_dip_that_ends_no_frame_length_is_not_a_gap();
  test_6cm_frame_cut_by_the_film_end_is_partial();
  test_six_full_colour_negative_frames();
  test_frames_with_grain_noise_blur_and_tilt_where_real_strips_lie();
  test_twelve_half_frames_with_1_mm_gaps_stay_in_the_holder();
  test_full_and_half_frames_mixed_on_one_strip();
  test_touching_frames_are_cut_by_the_grid_from_the_last_gap();
  test_base_like_dip_shorter_than_a_gap_stays_one_full_frame();
  test_half_lit_line_before_the_film_is_not_its_base();
  test_half_lit_line_after_a_film_piece_keeps_the_known_base();
  test_gap_with_a_light_leak_in_it_still_parts_two_frames();
  test_gap_of_5_lines_still_parts_two_frames();
  test_leaky_gap_and_then_a_narrow_gap_part_their_frames();
  test_2_base_like_lines_in_touching_frames_are_not_a_gap();
  test_slide_with_dark_gaps_and_a_dark_leader();
  test_frames_cut_by_the_film_start_and_end_are_partial();
  test_frame_cut_0_5_mm_short_by_the_film_end_is_still_full();
  test_thin_leader_and_edge_after_a_thin_gap_are_not_frame();
  test_open_run_is_sealed_only_by_the_strip_end();
  test_no_sprocket_holes_in_view_gives_the_same_frames();
  test_blank_frame_between_frames_is_gap();
  test_first_frame_with_a_faint_rest_is_found_whole();
  test_faint_side_of_a_faint_frame_is_inside_its_window();
  test_short_dense_patch_in_a_faint_frame_stays_one_frame();
  test_full_frame_with_a_faint_rest_is_found_whole();
  test_first_frame_cut_by_the_film_start_stays_partial();
  test_cut_frame_is_not_joined_to_the_next_over_a_marked_gap();
  test_two_faint_halves_over_a_marked_gap_stay_two_frames();
  test_faint_frame_after_a_cut_frame_is_found_whole();
  test_haze_with_no_frame_length_in_reach_changes_no_frame();
  test_held_partial_is_handed_over_when_the_strip_ends();
  test_frame_with_a_faint_start_is_found_whole();
  test_faint_start_almost_as_even_as_the_gap_is_found();
  test_first_frame_with_a_faint_start_is_found_whole();
  test_faint_side_of_a_faint_start_is_inside_its_window();
  test_short_dense_patch_in_a_faint_start_stays_one_frame();
  test_frame_faint_at_both_ends_is_found_whole();
  test_full_frame_with_a_faint_start_is_found_whole();
  test_short_frame_after_a_clean_gap_keeps_its_window();
  test_haze_before_a_frame_that_gives_no_frame_length_is_left_out();
  test_faint_start_with_no_clean_gap_before_it_stays_left_out();
  test_faint_start_before_a_break_in_the_film_stays_left_out();
  test_last_frame_with_a_faint_start_is_found_whole();
  test_last_frame_with_a_faint_start_cut_short_keeps_its_window();
  test_no_pixels_no_holder_or_band_off_the_line_is_refused();
  test_no_base_before_any_film_line_leaves_the_base_untouched();
  test_layout_to_job_clamps_windows_and_base_into_the_job_range();
  free(preview);
  synth_free_scene(scene);
  return TEST_DONE();
}
