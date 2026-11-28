/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Scan to share as a print: the steps around the print that the page's
 * share JPEG takes (quixote/engine/ftweb.c): the stats proxy, the film
 * base and balance of a frame, and the print text the JPEG carries. Pure
 * (heap, no files), so it runs in the browser. */
#ifndef FT_SHARE_PRINT_H
#define FT_SHARE_PRINT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ft.h"
#include "ft_image.h"
#include "ft_print.h"

/* The finish a JPEG had, for its print text: 0 = none. */
typedef struct ft_look_detail {
  /* sensor noise reduction, times the noise profile's sigma */
  double nr_sensor;
  /* chroma noise reduction, times nr_sensor */
  double nr_chroma;
  /* grain noise reduction, times the grain's sigma */
  double nr_grain;
  /* output sharpening amount */
  double sharpen;
} ft_look_detail;

/* The share JPEG's: sensor noise reduction at 1 sigma, chroma at 2 (k
 * and k x nr_chroma of ft_reduce_sensor_noise); no grain reduction, no
 * sharpening. */
extern const ft_look_detail ft_share_detail;

/* Write the shortest %g (6..9 digits) that reads back as value into
 * text. Returns text. */
const char* ft_format_float(float value, char* text, size_t capacity);

/* The stats proxy of a cut frame (ft_get_print_proxy_size, linear
 * resize); proxy is ft_init_image'd by the caller.
 * Returns 0, or -1 with error filled. */
int32_t ft_make_share_proxy(const ft_image* cut, ft_image* proxy,
                            ft_err* error);

/* The balance scope is the caller's: the region a print is measured over
 * is the set of proxies it passes here and to ft_measure_print_roll (the
 * page passes one: a frame's, or the whole strip's).
 *
 * The film base of a region: the median, per channel, of the bases known
 * for it (known: known_count r g b triples, at most FT_MAX_FRAMES; frames
 * without one are left out), else, with none known, estimated from the
 * region's stats proxies (ft_estimate_base_from_frames). *was_estimated
 * (may be NULL) says which. Returns 0, or -1 with error filled. */
int32_t ft_choose_share_base(const double* known, uint32_t known_count,
                             const ft_image* const* proxies,
                             uint32_t proxy_count, ft_render_mode mode,
                             float base[3], bool* was_estimated, ft_err* error);

/* The range and balance of one stats proxy (a roll of one frame): a
 * frame's own, or the whole strip's. base: the film base (negative, b&w)
 * or black (slide). roll and frame go to ft_make_print_recipe.
 * Returns 0, or -1 with error filled. */
int32_t ft_measure_share_balance(const ft_emulsion* emulsion,
                                 const float base[3], const ft_image* proxy,
                                 ft_print_roll* roll, ft_print_frame* frame,
                                 ft_err* error);

/* room for the print text */
#define FT_SHARE_TEXT_BYTES 4096

/* How the print was made: the .txt beside the JPEG and its comment.
 * frame_number < 0: no frame line. As snprintf: the full length is
 * returned. */
int32_t ft_format_share_print_text(char* text, size_t capacity,
                                   const ft_emulsion* emulsion,
                                   int32_t frame_number, ft_cmyd clicks,
                                   const ft_print_auto* automatic,
                                   const ft_recipe* recipe,
                                   const ft_look_detail* detail);

#endif
