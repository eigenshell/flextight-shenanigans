/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FT_SCAN_REQUEST_H
#define FT_SCAN_REQUEST_H

#include <stdint.h>

#include "ft_focus.h"
#include "ft_holder.h"
#include "ft_job.h"
#include "ft_text.h"

#define FT_CROP_REACH_ROUNDING_INSET_MM 0.01
#define FT_FOCUS_BAND_REACH_MARGIN_MM 0.3
#define FT_FOCUS_BAND_MIN_WIDTH_MM 2.0

typedef struct {
  double ppi, x_mm, y_mm, w_mm, h_mm;
  int bin_or_0_fastest;
  long ccd, optic, focus_offset;
  int is_offset_on_ccd_only;
  long keep;
  uint32_t hold;
  const char* out;
} ft_crop_request;

int ft_make_scan_request(const ft_job* job, const ft_holder* holder, int scan,
                         int32_t ccd_centre_pixel, ft_crop_request* request);
bool ft_say_frame_cut_by_the_ccd(const ft_job_frame* frame,
                                 const ft_holder* holder,
                                 int32_t ccd_centre_pixel,
                                 ft_text_buffer* said);
int ft_get_scan_todo(const ft_job* job, int scan);
long ft_get_scan_focus_step(const ft_lens* lens, double scale_ppi, int bin);
long ft_get_single_pass_focus_step(const ft_lens* lens, double scale_ppi,
                                   int bin);

#endif
