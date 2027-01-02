# SPDX-License-Identifier: GPL-2.0-or-later
GPU_FIXTURES = ../../tests/fixtures/gpu
ON_WGPU_NATIVE = $(BUILD)/on_wgpu_native

$(ON_WGPU_NATIVE)/qx: $(BUILD)/qx.o $(CLI_OBJ) $(GPU_OBJ) $(ENGINE_OBJ) \
		$(LIBFT)/libft.a $(MBEDTLS_ARCHIVES)
	@mkdir -p $(@D)
	$(CC) $(THREADS) -o $@ $(BUILD)/qx.o $(CLI_OBJ) $(GPU_OBJ) \
	    $(ENGINE_OBJ) $(LIBFT)/libft.a $(TLS_LIBS) $(WGPU_LIBS) -lm

$(ON_WGPU_NATIVE)/qx_dust_frames: $(BUILD)/qx_cli_dust.o
$(ON_WGPU_NATIVE)/qx_orient_frames: $(BUILD)/qx_cli_orient.o $(BUILD)/qx_cli_engine.o
$(ON_WGPU_NATIVE)/%_frames: $(GPU_FIXTURES)/%_frames.c $(GPU_OBJ) $(ENGINE_OBJ) \
		$(LIBFT)/libft.a $(wildcard *.h $(ENGINE)/*.h) $(LIBFT_H)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(THREADS) $(INC) -o $@ $(filter-out %.h,$^) \
	    $(WGPU_LIBS) -lm
