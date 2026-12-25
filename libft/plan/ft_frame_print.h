/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FT_FRAME_PRINT_H
#define FT_FRAME_PRINT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ft.h"
#include "ft_image.h"
#include "ft_print.h"

typedef struct ft_look_detail {
  double nr_sensor_sigmas;
  double nr_chroma_times_sensor;
  double nr_grain_sigmas;
  double sharpen_amount;
} ft_look_detail;

extern const ft_look_detail ft_default_look_detail;

const char* ft_format_shortest_round_trip_float(float value, char* text,
                                                size_t capacity);

int32_t ft_make_print_proxy(const ft_image* cut, ft_image* initialised_proxy,
                            ft_err* error);

int32_t ft_choose_print_base(const double* known_bases_rgb,
                             uint32_t known_base_count,
                             const ft_image* const* region_proxies,
                             uint32_t proxy_count, ft_render_mode mode,
                             float base[3], bool* was_estimated_or_null,
                             ft_err* error);

int32_t ft_measure_frame_balance(const ft_emulsion* emulsion,
                                 const float film_base_or_slide_black[3],
                                 const ft_image* proxy, ft_print_roll* roll,
                                 ft_print_frame* frame, ft_err* error);

#define FT_FRAME_PRINT_TEXT_BYTES 4096

int32_t ft_format_frame_print_text(char* text_or_null, size_t capacity,
                                   const ft_emulsion* emulsion,
                                   int32_t frame_number_or_negative,
                                   ft_cmyd clicks, ft_tone tone,
                                   const ft_print_auto* automatic,
                                   const ft_recipe* recipe,
                                   const ft_look_detail* detail);

#endif
