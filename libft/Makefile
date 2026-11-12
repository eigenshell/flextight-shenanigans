# SPDX-License-Identifier: GPL-2.0-or-later
CC ?= cc
CFLAGS ?= -std=c99 -O2 -Wall -Wextra -Wpedantic
LIBFT = .
include libft.mk
# a caller's CFLAGS=... (the sanitize job) must not drop the include dirs;
# -I. keeps "test/ftest.h" working
override CFLAGS += $(LIBFT_INC) -I.
CORE = core/ft.c core/ft_endian.c core/ft_geom.c core/ft_holder.c core/ft_focus.c \
  core/ft_focus_io.c core/ft_plan.c core/ft_preview.c core/ft_maint.c core/ft_upload.c \
  core/ft_progress.c core/ft_image.c core/ft_detect.c core/ft_job.c core/ft_job_io.c \
  core/ft_text.c core/ft_stats.c
CODEC = codec/ft_zip.c codec/ft_png.c codec/ft_tiff_ifd.c codec/ft_tiff.c codec/ft_dng.c \
  codec/ft_dng_io.c codec/ft_jpeg.c codec/ft_jpeg_io.c codec/ft_icc.c codec/ft_output.c codec/ft_out.c
SCIENCE = science/ft_calib.c science/ft_stream.c science/ft_stream_detect.c science/ft_develop.c \
  science/ft_curve.c science/ft_density.c science/ft_render.c science/ft_render_auto.c \
  science/ft_resize.c science/ft_atrous.c science/ft_noise_model.c science/ft_nr.c \
  science/ft_sharpen.c science/ft_look.c science/ft_print.c science/ft_pm_classic.c \
  science/ft_pm_stock.c science/ft_pm_frontier.c science/ft_pm_lut3d.c science/ft_emulsion.c \
  science/ft_print_file.c science/ft_sharpness.c
PLAN = plan/ft_dplan.c plan/ft_dmax.c plan/ft_share.c plan/ft_share_cut.c \
  plan/ft_share_cut_io.c plan/ft_share_print.c plan/ft_detail.c plan/ft_job_window.c \
  plan/ft_detail_job.c plan/ft_share_job.c
SRC = $(CORE) $(CODEC) $(SCIENCE) $(PLAN)
OBJ = $(SRC:.c=.o)
ARCHIVES = libft.a libft_core.a libft_codec.a libft_science.a libft_plan.a
TESTS = test/test_ft test/test_geom test/test_focus test/test_calib test/test_job test/test_png test/test_detect test/test_preview test/test_plan test/test_dmax test/test_maint test/test_upload test/test_develop test/test_curve test/test_render test/test_render_auto test/test_tiff test/test_density test/test_stream test/test_dplan test/test_detail test/test_share test/test_share_cut test/test_dng test/test_output test/test_icc test/test_resize test/test_jpeg test/test_icc_linear test/test_atrous test/test_noise_model test/test_nr test/test_sharpen test/test_look test/test_print test/test_frontier test/test_lut3d test/test_emulsion test/test_print_file test/test_progress test/test_jpeg_ref test/test_zip test/test_share_print test/test_stream_detect test/test_ring test/test_job_window test/test_detail_job test/test_share_job test/test_sharpness test/test_version test/test_text test/test_stats
# the render core, the 2b encoders, the share planner, the output colour
# units, the NR / sharpen units, looks and the print chain also build for
# the browser (WASM): libm and mem* only
PURE = science/ft_curve.o science/ft_render.o science/ft_render_auto.o \
       science/ft_density.o plan/ft_dplan.o core/ft_plan.o plan/ft_dmax.o \
       core/ft_geom.o plan/ft_share.o codec/ft_output.o codec/ft_icc.o \
       science/ft_resize.o science/ft_atrous.o science/ft_noise_model.o \
       science/ft_nr.o science/ft_sharpen.o science/ft_look.o \
       science/ft_print.o science/ft_pm_classic.o science/ft_pm_stock.o \
       science/ft_pm_frontier.o science/ft_pm_lut3d.o science/ft_emulsion.o \
       science/ft_print_file.o core/ft_endian.o core/ft_text.o core/ft_stats.o
# lcms2 is a test oracle only: libft itself never links it
LCMS_LIBS ?= $(shell pkg-config --libs lcms2 2>/dev/null || echo -llcms2)
# libjpeg-turbo is a test oracle only (test_jpeg, test_jpeg_ref): libft's
# own encoder (ft_jpeg.c) writes the same bytes
JPEG_LIBS ?= $(shell pkg-config --libs libjpeg 2>/dev/null || echo -ljpeg)

all: $(ARCHIVES)

libft.a: $(OBJ)
	$(AR) rcs $@ $(OBJ)
libft_core.a: $(CORE:.c=.o)
	$(AR) rcs $@ $^
libft_codec.a: $(CODEC:.c=.o)
	$(AR) rcs $@ $^
libft_science.a: $(SCIENCE:.c=.o)
	$(AR) rcs $@ $^
libft_plan.a: $(PLAN:.c=.o)
	$(AR) rcs $@ $^

%.o: %.c $(LIBFT_H)
	$(CC) $(CFLAGS) -c -o $@ $<

