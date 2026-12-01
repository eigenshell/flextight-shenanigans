/* SPDX-License-Identifier: GPL-2.0-or-later */
/* qx_dust_plan: how the page's dust removal (quixote/www/dust.js) runs
 * over one frame, worked out once per frame: the frame refused or not,
 * the GPU buffers' sizes, and for each row of tiles the rows it waits
 * for, the band of input rows it reads, its tiles (the network on each)
 * and its sub-bands (the repair), each GPU dispatch with its workgroups
 * and its uniform words. dust.js then only reads the plan: it holds the
 * rows, works out each tile's median from them and runs the GPU.
 *
 * The network runs on tiles of QX_DUST_TILE pixels with QX_DUST_MARGIN
 * pixels of context; the repair writes QX_DUST_SUB rows at a time and
 * reads QX_DUST_REACH rows past them. A row of tiles finishes the rows
 * down to QX_DUST_REACH above its bottom (the last: the frame's). */
#ifndef QX_DUST_PLAN_H
#define QX_DUST_PLAN_H

#include <stdint.h>

#include "ft.h"
#include "qx_dust_model.h"

/* a tile's own pixels, and the context around it (each side) */
#define QX_DUST_TILE 512
#define QX_DUST_MARGIN 48
/* rows past a row the repair reads: spots (5) + grow (2) + the colour
 * blur's reach (16) + the gate's (1 + 6), rounded up */
#define QX_DUST_REACH 32
/* rows the repair writes per sub-band */
#define QX_DUST_SUB 128
/* the smallest frame side the network's 4 halvings take */
#define QX_DUST_MIN_SIDE 64

/* Whether dust removal takes a frame of columns x rows pixels scanned at
 * ppi: 0, or -1 with the refusal in error ("a frame of 40 x 900 pixels
 * is too small for dust removal", "dust removal is not measured at 1000
 * ppi (only 525, 1220, ...)": the resolutions the network was measured
 * at, the preview's and the page's). */
int qx_dust_plan_check(int32_t columns, int32_t rows, double ppi,
                       ft_err* error);

/* The plan of a frame of columns x rows pixels at ppi, for the network
 * of widths (channels per level, the dust model's) -> a new JSON text
 * (malloc'd: free it), or NULL with error: the refusal of
 * qx_dust_plan_check, or that memory ran out.
 *
 * {"buffers": the GPU buffers' bytes (each a multiple of 16, at least
 *   16): "input" (the network's input planes for the largest tile),
 *   "blur" (the input blur's), "conv", "block" (per level: its first
 *   conv's output, its block's), "pool" (levels 1 to 4: the pooled
 *   input), "band" (the input rows a tile row reads, 16-bit), "lift" (one
 *   of the two lifts: the network's output rows), "plane", "planes3"
 *   (the repair's planes: one, three), "out" (a sub-band's output rows,
 *   and its read back),
 *  "rows": the rows of tiles, top to bottom, each
 *  {"ready": the frame rows that must have come before it runs,
 *   "keep": the first frame row still needed after it,
 *   "top": the first frame row of its band, "samples": the samples
 *   written to the band (a whole number of u32s),
 *   "lift": its lift (0 or 1),
 *   "carry": null, or [from, bytes]: the bytes from byte from of the
 *   other lift, copied to the start of this one first,
 *   "tiles": [{"median": [top, bottom, left, right]: the rows and
 *    columns of the tile with its context, "dispatches"}...],
 *   "subs": [{"read": the output's bytes copied and read back, "bytes":
 *    those that are the rows, "dispatches"}...]}}
 * A dispatch: {"slot": the bind group by name, "groups": [x, y, z],
 * "words": its uniform's u32s (a float as its bits)}. A tile's first
 * dispatch is "prep": its words 5, 6 and 7 (0 here) are the tile's
 * median density per colour over "median", for the page to fill in. */
char* qx_dust_plan(int32_t columns, int32_t rows, double ppi,
                   const uint32_t widths[QX_DUST_LEVELS], ft_err* error);

#endif
