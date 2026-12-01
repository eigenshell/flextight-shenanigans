/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_VIEW_H
#define QX_VIEW_H

#include <stdbool.h>
#include <stddef.h>

typedef struct qx_view_input {
  double frame_x_strip_px, frame_y_strip_px;
  double frame_width_strip_px, frame_height_strip_px;
  double turn_degrees_clockwise;
  bool has_strip_image;
  double image_width_strip_px, image_height_strip_px;
  double bed_width_css_px, bed_height_css_px;
  double window_height_css_px;
  bool is_wider_than_a_phone;
  double canvas_px_per_css_px;
} qx_view_input;

typedef struct qx_view_map {
  double x_per_x, x_per_y, x_at_origin;
  double y_per_x, y_per_y, y_at_origin;
} qx_view_map;

typedef struct qx_view {
  double x_strip_px, y_strip_px, width_strip_px, height_strip_px;
  double turned_width_strip_px, turned_height_strip_px;
  double canvas_px_per_strip_px;
  double canvas_width_px, canvas_height_px;
  double print_edge_canvas_px;
  double grab_distance_canvas_px;
  double least_crop_side_canvas_px;
  qx_view_map strip_to_canvas, canvas_to_strip;
} qx_view;

qx_view qx_view_make(const qx_view_input* input);

void qx_view_map_point(const qx_view_map* map, double x, double y,
                       double* mapped_x, double* mapped_y);

enum { QX_VIEW_INPUTS = 13, QX_VIEW_NUMBERS = 32 };

int qx_view_input_read(const double* numbers, size_t count,
                       qx_view_input* input);

void qx_view_write(const qx_view* view, double numbers[QX_VIEW_NUMBERS]);

#endif
