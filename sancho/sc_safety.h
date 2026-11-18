/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_SAFETY_H
#define SC_SAFETY_H

#include <stdbool.h>
#include <stdint.h>

#include "ft_focus.h"
#include "ft_geom.h"
#include "sancho.h"

/* The guards every scan passes before anything is sent: the CCD/lens
 * pair, the holder's length, the drum travel and a crop's window. Each
 * says why it refused (message) and sends nothing itself. */

/* mm across: the holder's crop limit */
#define SC_CROP_X_MAX_MM FT_CROP_X_MAX_MM
/* mm along: the holder's crop limit */
#define SC_CROP_Y_MAX_MM FT_CROP_Y_MAX_MM

/* With the CCD past the lens (1020000 / 997296) the calibration lines
 * flickered, the white batch never came and the carriage did not move to
 * the start line. true when ccd/lens are inside FT_CCD/LENS_*_STEPS and
 * the lens is >= FT_GAP_MIN_STEPS above the CCD (ft_are_positions_safe);
 * otherwise says why and answers false. */
bool sc_are_positions_ok(int64_t ccd, int64_t lens,
                         sc_message_function* message);

/* The holder length: the window from start_line, lines long, must end
 * inside the holder at this resolution field (ppi x 10000). 0, or -1
 * (said why). */
int32_t sc_check_holder_end(int64_t start_line, uint32_t lines,
                            uint32_t resolution, sc_message_function* message);

/* The drum-travel cap: never read more lines than the window has (more
 * would run the drum past the window, into the holder). wanted <= 0
 * means the whole window. */
int64_t sc_cap_lines(int64_t wanted, uint32_t window_lines);

/* A crop window, in mm, as a scan would ask for it. */
typedef struct sc_crop_window {
  /* output resolution and the window: x across, y along, w, h (mm) */
  double ppi, x, y, w, h;
  /* CCD pixels per output pixel; 0: the fastest (ft_get_bin_for_ppi) */
  int32_t bin;
  /* explicit CCD/lens positions (-p); ccd < 0: from the focus curve */
  int64_t ccd, lens;
  /* added to the focus curve's positions */
  int64_t focus_offset;
  /* the offset goes on the CCD alone (calibration) */
  bool ccd_only;
} sc_crop_window;

/* The bin a crop uses: window->bin when the optics reach it (any optics
 * down to FT_SCALE_REACH_MIN_PPI with explicit positions), the fastest
 * when 0; -1 when not usable. */
int32_t sc_crop_bin(const sc_crop_window* window);

/* Every check a crop makes before it sends anything (NaN fails each):
 * ppi 525..6300, inside the holder's crop area, a usable bin, one line
 * fits one ReadExt, w and h at least one pixel and line once rounded as
 * ft crop rounds them, focus known for the optical scale (lens: the focus
 * curve), a safe CCD/lens pair, and the window on the CCD. 0 with the
 * pair it would use in *ccd / *lens, or -1 (said why). */
int32_t sc_check_crop(const sc_crop_window* window, const ft_lens* lens,
                      int64_t* ccd, int64_t* lens_position,
                      sc_message_function* message);

#endif
