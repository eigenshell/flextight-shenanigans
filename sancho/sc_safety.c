/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "sc_safety.h"

#include <inttypes.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>

#include "ft_focus.h"
#include "ft_geom.h"
#include "ft_plan.h"
#include "ft_preview.h"
#include "sc_internal.h"

/* the resolution field of the standard 525 ppi preview */
#define PREVIEW_RESOLUTION 5250000.0
/* one ReadExt carries at most this many bytes (6 per pixel) */
#define MAX_LINE_BYTES 60000
#define BYTES_PER_PIXEL 6
#define MIN_CROP_PPI 525
#define MAX_CROP_PPI 6300
/* bin divides 12 (byte 55 = 12 / bin in every capture) */
#define BIN_BASE 12
#define MM_PER_INCH 25.4

bool sc_are_positions_ok(int64_t ccd, int64_t lens,
                         sc_message_function* message) {
  if(ft_are_positions_safe(ccd, lens)) return true;
  sc_say(message, SC_MESSAGE_ERROR,
         "CCD/lens %" PRId64 "/%" PRId64
         " outside the safe range (CCD "
         "%ld..%ld, lens %ld..%ld, lens - CCD >= %ld)\n",
         ccd, lens, FT_CCD_MIN_STEPS, FT_CCD_MAX_STEPS, FT_LENS_MIN_STEPS,
         FT_LENS_MAX_STEPS, FT_GAP_MIN_STEPS);
  return false;
}

int32_t sc_check_holder_end(int64_t start_line, uint32_t lines,
                            uint32_t resolution, sc_message_function* message) {
  /* the holder's length in lines scales with the resolution */
  long holder_lines =
    (long)((double)FT_PREVIEW_LINES_AT_525 * resolution / PREVIEW_RESOLUTION);
  if(start_line < 0) return 0;
  if(start_line + (int64_t)lines > holder_lines) {
    sc_say(message, SC_MESSAGE_ERROR,
           "start line %" PRId64 " + %" PRIu32
           " lines is past the holder end "
           "(%ld"
           "lines at %" PRIu32 " ppi)\n",
           start_line, lines, holder_lines, resolution / 10000);
    return -1;
  }
  return 0;
}

int64_t sc_cap_lines(int64_t wanted, uint32_t window_lines) {
  if(wanted <= 0 || wanted > (int64_t)window_lines) return window_lines;
  return wanted;
}

int32_t sc_crop_bin(const sc_crop_window* window) {
  if(window->bin == 0) return ft_get_bin_for_ppi(window->ppi);
  /* safe: bin is positive when usable */
  if(ft_is_bin_usable(window->ppi, (uint32_t)window->bin)) return window->bin;
  /* explicit positions (-p): any optics the scanner reaches, down to
   * FT_SCALE_REACH_MIN_PPI (the curve stops at FT_SCALE_MIN_PPI) */
  double scale = window->ppi * window->bin;
  if(window->ccd >= 0 &&
     window->bin >= 1 &&
     BIN_BASE % window->bin == 0 &&
     scale >= FT_SCALE_REACH_MIN_PPI - 1e-6 &&
     scale <= FT_SCALE_MAX_PPI + 1e-6)
    return window->bin;
  return -1;
}

int32_t sc_check_crop(const sc_crop_window* window, const ft_lens* lens,
                      int64_t* ccd_out, int64_t* lens_out,
                      sc_message_function* message) {
  const sc_crop_window* r = window;
  int64_t ccd = r->ccd, optic = r->lens;

  /* every range check is written so that NaN fails it */
  if(!isfinite(r->ppi) ||
     !isfinite(r->x) ||
     !isfinite(r->y) ||
     !isfinite(r->w) ||
     !isfinite(r->h)) {
    sc_say(message, SC_MESSAGE_ERROR, "crop: non-finite window\n");
    return -1;
  }
  if(!(r->ppi >= MIN_CROP_PPI && r->ppi <= MAX_CROP_PPI)) {
    sc_say(message, SC_MESSAGE_ERROR, "crop: ppi 525..6300\n");
    return -1;
  }
  /* the preview covers 0.92..33.14 mm across and ~232 mm along; crops
   * stay within the holder's crop limits, 32 x 231 mm */
  if(!(r->x >= 0 &&
       r->w > 0 &&
       r->x + r->w <= SC_CROP_X_MAX_MM &&
       r->y >= 0 &&
       r->h > 0 &&
       r->y + r->h <= SC_CROP_Y_MAX_MM)) {
    sc_say(message, SC_MESSAGE_ERROR,
           "crop: window outside the holder area FlexColor "
           "scanned (x+w <= 32 mm, y+h <= 231 mm)\n");
    return -1;
  }
  /* bin divides 12; by default the largest that keeps the optical scale
   * ppi x bin within 6300 (the fastest); a smaller one is a lower
   * magnification (ft_plan.h) */
  int32_t bin = sc_crop_bin(r);
  if(bin < 0) {
    sc_say(message, SC_MESSAGE_ERROR,
           "crop: bin %" PRId32
           " not usable at %g ppi (the optics ppi x "
           "bin must be %.0f..%.0f)\n",
           r->bin, r->ppi, FT_SCALE_MIN_PPI, FT_SCALE_MAX_PPI);
    return -1;
  }
  double scale = r->ppi * bin;
  /* the pixels and lines ft crop (ft/run_scan.c crop_scan) will send, rounded
   * as it does */
  long pixels = (long)(r->w / MM_PER_INCH * r->ppi + 0.5);
  long lines = (long)(r->h / MM_PER_INCH * r->ppi + 0.5);
  if(pixels * BYTES_PER_PIXEL > MAX_LINE_BYTES) {
    sc_say(message, SC_MESSAGE_ERROR, "crop: line too long for one ReadExt\n");
    return -1;
  }
  /* a window under half an output pixel would go out as @22 or @26 = 0 */
  if(pixels <= 0) {
    sc_say(message, SC_MESSAGE_ERROR,
           "crop: w %g mm rounds to 0 pixels at %g ppi\n", r->w, r->ppi);
    return -1;
  }
  if(lines <= 0) {
    sc_say(message, SC_MESSAGE_ERROR,
           "crop: h %g mm rounds to 0 lines at %g ppi\n", r->h, r->ppi);
    return -1;
  }
  if(ccd < 0) {
    if(ft_find_optics_positions(lens, scale, &ccd, &optic)) {
      sc_say(message, SC_MESSAGE_ERROR,
             "crop: %g ppi x bin %" PRId32
             " = optical scale %.0f; "
             "focus is known for %.0f..%.0f (or give -p)\n",
             r->ppi, bin, scale, FT_SCALE_MIN_PPI, FT_SCALE_MAX_PPI);
      return -1;
    }
    ccd += r->focus_offset;
    if(r->ccd_only == false) optic += r->focus_offset;
  }
  if(sc_are_positions_ok(ccd, optic, message) == false) return -1;
  /* mm across are measured at the 6000 scale; other scales magnify
   * about the optical axis */
  double cx = ft_get_ccd_pixel_from_mm(r->x, scale);
  if(!(cx >= FT_CCD_FIRST_PIXEL && cx + r->w / MM_PER_INCH * scale <=
                                     FT_CCD_FIRST_PIXEL + FT_CCD_PIXEL_COUNT)) {
    sc_say(message, SC_MESSAGE_ERROR,
           "crop: window runs off the CCD at this scale\n");
    return -1;
  }
  *ccd_out = ccd;
  *lens_out = optic;
  return 0;
}
