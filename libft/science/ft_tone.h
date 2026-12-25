/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FT_TONE_H
#define FT_TONE_H

#include <stdbool.h>
#include <stdint.h>

#include "ft.h"

#define FT_TONE_MAX 100

typedef struct ft_tone {
  int32_t blacks;
  int32_t shadows;
  int32_t highlights;
  int32_t whites;
} ft_tone;

typedef struct ft_print_ends {
  double black_srgb;
  double white_srgb;
} ft_print_ends;

bool ft_is_tone_zero(ft_tone tone);

int32_t ft_check_tone(ft_tone tone, ft_err* error);

double ft_get_rec2020_luminance(const double linear_rec2020[3]);

double ft_move_grey_tone(ft_tone tone, const ft_print_ends* ends,
                         double linear);

void ft_move_colour_tone(ft_tone tone, const ft_print_ends* ends,
                         const double linear_rec2020[3], double moved[3]);

#endif
