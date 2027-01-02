# SPDX-License-Identifier: GPL-2.0-or-later
LIBFT = ../../../libft
ENGINE = ../../../quixote/engine
include $(LIBFT)/libft.mk
WASI_SDK ?= $(HOME)/.local/opt/wasi-sdk-34.0-x86_64-linux
WCC = $(WASI_SDK)/bin/clang --target=wasm32-wasip1 -std=c99 -O2 \
	$(LIBFT_INC) -I$(ENGINE)
ANY_SOURCE = $(wildcard *.c $(ENGINE)/*.[ch] \
	$(addsuffix /*.[ch],$(addprefix $(LIBFT)/,$(LIBFT_DIRS))))

NOISE = ft_reduce_sensor_noise ft_get_noise_reduction_scratch_bytes
build/noise.wasm: ON_CPU = $(LIBFT)/science/ft_nr_cpu.c
build/noise.wasm: RENAMED = $(NOISE)
build/noise.wasm: EXPORTS = ft_reduce_sensor_noise $(NOISE:=_on_cpu)
build/noise.wasm: SOURCES = $(addprefix $(LIBFT)/,science/ft_nr.c core/ft.c \
	science/ft_atrous.c core/ft_stats.c)

QUANTISE = ft_quantise_jpeg_blocks
build/jpeg.wasm: ON_CPU = $(LIBFT)/codec/ft_jpeg_blocks_cpu.c
build/jpeg.wasm: RENAMED = $(QUANTISE)
build/jpeg.wasm: EXPORTS = ft_build_jpeg_block_tables $(QUANTISE) \
	$(QUANTISE)_on_cpu
build/jpeg.wasm: SOURCES = $(addprefix $(LIBFT)/,codec/ft_jpeg.c core/ft.c)

DEVELOP = qx_develop_open qx_develop_band qx_develop_close
build/develop.wasm: ON_CPU = $(ENGINE)/qx_develop_cpu.c \
	$(LIBFT)/codec/ft_jpeg_blocks_cpu.c
build/develop.wasm: RENAMED = $(DEVELOP) $(QUANTISE)
build/develop.wasm: EXPORTS = ref_print_or_null_unless_of_kind \
	ref_srgb_soft_output ref_frame \
	ref_rgb8_band_qx_develop_cpu_feeds_its_dct ft_build_jpeg_block_tables \
	$(DEVELOP) $(DEVELOP:=_on_cpu)
build/develop.wasm: SOURCES = ref_develop.c $(addprefix $(LIBFT)/,core/ft.c \
	core/ft_stats.c core/ft_image.c core/ft_text.c core/ft_format.c \
	core/ft_decimal.c codec/ft_output.c codec/ft_jpeg.c \
	codec/ft_output_heap.c science/ft_print_heap.c science/ft_render.c \
	science/ft_render_auto.c science/ft_print.c science/ft_tone.c \
	science/ft_pm_classic.c science/ft_pm_stock.c science/ft_pm_frontier.c \
	science/ft_pm_finish.c science/ft_paper.c science/ft_emulsion.c)

build/%.wasm: Makefile $(ANY_SOURCE)
	@mkdir -p build/$*
	$(foreach source,$(ON_CPU),$(WCC) \
	    $(foreach name,$(RENAMED),-D$(name)=$(name)_on_cpu) \
	    -c -o build/$*/$(notdir $(source:.c=.o)) $(source) &&) \
	$(WCC) -mexec-model=reactor \
	    $(addprefix -Wl$(comma)--export=,ref_alloc $(EXPORTS)) -o $@ ref.c \
	    $(ENGINE)/qx_gpu.c \
	    $(addprefix build/$*/,$(notdir $(ON_CPU:.c=.o))) $(SOURCES) -lm

comma = ,
