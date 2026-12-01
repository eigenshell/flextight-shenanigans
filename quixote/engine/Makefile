# SPDX-License-Identifier: GPL-2.0-or-later
CC ?= cc
CFLAGS ?= -std=c99 -O2 -Wall -Wextra -Wpedantic
LIBFT = ../../libft
include $(LIBFT)/libft.mk

all: ftdev purity-web

# the engine's own modules (qx_*.c), the page's logic in C: each is
# linked into ftdev and the wasm builds, and has its C test in test/
QX_UNITS = qx_json qx_scan qx_job_text qx_dust_model qx_keymap qx_library \
	qx_view qx_texts qx_dust_plan qx_words qx_spool qx_fields qx_library_view \
	qx_plan qx_scan_record qx_queue
QX_SRC = $(addsuffix .c,$(QX_UNITS))
QX_OBJ = $(addsuffix .o,$(QX_UNITS))

# the engine natively, driven from files (tests/test_ftweb.py)
ftdev: ftdev.c ftweb.c ftweb.h $(QX_SRC) $(LIBFT)/libft.a
	$(CC) $(CFLAGS) $(LIBFT_INC) -o $@ ftdev.c ftweb.c $(QX_SRC) \
	    $(LIBFT)/libft.a -lm

# -MMD -MP: the compiler writes ftweb.d, the headers ftweb.c included
# (libft's too), read back at the end of this file
DEPFLAGS = -MMD -MP
ftweb.o: ftweb.c
	$(CC) $(CFLAGS) $(DEPFLAGS) $(LIBFT_INC) -c -o $@ ftweb.c

qx_%.o: qx_%.c
	$(CC) $(CFLAGS) $(DEPFLAGS) $(LIBFT_INC) -c -o $@ $<

# the engine is browser tier
purity-web: ftweb.o $(QX_OBJ)
	@sh $(LIBFT)/test/purity_web.sh ftweb.o $(QX_OBJ)

# the modules' C tests (libft's test/ftest.h), each run
QX_TESTS = $(addprefix test/test_,$(QX_UNITS))
test/test_%: test/test_%.c %.o $(QX_OBJ) $(LIBFT)/libft.a
	$(CC) $(CFLAGS) $(LIBFT_INC) -I$(LIBFT) -I. -o $@ $< $(QX_OBJ) \
	    $(LIBFT)/libft.a -lm

test: $(QX_TESTS)
	@for t in $(QX_TESTS); do ./$$t || exit 1; done

$(LIBFT)/libft.a: FORCE
	$(MAKE) -C $(LIBFT) libft.a

# ---- wasm32 (wasi-sdk: https://github.com/WebAssembly/wasi-sdk, 34) ----
# ftweb.wasm: the page's engine, a reactor exporting the ftw_* calls.
# ftdev.wasm: ftdev as a WASI program (tests: wasm == native).
# Only libft's browser tier links: another unit fails the link.
WASI_SDK ?= $(HOME)/.local/opt/wasi-sdk-34.0-x86_64-linux
WCC = $(WASI_SDK)/bin/clang --target=wasm32-wasip1
WCFLAGS = -std=c99 -O2 -Wall -Wextra -Wpedantic $(LIBFT_INC)
WLDFLAGS = -Wl,-z,stack-size=1048576 -Wl,--gc-sections -Wl,--strip-all
# libft's browser tier (WEB in libft/sources.mk), as bare unit names:
# core/ft_geom.o becomes ft_geom (vpath below finds the .c)
include $(LIBFT)/sources.mk
WEB_UNITS = $(notdir $(basename $(WEB)))
WEB_OBJ = $(addprefix wasm/,$(addsuffix .o,$(WEB_UNITS)))
EXPORTS = ftw_new ftw_free ftw_error ftw_out ftw_out_len ftw_text \
	ftw_version ftw_emulsions ftw_resolutions ftw_holders ftw_holder_decide ftw_lens ftw_dmax_load ftw_dmax_measure ftw_job_load ftw_plan_load ftw_job_json \
	ftw_plan ftw_job_text ftw_frame_box \
	ftw_frame_add ftw_frame_split ftw_frame_merge ftw_frames_set \
	ftw_frames_redetect \
	ftw_print_load ftw_print_new ftw_print_emulsion ftw_print_paper ftw_print_film ftw_papers ftw_print_get \
	ftw_print_clicks ftw_print_rotate ftw_print_rotation \
	ftw_print_set_name ftw_print_text ftw_print_state ftw_alloc \
	ftw_jpeg_begin ftw_jpeg_lines ftw_jpeg_end ftw_jpeg_abort \
	ftw_dng_begin ftw_dng_lines ftw_dng_end ftw_dng_abort \
	ftw_preview_print ftw_preview_px ftw_preview_frame ftw_preview_dust ftw_preview_dusted ftw_live_begin ftw_live_rows ftw_strip_print \
	ftw_strip_proxy ftw_proxy_load \
	ftw_render_begin ftw_render_measure ftw_render_rows ftw_render_end ftw_render_abort ftw_detail \
	ftw_look_begin ftw_look_rows ftw_look_print ftw_look_end \
	ftw_sha256_begin ftw_sha256_update ftw_sha256_end \
	ftw_stream_begin ftw_stream_feed \
	ftw_stream_end ftw_stream_windows ftw_decode_table ftw_dark_offsets \
	ftw_tasks ftw_share_keys ftw_sweep_reset ftw_sweep_add ftw_sweep_point \
	ftw_release \
	ftw_focusmap_load ftw_focusmap_unknown ftw_focusmap_use \
	ftw_focusmap_peak \
	ftw_search_decide ftw_search_after ftw_region_sharpness \
	ftw_focus_strip_load ftw_focus_strip_put \
	ftw_focus_calibration \
	ftw_edge_begin ftw_edge_lines ftw_edge_end ftw_edge_join \
	ftw_microcode_check \
	ftw_scan_state ftw_scan_check \
	ftw_job_is_structural ftw_job_changed ftw_job_with_peeks \
	ftw_dust_model ftw_keymaps ftw_library_state ftw_library_new \
	ftw_view \
	ftw_dng_text ftw_day ftw_edge_said ftw_calibration_said ftw_redetect_said \
	ftw_focusmap_boot ftw_holder_decide_end ftw_resolution_buttons \
	ftw_dust_plan \
	ftw_update_view ftw_microcode_status ftw_microcode_sent \
	ftw_microcode_picked ftw_spool_ends_whole ftw_text_fields \
	ftw_library_view_words ftw_library_view_look ftw_library_view_tiles \
	ftw_library_view_frame ftw_library_view_editor ftw_library_view_fit \
	ftw_library_view_canvas ftw_library_view_merge ftw_library_view_name \
	ftw_plan_frames ftw_plan_dofs ftw_plan_task ftw_search_band \
	ftw_sweep_replay ftw_search_check ftw_search_answer ftw_frame_names \
	ftw_split_cut \
	ftw_scan_new ftw_scan_change ftw_scan_decode ftw_scan_out ftw_print_from \
	ftw_queue

