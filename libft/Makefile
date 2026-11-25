# SPDX-License-Identifier: GPL-2.0-or-later
CC ?= cc
CFLAGS ?= -std=c99 -O2 -Wall -Wextra -Wpedantic
LIBFT = .
include libft.mk
# a caller's CFLAGS=... (the sanitize job) must not drop the include dirs;
# -I. keeps "test/ftest.h" working
override CFLAGS += $(LIBFT_INC) -I.
# CORE, CODEC, SCIENCE, PLAN (the sources) and PURE, WEB, SCANNER (the
# object groups the purity checks read)
include sources.mk
SRC = $(CORE) $(CODEC) $(SCIENCE) $(PLAN)
OBJ = $(SRC:.c=.o)
ARCHIVES = libft.a libft_core.a libft_codec.a libft_science.a libft_plan.a \
  libft_scanner.a
TESTS = test/test_ft test/test_geom test/test_focus test/test_calib test/test_job test/test_png test/test_detect test/test_preview test/test_plan test/test_dmax test/test_dmax_cal test/test_maint test/test_upload test/test_develop test/test_curve test/test_render test/test_render_auto test/test_tiff test/test_density test/test_stream test/test_dplan test/test_detail test/test_share test/test_share_cut test/test_dng test/test_output test/test_icc test/test_resize test/test_jpeg test/test_jpeg_stream test/test_icc_linear test/test_atrous test/test_noise_model test/test_nr test/test_sharpen test/test_look test/test_print test/test_frontier test/test_lut3d test/test_finish test/test_paper test/test_emulsion test/test_print_file test/test_progress test/test_jpeg_ref test/test_zip test/test_share_print test/test_stream_detect test/test_ring test/test_job_window test/test_detail_job test/test_share_job test/test_sharpness test/test_version test/test_text test/test_stats test/test_focusmap test/test_focus_check test/test_focus_search test/test_grain test/test_edgeband test/test_companding test/test_holder_code test/test_flatfield test/test_dng_stream test/test_dng_reference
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
# the scanner tier, what Sancho links (sources.mk SCANNER). Removed
# first: ar would keep a member that has left the list, and Sancho's
# check-core would then still find its symbols.
libft_scanner.a: $(SCANNER)
	rm -f $@
	$(AR) rcs $@ $^

# -MMD writes foo.d beside foo.o: the headers foo.c included, as make
# rules (read back at the end of this file). -MP adds an empty rule per
# header, so deleting a header does not break the build.
DEPFLAGS = -MMD -MP
%.o: %.c
	$(CC) $(CFLAGS) $(DEPFLAGS) -c -o $@ $<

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

# one run target per suite: make -j runs them side by side
check: $(TESTS:%=run-%)

$(TESTS:%=run-%): run-%: %
	@./$<

# a file includes only its own component or a lower one (test/layering.sh)
layering:
	@sh test/layering.sh

test: check purity purity-web purity-scanner layering

clean:
	rm -f $(OBJ) $(OBJ:.o=.d) $(ARCHIVES) $(TESTS) test/png_dump test/window_dump test/strip_raw test/stream_dump test/companding_gen test/web/*.o \
	    test/scanner/*.o

# the emulsions' 3D tables (libft/emulsions/README.md): needs Python 3;
# the generated header is committed
luts:
	python3 ../tools/cube2c.py emulsions science/ft_emulsion_luts.h

# the sqrt1 tables (core/ft_companding_table.h, ft_companding.h): made
# by test/companding_gen; the generated header is committed. Run after
# changing the generator.
companding: test/companding_gen
	./test/companding_gen > core/ft_companding_table.h.new
	mv core/ft_companding_table.h.new core/ft_companding_table.h

test/companding_gen: test/companding_gen.c core/ft_companding.h
	$(CC) $(CFLAGS) -o $@ test/companding_gen.c -lm

test/web/%.o: test/web/%.c
	$(CC) $(CFLAGS) -c -o $@ $<

purity-web: $(WEB) test/web/web_good.o test/web/web_bad.o
	@sh test/purity_web.sh $(WEB) test/web/web_good.o
	@sh test/purity_web.sh test/web/web_bad.o >/dev/null; test $$? -eq 1 || \
	    { echo "purity-web: the check did not reject fopen"; exit 1; }

# the scanner tier (test/purity_scanner.sh): core units only, and none
# allocates, touches a file or stdio, reads the clock or exits. The check
# must also reject each of those in a sample object, and vsnprintf there
# (only ft.o may call it).
SCANNER_NOT_CORE = $(filter-out $(CORE:.c=.o),$(SCANNER))
SCANNER_BAD = malloc calloc realloc free fopen fprintf sscanf time exit \
  vsnprintf
test/scanner/%.o: test/scanner/%.c
	$(CC) $(CFLAGS) -c -o $@ $<

purity-scanner: $(SCANNER) test/scanner/scanner_bad.o
	@test -z "$(SCANNER_NOT_CORE)" || \
	    { echo "purity-scanner: not core units: $(SCANNER_NOT_CORE)"; exit 1; }
	@sh test/purity_scanner.sh $(SCANNER)
	@out=$$(sh test/purity_scanner.sh test/scanner/scanner_bad.o); \
	test $$? -eq 1 || \
	    { echo "purity-scanner: the check passed scanner_bad.o"; exit 1; }; \
	for symbol in $(SCANNER_BAD); do \
	    echo "$$out" | grep -Eq "[ _]$${symbol}(_chk)?( |$$)" || \
	    { echo "purity-scanner: the check did not reject $$symbol"; exit 1; }; \
	done

.PHONY: all tests check $(TESTS:%=run-%) test layering clean purity purity-web purity-scanner luts companding

# the header dependencies -MMD wrote (none yet on a first build: then
# every object is missing and gets built anyway)
-include $(OBJ:.o=.d)
