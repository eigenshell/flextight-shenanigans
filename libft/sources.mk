# SPDX-License-Identifier: GPL-2.0-or-later
CORE = core/ft.c core/ft_endian.c core/ft_geom.c core/ft_holder.c \
  core/ft_focus.c core/ft_focus_text.c core/ft_focus_io.c core/ft_plan.c \
  core/ft_preview.c core/ft_upload.c core/ft_progress.c \
  core/ft_image.c core/ft_job.c core/ft_text.c core/ft_stats.c \
  core/ft_focusmap.c core/ft_edgeband.c core/ft_companding.c \
  core/ft_holder_code.c core/ft_sha256.c core/ft_microcode.c \
  core/ft_bus_watchdog.c \
  core/ft_label.c core/ft_format.c core/ft_decimal.c core/ft_stream_io.c \
  core/ft_line_period.c core/ft_motor_positions.c \
  core/ft_motor_positions_page.c core/ft_scanner_mark.c
CODEC = codec/ft_dng.c codec/ft_dng_stream.c codec/ft_jpeg.c codec/ft_jpeg_blocks_cpu.c codec/ft_icc.c \
  codec/ft_output.c codec/ft_output_heap.c
SCIENCE = science/ft_faulty_pixels.c science/ft_faulty_list.c science/ft_dark_history.c science/ft_calib.c science/ft_stream.c \
  science/ft_stream_detect.c science/ft_develop.c \
  science/ft_render.c science/ft_render_auto.c \
  science/ft_resize.c science/ft_atrous.c science/ft_noise_model.c science/ft_nr.c science/ft_nr_cpu.c science/ft_nr_stream.c \
  science/ft_print.c science/ft_tone.c science/ft_pm_classic.c \
  science/ft_pm_stock.c science/ft_pm_frontier.c science/ft_pm_finish.c science/ft_paper.c science/ft_emulsion.c \
  science/ft_print_file.c science/ft_sharpness.c \
  science/ft_dmax_cal.c science/ft_white_check.c science/ft_dmax_text.c science/ft_flatfield.c \
  science/ft_print_heap.c
PLAN = plan/ft_dmax.c plan/ft_exposure.c plan/ft_scan_plan.c plan/ft_scan_cut.c \
  plan/ft_frame_print.c plan/ft_scan_request.c plan/ft_focus_probe.c plan/ft_focus_sweep.c \
  plan/ft_scan_time.c

PURE = core/ft.o core/ft_format.o core/ft_decimal.o \
       science/ft_render.o science/ft_render_auto.o \
       core/ft_plan.o plan/ft_dmax.o plan/ft_exposure.o \
       core/ft_geom.o plan/ft_scan_plan.o codec/ft_output.o codec/ft_icc.o codec/ft_jpeg_blocks_cpu.o \
       science/ft_resize.o science/ft_atrous.o science/ft_noise_model.o \
       science/ft_nr.o science/ft_nr_cpu.o science/ft_nr_stream.o \
       science/ft_print.o science/ft_tone.o science/ft_pm_classic.o science/ft_pm_stock.o \
       science/ft_pm_frontier.o science/ft_pm_finish.o science/ft_paper.o science/ft_emulsion.o \
       science/ft_print_file.o core/ft_endian.o core/ft_text.o core/ft_stats.o \
       science/ft_dmax_cal.o science/ft_white_check.o core/ft_companding.o core/ft_sha256.o \
       core/ft_microcode.o plan/ft_focus_probe.o core/ft_label.o \
       core/ft_bus_watchdog.o core/ft_line_period.o plan/ft_scan_time.o \
       core/ft_focus.o core/ft_holder.o

SCANNER = core/ft.o core/ft_endian.o core/ft_focus.o core/ft_geom.o \
          core/ft_plan.o core/ft_preview.o core/ft_upload.o \
          core/ft_focusmap.o core/ft_companding.o core/ft_holder_code.o \
          core/ft_holder.o core/ft_sha256.o core/ft_microcode.o \
          core/ft_bus_watchdog.o \
          core/ft_label.o core/ft_format.o core/ft_decimal.o \
          core/ft_line_period.o core/ft_scanner_mark.o \
          core/ft_motor_positions_page.o

WEB = $(PURE) core/ft_image.o core/ft_job.o \
      core/ft_focus_text.o core/ft_progress.o \
      codec/ft_jpeg.o plan/ft_scan_cut.o codec/ft_dng.o \
      science/ft_faulty_pixels.o science/ft_faulty_list.o science/ft_dark_history.o science/ft_calib.o science/ft_develop.o \
      core/ft_preview.o plan/ft_frame_print.o science/ft_stream_detect.o \
      plan/ft_scan_request.o plan/ft_focus_sweep.o \
      science/ft_sharpness.o core/ft_focusmap.o \
      core/ft_edgeband.o science/ft_dmax_text.o science/ft_flatfield.o \
      codec/ft_dng_stream.o core/ft_holder_code.o codec/ft_output_heap.o \
      science/ft_print_heap.o core/ft_motor_positions.o \
      core/ft_scanner_mark.o