test/test_detect: test/test_detect.c test/synth.c test/synth.h test/ftest.h libft.a
	$(CC) $(CFLAGS) -o $@ test/test_detect.c test/synth.c libft.a -lm

# libtiff reads the tiled writer's files back (tests only, an independent
# reader); libft itself never links it
test/test_tiff: test/test_tiff.c test/ftest.h libft.a
	$(CC) $(CFLAGS) $$(pkg-config --cflags libtiff-4) -o $@ test/test_tiff.c libft.a $$(pkg-config --libs libtiff-4) -lm

test/test_detail: test/test_detail.c test/synth.c test/synth.h test/ftest.h libft.a
	$(CC) $(CFLAGS) $$(pkg-config --cflags libtiff-4) -o $@ test/test_detail.c test/synth.c libft.a $$(pkg-config --libs libtiff-4) -lm

test/test_stream_detect: test/test_stream_detect.c test/synth.c test/synth.h test/ftest.h libft.a
	$(CC) $(CFLAGS) -o $@ test/test_stream_detect.c test/synth.c libft.a -lm

test/test_sharpness: test/test_sharpness.c test/synth.c test/synth.h test/ftest.h libft.a
	$(CC) $(CFLAGS) -o $@ test/test_sharpness.c test/synth.c libft.a -lm

test/test_share_cut: test/test_share_cut.c test/synth.c test/synth.h test/ftest.h libft.a
	$(CC) $(CFLAGS) -o $@ test/test_share_cut.c test/synth.c libft.a -lm

# the ring between the scanner and the pass worker (host/: ft and ftdev
# compile ring.c and worker.c themselves)
test/test_ring: test/test_ring.c host/ring.c host/ring.h test/ftest.h
	$(CC) $(CFLAGS) -o $@ test/test_ring.c host/ring.c -pthread

test/window_dump: test/window_dump.c test/synth.c test/synth.h libft.a
	$(CC) $(CFLAGS) -o $@ test/window_dump.c test/synth.c libft.a -lm

# the fake scanner's preview image (ftio/test/ftio_fake.c, FTIO_FAKE_IMAGE)
test/strip_raw: test/strip_raw.c test/synth.c test/synth.h libft.a
	$(CC) $(CFLAGS) -o $@ test/strip_raw.c test/synth.c libft.a -lm

test/test_icc: test/test_icc.c test/ftest.h libft.a
	$(CC) $(CFLAGS) -o $@ test/test_icc.c libft.a $(LCMS_LIBS) -lm

test/test_icc_linear: test/test_icc_linear.c test/ftest.h libft.a
	$(CC) $(CFLAGS) -o $@ test/test_icc_linear.c libft.a $(LCMS_LIBS) -lm

test/test_jpeg test/test_jpeg_ref: test/%: test/%.c test/ftest.h libft.a
	$(CC) $(CFLAGS) -o $@ $< libft.a $(JPEG_LIBS) -lm

test/%: test/%.c test/ftest.h libft.a
	$(CC) $(CFLAGS) -o $@ $< libft.a -lm

# the check must pass the render core and catch an allocating object
purity: $(PURE) core/ft_image.o
	@sh test/purity.sh $(PURE)
	@sh test/purity.sh core/ft_image.o >/dev/null; test $$? -eq 1 || \
	    { echo "purity: the check did not reject calloc in ft_image.o"; exit 1; }

# the suites alone; sanitizer builds skip purity (it sees their runtime)
# every suite built, none run (CI's warnings-checked build)
tests: $(TESTS)

check: $(TESTS)
	@for t in $(TESTS); do ./$$t || exit 1; done

# a file includes only its own component or a lower one (test/layering.sh)
layering:
	@sh test/layering.sh

test: check purity purity-web layering

clean:
	rm -f $(OBJ) $(ARCHIVES) $(TESTS) test/png_dump test/window_dump test/strip_raw test/web/*.o

# the emulsions' 3D tables (libft/emulsions/README.md): needs Python 3;
# the generated header is committed
luts:
	python3 ../tools/cube2c.py emulsions science/ft_emulsion_luts.h

# the browser tier (WASM with a libc): heap and formatting into buffers
# are fine; file and stream I/O, threads and processes are not
WEB = $(PURE) core/ft_image.o core/ft_job.o core/ft_focus.o core/ft_holder.o \
      core/ft_progress.o codec/ft_jpeg.o codec/ft_zip.o plan/ft_share_cut.o \
      codec/ft_dng.o science/ft_calib.o science/ft_develop.o core/ft_detect.o \
      core/ft_preview.o plan/ft_share_print.o science/ft_stream_detect.o \
      plan/ft_job_window.o plan/ft_detail_job.o plan/ft_share_job.o \
      science/ft_sharpness.o
test/web/%.o: test/web/%.c
	$(CC) $(CFLAGS) -c -o $@ $<

purity-web: $(WEB) test/web/web_good.o test/web/web_bad.o
	@sh test/purity_web.sh $(WEB) test/web/web_good.o
	@sh test/purity_web.sh test/web/web_bad.o >/dev/null; test $$? -eq 1 || \
	    { echo "purity-web: the check did not reject fopen"; exit 1; }

.PHONY: all tests check test layering clean purity purity-web luts
