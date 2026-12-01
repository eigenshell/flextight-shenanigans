/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <math.h>
#include <string.h>

#include "qx_view.h"
#include "test/ftest.h"

static void map_point_as_the_page_does(const qx_view_map* map, double x,
                                       double y, double* out_x, double* out_y) {
  double u = (x - map->from_x) / map->by;
  double v = (y - map->from_y) / map->by;
  *out_x = map->to_x + (u * map->m[0] + v * map->m[1]) * map->scale;
  *out_y = map->to_y + (u * map->m[2] + v * map->m[3]) * map->scale;
}

static qx_view_input wide_bed_input(double turn_degrees) {
  qx_view_input input = {
    .frame_x_strip_px = 500,
    .frame_y_strip_px = 200,
    .frame_width_strip_px = 1000,
    .frame_height_strip_px = 600,
    .turn_degrees_clockwise = turn_degrees,
    .has_strip_image = true,
    .image_width_strip_px = 4000,
    .image_height_strip_px = 900,
    .bed_width_css_px = 800,
    .bed_height_css_px = 500,
    .window_height_css_px = 1000,
    .is_wider_than_a_phone = true,
    .canvas_px_per_css_px = 2,
  };
  return input;
}

static qx_view_input phone_input_without_image(void) {
  qx_view_input input = {
    .frame_x_strip_px = 50,
    .frame_y_strip_px = 30,
    .frame_width_strip_px = 200,
    .frame_height_strip_px = 100,
    .turn_degrees_clockwise = 0,
    .has_strip_image = false,
    .image_width_strip_px = 0,
    .image_height_strip_px = 0,
    .bed_width_css_px = 375,
    .bed_height_css_px = 0,
    .window_height_css_px = 700,
    .is_wider_than_a_phone = false,
    .canvas_px_per_css_px = 3,
  };
  return input;
}

static qx_view_input empty_frame_without_image(void) {
  qx_view_input input = wide_bed_input(0);
  input.frame_x_strip_px = 0;
  input.frame_y_strip_px = 0;
  input.frame_width_strip_px = 0;
  input.frame_height_strip_px = 0;
  input.has_strip_image = false;
  input.bed_height_css_px = 500;
  input.window_height_css_px = 900;
  input.canvas_px_per_css_px = 1;
  return input;
}

static void test_margin_is_0_12_of_the_long_side_clamped_to_the_image(void) {
  qx_view_input input = wide_bed_input(0);
  qx_view view = qx_view_make(&input);
  CHECK(view.x_strip_px == 380 && view.y_strip_px == 80);
  CHECK(view.width_strip_px == 1240 && view.height_strip_px == 820);
  CHECK(view.turned_width_strip_px == 1240 &&
        view.turned_height_strip_px == 820);
}

static void test_the_turned_view_fits_the_bed_in_canvas_px(void) {
  qx_view_input input = wide_bed_input(0);
  qx_view view = qx_view_make(&input);
  CHECK(view.canvas_px_per_strip_px == 1000.0 / 820);
  CHECK(view.canvas_width_px == 1512 && view.canvas_height_px == 1000);
  CHECK(view.print_edge_canvas_px == 1220);
  CHECK(view.grab_distance_canvas_px == 20 &&
        view.least_crop_side_canvas_px == 48);
}

static void test_a_point_maps_onto_the_canvas_and_back(void) {
  qx_view_input input = wide_bed_input(0);
  qx_view view = qx_view_make(&input);
  double x, y, back_x, back_y;
  map_point_as_the_page_does(&view.strip_to_canvas, 500, 200, &x, &y);
  CHECK(x == 756 + (500.0 - 1000) * view.canvas_px_per_strip_px);
  CHECK(y == 500 + (200.0 - 490) * view.canvas_px_per_strip_px);
  map_point_as_the_page_does(&view.canvas_to_strip, x, y, &back_x, &back_y);
  CHECK_NEAR(back_x, 500, 1e-9);
  CHECK_NEAR(back_y, 200, 1e-9);
}

static void test_a_quarter_turn_swaps_the_views_sides_on_the_canvas(void) {
  qx_view_input input = wide_bed_input(90);
  qx_view view = qx_view_make(&input);
  CHECK(view.turned_width_strip_px == 820 &&
        view.turned_height_strip_px == 1240);
  CHECK(view.canvas_px_per_strip_px == 1000.0 / 1240);
  CHECK(view.canvas_width_px == 661 && view.canvas_height_px == 1000);
}

