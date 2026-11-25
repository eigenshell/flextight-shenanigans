# SPDX-License-Identifier: GPL-2.0-or-later
# libft's units, the one list. Paths are relative to libft/; a consumer
# in another directory adds its own prefix (quixote/engine/Makefile).
# Only variables here, no rules: an including Makefile keeps its own
# default target.

# the components, lowest layer first (libft.mk has their -I flags)
CORE = core/ft.c core/ft_endian.c core/ft_geom.c core/ft_holder.c \
  core/ft_focus.c core/ft_focus_text.c core/ft_focus_io.c core/ft_plan.c \
  core/ft_preview.c core/ft_maint.c core/ft_upload.c core/ft_progress.c \
  core/ft_image.c core/ft_job.c core/ft_job_io.c core/ft_text.c core/ft_stats.c \
  core/ft_focusmap.c core/ft_edgeband.c core/ft_companding.c \
  core/ft_holder_code.c
CODEC = codec/ft_zip.c codec/ft_png.c codec/ft_tiff_ifd.c codec/ft_tiff.c codec/ft_dng.c \
  codec/ft_dng_io.c codec/ft_dng_stream.c codec/ft_jpeg.c codec/ft_jpeg_io.c codec/ft_icc.c codec/ft_output.c codec/ft_out.c
SCIENCE = science/ft_calib.c science/ft_detect.c science/ft_stream.c \
  science/ft_stream_detect.c science/ft_develop.c science/ft_curve.c \
  science/ft_density.c science/ft_render.c science/ft_render_auto.c \
  science/ft_resize.c science/ft_atrous.c science/ft_noise_model.c science/ft_nr.c \
  science/ft_sharpen.c science/ft_look.c science/ft_print.c science/ft_pm_classic.c \
  science/ft_pm_stock.c science/ft_pm_frontier.c science/ft_pm_lut3d.c science/ft_pm_finish.c science/ft_paper.c science/ft_emulsion.c \
  science/ft_print_file.c science/ft_sharpness.c science/ft_focus_check.c \
  science/ft_dmax_cal.c science/ft_dmax_text.c science/ft_flatfield.c
PLAN = plan/ft_dplan.c plan/ft_dmax.c plan/ft_share.c plan/ft_share_cut.c \
  plan/ft_share_cut_io.c plan/ft_share_print.c plan/ft_detail.c plan/ft_job_window.c \
  plan/ft_detail_job.c plan/ft_share_job.c plan/ft_focus_search.c

# the render core, the 2b encoders, the share planner, the output colour
# units, the NR / sharpen units, looks and the print chain also build for
# the browser (WASM): libm and mem* only (test/purity.sh)
PURE = science/ft_curve.o science/ft_render.o science/ft_render_auto.o \
       science/ft_density.o plan/ft_dplan.o core/ft_plan.o plan/ft_dmax.o \
       core/ft_geom.o plan/ft_share.o codec/ft_output.o codec/ft_icc.o \
       science/ft_resize.o science/ft_atrous.o science/ft_noise_model.o \
       science/ft_nr.o science/ft_sharpen.o science/ft_look.o \
       science/ft_print.o science/ft_pm_classic.o science/ft_pm_stock.o \
       science/ft_pm_frontier.o science/ft_pm_lut3d.o science/ft_pm_finish.o science/ft_paper.o science/ft_emulsion.o \
       science/ft_print_file.o core/ft_endian.o core/ft_text.o core/ft_stats.o \
       science/ft_dmax_cal.o core/ft_companding.o plan/ft_focus_search.o

# the scanner tier: the core units Sancho links, which will run on the
# scanner's RP2350 (no heap to speak of, no file system). Derived from a
# link map of libsancho.a against libft; sancho/Makefile's check-core
# keeps Sancho inside it. test/purity_scanner.sh: no heap, files, stdio
# (but ft.o's vsnprintf), clock or exit.
SCANNER = core/ft.o core/ft_endian.o core/ft_focus.o core/ft_geom.o \
          core/ft_maint.o core/ft_plan.o core/ft_preview.o core/ft_upload.o \
          core/ft_focusmap.o core/ft_companding.o core/ft_holder_code.o \
          core/ft_holder.o

# the browser tier (WASM with a libc): heap and formatting into buffers
# are fine; file and stream I/O, threads and processes are not
# (test/purity_web.sh). Quixote's engine links exactly these.
# core/ft.o (ft_fail, which every unit calls) formats with vsnprintf, so
# it is web but not PURE. It comes first: that keeps ftweb.wasm's layout
# as it was when Quixote kept its own list.
WEB = core/ft.o $(PURE) core/ft_image.o core/ft_job.o core/ft_focus.o \
      core/ft_focus_text.o core/ft_holder.o core/ft_progress.o \
      codec/ft_jpeg.o codec/ft_zip.o plan/ft_share_cut.o codec/ft_dng.o \
      science/ft_calib.o science/ft_develop.o science/ft_detect.o \
      core/ft_preview.o plan/ft_share_print.o science/ft_stream_detect.o \
      plan/ft_job_window.o plan/ft_detail_job.o plan/ft_share_job.o \
      science/ft_sharpness.o core/ft_focusmap.o science/ft_focus_check.o \
      core/ft_edgeband.o science/ft_dmax_text.o science/ft_flatfield.o \
      codec/ft_dng_stream.o
