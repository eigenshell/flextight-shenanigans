/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qx_view.h"

#include <math.h>

#include "qx_plan.h"

#define JS_MATH_PI 3.141592653589793
#define MARGIN_SHARE_OF_FRAME_LONG_SIDE 0.12
#define PHONE_BED_SHARE_OF_WINDOW_HEIGHT 0.66
#define PHONE_BED_MOST_CSS_PX 640.0
#define GRAB_DISTANCE_CSS_PX 10.0
#define LEAST_CROP_SIDE_CSS_PX 24.0
#define HTML_CANVAS_LARGEST_SIZE_PX 2147483647.0
#define HTML_CANVAS_DEFAULT_WIDTH_PX 300.0
#define HTML_CANVAS_DEFAULT_HEIGHT_PX 150.0
#define WEBIDL_UNSIGNED_LONG_WRAPS_AT 4294967296.0
#define PAGE_MAP_FROM_ORIGIN 0.0
#define PAGE_MAP_UNSCALED 1.0

static double js_math_min(double a, double b) {
  if(isnan(a) || isnan(b)) return NAN;
  if(a == b) return signbit(a) ? a : b;
  return a < b ? a : b;
}

static double js_math_max(double a, double b) {
  if(isnan(a) || isnan(b)) return NAN;
  if(a == b) return signbit(a) ? b : a;
  return a > b ? a : b;
}

static double js_remainder(double dividend, double divisor) {
  return fmod(dividend, divisor);
}

static bool js_truthy(double x) { return x != 0 && !isnan(x); }

static double without_minus_zero(double x) { return x == 0 ? 0 : x; }

static double canvas_size_as_html_keeps_it(double x, double default_size) {
  if(isnan(x) || isinf(x)) return 0;
  double wrapped = fmod(trunc(x), WEBIDL_UNSIGNED_LONG_WRAPS_AT);
  if(wrapped < 0) wrapped += WEBIDL_UNSIGNED_LONG_WRAPS_AT;
  wrapped = without_minus_zero(wrapped);
  return wrapped > HTML_CANVAS_LARGEST_SIZE_PX ? default_size : wrapped;
}

static qx_view_map make_turned_scaled_map(double turn_degrees, double scale,
                                          double from_x, double from_y,
                                          double to_x, double to_y) {
  double angle = (turn_degrees * JS_MATH_PI) / 180;
  double cosine = round(cos(angle));
  double sine = round(sin(angle));
  qx_view_map map;
  map.x_per_x = cosine * scale;
  map.x_per_y = -sine * scale;
  map.y_per_x = sine * scale;
  map.y_per_y = cosine * scale;
  map.x_at_origin = to_x - (map.x_per_x * from_x + map.x_per_y * from_y);
  map.y_at_origin = to_y - (map.y_per_x * from_x + map.y_per_y * from_y);
  return map;
}

void qx_view_map_point(const qx_view_map* map, double x, double y,
                       double* mapped_x, double* mapped_y) {
  *mapped_x = map->x_at_origin + (map->x_per_x * x + map->x_per_y * y);
  *mapped_y = map->y_at_origin + (map->y_per_x * x + map->y_per_y * y);
}

