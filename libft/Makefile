# SPDX-License-Identifier: GPL-2.0-or-later
CC ?= cc
.DEFAULT_GOAL := all
LIBFT = .
include libft.mk
PLAIN_CFLAGS = -std=c99 -O2 -Wall -Wextra -Wpedantic $(LIBFT_STACK_FRAME_LIMIT)
CFLAGS ?= $(PLAIN_CFLAGS)
INC = $(LIBFT_INC) -I.
UNIT_CFLAGS = $(INC)
include sources.mk
include ../mk/archive.mk
include ../mk/objects.mk
include ../mk/once.mk
SRC = $(CORE) $(CODEC) $(SCIENCE) $(PLAN)
OBJ = $(SRC:.c=.o)
ARCHIVES = $(OUT)libft.a $(OUT)libft_scanner.a
TESTS = test/test_ft test/test_line_period test/test_scan_time test/test_geom test/test_focus test/test_faulty_pixels test/test_faulty_list test/test_dark_history test/test_calib test/test_job test/test_preview test/test_plan test/test_dmax test/test_exposure test/test_dmax_cal test/test_white_check test/test_upload test/test_bus_watchdog test/test_develop test/test_render test/test_render_auto test/test_stream test/test_scan_plan test/test_scan_cut test/test_output test/test_icc test/test_resize test/test_jpeg test/test_jpeg_stream test/test_atrous test/test_noise_model test/test_nr test/test_print test/test_tone test/test_frontier test/test_finish test/test_paper test/test_emulsion test/test_print_file test/test_progress test/test_jpeg_ref test/test_frame_print test/test_stream_detect test/test_scan_request test/test_sharpness test/test_version test/test_text test/test_stats test/test_focus_probe test/test_focus_sweep test/test_grain test/test_companding test/test_holder_code test/test_flatfield test/test_dng_stream test/test_dng_reference test/test_microcode test/test_nr_stream test/test_motor_positions test/test_holder
TEST_ORACLE_LCMS_LIBS ?= $(shell pkg-config --libs lcms2 2>/dev/null || echo -llcms2)
TEST_ORACLE_JPEG_LIBS ?= $(shell pkg-config --libs libjpeg 2>/dev/null || echo -ljpeg)

all: $(ARCHIVES)

$(OUT)libft.a: $(addprefix $(OUT),$(OBJ))
	$(archive_from_prerequisites)

$(OUT)libft_scanner.a: $(addprefix $(OUT),$(SCANNER))
	$(archive_from_prerequisites)

ON_A_SYNTHETIC_STRIP = test/test_stream_detect test/test_sharpness \
	test/window_dump test/strip_raw
$(addprefix $(OUT),$(ON_A_SYNTHETIC_STRIP)): test/synth.o
$(OUT)test/test_icc: ORACLE_LIBS = $(TEST_ORACLE_LCMS_LIBS)
$(OUT)test/test_jpeg $(OUT)test/test_jpeg_ref: \
	ORACLE_LIBS = $(TEST_ORACLE_JPEG_LIBS)

LIBFT_FUZZ = test/fuzz_dng test/fuzz_calib
FUZZ_REQUIRE = test/fuzz_require.h
$(addprefix $(OUT),$(LIBFT_FUZZ)): $(OUT)test/fuzz_replay.o
$(OUT)test/fuzz_%.o: UNIT_CFLAGS = $(INC) -Itest

$(OUT)test/%: $(OUT)test/%.o $(OUT)test/holders_from_repo.o $(OUT)libft.a
	$(link_prerequisites) $(ORACLE_LIBS) -lm

FUZZ_CC = clang
FUZZ_CFLAGS = -std=c99 -O1 -g -fno-omit-frame-pointer \
	-fsanitize=fuzzer,address,undefined -fno-sanitize-recover=all
FUZZ_SECONDS ?= 60
FUZZ_BUILD = build/fuzz

$(LIBFT_FUZZ:%=$(FUZZ_BUILD)/%): $(FUZZ_BUILD)/%: %.c $(FUZZ_REQUIRE) \
	$(CORE) $(CODEC) $(SCIENCE) $(PLAN)
	@mkdir -p $(@D)
	$(FUZZ_CC) $(FUZZ_CFLAGS) $(INC) -Itest -o $@ $< \
	    $(CORE) $(CODEC) $(SCIENCE) $(PLAN) -lm

