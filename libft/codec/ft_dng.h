/* SPDX-License-Identifier: GPL-2.0-or-later */
/* A linear DNG's samples (the archive's, ft_dng_stream.h): transmittance
 * 0..1 as 16-bit 0..65535. And a reader for exactly those DNGs, which
 * the tests check ft_dng_stream's files with: little-endian, LinearRaw,
 * 3 x 16-bit chunky, uncompressed strips; anything else is refused with
 * the reason. Its header alone can be read too, for a reader that takes
 * the rows a band at a time (the viewer's re-render). Pure, so it runs in
 * the browser. */
#ifndef FT_DNG_H
#define FT_DNG_H

#include <stddef.h>
#include <stdint.h>

#include "ft.h"
#include "ft_image.h"

/* ImageDescription at its longest that ft_parse_dng_header keeps, NUL
 * included (ft_dng_stream writes at most FT_DNG_STREAM_DESCRIPTION_MAX,
 * the same) */
#define FT_DNG_DESCRIPTION_BYTES 512

/* What a DNG's header says about its rows (ft_parse_dng_header): enough
 * to read them a band at a time, row r at data_offset + r x row_bytes. */
typedef struct ft_dng_header {
  /* pixels per row (ImageWidth) and rows (ImageLength) */
  uint32_t columns, rows;
  /* bytes per row: columns x 3 samples x 2 bytes */
  uint32_t row_bytes;
  /* the file offset of the first row (the first strip's offset): the
   * strips follow it in one run */
  uint64_t data_offset;
  /* XResolution (0: the file has none) */
  double ppi;
  /* the TIFF Orientation, 1..8 (1: the file has none) */
  uint16_t orientation;
  /* ImageDescription, cut to fit ("": none) */
  char description[FT_DNG_DESCRIPTION_BYTES];
  /* NoiseProfile (ft_noise_model.h's S_r O_r S_g O_g S_b O_b over the
   * samples / 65535): one pair per plane, or one for all; each S >= 0
   * and O > 0, finite. Anything else: none */
  bool has_noise_profile;
  double noise_profile[6];
} ft_dng_header;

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

/* Read a DNG's header only, without a pixel: the same checks as
 * ft_parse_dng (the format, the size, every strip inside the file), and
 * one more: the strips lie one after the other with no gap, in order
 * (ft_dng_stream's layout), so the rows are one run from data_offset.
 *
 * head         the file's first head_length bytes: at least its IFD and
 *              every value the IFD points to (the strip arrays among
 *              them); ft_dng_stream's header is under 256 KiB for every
 *              image it writes up to 43690 px wide (rows of 256 KB) and
 *              2 GB, and under 2 KiB + 8 x strips always
 * file_length  the whole file's bytes (the strips must lie inside it)
 * header       receives the layout
 *
 * Returns 0, or -1 with error filled (also: a value past head_length,
 * "dng: the header reaches past the first N bytes", or strips not in
 * one run). */
int32_t ft_parse_dng_header(const uint8_t* head, size_t head_length,
                            uint64_t file_length, ft_dng_header* header,
                            ft_err* error);

#endif
