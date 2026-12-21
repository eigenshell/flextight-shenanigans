/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ft_scan_time.h"

#include <stdint.h>

#include "ft.h"
#include "ft_line_period.h"
#include "ft_plan.h"
#include "ft_scan_plan.h"

int32_t ft_estimate_frame_seconds(const ft_frame_time_inputs* inputs,
                                  double* seconds, ft_err* error) {
  double scale_ceiling_ppi =
    inputs->holder_or_null != NULL
      ? ft_get_holder_scale_ceiling_ppi(inputs->holder_or_null)
      : FT_SCALE_MAX_PPI;
  if(ft_is_bin_usable(inputs->output_ppi, inputs->bin, scale_ceiling_ppi) ==
     false)
    return ft_fail(error, "scan time: bin %u is not usable at %g ppi",
                   (unsigned)inputs->bin, inputs->output_ppi);
  if(ft_is_positive_and_finite(inputs->along_length_mm) == false)
    return ft_fail(error, "scan time: frame length %g mm",
                   inputs->along_length_mm);
  if(inputs->exposure_x100 < FT_EXPOSURE_STOCK_X100)
    return ft_fail(error, "scan time: exposure x%.2f is below stock",
                   inputs->exposure_x100 / 100.0);
  ft_line_period_setting setting = {inputs->bin, inputs->pixels_per_line};
  uint8_t line_period_byte = FT_LINE_PERIOD_BYTE_STOCK;
  if(ft_find_line_period_byte_for_exposure(inputs->exposure_x100, setting,
                                           &line_period_byte) != 0)
    return ft_fail(error,
                   "scan time: exposure x%.2f is out of reach at %u pixels a "
                   "line",
                   inputs->exposure_x100 / 100.0,
                   (unsigned)inputs->pixels_per_line);
  uint32_t stretch_x10000 =
    ft_get_line_period_stretch_x10000(line_period_byte, setting);
  *seconds =
    inputs->focus_crop_count * FT_SCAN_FOCUS_CROP_SECONDS +
    ft_estimate_stretched_scan_seconds(inputs->output_ppi, inputs->bin,
                                       inputs->along_length_mm, stretch_x10000);
  return 0;
}
