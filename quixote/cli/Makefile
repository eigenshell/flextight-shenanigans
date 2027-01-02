# SPDX-License-Identifier: GPL-2.0-or-later
CC ?= cc
PLAIN_CFLAGS = -std=c99 -O2 -Wall -Wextra -Wpedantic
CFLAGS ?= $(PLAIN_CFLAGS)
.DEFAULT_GOAL := all
LIBFT = ../../libft
ENGINE = ../engine
include $(LIBFT)/libft.mk
include ../../mk/mbedtls.mk
include ../../mk/wgpu.mk
include ../../mk/archive.mk
include ../../mk/objects.mk
include ../../mk/once.mk

all: $(OUT)qx prefix

PARSER_UNITS = qx_cli_http qx_cli_sse qx_cli_address qx_cli_trust \
	qx_cli_record
FRAME_UNITS_ON_TLS_HASHES = qx_cli_websocket
NETWORK_UNITS = qx_cli_connection qx_cli_client qx_cli_session qx_cli_data \
	qx_cli_keeper qx_cli_command
SCAN_UNITS = qx_cli_spool qx_cli_replay qx_cli_engine qx_cli_part \
	qx_cli_preview qx_cli_library qx_cli_scan_file qx_cli_numbers qx_cli_writer \
	qx_cli_frames qx_cli_tasks qx_cli_develop qx_cli_scan \
	qx_cli_viewer qx_cli_recipe qx_cli_render qx_cli_print qx_cli_look \
	qx_cli_faulty qx_cli_dark qx_cli_dmax qx_cli_white qx_cli_follow qx_cli_probe qx_cli_window \
	qx_cli_dust qx_cli_dust_choice qx_cli_dust_frames qx_cli_orient qx_cli_log
SETUP_UNITS = qx_cli_microcode qx_cli_setup qx_cli_untested
CLI_UNITS = $(PARSER_UNITS) $(FRAME_UNITS_ON_TLS_HASHES) $(NETWORK_UNITS) \
	$(SCAN_UNITS) $(SETUP_UNITS)
BUILD = $(or $(OUT:%/=%),build)
ifdef HAS_WGPU
GPU_OBJ = $(BUILD)/qx_cli_gpu_wgpu.o $(BUILD)/qx_cli_wgsl.o
GPU_PREFIXES = |qx_net_gpu_
else
GPU_OBJ = $(BUILD)/qx_cli_gpu_none.o
GPU_PREFIXES =
endif
CLI_OBJ = $(addprefix $(BUILD)/,$(CLI_UNITS:=.o))
ENGINE_OBJ = $(ENGINE)/$(OUT)libqx.a
LIBFT_A = $(LIBFT)/$(OUT)libft.a
INC = $(LIBFT_INC) -I$(ENGINE) -I.
THREADS = -pthread
UNIT_CFLAGS = $(THREADS) $(TLS_CFLAGS) $(INC)

$(CLI_OBJ) $(BUILD)/qx.o: | mbedtls-3.6

$(BUILD)/%.o: %.c
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(DEPFLAGS) $(UNIT_CFLAGS) -c -o $@ $<

