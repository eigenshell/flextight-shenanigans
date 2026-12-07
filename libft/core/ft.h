/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FT_H
#define FT_H

#include <float.h>
#include <stdbool.h>
#include <stdint.h>

typedef struct ft_err {
  char message[200];
} ft_err;

#ifdef __GNUC__
__attribute__((format(printf, 2, 3)))
#endif
int32_t ft_fail(ft_err* error_or_null, const char* printf_format, ...);

static inline bool ft_is_positive_and_finite(double value) {
  return value > 0 && value <= DBL_MAX;
}

typedef enum ft_film { FT_FILM_NEGATIVE, FT_FILM_SLIDE } ft_film;

typedef enum ft_frame_type {
  FT_FRAME_FULL,
  FT_FRAME_HALF,
  FT_FRAME_PANORAMA,
  FT_FRAME_PARTIAL,
  FT_FRAME_USER_EDITED,
  FT_FRAME_TYPE_COUNT
} ft_frame_type;

extern const char* const ft_frame_type_words[FT_FRAME_TYPE_COUNT];

static inline bool ft_is_frame_type_known(ft_frame_type type) {
  return (unsigned)type < (unsigned)FT_FRAME_TYPE_COUNT;
}

typedef enum ft_focus_mode {
  FT_FOCUS_SHIFTED_FROM_MEASURED,
  FT_FOCUS_PER_FRAME
} ft_focus_mode;

#define FT_MAX_FRAMES_PER_STRIP 64

#define FT_TRANSMITTANCE_FLOOR_DENSITY_4_5 3.16227766e-5

#endif
