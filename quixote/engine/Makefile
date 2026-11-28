# SPDX-License-Identifier: GPL-2.0-or-later
CC ?= cc
CFLAGS ?= -std=c99 -O2 -Wall -Wextra -Wpedantic
LIBFT = ../../libft
include $(LIBFT)/libft.mk

all: ftdev purity-web

# the engine natively, driven from files (tests/test_ftweb.py)
ftdev: ftdev.c ftweb.c ftweb.h $(LIBFT)/libft.a
	$(CC) $(CFLAGS) $(LIBFT_INC) -o $@ ftdev.c ftweb.c $(LIBFT)/libft.a -lm

# -MMD -MP: the compiler writes ftweb.d, the headers ftweb.c included
# (libft's too), read back at the end of this file
DEPFLAGS = -MMD -MP
ftweb.o: ftweb.c
	$(CC) $(CFLAGS) $(DEPFLAGS) $(LIBFT_INC) -c -o $@ ftweb.c

# the engine is browser tier
purity-web: ftweb.o
	@sh $(LIBFT)/test/purity_web.sh ftweb.o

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
	ftw_preview_print ftw_preview_px ftw_preview_frame ftw_preview_dust ftw_preview_dusted ftw_preview_print_scanned ftw_live_begin ftw_live_rows ftw_strip_print \
	ftw_strip_proxy ftw_proxy_load \
	ftw_render_begin ftw_render_rows ftw_render_end ftw_render_abort \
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
	ftw_microcode_check

wasm: ftweb.wasm ftdev.wasm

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

ftweb.wasm: wasm/ftweb.o $(WEB_OBJ)
	$(WCC) -mexec-model=reactor $(WLDFLAGS) \
	    $(addprefix -Wl$(comma)--export=,$(EXPORTS)) -o $@ $^ -lm

ftdev.wasm: ftdev.c wasm/ftweb.o $(WEB_OBJ)
	$(WCC) $(WCFLAGS) $(WLDFLAGS) -o $@ $^ -lm

comma = ,

clean:
	rm -rf ftdev ftweb.o ftweb.d wasm ftweb.wasm ftdev.wasm \
	    ../www/ftweb.wasm

FORCE:
.PHONY: all clean purity-web wasm www FORCE

# the header dependencies -MMD wrote, native and wasm
-include ftweb.d wasm/ftweb.d $(WEB_OBJ:.o=.d)
