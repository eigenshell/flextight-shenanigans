/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The live edge check (notes/specs/2026-11-16-focus-trust-design.md, rule
 * 3): while a window's lines come in, per 5 mm block along the strip the
 * 10-90 % spread of the holder mask's two long edges (the opaque mask
 * beside the film, a sharp metal edge in the film's plane). A block's
 * spread is judged against this holder + bucket's history (a running
 * mean and variance); outside the 95 % band, once the history has
 * FT_EDGEBAND_STRIPS_MIN strips, the page warns (a warning only). The
 * in-band blocks of a finished scan join the history.
 *
 * ft_edgeband (the history) and its band math are plain arithmetic, no
 * heap: Sancho keeps the history in focusmap.txt (ft_focusmap.h). The
 * scan (ft_edge_scan) takes the heap: browser tier. */
#ifndef FT_EDGEBAND_H
#define FT_EDGEBAND_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ft.h"

/* a block's length along the strip (the focus map's FT_FOCUSMAP_BLOCK_MM) */
#define FT_EDGE_BLOCK_MM 5.0
/* the history judges once this many strips joined it */
#define FT_EDGEBAND_STRIPS_MIN 5
/* the 95 % band: mean +- this many standard deviations */
#define FT_EDGEBAND_Z95 1.959964
/* a block is measured when its lines cover at least this much of it */
#define FT_EDGE_BLOCK_MIN_MM 2.5
/* an edge needs this rise across it (flat-fielded: 0 dark, 1 white) */
#define FT_EDGE_CONTRAST_MIN 0.05
/* the 10 and 90 % points are looked for this far either side of the
 * edge's middle */
#define FT_EDGE_REACH_MM 0.5
/* the blocks one scan holds (a 217 mm holder has 44) */
#define FT_EDGE_SCAN_BLOCKS_MAX 64

/* One holder + bucket's history: Welford's running mean and sum of
 * squared deviations over the blocks that joined. */
typedef struct ft_edgeband {
  /* the strips whose blocks joined */
  uint32_t strips;
  /* the blocks that joined */
  uint32_t count;
  /* their mean spread, micrometres */
  double mean_um;
  /* the sum of squared deviations from the mean, square micrometres */
  double m2;
} ft_edgeband;

/* What a block is, judged. */
typedef enum ft_edgeband_verdict {
  /* no edge measured in the block */
  FT_EDGEBAND_NONE,
  /* the history is too short to judge (it learns) */
  FT_EDGEBAND_LEARNING,
  /* inside the 95 % band */
  FT_EDGEBAND_IN,
  /* outside it: the page warns */
  FT_EDGEBAND_OUT
} ft_edgeband_verdict;

/* One sample into the history (Welford). Not a finite number: ignored. */
void ft_add_edgeband_sample(ft_edgeband* band, double spread_um);

/* The 95 % band, mean +- FT_EDGEBAND_Z95 x the sample standard
 * deviation. false (low and high untouched) until the history has
 * FT_EDGEBAND_STRIPS_MIN strips and two blocks. */
bool ft_get_edgeband_limits(const ft_edgeband* band, double* low, double* high);

/* A block's spread judged against band: NONE when the spread is not a
 * finite number, LEARNING while ft_get_edgeband_limits is false. */
ft_edgeband_verdict ft_judge_edgeband(const ft_edgeband* band,
                                      double spread_um);

/* One edge's 10-90 % rise (px) in profile, dark at its start and white
 * inward: the middle is the first sample at or over half way between
 * the profile's lowest and highest; the levels are the lowest within
 * reach before it and the highest within reach after; the 10 and 90 %
 * points are interpolated between samples. NAN: no edge (fewer than 4
 * samples, less than FT_EDGE_CONTRAST_MIN of rise, or light from the
 * start). */
double ft_measure_edge_rise(const double* profile, uint32_t n, uint32_t reach);

/* Both long edges of an across profile (one line, or a block's mean):
 * the first half's from its start, the second half's from its end.
 * Returns the edges found (0..2); *spread_px their mean (NAN when none). */
uint32_t ft_measure_long_edges(const double* profile, uint32_t n,
                               uint32_t reach, double* spread_px);

/* One block of a scan, measured. */
typedef struct ft_edge_block {
  /* floor(along_mm / FT_EDGE_BLOCK_MM) */
  int32_t block;
  /* the lines it got */
  uint32_t lines;
  /* the long edges found (0..2) and their mean spread, um (NAN: none) */
  uint32_t edges;
  double spread_um;
  /* judged against the scan's history */
  ft_edgeband_verdict verdict;
} ft_edge_block;

/* One window's lines as they come: summed per block (green), measured
 * when the block ends. */
typedef struct ft_edge_scan {
  /* a line's pixels; um per pixel across, mm per line along */
  uint32_t px;
  double um_per_px;
  double mm_per_line;
  /* the window's first line along the strip, mm */
  double along_mm;
  /* lines in so far */
  uint64_t lines;
  /* the open block (-1: none), its lines and green sums (px) */
  int32_t block;
  uint32_t block_lines;
  double* sum;
  /* a block's mean profile (px) */
  double* mean;
  /* the blocks closed, in order */
  ft_edge_block blocks[FT_EDGE_SCAN_BLOCKS_MAX];
  uint32_t count;
  /* the history the blocks are judged against (a copy from the start) */
  ft_edgeband history;
} ft_edge_scan;

/* A scan of px-pixel lines at ppi (its pitch both ways), its first line
 * at along_mm; history: the holder + bucket's (NULL: none yet).
 * 0, or -1 with error (a bad argument, out of memory). */
int32_t ft_begin_edge_scan(ft_edge_scan* scan, uint32_t px, double ppi,
                           double along_mm, const ft_edgeband* history,
                           ft_err* error);

/* lines flat-fielded RGB rows (px x 3 floats each): their green summed
 * into their blocks (a line's block: where its middle is); a block ends
 * (measured) when a line of the next comes. */
void ft_add_edge_lines(ft_edge_scan* scan, const float* rgb, uint32_t lines);

/* The scan's last block ended (measured). */
void ft_end_edge_scan(ft_edge_scan* scan);

/* Frees what ft_begin_edge_scan took. */
void ft_free_edge_scan(ft_edge_scan* scan);

/* The ended scan's blocks into history: the in-band ones, and every
 * measured one while the history learns (none OUT, none NONE).
 * is_new_strip: the first scan of its strip to join (strips + 1 when a
 * block joined). Returns the blocks joined. */
uint32_t ft_join_edge_scan(const ft_edge_scan* scan, ft_edgeband* history,
                           bool is_new_strip);

#endif
