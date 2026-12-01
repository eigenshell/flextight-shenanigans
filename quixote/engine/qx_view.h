/* SPDX-License-Identifier: GPL-2.0-or-later */
/* qx_view: the review's large view, laid out: the frame with a margin
 * around it, cut from the strip image, turned and fitted to the bed. The
 * page asks once per change of its inputs (the frame, its turn, the
 * strip image's size, the bed's size) and keeps the answer: a pointer
 * event only puts its point through one of the two maps, at once.
 *
 * Every number is the old review.js's (viewOf, rot, toScreen, toStrip,
 * edgeOf, drawBig's canvas): its operations in its order, JavaScript's
 * Math.round, Math.min and Math.max (NaN, -0) included, so the page's
 * numbers stay the same to the last bit. */
#ifndef QX_VIEW_H
#define QX_VIEW_H

#include <stdbool.h>
#include <stddef.h>

/* the view's inputs, as the page reads them */
typedef struct qx_view_input {
  /* the frame's box on the strip image (strip px) */
  double frame_x, frame_y, frame_width, frame_height;
  /* the frame's turn (degrees, clockwise on screen: 0, 90, 180, 270) */
  double turn;
  /* the strip image is there: the view stays within it; none: the view
   * is the frame and its whole margin */
  bool has_image;
  /* the strip image's size (px; naturalWidth or width) */
  double image_width, image_height;
  /* the bed's size in CSS px (clientWidth; clientHeight, read for a wide
   * view only) */
  double bed_width, bed_height;
  /* the window's height in CSS px (innerHeight): a phone's bed */
  double window_height;
  /* the work area fits one screen (wider than a phone): the view fills
   * its bed; a phone's view is at most 0.66 of the window, 640 px */
  bool is_wide;
  /* canvas px per CSS px (devicePixelRatio) */
  double pixel_ratio;
} qx_view_input;

/* one of the view's maps, a point (x, y) to
 * (to_x, to_y) + m * ((x, y) - (from_x, from_y)) / by * scale,
 * worked in that order: the 2x2 m (row by row) is the turn's, of -1, 0
 * and 1 only. The order is the old page's (a plain 2x3 would round
 * differently); one of by and scale is 1. */
typedef struct qx_view_map {
  /* the point the turn is about, in the map's input */
  double from_x, from_y;
  /* the input's offset divided by it first */
  double by;
  /* the turn: m[0] m[1] / m[2] m[3] */
  double m[4];
  /* the turned offset multiplied by it */
  double scale;
  /* the point the turn is about, in the map's output */
  double to_x, to_y;
} qx_view_map;

/* the large view */
typedef struct qx_view {
  /* the view on the strip image (strip px): the frame and a margin of
   * 0.12 of its long side, within the image */
  double x, y, width, height;
  /* its size turned (width and height swapped at 90 and 270) */
  double turned_width, turned_height;
  /* canvas px per strip px: the turned view fits the bed */
  double scale;
  /* the canvas's size (px; as the canvas keeps it: a whole number) */
  double canvas_width, canvas_height;
  /* the frame's print edge in canvas px: its long side at that scale
   * (the print asked for it, the prefetch's the same) */
  double edge;
  /* how near an edge the pointer grabs it (canvas px: 10 CSS px) */
  double grab;
  /* a crop's least side while dragged (canvas px: 24 CSS px) */
  double least;
  /* strip px to canvas px, and back */
  qx_view_map to_screen, to_strip;
} qx_view;

/* the view for input (no failure: odd inputs give JavaScript's odd
 * numbers, NaN or Infinity, as the old page did) */
qx_view qx_view_make(const qx_view_input* input);

/* the page's numbers in and out (the engine call's: Float64 arrays) */
enum {
  /* the inputs in qx_view_input's order (bools as 0 or 1) */
  QX_VIEW_INPUTS = 13,
  /* the view in qx_view's order, the maps' fields in qx_view_map's */
  QX_VIEW_NUMBERS = 32
};

/* count numbers (QX_VIEW_INPUTS of them, else -1) into *input; 0 */
int qx_view_input_read(const double* numbers, size_t count,
                       qx_view_input* input);

/* view into numbers (QX_VIEW_NUMBERS of them) */
void qx_view_write(const qx_view* view, double numbers[QX_VIEW_NUMBERS]);

#endif
