# SPDX-License-Identifier: GPL-2.0-or-later
CC ?= cc
.DEFAULT_GOAL := all
LIBFT = ../../libft
include $(LIBFT)/libft.mk
CFLAGS ?= -std=c99 -O2 -Wall -Wextra -Wpedantic $(LIBFT_STACK_FRAME_LIMIT)

all: ftdev purity-web prefix

include qx_units.mk
include ../../mk/once.mk
QX_SRC = $(addsuffix .c,$(QX_UNITS))
QX_OBJ = $(addsuffix .o,$(QX_UNITS))

HOLDER_FILES = $(sort $(wildcard ../../holders/*.json))
FTDEV_HOLDERS = build/ftdev_holders.c
$(FTDEV_HOLDERS): $(HOLDER_FILES)
	@mkdir -p build
	python3 -c 'import json, os, sys; print("const char FTDEV_HOLDERS[] = %s;" % json.dumps("{" + ",".join(json.dumps(os.path.basename(p)[:-5]) + ":" + open(p).read() for p in sys.argv[1:]) + "}"))' $(HOLDER_FILES) > $@

ftdev: ftdev.c ftweb.c ftweb.h $(QX_SRC) $(FTDEV_HOLDERS) $(LIBFT)/libft.a
	$(CC) $(CFLAGS) $(LIBFT_INC) -o $@ ftdev.c ftweb.c $(QX_SRC) \
	    $(FTDEV_HOLDERS) $(LIBFT)/libft.a -lm

WRITE_HEADER_DEPENDENCY_FILES = -MMD -MP
ftweb.o: ftweb.c
	$(CC) $(CFLAGS) $(WRITE_HEADER_DEPENDENCY_FILES) $(LIBFT_INC) -c -o $@ ftweb.c

qx_%.o: qx_%.c
	$(CC) $(CFLAGS) $(WRITE_HEADER_DEPENDENCY_FILES) $(LIBFT_INC) -c -o $@ $<

prefix: ftweb.o $(QX_OBJ)
	@sh $(LIBFT)/test/prefix.sh 'qx_|ftw_|QX_' ftweb.o $(QX_OBJ)

purity-web: ftweb.o $(QX_OBJ)
	@sh $(LIBFT)/test/purity_web.sh ftweb.o $(QX_OBJ)

QX_TESTS = $(addprefix test/test_,$(QX_UNITS))
HOLDERS_FROM_REPO = $(LIBFT)/test/holders_from_repo.c
test/test_%: test/test_%.c %.o $(QX_OBJ) $(HOLDERS_FROM_REPO) $(LIBFT)/libft.a
	$(CC) $(CFLAGS) $(LIBFT_INC) -I$(LIBFT) -I. -o $@ $< $(QX_OBJ) \
	    $(HOLDERS_FROM_REPO) $(LIBFT)/libft.a -lm

NO_GPU_FOR_NETWORKS = qx_net_gpu_none.o
ON_A_FAKE_GPU = test/test_qx_dust test/test_qx_orient
$(ON_A_FAKE_GPU): test/%: test/%.c $(QX_OBJ) $(LIBFT)/libft.a
	$(CC) $(CFLAGS) $(LIBFT_INC) -I$(LIBFT) -I. -o $@ $< \
	    $(filter-out $(NO_GPU_FOR_NETWORKS),$(QX_OBJ)) $(LIBFT)/libft.a -lm

FTW_TEST = test/test_ftweb
$(FTW_TEST): %: %.c ftweb.o $(QX_OBJ) $(LIBFT)/libft.a
	$(CC) $(CFLAGS) $(LIBFT_INC) -I$(LIBFT) -I. -o $@ $< ftweb.o $(QX_OBJ) \
	    $(LIBFT)/libft.a -lm

QX_FUZZ = test/fuzz_qx_json test/fuzz_qx_scan_record test/fuzz_qx_queue \
	test/fuzz_qx_library_view test/fuzz_qx_plan test/fuzz_qx_log
FUZZ_REPLAY = $(LIBFT)/test/fuzz_replay.c
$(QX_FUZZ): test/%: test/%.c $(FUZZ_REPLAY) $(QX_OBJ) $(LIBFT)/libft.a
	$(CC) $(CFLAGS) $(LIBFT_INC) -I$(LIBFT) -I$(LIBFT)/test -I. -o $@ $< \
	    $(FUZZ_REPLAY) $(QX_OBJ) $(LIBFT)/libft.a -lm

FUZZ_CC = clang
FUZZ_CFLAGS = -std=c99 -O1 -g -fno-omit-frame-pointer \
	-fsanitize=fuzzer,address,undefined -fno-sanitize-recover=all
FUZZ_SECONDS ?= 60
FUZZ_BUILD = build/fuzz
include $(LIBFT)/sources.mk
LIBFT_ALL_SOURCES = $(addprefix $(LIBFT)/,$(CORE) $(CODEC) $(SCIENCE) $(PLAN))

$(QX_FUZZ:%=$(FUZZ_BUILD)/%): $(FUZZ_BUILD)/%: %.c $(QX_SRC)
	@mkdir -p $(@D)
	$(FUZZ_CC) $(FUZZ_CFLAGS) $(LIBFT_INC) -I$(LIBFT) -I$(LIBFT)/test -I. \
	    -o $@ $< $(QX_SRC) $(LIBFT_ALL_SOURCES) -lm

FUZZ_ONLY ?= $(QX_FUZZ)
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

fuzz-replay: $(QX_FUZZ)
	@for f in $(QX_FUZZ); do $(ONCE) ./$$f test/seeds/$$(basename $$f) || exit 1; done

test: $(QX_TESTS) $(FTW_TEST) fuzz-replay
	@for t in $(QX_TESTS) $(FTW_TEST); do $(ONCE) ./$$t || exit 1; done

ifndef LIBFT_BUILT
$(LIBFT)/libft.a: FORCE
	$(MAKE) -C $(LIBFT) libft.a
endif

WASI_SDK ?= $(HOME)/.local/opt/wasi-sdk-34.0-x86_64-linux
WCC = $(WASI_SDK)/bin/clang --target=wasm32-wasip1
WCFLAGS = -std=c99 -O2 -Wall -Wextra -Wpedantic $(LIBFT_STACK_FRAME_LIMIT) \
	-Werror=frame-larger-than $(LIBFT_INC)
WLDFLAGS = -Wl,-z,stack-size=1048576 -Wl,--gc-sections -Wl,--strip-all
WEB_UNIT_NAMES_WITHOUT_DIRECTORY = $(notdir $(basename $(WEB)))
WEB_OBJ = $(addprefix wasm/,$(addsuffix .o,$(WEB_UNIT_NAMES_WITHOUT_DIRECTORY)))
EXPORTS = ftw_new ftw_free ftw_error ftw_out ftw_out_len ftw_out_release ftw_text ftw_fields ftw_dng_head_bytes \
	ftw_version ftw_emulsions ftw_resolutions ftw_holders ftw_holders_load ftw_lens ftw_motor_positions_import ftw_motor_positions_export ftw_dmax_load ftw_dmax_measure ftw_white_check ftw_job_load ftw_plan_load ftw_job_json \
	ftw_plan ftw_job_text ftw_frame_box \
	ftw_frame_add ftw_frame_split ftw_frame_merge ftw_frames_set \
	ftw_frames_redetect \
	ftw_print_load ftw_print_new ftw_print_emulsion ftw_print_paper ftw_print_frame_paper ftw_print_paper_of ftw_print_film ftw_papers ftw_print_get \
	ftw_print_clicks ftw_print_set_tone ftw_print_get_tone ftw_print_rotate ftw_print_rotation \
	ftw_print_set_name ftw_print_text ftw_print_state ftw_alloc \
	ftw_jpeg_begin ftw_jpeg_lines ftw_jpeg_end ftw_jpeg_abort \
	ftw_dng_begin ftw_dng_lines ftw_dng_end ftw_dng_abort \
	ftw_preview_print ftw_preview_px ftw_preview_frame ftw_preview_dust ftw_preview_dusted ftw_live_begin ftw_live_rows ftw_strip_print ftw_strip_print_on_paper_of \
	ftw_preview_dng ftw_preview_load \
	ftw_render_begin ftw_render_measure ftw_render_rows ftw_render_end ftw_render_abort ftw_detail \
	ftw_look_begin ftw_look_lone_dng ftw_look_rows ftw_look_scanned_dng_rows ftw_look_print ftw_look_print_base ftw_look_end \
	ftw_sha256_begin ftw_sha256_update ftw_sha256_end \
	ftw_stream_begin ftw_stream_feed \
	ftw_stream_end ftw_stream_windows ftw_decode_table ftw_dark_offsets \
	ftw_tasks ftw_frame_estimate ftw_scan_keys ftw_probe_add \
	ftw_release __stack_pointer \
	ftw_focusmap_load ftw_focusmap_unknown ftw_focusmap_use \
	ftw_focusmap_peak \
	ftw_region_sharpness \
	ftw_focus_strip_load ftw_focus_strip_put ftw_film_shift ftw_film_shift_forget \
	ftw_focus_calibration \
	ftw_edge_begin ftw_edge_lines ftw_edge_end ftw_edge_join \
	ftw_microcode_check \
	ftw_dark_collect ftw_dark_fold ftw_dark_forget ftw_faulty_state ftw_faulty_change \
	ftw_scan_state ftw_scan_check \
	ftw_job_is_structural ftw_job_changed ftw_job_with_probes \
	ftw_dust_open ftw_dust_begin ftw_dust_rows ftw_dust_end \
	ftw_orient_open ftw_orient_open_stand_in ftw_orient_preview ftw_keymaps ftw_library_state ftw_library_new \
	ftw_view \
	ftw_dng_text ftw_day ftw_edge_said ftw_calibration_said ftw_redetect_said \
	ftw_focusmap_boot ftw_holder_decide_end \
	ftw_microcode_status ftw_microcode_sent \
	ftw_microcode_picked ftw_spool_ends_whole ftw_text_fields \
	ftw_library_view_words ftw_library_view_look ftw_library_view_tiles ftw_library_view_cover \
	ftw_library_view_frame ftw_library_view_editor ftw_library_view_fit \
	ftw_library_view_canvas ftw_library_view_merge ftw_library_view_name \
	ftw_plan_frames ftw_plan_dofs ftw_plan_task ftw_probe_band \
	ftw_probe_replay ftw_focus_sweep_begin ftw_focus_sweep_preview_begin \
	ftw_focus_sweep_preview_feed ftw_focus_sweep_preview_end \
	ftw_focus_sweep_next ftw_focus_sweep_add ftw_probe_check ftw_probe_step ftw_probe_answer \
	ftw_single_pass \
	ftw_frame_names ftw_split_cut \
	ftw_scan_new ftw_scan_change ftw_scan_decode ftw_scan_out ftw_print_from \
	ftw_queue ftw_writer ftw_scan_rules \
	ftw_window ftw_thumb_long_side_px ftw_print_open ftw_dmax_fresh \
	ftw_focusmap_found ftw_edge_join_strip \
	ftw_library_rules ftw_print_rules \
	ftw_log_read ftw_log_index

wasm: ftweb.wasm ftdev.wasm ftweb_on_cpu_for_node_without_webgpu.wasm

NETWORK_WGSL_JS = ../www/dust_wgsl.js ../www/orient_wgsl.js
www: ../www/ftweb.wasm $(NETWORK_WGSL_JS)

../www/ftweb.wasm: ftweb.wasm
	cp ftweb.wasm $@

DUST_WGSL = $(sort $(wildcard dust/*.wgsl))
../www/dust_wgsl.js: wgsl_js.sh $(DUST_WGSL)
	sh wgsl_js.sh dust $(DUST_WGSL) > $@

ORIENT_WGSL = $(sort $(wildcard orient/*.wgsl))
../www/orient_wgsl.js: wgsl_js.sh $(ORIENT_WGSL)
	sh wgsl_js.sh orient $(ORIENT_WGSL) > $@

vpath %.c $(addprefix $(LIBFT)/,$(LIBFT_DIRS))
wasm/%.o: %.c
	@mkdir -p wasm
	$(WCC) $(WCFLAGS) $(WRITE_HEADER_DEPENDENCY_FILES) -c -o $@ $<

wasm/ftweb.o: ftweb.c
	@mkdir -p wasm
	$(WCC) $(WCFLAGS) $(WRITE_HEADER_DEPENDENCY_FILES) -c -o $@ ftweb.c

WASM_QX_OBJ = $(addprefix wasm/,$(QX_OBJ))
$(WASM_QX_OBJ): wasm/%.o: %.c
	@mkdir -p wasm
	$(WCC) $(WCFLAGS) -Oz $(WRITE_HEADER_DEPENDENCY_FILES) -c -o $@ $<

BACKENDS_ON_CPU = wasm/ft_nr_cpu.o wasm/ft_jpeg_blocks_cpu.o
BACKENDS_ON_THE_PAGES_GPU = wasm/qx_gpu.o
PAGE_OBJ = $(filter-out $(BACKENDS_ON_CPU),$(WEB_OBJ)) \
	$(BACKENDS_ON_THE_PAGES_GPU)
DEVELOP_ON_CPU = qx_develop_cpu.o
PAGE_QX_OBJ = $(filter-out wasm/$(NO_GPU_FOR_NETWORKS) wasm/$(DEVELOP_ON_CPU),\
	$(WASM_QX_OBJ))

ftweb.wasm: wasm/ftweb.o $(PAGE_QX_OBJ) $(PAGE_OBJ)
	$(WCC) -mexec-model=reactor $(WLDFLAGS) \
	    $(addprefix -Wl$(comma)--export=,$(EXPORTS)) -o $@ $^ -lm

ftdev.wasm: ftdev.c $(FTDEV_HOLDERS) wasm/ftweb.o $(WASM_QX_OBJ) $(WEB_OBJ)
	$(WCC) $(WCFLAGS) $(WLDFLAGS) -o $@ $^ -lm

ftweb_on_cpu_for_node_without_webgpu.wasm: wasm/ftweb.o $(WASM_QX_OBJ) $(WEB_OBJ)
	$(WCC) -mexec-model=reactor $(WLDFLAGS) \
	    $(addprefix -Wl$(comma)--export=,$(EXPORTS)) -o $@ $^ -lm

comma = ,

clean:
	rm -rf build/ftdev_holders.c ftdev ftweb.o ftweb.d $(QX_OBJ) $(QX_OBJ:.o=.d) $(QX_TESTS) $(FTW_TEST) wasm \
	    ftweb.wasm ftdev.wasm ftweb_on_cpu_for_node_without_webgpu.wasm \
	    ../www/ftweb.wasm $(NETWORK_WGSL_JS)

FORCE:
.PHONY: prefix all clean purity-web test wasm www FORCE

HEADER_DEPENDENCY_FILES = ftweb.d wasm/ftweb.d $(WEB_OBJ:.o=.d) \
	$(BACKENDS_ON_THE_PAGES_GPU:.o=.d) $(QX_OBJ:.o=.d) $(WASM_QX_OBJ:.o=.d)
-include $(HEADER_DEPENDENCY_FILES)
