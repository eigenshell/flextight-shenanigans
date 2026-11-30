/* SPDX-License-Identifier: GPL-2.0-or-later */
/* qx_view: the review's large view, laid out (qx_view.h). */
#include "qx_view.h"

#include <math.h>

/* JavaScript's Math.PI: the double nearest pi (C99 has no M_PI) */
#define PI 3.141592653589793
/* the view's margin around the frame: of its long side */
#define MARGIN 0.12
/* a phone's bed: of the window's height, and at most (CSS px) */
#define PHONE_BED_SHARE 0.66
#define PHONE_BED_MOST 640.0
/* how near an edge the pointer grabs it; a crop's least side (CSS px) */
#define GRAB_CSS 10.0
#define LEAST_CSS 24.0
/* a canvas's size as it keeps it: an HTML unsigned long's largest, and
 * its defaults (taken for a size out of range) */
#define CANVAS_MOST 2147483647.0
#define CANVAS_DEFAULT_WIDTH 300.0
#define CANVAS_DEFAULT_HEIGHT 150.0
/* 2 to the 32: WebIDL's unsigned long wraps at it */
#define TWO_TO_32 4294967296.0

/* JavaScript's Math.round: the nearest whole number, halves up (-2.5 to
 * -2); NaN, the infinities and the zeros as they are, -0 for -0.5 to 0.
 * x - floor(x) is exact for a double (no bits are lost), so the halves
 * are found exactly. */
static double js_round(double x) {
  if(isnan(x) || isinf(x) || x == 0) return x;
  double whole = floor(x);
  double rounded = x - whole >= 0.5 ? whole + 1 : whole;
  return rounded == 0 && x < 0 ? -0.0 : rounded;
}

/* JavaScript's Math.min: NaN if either is, -0 below +0 */
static double js_min(double a, double b) {
  if(isnan(a) || isnan(b)) return NAN;
  if(a == b) return signbit(a) ? a : b;
  return a < b ? a : b;
}

/* JavaScript's Math.max: NaN if either is, +0 above -0 */
static double js_max(double a, double b) {
  if(isnan(a) || isnan(b)) return NAN;
  if(a == b) return signbit(a) ? b : a;
  return a > b ? a : b;
}

/* JavaScript's truthiness of a number: not 0, -0 or NaN */
static bool js_truthy(double x) { return x != 0 && !isnan(x); }

/* the size a canvas keeps when given x: WebIDL's unsigned long (the
 * whole part, wrapped at 2^32; NaN and the infinities: 0), then HTML's
 * reflection (above 2^31 - 1: the default) */
static double canvas_size(double x, double default_size) {
  if(isnan(x) || isinf(x)) return 0;
  double wrapped = fmod(trunc(x), TWO_TO_32);
  if(wrapped < 0) wrapped += TWO_TO_32;
  /* fmod keeps -0 for -0: the size is +0 */
  if(wrapped == 0) return 0;
  return wrapped > CANVAS_MOST ? default_size : wrapped;
}

/* the turn by degrees as the old page's rot made it: cos and sin of the
 * angle, each rounded to a whole number, into m (row by row) */
static void turn_matrix(double degrees, double m[4]) {
  double angle = (degrees * PI) / 180;
  double cosine = js_round(cos(angle));
  double sine = js_round(sin(angle));
  /* rot's dx * c - dy * s is dx * c + dy * (-s) to the bit: negating is
   * exact, and a - b is a + (-b) in IEEE arithmetic, zeros' signs too */
  m[0] = cosine;
  m[1] = -sine;
  m[2] = sine;
  m[3] = cosine;
}