static void test_a_quarter_turn_maps_dx_dy_to_minus_dy_dx(void) {
  qx_view_input input = wide_bed_input(90);
  qx_view view = qx_view_make(&input);
  CHECK(view.strip_to_canvas.m[0] == 0 && view.strip_to_canvas.m[1] == -1);
  CHECK(view.strip_to_canvas.m[2] == 1 && view.strip_to_canvas.m[3] == 0);
  CHECK(view.canvas_to_strip.m[1] == 1 && view.canvas_to_strip.m[2] == -1);
  double x, y;
  map_point_as_the_page_does(&view.strip_to_canvas, 1000, 200, &x, &y);
  CHECK(x == 330.5 + 290 * view.canvas_px_per_strip_px && y == 500);
}

static void test_at_270_cos_rounds_to_minus_zero_as_math_round_did(void) {
  qx_view_input input = wide_bed_input(270);
  qx_view view = qx_view_make(&input);
  CHECK(view.strip_to_canvas.m[0] == 0 && signbit(view.strip_to_canvas.m[0]));
  CHECK(view.strip_to_canvas.m[1] == 1 && view.strip_to_canvas.m[2] == -1);
}

static bool same_bits(double a, double b) {
  return memcmp(&a, &b, sizeof a) == 0;
}

static void test_dx_c_plus_dy_times_m1_is_rots_dx_c_minus_dy_s_bit_for_bit(
  void) {
  static const double TURNS[] = {0, 90, 180, 270};
  static const double DELTAS[] = {0.0, -0.0, 1.5, -2.25, 1e300, -1e-300};
  const size_t delta_count = sizeof DELTAS / sizeof DELTAS[0];
  for(size_t t = 0; t < sizeof TURNS / sizeof TURNS[0]; t++) {
    qx_view_input input = wide_bed_input(TURNS[t]);
    qx_view view = qx_view_make(&input);
    const double* m = view.strip_to_canvas.m;
    double c = m[0], s = m[2];
    CHECK(same_bits(m[1], -s));
    for(size_t i = 0; i < delta_count; i++) {
      for(size_t j = 0; j < delta_count; j++) {
        double dx = DELTAS[i], dy = DELTAS[j];
        CHECK(same_bits(dx * c + dy * m[1], dx * c - dy * s));
      }
    }
  }
}

static void test_a_half_turn_keeps_the_sides_and_flips_both_axes(void) {
  qx_view_input input = wide_bed_input(180);
  qx_view view = qx_view_make(&input);
  CHECK(view.turned_width_strip_px == 1240 && view.strip_to_canvas.m[0] == -1);
}

static void test_without_an_image_the_view_is_the_frame_and_its_whole_margin(
  void) {
  qx_view_input input = phone_input_without_image();
  qx_view view = qx_view_make(&input);
  CHECK(view.x_strip_px == 26 && view.y_strip_px == 6);
  CHECK(view.width_strip_px == 248 && view.height_strip_px == 148);
}

static void test_a_phones_bed_is_0_66_of_the_window_height(void) {
  qx_view_input input = phone_input_without_image();
  qx_view view = qx_view_make(&input);
  CHECK(view.canvas_px_per_strip_px == 1125.0 / 248);
  CHECK(view.canvas_width_px == 1125 && view.canvas_height_px == 671);
}

static void test_a_phones_bed_is_640_css_px_at_most(void) {
  qx_view_input input = phone_input_without_image();
  input.window_height_css_px = 2000;
  input.frame_height_strip_px = 2000;
  qx_view view = qx_view_make(&input);
  CHECK(view.turned_height_strip_px == 2270 &&
        view.canvas_px_per_strip_px == 1920.0 / 2270);
}

static void test_math_round_rounds_a_half_bed_up(void) {
  qx_view_input input = wide_bed_input(0);
  input.bed_width_css_px = 450;
  input.canvas_px_per_css_px = 1.25;
  qx_view view = qx_view_make(&input);
  CHECK(view.canvas_px_per_strip_px == 563.0 / 1240);
}

