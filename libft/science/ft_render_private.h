/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FT_RENDER_PRIVATE_H
#define FT_RENDER_PRIVATE_H

#include "ft_render.h"

struct ft_render {
  ft_render_mode mode;
  float bw_luminance_weights[3];
  float film_to_linear[3][FT_RENDER_INPUT_SIZE];
  float scanner_to_rec2020[9];
  float output_curve[3][FT_RENDER_OUTPUT_CURVE_SIZE];
};

#endif
