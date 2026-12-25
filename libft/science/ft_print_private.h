/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FT_PRINT_PRIVATE_H
#define FT_PRINT_PRIVATE_H

#include <stdbool.h>
#include <stddef.h>

#include "ft_print.h"
#include "ft_render_private.h"

#define FT_FINISH_CUBE_NODES_PER_AXIS 25
#define FT_FINISH_CUBE_NODES       \
  (FT_FINISH_CUBE_NODES_PER_AXIS * \
   FT_FINISH_CUBE_NODES_PER_AXIS * \
   FT_FINISH_CUBE_NODES_PER_AXIS)

typedef struct ft_print_finish {
  ft_render render;
  bool has_colour_stage;
  ft_cube cube;
  float nodes[FT_FINISH_CUBE_NODES * 3];
} ft_print_finish;

typedef enum ft_print_kind {
  FT_PRINT_KIND_RENDER,
  FT_PRINT_KIND_FINISH
} ft_print_kind;

struct ft_print_render {
  ft_print_kind kind;
  union {
    ft_render render;
    ft_print_finish finish;
  } compiled;
};

void ft_get_colour_cube_node_colour(uint32_t node, double linear_rec2020[3]);

void ft_fill_colour_cube_unchanged(ft_print_finish* finish);

void ft_apply_finish(const ft_print_finish* finish, const float* transmittance,
                     float* linear_rec2020, size_t pixel_count);

#endif