qx_view qx_view_make(const qx_view_input* input) {
  qx_view view;
  double frame_long = js_max(input->frame_width, input->frame_height);
  double margin = MARGIN * frame_long;
  double frame_right = input->frame_x + input->frame_width + margin;
  double frame_bottom = input->frame_y + input->frame_height + margin;
  double image_width = input->has_image ? input->image_width : frame_right;
  double image_height = input->has_image ? input->image_height : frame_bottom;
  view.x = js_max(0, input->frame_x - margin);
  view.y = js_max(0, input->frame_y - margin);
  view.width = js_min(image_width, frame_right) - view.x;
  view.height = js_min(image_height, frame_bottom) - view.y;

  /* JavaScript's r % 180 is C's fmod (the dividend's sign, NaN alike) */
  bool is_turned = js_truthy(fmod(input->turn, 180));
  view.turned_width = is_turned ? view.height : view.width;
  view.turned_height = is_turned ? view.width : view.height;

  double ratio = input->pixel_ratio;
  double bed_width = js_round(input->bed_width * ratio);
  double bed_css_height =
    input->is_wide
      ? input->bed_height
      : js_min(input->window_height * PHONE_BED_SHARE, PHONE_BED_MOST);
  double bed_height = js_round(bed_css_height * ratio);
  view.scale =
    js_min(bed_width / view.turned_width, bed_height / view.turned_height);

  view.canvas_width =
    canvas_size(js_round(view.turned_width * view.scale), CANVAS_DEFAULT_WIDTH);
  view.canvas_height = canvas_size(js_round(view.turned_height * view.scale),
                                   CANVAS_DEFAULT_HEIGHT);
  view.edge = js_round(view.scale * frame_long);
  view.grab = GRAB_CSS * ratio;
  view.least = LEAST_CSS * ratio;

  /* the turn is about the view's centre, on the strip and the canvas */
  double strip_x = view.x + view.width / 2;
  double strip_y = view.y + view.height / 2;
  double canvas_x = view.canvas_width / 2;
  double canvas_y = view.canvas_height / 2;

  /* toScreen: turned, then scaled, then onto the canvas's centre */
  view.to_screen.from_x = strip_x;
  view.to_screen.from_y = strip_y;
  view.to_screen.by = 1;
  turn_matrix(input->turn, view.to_screen.m);
  view.to_screen.scale = view.scale;
  view.to_screen.to_x = canvas_x;
  view.to_screen.to_y = canvas_y;

  /* toStrip: scaled down first, turned back (rot by -r), then onto the
   * view's centre */
  view.to_strip.from_x = canvas_x;
  view.to_strip.from_y = canvas_y;
  view.to_strip.by = view.scale;
  turn_matrix(-input->turn, view.to_strip.m);
  view.to_strip.scale = 1;
  view.to_strip.to_x = strip_x;
  view.to_strip.to_y = strip_y;
  return view;
}

int qx_view_input_read(const double* numbers, size_t count,
                       qx_view_input* input) {
  if(count != QX_VIEW_INPUTS) return -1;
  input->frame_x = numbers[0];
  input->frame_y = numbers[1];
  input->frame_width = numbers[2];
  input->frame_height = numbers[3];
  input->turn = numbers[4];
  input->has_image = numbers[5] != 0;
  input->image_width = numbers[6];
  input->image_height = numbers[7];
  input->bed_width = numbers[8];
  input->bed_height = numbers[9];
  input->window_height = numbers[10];
  input->is_wide = numbers[11] != 0;
  input->pixel_ratio = numbers[12];
  return 0;
}

/* a map's numbers in its fields' order; the next free place */
static double* write_map(const qx_view_map* map, double* numbers) {
  const double fields[] = {map->from_x, map->from_y, map->by,   map->m[0],
                           map->m[1],   map->m[2],   map->m[3], map->scale,
                           map->to_x,   map->to_y};
  for(size_t i = 0; i < sizeof fields / sizeof fields[0]; i++)
    *numbers++ = fields[i];
  return numbers;
}

void qx_view_write(const qx_view* view, double numbers[QX_VIEW_NUMBERS]) {
  const double fields[] = {view->x,
                           view->y,
                           view->width,
                           view->height,
                           view->turned_width,
                           view->turned_height,
                           view->scale,
                           view->canvas_width,
                           view->canvas_height,
                           view->edge,
                           view->grab,
                           view->least};
  double* at = numbers;
  for(size_t i = 0; i < sizeof fields / sizeof fields[0]; i++)
    *at++ = fields[i];
  at = write_map(&view->to_screen, at);
  write_map(&view->to_strip, at);
}
