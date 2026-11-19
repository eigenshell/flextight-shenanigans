/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FT_FLATFIELD_H
#define FT_FLATFIELD_H

/* Streaming flat field (one-scan-path spec rule 2; moved from Sancho's
 * sc_flatfield unchanged but for names and the failure type): the scan's
 * own calibration lines summed as they arrive and dropped, then each
 * image line corrected in a work line: (raw - dark) x 65535 / (white -
 * dark) as float32, to u16, the Faul Pixs pixels interpolated, and the
 * CCD's three colour rows realigned through a ring of 2k blue and k
 * green rows (k = 12 / bin, ft_align_rgb_rows). Line for line it gives
 * what ft_stream gives through ft_quantise_dng_sample, within 1 DN
 * (test/test_flatfield.c), and byte for byte what Sancho's archive DNG
 * held (test/test_dng_reference.c). No heap: the caller hands a core of
 * ft_flatfield_core_bytes and a ring of ft_flatfield_ring_bytes. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ft.h"

/* the calibration lines a scan sends (200 + 50), with room */
#define FT_FLATFIELD_CALIBRATION_LINES_MAX 256
/* fewer dark or white lines than this: no calibration (ft's) */
#define FT_FLATFIELD_MIN_LINES 10
/* the classifier's least dark band, DN per value */
#define FT_FLATFIELD_DARK_FLOOR_DN 16
/* faulty pixels kept per channel (FT_FAULTY_PIXEL_MAX) */
#define FT_FLATFIELD_FAULTY_MAX 64
/* the widest window line (Sancho's sc_window.c MAX_LINE_BYTES / 6) */
#define FT_FLATFIELD_PIXELS_MAX 10000
/* the core's most bytes: dark, gain (float), the work line (u16) at
 * the widest line */
#define FT_FLATFIELD_CORE_BYTES_MAX \
  ((size_t)FT_FLATFIELD_PIXELS_MAX * (3 * 4 * 2 + 3 * 2))
/* the ring's most bytes: 2k + k rows (u16) at the widest line, bin 1
 * (k = 12) */
#define FT_FLATFIELD_RING_BYTES_MAX ((size_t)FT_FLATFIELD_PIXELS_MAX * 36 * 2)

/* What a calibration line was. */
typedef enum {
  FT_FLATFIELD_LINE_DARK,
  FT_FLATFIELD_LINE_WHITE,
  FT_FLATFIELD_LINE_NEITHER
} ft_flatfield_line_class;

/* One interpolated pixel: the output pixel and its good neighbours (-1:
 * none on that side). */
typedef struct ft_flatfield_repair {
  int32_t pixel, left, right;
} ft_flatfield_repair;

typedef struct ft_flatfield {
  /* pixels per line, bin, k = 12 / bin, the window's first pixel */
  uint32_t pixels, bin, row_offset;
  int32_t first_pixel;
  /* pixels x 3 */
  uint32_t values;
  /* calibration: sums; after ft_flatfield_calibration_done: dark, gain */
  float *dark, *gain;
  /* the work line (u16 x values): the held calibration line, then each
   * image line corrected and realigned in place */
  uint16_t* line;
  /* 2k blue rows and k green rows, pixels each */
  uint16_t *blue_ring, *green_ring;
  /* calibration lines seen; their integer sums; their classes */
  uint32_t calibration_count;
  uint64_t sums[FT_FLATFIELD_CALIBRATION_LINES_MAX];
  uint8_t classes[FT_FLATFIELD_CALIBRATION_LINES_MAX];
  uint64_t lowest, highest;
  uint32_t dark_count, white_count;
  bool is_ready;
  /* Faul Pixs entries (CCD pixels) per channel, then their repairs */
  int32_t faulty[3][FT_FLATFIELD_FAULTY_MAX];
  uint32_t faulty_count[3];
  ft_flatfield_repair repairs[3][FT_FLATFIELD_FAULTY_MAX];
  uint32_t repair_count[3];
  /* image lines corrected so far */
  uint64_t image_lines;
} ft_flatfield;

/* Bytes the core (dark, gain, work line) and the ring (2k blue + k
 * green rows) need for pixels at bin (1, 2, 3, 4, 6, 12); 0 for a bad
 * bin, 0 pixels or more than FT_FLATFIELD_PIXELS_MAX. */
size_t ft_flatfield_core_bytes(uint32_t pixels, uint32_t bin);
size_t ft_flatfield_ring_bytes(uint32_t pixels, uint32_t bin);

/* Starts one scan. core: ft_flatfield_core_bytes, ring:
 * ft_flatfield_ring_bytes (two regions: the ring may live in other
 * memory), both 4-byte aligned. first_pixel: the descriptor's @14 (the
 * HEADER's x=). 0, or -1 with error filled. */
int32_t ft_flatfield_init(ft_flatfield* flatfield, void* core,
                          size_t core_bytes, void* ring, size_t ring_bytes,
                          uint32_t pixels, uint32_t bin, int32_t first_pixel,
                          ft_err* error);

/* The Faul Pixs table as the scanner sends it (text: a header line,
 * then per channel "100\t0" and "<ccd pixel>\t+999" lines; ft's
 * ft_parse_faulty_pixels without sscanf). Returns the entries kept. */
uint32_t ft_flatfield_faulty_pixels(ft_flatfield* flatfield,
                                    const uint8_t* table, uint32_t length);

/* One calibration line (little-endian u16 RGB, values x 2 bytes). 0, or
 * -1 with error filled (a wrong length, more than
 * FT_FLATFIELD_CALIBRATION_LINES_MAX). */
int32_t ft_flatfield_calibration_line(ft_flatfield* flatfield,
                                      const uint8_t* line, uint32_t length,
                                      ft_err* error);

/* After the last calibration line: dark and gain in place. 0, or -1
 * ("calibration: N dark / M white lines"). */
int32_t ft_flatfield_calibration_done(ft_flatfield* flatfield, ft_err* error);

/* One image line, corrected. Returns 1 when flatfield->line holds an
 * output row (realigned), 0 while the first 2k lines fill the ring, -1
 * for a wrong length or no calibration yet (error filled). */
int32_t ft_flatfield_image_line(ft_flatfield* flatfield, const uint8_t* line,
                                uint32_t length, ft_err* error);

#endif
