/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Scan to share, the window scan: several selected frames of a share job
 * scanned as one window, each frame then cut from it at its preview box
 * (the page's JPEG and DNG, written while the window streams in).
 *
 * Text format (key=value lines, as the scan's .txt): the share keys a
 * window scan's .txt carries for a share job:
 *   film=negative|slide  holder=24x217  share=2000  hf_half_res=0|1
 *   film_base=<D r> <D g> <D b>  (optional)
 *   share_frame=<index> <type> <y0> <len> <x0> <width>   (one per frame,
 *   holder mm, the preview box) */
#ifndef FT_SHARE_CUT_H
#define FT_SHARE_CUT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ft.h"
#include "ft_job.h"
#include "ft_share.h"

/* A window scan's .txt, read back. */
typedef struct ft_share_metadata {
  /* the scan (Sancho's own keys): ppi, bin, pixels per line, the first
   * output pixel across and the first line along */
  double ppi;
  int32_t bin;
  int32_t pixel_count;
  int64_t first_pixel;
  int64_t first_line;
  /* the window's planned lines (lines=); 0 when the .txt has none */
  int64_t lines;
  /* the share keys */
  ft_film film;
  char holder[16];
  double share_pixels;
  bool half_frames_at_full_frame_ppi;
  bool has_film_base;
  double film_base_density[3];
  /* the frames of the window, as the preview saw them */
  uint32_t frame_count;
  ft_share_frame frames[FT_MAX_FRAMES];
} ft_share_metadata;

/* Read a window scan's .txt.
 * Returns 0, or -1 with error naming the key when a value is bad or a
 * required key (ppi px x y bin share, at least one share_frame) is
 * missing. */
int32_t ft_parse_share_metadata(const char* text, size_t text_length,
                                ft_share_metadata* metadata, ft_err* error);

/* Where frame index's preview box (holder mm) falls in the window's
 * RGB-aligned scan, mapped as Sancho writes the window: box = first row
 * (aligned line, along), first column (pixel, across), rows, columns;
 * clamped to the scan's start, its pixel_count and its RGB-aligned lines
 * (lines= less twice the row spacing; no lines=: not clamped along).
 * Returns 0, or -1 with error filled (no such frame, or under 8 x 8 px
 * left). */
int32_t ft_locate_share_frame(const ft_share_metadata* metadata, uint32_t index,
                              int64_t box[4], ft_err* error);

/* Write the window scan .txt's share keys (the format above) for the
 * frames of job: group's included ones (group > 0), else the frame
 * numbers frames[0..frame_count). share_pixels: the target px. As
 * snprintf does: the full length is returned, at most capacity - 1 bytes
 * and a NUL are written; text may be NULL with capacity 0. */
int32_t ft_format_share_metadata(char* text, size_t capacity, const ft_job* job,
                                 int32_t group, const int32_t* frames,
                                 int32_t frame_count, double share_pixels);

#endif