NETWORKS_ON_THE_GPU = dust orient
NETWORK_WGSL = $(sort $(foreach network,$(NETWORKS_ON_THE_GPU),\
	$(wildcard $(ENGINE)/$(network)/*.wgsl)))
$(BUILD)/qx_cli_wgsl.c: wgsl_c.sh $(NETWORK_WGSL)
	@mkdir -p $(@D)
	sh wgsl_c.sh $(NETWORK_WGSL) > $@

$(BUILD)/qx_cli_wgsl.o: $(BUILD)/qx_cli_wgsl.c
	$(CC) $(CFLAGS) -I. -c -o $@ $<

$(BUILD)/qx_cli_gpu_wgpu.o: qx_cli_gpu_wgpu.c
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(WGPU_CFLAGS) $(DEPFLAGS) $(INC) -c -o $@ $<

GPU_CHOICE = $(if $(HAS_WGPU),wgpu-native $(WGPU_NATIVE_VERSION) $(WGPU_LIBS),none)
$(BUILD)/gpu_choice: FORCE
	@mkdir -p $(@D)
	@echo '$(GPU_CHOICE)' | cmp -s - $@ || echo '$(GPU_CHOICE)' > $@

link_qx = $(link_prerequisites) $(THREADS) $(TLS_LIBS) $(WGPU_LIBS) -lm
QX_PREREQUISITES = $(BUILD)/qx.o $(CLI_OBJ) $(GPU_OBJ) $(ENGINE_OBJ) \
	$(LIBFT_A) $(MBEDTLS_ARCHIVES) $(BUILD)/gpu_choice
$(OUT)qx: $(QX_PREREQUISITES)
	$(link_qx)

prefix: $(CLI_OBJ) $(GPU_OBJ)
	@sh $(LIBFT)/test/prefix.sh 'qx_cli_|QX_CLI_$(GPU_PREFIXES)' $(CLI_OBJ) \
	    $(GPU_OBJ)

PARSER_TESTS = test/test_qx_cli_http test/test_qx_cli_sse \
	test/test_qx_cli_trust test/test_qx_cli_record
FRAME_TESTS = test/test_qx_cli_websocket
CLIENT_TESTS = test/test_qx_cli_client
POSTING_TESTS = test/test_qx_cli_tasks
CHOICE_TESTS = test/test_qx_cli_dust_choice
WHITE_TESTS = test/test_qx_cli_white
TESTS = $(PARSER_TESTS) $(FRAME_TESTS) $(CLIENT_TESTS) $(POSTING_TESTS) \
	$(CHOICE_TESTS) $(WHITE_TESTS)
DUST_TRACE = test/qx_cli_dust_trace
units_of = $(addprefix $(BUILD)/,$(addsuffix .o,$(1)))
$(addprefix $(OUT),$(PARSER_TESTS)): $(call units_of,$(PARSER_UNITS))
$(addprefix $(OUT),$(FRAME_TESTS)): \
	$(call units_of,$(FRAME_UNITS_ON_TLS_HASHES))
$(addprefix $(OUT),$(CLIENT_TESTS)): $(call units_of,qx_cli_client \
	qx_cli_connection qx_cli_http qx_cli_address qx_cli_trust)
$(addprefix $(OUT),$(POSTING_TESTS)): $(call units_of,qx_cli_tasks)
$(addprefix $(OUT),$(CHOICE_TESTS)): $(call units_of,qx_cli_dust_choice)
$(addprefix $(OUT),$(WHITE_TESTS)): $(call units_of,qx_cli_white \
	qx_cli_engine qx_cli_part qx_cli_record) $(GPU_OBJ)
$(addprefix $(OUT),$(TESTS) $(DUST_TRACE)): $(OUT)test/%: \
		$(BUILD)/test/%.o $(ENGINE_OBJ) $(LIBFT_A) $(MBEDTLS_ARCHIVES)
	$(link_qx)

$(BUILD)/test/%.o: UNIT_CFLAGS += -I$(LIBFT)
$(addprefix $(OUT),$(CLIENT_TESTS)): TLS_LIBS += \
	-Wl,--wrap=qx_cli_connection_read

UNITS_LOOKING_OFTEN = qx_cli_connection qx_cli_setup qx_cli_microcode
OBJ_LOOKING_OFTEN = $(addprefix $(BUILD)/often/,$(UNITS_LOOKING_OFTEN:=.o))
LOOK_EVERY_MS_IN_TESTS = 10
$(OBJ_LOOKING_OFTEN): $(BUILD)/often/%.o: %.c | mbedtls-3.6
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(DEPFLAGS) $(UNIT_CFLAGS) \
	    -DSTOP_LOOK_EVERY_MS=$(LOOK_EVERY_MS_IN_TESTS) \
	    -DPOLL_MS=$(LOOK_EVERY_MS_IN_TESTS) \
	    -DPAUSE_BETWEEN_ASKS_DURING_AN_UPLOAD_MS=$(LOOK_EVERY_MS_IN_TESTS) \
	    -c -o $@ $<
QX_PREREQUISITES_LOOKING_OFTEN = $(OBJ_LOOKING_OFTEN) $(filter-out \
	$(UNITS_LOOKING_OFTEN:%=$(BUILD)/%.o),$(QX_PREREQUISITES))

QX_LOOKING_OFTEN = test/qx_looking_often
$(OUT)$(QX_LOOKING_OFTEN): $(QX_PREREQUISITES_LOOKING_OFTEN)
	$(link_qx)

QX_ON_THE_SYNTHETIC_MICROCODE_LIST = test/qx_on_the_synthetic_microcode_list
MICROCODE_CHECK_WITHOUT_ITS_LIST = $(BUILD)/test/ft_microcode_without_its_list.o
$(MICROCODE_CHECK_WITHOUT_ITS_LIST): $(LIBFT)/core/ft_microcode.c
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(INC) -Dft_microcode_tested=ft_microcode_list_left_out \
	    -Dft_microcode_tested_count=ft_microcode_list_left_out_count \
	    -c -o $@ $<

$(OUT)$(QX_ON_THE_SYNTHETIC_MICROCODE_LIST): $(QX_PREREQUISITES_LOOKING_OFTEN) \
		$(MICROCODE_CHECK_WITHOUT_ITS_LIST) \
		$(BUILD)/test/qx_cli_synthetic_microcode_list.o
	$(link_qx)

test: $(addprefix $(OUT),$(TESTS))
	@for t in $(TESTS); do $(ONCE) ./$(OUT)$$t || exit 1; done

$(ENGINE_OBJ): FORCE
	$(MAKE) -C $(ENGINE) $(OUT)libqx.a

ifndef LIBFT_BUILT
$(LIBFT_A): FORCE
	$(MAKE) -C $(LIBFT) $(OUT)libft.a
endif

clean:
	rm -rf qx $(BUILD) $(TESTS) test/qx_cli_dust_trace \
	    $(QX_ON_THE_SYNTHETIC_MICROCODE_LIST) $(QX_LOOKING_OFTEN)

FORCE:
.PHONY: all prefix test clean FORCE

-include $(CLI_OBJ:.o=.d) $(OBJ_LOOKING_OFTEN:.o=.d) $(BUILD)/qx.d $(GPU_OBJ:.o=.d) \
	$(wildcard $(BUILD)/test/*.d)