wasm: ftweb.wasm ftdev.wasm ftweb_cpu.wasm

# the page's copy: ftwebd serves it from quixote/www (not in git)
www: ../www/ftweb.wasm

../www/ftweb.wasm: ftweb.wasm
	cp ftweb.wasm $@

# libft's sources, found in its component dirs
vpath %.c $(addprefix $(LIBFT)/,$(LIBFT_DIRS))
wasm/%.o: %.c
	@mkdir -p wasm
	$(WCC) $(WCFLAGS) $(DEPFLAGS) -c -o $@ $<

wasm/ftweb.o: ftweb.c
	@mkdir -p wasm
	$(WCC) $(WCFLAGS) $(DEPFLAGS) -c -o $@ ftweb.c

# the page's GPU step (qx_gpu.c) stands in for libft's: ft_nr.c is built
# again for ftweb.wasm with those functions renamed away (and dropped by
# --gc-sections; its grain reduction too, which nothing in the page
# calls). ftdev.wasm keeps libft's.
GPU_STEPS = ft_reduce_sensor_noise ft_get_noise_reduction_scratch_bytes \
	ft_reduce_grain
GPU_UNITS = ft_nr
GPU_OBJ = $(addprefix wasm/gpu_,$(addsuffix .o,$(GPU_UNITS)))
wasm/gpu_%.o: %.c
	@mkdir -p wasm
	$(WCC) $(WCFLAGS) $(foreach f,$(GPU_STEPS),-D$(f)=$(f)_on_cpu) \
	    $(DEPFLAGS) -c -o $@ $<

# the qx modules are glue (once per change, never per pixel): small over
# fast, so the page's wasm stays light; qx_gpu.c keeps -O2 (its own rule)
wasm/qx_gpu.o: qx_gpu.c
	@mkdir -p wasm
	$(WCC) $(WCFLAGS) $(DEPFLAGS) -c -o $@ qx_gpu.c

wasm/qx_%.o: qx_%.c
	@mkdir -p wasm
	$(WCC) $(WCFLAGS) -Oz $(DEPFLAGS) -c -o $@ $<

WASM_QX_OBJ = $(addprefix wasm/,$(QX_OBJ))

PAGE_OBJ = $(filter-out $(addprefix wasm/,$(addsuffix .o,$(GPU_UNITS))),\
	$(WEB_OBJ)) $(GPU_OBJ) wasm/qx_gpu.o

ftweb.wasm: wasm/ftweb.o $(WASM_QX_OBJ) $(PAGE_OBJ)
	$(WCC) -mexec-model=reactor $(WLDFLAGS) \
	    $(addprefix -Wl$(comma)--export=,$(EXPORTS)) -o $@ $^ -lm

ftdev.wasm: ftdev.c wasm/ftweb.o $(WASM_QX_OBJ) $(WEB_OBJ)
	$(WCC) $(WCFLAGS) $(WLDFLAGS) -o $@ $^ -lm

# tests only: the page's engine with libft's noise reduction in place of
# the GPU step, for node's test driver (no WebGPU there): the worker's
# JPEGs then are ftdev's, byte for byte. Never served.
ftweb_cpu.wasm: wasm/ftweb.o $(WASM_QX_OBJ) $(WEB_OBJ)
	$(WCC) -mexec-model=reactor $(WLDFLAGS) \
	    $(addprefix -Wl$(comma)--export=,$(EXPORTS)) -o $@ $^ -lm

comma = ,

clean:
	rm -rf ftdev ftweb.o ftweb.d $(QX_OBJ) $(QX_OBJ:.o=.d) $(QX_TESTS) wasm \
	    ftweb.wasm ftdev.wasm ftweb_cpu.wasm ../www/ftweb.wasm

FORCE:
.PHONY: all clean purity-web test wasm www FORCE

# the header dependencies -MMD wrote, native and wasm
-include ftweb.d wasm/ftweb.d $(WEB_OBJ:.o=.d) $(GPU_OBJ:.o=.d) wasm/qx_gpu.d \
	$(QX_OBJ:.o=.d) $(WASM_QX_OBJ:.o=.d)
