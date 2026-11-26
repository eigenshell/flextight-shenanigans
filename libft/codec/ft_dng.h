/* SPDX-License-Identifier: GPL-2.0-or-later */
/* A linear DNG's samples (the archive's, ft_dng_stream.h): transmittance
 * 0..1 as 16-bit 0..65535. And a reader for exactly those DNGs, which
 * the tests check ft_dng_stream's files with: little-endian, LinearRaw,
 * 3 x 16-bit chunky, uncompressed strips; anything else is refused with
 * the reason. Pure, so it runs in the browser. */
#ifndef FT_DNG_H
#define FT_DNG_H

#include <stddef.h>
#include <stdint.h>

#include "ft.h"
#include "ft_image.h"

/* A sample as the file stores it: 0..1 -> 0..65535, rounded. */
uint16_t ft_quantise_dng_sample(float value);

/* Read a DNG from memory.
 *
 * image  ft_init_image'd by the caller. Receives the pixels (allocated
 *        here, samples / 65535), ppi from XResolution, ColorMatrix1 into
 *        xyz_to_rgb, description, make and model.
 *
 * Returns 0, or -1 with error filled; image has no pixels then. */
int32_t ft_parse_dng(const uint8_t* bytes, size_t length, ft_image* image,
                     ft_err* error);

#endif
