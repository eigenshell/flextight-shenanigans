/* SPDX-License-Identifier: GPL-2.0-or-later */
/* qx_view: the large view as the old review.js laid it out (viewOf,
 * rot, toScreen, toStrip, edgeOf, drawBig's canvas), its numbers
 * worked by hand from that code. */
#include <math.h>
#include <string.h>

#include "qx_view.h"
#include "test/ftest.h"

/* a point through a map, in the page's order (review.js mapPoint) */
static void map_point(const qx_view_map* map, double x, double y, double* out_x,
                      double* out_y) {
  double u = (x - map->from_x) / map->by;
  double v = (y - map->from_y) / map->by;
  *out_x = map->to_x + (u * map->m[0] + v * map->m[1]) * map->scale;
  *out_y = map->to_y + (u * map->m[2] + v * map->m[3]) * map->scale;
}

/* a 1000 x 600 frame at (500, 200) on a 4000 x 900 strip, a wide bed of
 * 800 x 500 CSS px at pixel ratio 2 */
static qx_view_input wide_input(double turn) {
  qx_view_input input = {500, 200, 1000, 600,  turn, true, 4000,
                         900, 800, 500,  1000, true, 2};
  return input;
}

static void test_unturned(void) {
  qx_view_input input = wide_input(0);
  qx_view view = qx_view_make(&input);
  /* margin 120: the top and bottom clamped to the image */
  CHECK(view.x == 380 && view.y == 80);
  CHECK(view.width == 1240 && view.height == 820);
  CHECK(view.turned_width == 1240 && view.turned_height == 820);
  /* bed 1600 x 1000 canvas px: the height binds */
  CHECK(view.scale == 1000.0 / 820);
  CHECK(view.canvas_width == 1512 && view.canvas_height == 1000);
  CHECK(view.edge == 1220);
  CHECK(view.grab == 20 && view.least == 48);
  /* the frame's corner onto the canvas and back */
  double x, y, back_x, back_y;
  map_point(&view.to_screen, 500, 200, &x, &y);
  CHECK(x == 756 + (500.0 - 1000) * view.scale);
  CHECK(y == 500 + (200.0 - 490) * view.scale);
  map_point(&view.to_strip, x, y, &back_x, &back_y);
  CHECK_NEAR(back_x, 500, 1e-9);
  CHECK_NEAR(back_y, 200, 1e-9);
}

static void test_turned(void) {
  qx_view_input input = wide_input(90);
  qx_view view = qx_view_make(&input);
  CHECK(view.turned_width == 820 && view.turned_height == 1240);
  /* 1000 / 1240 binds; the canvas is the turned view's */
  CHECK(view.scale == 1000.0 / 1240);
  CHECK(view.canvas_width == 661 && view.canvas_height == 1000);
  /* 90: (dx, dy) to (-dy, dx), as rot made it */
  CHECK(view.to_screen.m[0] == 0 && view.to_screen.m[1] == -1);
  CHECK(view.to_screen.m[2] == 1 && view.to_screen.m[3] == 0);
  CHECK(view.to_strip.m[1] == 1 && view.to_strip.m[2] == -1);
  double x, y;
  map_point(&view.to_screen, 1000, 200, &x, &y);
  CHECK(x == 330.5 + 290 * view.scale && y == 500);
  /* 270 and 180: cos rounds to -0 at 270, as Math.round did */
  input.turn = 270;
  view = qx_view_make(&input);
  CHECK(view.to_screen.m[0] == 0 && signbit(view.to_screen.m[0]));
  CHECK(view.to_screen.m[1] == 1 && view.to_screen.m[2] == -1);
  input.turn = 180;
  view = qx_view_make(&input);
  CHECK(view.turned_width == 1240 && view.to_screen.m[0] == -1);
}

static void test_no_image_and_phone(void) {
  /* no image: the whole margin, on a phone's bed (0.66 of 700 CSS px) */
  qx_view_input input = {50, 30,  200, 100, 0,     false, 0,
                         0,  375, 0,   700, false, 3};
  qx_view view = qx_view_make(&input);
  CHECK(view.x == 26 && view.y == 6);
  CHECK(view.width == 248 && view.height == 148);
  /* bed 1125 x round(462 * 3) = 1386 */
  CHECK(view.scale == 1125.0 / 248);
  CHECK(view.canvas_width == 1125 && view.canvas_height == 671);
  /* a tall window: a phone's bed is 640 CSS px at most */
  input.window_height = 2000;
  input.frame_height = 2000;
  view = qx_view_make(&input);
  CHECK(view.turned_height == 2270 && view.scale == 1920.0 / 2270);
}

static void test_javascript_numbers(void) {
  /* Math.round's halves up: a 1.25 ratio puts the bed at 562.5 -> 563 */
  qx_view_input input = wide_input(0);
  input.bed_width = 450;
  input.pixel_ratio = 1.25;
  qx_view view = qx_view_make(&input);
  CHECK(view.scale == 563.0 / 1240);
  /* an empty frame with no image: an infinite scale, its edge NaN, as
   * JS had; the canvas keeps 0 */
  qx_view_input empty = {0, 0, 0, 0, 0, false, 0, 0, 800, 500, 900, true, 1};
  view = qx_view_make(&empty);
  CHECK(view.width == 0 && !signbit(view.x));
  CHECK(isinf(view.scale) && isnan(view.edge));
  CHECK(view.canvas_width == 0 && view.canvas_height == 0);
  /* a frame past the image's end: a negative view, the canvas's size
   * out of range gives its default */
  input = wide_input(0);
  input.frame_x = 5000;
  view = qx_view_make(&input);
  CHECK(view.width == 4000 - 4880);
  CHECK(view.canvas_width == 1600 && view.canvas_height == 150);
  /* a turn read as NaN is no turn (r % 180 falsy) */
  input = wide_input(NAN);
  view = qx_view_make(&input);
  CHECK(view.turned_width == view.width);
}

static void test_numbers(void) {
  double in[QX_VIEW_INPUTS] = {500, 200, 1000, 600,  90, 1, 4000,
                               900, 800, 500,  1000, 1,  2};
  qx_view_input input;
  CHECK(qx_view_input_read(in, QX_VIEW_INPUTS - 1, &input) == -1);
  CHECK(qx_view_input_read(in, QX_VIEW_INPUTS, &input) == 0);
  CHECK(input.turn == 90 && input.has_image && input.pixel_ratio == 2);
  qx_view view = qx_view_make(&input);
  double out[QX_VIEW_NUMBERS];
  qx_view_write(&view, out);
  CHECK(out[0] == view.x && out[6] == view.scale);
  CHECK(out[11] == view.least);
  /* to_screen from 12, to_strip from 22, as qx_view_map's fields */
  CHECK(out[12] == view.to_screen.from_x && out[14] == 1);
  CHECK(out[16] == -1 && out[19] == view.scale);
  CHECK(out[22] == view.to_strip.from_x && out[24] == view.scale);
  CHECK(out[31] == view.to_strip.to_y);
}

int main(void) {
  test_unturned();
  test_turned();
  test_no_image_and_phone();
  test_javascript_numbers();
  test_numbers();
  return TEST_DONE();
}