FUZZ_ONLY ?= $(LIBFT_FUZZ)
fuzz: $(FUZZ_ONLY:%=$(FUZZ_BUILD)/%)
	@for f in $(FUZZ_ONLY); do \
	  name=$$(basename $$f); corpus=$(FUZZ_BUILD)/corpus/$$name; \
	  mkdir -p $$corpus; \
	  for seed in $$(dirname $$f)/seeds/$$name/*.hex; do \
	    xxd -r -p $$seed > $$corpus/$$(basename $$seed .hex); \
	  done; \
	  $(FUZZ_BUILD)/$$f -max_total_time=$(FUZZ_SECONDS) \
	    -artifact_prefix=$(FUZZ_BUILD)/$$name- $$corpus || exit 1; \
	done

fuzz-replay: $(addprefix $(OUT),$(LIBFT_FUZZ))
	@for f in $(LIBFT_FUZZ); do \
	  $(ONCE) ./$(OUT)$$f test/seeds/$$(basename $$f) || exit 1; \
	done

purity: $(PURE) core/ft_image.o
	@sh test/purity.sh $(PURE)
	@sh test/purity.sh core/ft_image.o >/dev/null; \
	test $$? -eq 1 || \
	    { echo "purity: the check did not reject calloc in ft_image.o"; exit 1; }

tests: $(addprefix $(OUT),$(TESTS))

check: $(TESTS:%=run-%)

$(TESTS:%=run-%): run-%: $(OUT)%
	@$(ONCE) ./$<

layering:
	@sh test/layering.sh

prefix: $(OBJ) test/prefix/prefix_bad.o
	@sh test/prefix.sh 'ft_|FT_' $(OBJ)
	@out=$$(sh test/prefix.sh 'ft_|FT_' test/prefix/prefix_bad.o); \
	test $$? -eq 1 && echo "$$out" | grep -q unprefixed_counter && \
	  ! echo "$$out" | grep -q ft_prefixed_counter || \
	  { echo "prefix: the check did not reject unprefixed_counter alone"; exit 1; }

test: check purity purity-web purity-scanner layering prefix compiled-only-on-the-heap fuzz-replay

BAD_SAMPLES = test/prefix/prefix_bad.o test/web/web_good.o test/web/web_bad.o \
	test/scanner/scanner_bad.o
PROGRAMS = $(TESTS) $(LIBFT_FUZZ) test/window_dump test/strip_raw \
	test/stream_dump test/companding_gen
BUILT_OBJ = $(OBJ) $(PROGRAMS:=.o) $(BAD_SAMPLES) test/synth.o \
	test/holders_from_repo.o test/fuzz_replay.o
clean:
	rm -rf build
	rm -f $(BUILT_OBJ) $(BUILT_OBJ:.o=.d) libft.a libft_scanner.a $(PROGRAMS)

companding: $(OUT)test/companding_gen
	./$(OUT)test/companding_gen > core/ft_companding_table.h.new
	mv core/ft_companding_table.h.new core/ft_companding_table.h

$(OUT)test/companding_gen: $(OUT)test/companding_gen.o
	$(link_prerequisites) -lm

purity-web: $(WEB) test/web/web_good.o test/web/web_bad.o
	@sh test/purity_web.sh $(WEB) test/web/web_good.o
	@sh test/purity_web.sh test/web/web_bad.o >/dev/null; \
	test $$? -eq 1 || \
	    { echo "purity-web: the check did not reject fopen"; exit 1; }

SCANNER_NOT_CORE = $(filter-out $(CORE:.c=.o),$(SCANNER))
SCANNER_BAD = malloc calloc realloc free fopen fprintf sscanf time exit \
  vsnprintf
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

COMPILED_TYPES = ft_render ft_print_render ft_output
compiled-only-on-the-heap:
	@$(CC) $(PLAIN_CFLAGS) $(INC) -DCOMPILED_TYPE=ft_recipe -fsyntax-only \
	    test/heap/on_the_stack.c || \
	    { echo "$@: the check does not compile a small type"; exit 1; }
	@for type in $(COMPILED_TYPES); do \
	    $(CC) $(PLAIN_CFLAGS) $(INC) -DCOMPILED_TYPE=$$type -fsyntax-only \
	        test/heap/on_the_stack.c 2>/dev/null && \
	    { echo "$@: $$type compiles on the stack"; exit 1; }; \
	done; \
	echo "$@: $(COMPILED_TYPES) come only from ft_new_*"

.PHONY: prefix fuzz fuzz-replay all tests check $(TESTS:%=run-%) test layering clean purity purity-web purity-scanner companding compiled-only-on-the-heap

-include $(sort $(BUILT_OBJ:.o=.d) $(addprefix $(OUT),$(BUILT_OBJ:.o=.d)))