qx_view qx_view_make(const qx_view_input* input) {
  qx_view view;
  double frame_long =
    js_math_max(input->frame_width_strip_px, input->frame_height_strip_px);
  double margin = MARGIN_SHARE_OF_FRAME_LONG_SIDE * frame_long;
  double frame_right =
    input->frame_x_strip_px + input->frame_width_strip_px + margin;
  double frame_bottom =
    input->frame_y_strip_px + input->frame_height_strip_px + margin;
  double image_width =
    input->has_strip_image ? input->image_width_strip_px : frame_right;
  double image_height =
    input->has_strip_image ? input->image_height_strip_px : frame_bottom;
  view.x_strip_px = js_math_max(0, input->frame_x_strip_px - margin);
  view.y_strip_px = js_math_max(0, input->frame_y_strip_px - margin);
  view.width_strip_px = js_math_min(image_width, frame_right) - view.x_strip_px;
  view.height_strip_px =
    js_math_min(image_height, frame_bottom) - view.y_strip_px;

  bool is_turned = js_truthy(js_remainder(input->turn_degrees_clockwise, 180));
  view.turned_width_strip_px =
    is_turned ? view.height_strip_px : view.width_strip_px;
  view.turned_height_strip_px =
    is_turned ? view.width_strip_px : view.height_strip_px;

  double ratio = input->canvas_px_per_css_px;
  double bed_width = qx_plan_js_math_round(input->bed_width_css_px * ratio);
  double bed_css_height = input->is_wider_than_a_phone
                            ? input->bed_height_css_px
                            : js_math_min(input->window_height_css_px *
                                            PHONE_BED_SHARE_OF_WINDOW_HEIGHT,
                                          PHONE_BED_MOST_CSS_PX);
  double bed_height = qx_plan_js_math_round(bed_css_height * ratio);
  view.canvas_px_per_strip_px =
    js_math_min(bed_width / view.turned_width_strip_px,
                bed_height / view.turned_height_strip_px);

  view.canvas_width_px = canvas_size_as_html_keeps_it(
    qx_plan_js_math_round(view.turned_width_strip_px *
                          view.canvas_px_per_strip_px),
    HTML_CANVAS_DEFAULT_WIDTH_PX);
  view.canvas_height_px = canvas_size_as_html_keeps_it(
    qx_plan_js_math_round(view.turned_height_strip_px *
                          view.canvas_px_per_strip_px),
    HTML_CANVAS_DEFAULT_HEIGHT_PX);
  view.print_edge_canvas_px =
    qx_plan_js_math_round(view.canvas_px_per_strip_px * frame_long);
  view.grab_distance_canvas_px = GRAB_DISTANCE_CSS_PX * ratio;
  view.least_crop_side_canvas_px = LEAST_CROP_SIDE_CSS_PX * ratio;

  double view_centre_strip_x = view.x_strip_px + view.width_strip_px / 2;
  double view_centre_strip_y = view.y_strip_px + view.height_strip_px / 2;
  double canvas_centre_x = view.canvas_width_px / 2;
  double canvas_centre_y = view.canvas_height_px / 2;

  view.strip_to_canvas = make_turned_scaled_map(
    input->turn_degrees_clockwise, view.canvas_px_per_strip_px,
    view_centre_strip_x, view_centre_strip_y, canvas_centre_x, canvas_centre_y);
  view.canvas_to_strip = make_turned_scaled_map(
    -input->turn_degrees_clockwise, 1 / view.canvas_px_per_strip_px,
    canvas_centre_x, canvas_centre_y, view_centre_strip_x, view_centre_strip_y);
  return view;
}

int qx_view_input_read(const double* numbers, size_t count,
                       qx_view_input* input) {
  if(count != QX_VIEW_INPUTS) return -1;
  input->frame_x_strip_px = numbers[0];
  input->frame_y_strip_px = numbers[1];
  input->frame_width_strip_px = numbers[2];
  input->frame_height_strip_px = numbers[3];
  input->turn_degrees_clockwise = numbers[4];
  input->has_strip_image = numbers[5] != 0;
  input->image_width_strip_px = numbers[6];
  input->image_height_strip_px = numbers[7];
  input->bed_width_css_px = numbers[8];
  input->bed_height_css_px = numbers[9];
  input->window_height_css_px = numbers[10];
  input->is_wider_than_a_phone = numbers[11] != 0;
  input->canvas_px_per_css_px = numbers[12];
  return 0;
}

static double* write_map_returning_next_free(const qx_view_map* map,
                                             double* numbers) {
  const double fields[] = {PAGE_MAP_FROM_ORIGIN, PAGE_MAP_FROM_ORIGIN,
                           PAGE_MAP_UNSCALED,    map->x_per_x,
                           map->x_per_y,         map->y_per_x,
                           map->y_per_y,         PAGE_MAP_UNSCALED,
                           map->x_at_origin,     map->y_at_origin};
  for(size_t i = 0; i < sizeof fields / sizeof fields[0]; i++)
    *numbers++ = fields[i];
  return numbers;
}

void qx_view_write(const qx_view* view, double numbers[QX_VIEW_NUMBERS]) {
  const double fields[] = {view->x_strip_px,
                           view->y_strip_px,
                           view->width_strip_px,
                           view->height_strip_px,
                           view->turned_width_strip_px,
                           view->turned_height_strip_px,
                           view->canvas_px_per_strip_px,
                           view->canvas_width_px,
                           view->canvas_height_px,
                           view->print_edge_canvas_px,
                           view->grab_distance_canvas_px,
                           view->least_crop_side_canvas_px};
  double* at = numbers;
  for(size_t i = 0; i < sizeof fields / sizeof fields[0]; i++)
    *at++ = fields[i];
  at = write_map_returning_next_free(&view->strip_to_canvas, at);
  write_map_returning_next_free(&view->canvas_to_strip, at);
}