static void test_an_empty_frame_gives_an_infinite_scale_a_nan_edge_a_0_canvas(
  void) {
  qx_view_input input = empty_frame_without_image();
  qx_view view = qx_view_make(&input);
  CHECK(view.width_strip_px == 0 && !signbit(view.x_strip_px));
  CHECK(isinf(view.canvas_px_per_strip_px) && isnan(view.print_edge_canvas_px));
  CHECK(view.canvas_width_px == 0 && view.canvas_height_px == 0);
}

static void test_math_max_puts_plus_zero_above_minus_zero(void) {
  qx_view_input input = empty_frame_without_image();
  input.frame_x_strip_px = -0.0;
  qx_view view = qx_view_make(&input);
  CHECK(view.x_strip_px == 0 && !signbit(view.x_strip_px));
}

static void test_a_nan_image_width_makes_the_view_width_nan(void) {
  qx_view_input input = wide_bed_input(0);
  input.image_width_strip_px = NAN;
  qx_view view = qx_view_make(&input);
  CHECK(isnan(view.width_strip_px));
}

static void test_an_out_of_range_canvas_size_falls_back_to_the_html_default(
  void) {
  qx_view_input input = wide_bed_input(0);
  input.frame_x_strip_px = 5000;
  qx_view view = qx_view_make(&input);
  CHECK(view.width_strip_px == 4000 - 4880);
  CHECK(view.canvas_width_px == 1600 && view.canvas_height_px == 150);
}

static void test_a_nan_turn_is_no_turn(void) {
  qx_view_input input = wide_bed_input(NAN);
  qx_view view = qx_view_make(&input);
  CHECK(view.turned_width_strip_px == view.width_strip_px);
}

static void test_input_read_takes_exactly_qx_view_inputs_numbers(void) {
  double in[QX_VIEW_INPUTS] = {500, 200, 1000, 600,  90, 1, 4000,
                               900, 800, 500,  1000, 1,  2};
  qx_view_input input;
  CHECK(qx_view_input_read(in, QX_VIEW_INPUTS - 1, &input) == -1);
  CHECK(qx_view_input_read(in, QX_VIEW_INPUTS, &input) == 0);
  CHECK(input.turn_degrees_clockwise == 90 &&
        input.has_strip_image &&
        input.canvas_px_per_css_px == 2);
}

static void test_numbers_are_the_views_fields_then_both_maps_in_field_order(
  void) {
  qx_view_input input = wide_bed_input(90);
  qx_view view = qx_view_make(&input);
  double out[QX_VIEW_NUMBERS];
  qx_view_write(&view, out);
  CHECK(out[0] == view.x_strip_px && out[6] == view.canvas_px_per_strip_px);
  CHECK(out[11] == view.least_crop_side_canvas_px);
  CHECK(out[12] == view.strip_to_canvas.from_x && out[14] == 1);
  CHECK(out[16] == -1 && out[19] == view.canvas_px_per_strip_px);
  CHECK(out[22] == view.canvas_to_strip.from_x &&
        out[24] == view.canvas_px_per_strip_px);
  CHECK(out[31] == view.canvas_to_strip.to_y);
}

int main(void) {
  test_margin_is_0_12_of_the_long_side_clamped_to_the_image();
  test_the_turned_view_fits_the_bed_in_canvas_px();
  test_a_point_maps_onto_the_canvas_and_back();
  test_a_quarter_turn_swaps_the_views_sides_on_the_canvas();
  test_a_quarter_turn_maps_dx_dy_to_minus_dy_dx();
  test_at_270_cos_rounds_to_minus_zero_as_math_round_did();
  test_dx_c_plus_dy_times_m1_is_rots_dx_c_minus_dy_s_bit_for_bit();
  test_a_half_turn_keeps_the_sides_and_flips_both_axes();
  test_without_an_image_the_view_is_the_frame_and_its_whole_margin();
  test_a_phones_bed_is_0_66_of_the_window_height();
  test_a_phones_bed_is_640_css_px_at_most();
  test_math_round_rounds_a_half_bed_up();
  test_an_empty_frame_gives_an_infinite_scale_a_nan_edge_a_0_canvas();
  test_math_max_puts_plus_zero_above_minus_zero();
  test_a_nan_image_width_makes_the_view_width_nan();
  test_an_out_of_range_canvas_size_falls_back_to_the_html_default();
  test_a_nan_turn_is_no_turn();
  test_input_read_takes_exactly_qx_view_inputs_numbers();
  test_numbers_are_the_views_fields_then_both_maps_in_field_order();
  return TEST_DONE();
}
