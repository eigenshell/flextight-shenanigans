# SPDX-License-Identifier: GPL-2.0-or-later
CC ?= cc
CFLAGS ?= -std=c99 -O2 -Wall -Wextra -Wpedantic
.DEFAULT_GOAL := all
LIBFT = ../../libft
ENGINE = ../engine
include $(LIBFT)/libft.mk
include ../../mk/mbedtls.mk
include ../../mk/wgpu.mk
include ../../mk/archive.mk
include ../../mk/once.mk

all: qx prefix

PARSER_UNITS = qx_cli_http qx_cli_sse qx_cli_address qx_cli_trust \
	qx_cli_record
FRAME_UNITS_ON_TLS_HASHES = qx_cli_websocket
NETWORK_UNITS = qx_cli_connection qx_cli_client qx_cli_session qx_cli_data \
	qx_cli_keeper qx_cli_command
SCAN_UNITS = qx_cli_spool qx_cli_replay qx_cli_engine qx_cli_part \
	qx_cli_preview qx_cli_library qx_cli_scan_file qx_cli_writer \
	qx_cli_frames qx_cli_tasks qx_cli_develop qx_cli_scan \
	qx_cli_viewer qx_cli_recipe qx_cli_render qx_cli_print qx_cli_look \
	qx_cli_focusmap qx_cli_faulty qx_cli_dark qx_cli_dmax qx_cli_white qx_cli_follow qx_cli_probe qx_cli_window \
	qx_cli_dust qx_cli_dust_choice qx_cli_dust_frames qx_cli_orient qx_cli_log
SETUP_UNITS = qx_cli_microcode qx_cli_setup qx_cli_untested
CLI_UNITS = $(PARSER_UNITS) $(FRAME_UNITS_ON_TLS_HASHES) $(NETWORK_UNITS) \
	$(SCAN_UNITS) $(SETUP_UNITS)
include $(ENGINE)/qx_units.mk
BUILD = build
ifdef HAS_WGPU
ENGINE_UNITS = ftweb $(filter-out qx_net_gpu_none,$(QX_UNITS))
GPU_OBJ = $(BUILD)/qx_cli_gpu_wgpu.o $(BUILD)/qx_cli_wgsl.o
GPU_PREFIXES = |qx_net_gpu_
else
ENGINE_UNITS = ftweb $(QX_UNITS)
GPU_OBJ = $(BUILD)/qx_cli_gpu_none.o
GPU_PREFIXES =
endif
CLI_OBJ = $(addprefix $(BUILD)/,$(CLI_UNITS:=.o))
PARSER_OBJ = $(addprefix $(BUILD)/,$(PARSER_UNITS:=.o))
ENGINE_OBJ = $(addprefix $(BUILD)/engine/,$(ENGINE_UNITS:=.o))
INC = $(LIBFT_INC) -I$(ENGINE) -I.
THREADS = -pthread
WRITE_HEADER_DEPENDENCY_FILES = -MMD -MP

$(BUILD)/%.o: %.c | mbedtls-3.6
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(THREADS) $(TLS_CFLAGS) $(WRITE_HEADER_DEPENDENCY_FILES) \
	    $(INC) \
	    -c -o $@ $<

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
	$(CC) $(CFLAGS) $(WGPU_CFLAGS) $(WRITE_HEADER_DEPENDENCY_FILES) $(INC) \
	    -c -o $@ $<

$(BUILD)/engine/%.o: $(ENGINE)/%.c
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(WRITE_HEADER_DEPENDENCY_FILES) $(INC) -c -o $@ $<

GPU_CHOICE = $(if $(HAS_WGPU),wgpu-native $(WGPU_NATIVE_VERSION) $(WGPU_LIBS),none)
$(BUILD)/gpu_choice: FORCE
	@mkdir -p $(@D)
	@echo '$(GPU_CHOICE)' | cmp -s - $@ || echo '$(GPU_CHOICE)' > $@

qx: $(BUILD)/qx.o $(CLI_OBJ) $(GPU_OBJ) $(ENGINE_OBJ) $(LIBFT)/libft.a \
		$(MBEDTLS_ARCHIVES) $(BUILD)/gpu_choice
	$(CC) $(CFLAGS) $(THREADS) -o $@ $(BUILD)/qx.o $(CLI_OBJ) $(GPU_OBJ) \
	    $(ENGINE_OBJ) $(LIBFT)/libft.a $(TLS_LIBS) $(WGPU_LIBS) -lm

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
WHITE_OBJ = $(addprefix $(BUILD)/,$(addsuffix .o,qx_cli_white qx_cli_engine \
	qx_cli_part qx_cli_record))
$(WHITE_TESTS): test/%: test/%.c $(WHITE_OBJ) $(GPU_OBJ) $(ENGINE_OBJ) \
		$(LIBFT)/libft.a
	$(CC) $(CFLAGS) $(INC) -I$(LIBFT) -o $@ $< $(WHITE_OBJ) $(GPU_OBJ) \
	    $(ENGINE_OBJ) $(LIBFT)/libft.a $(WGPU_LIBS) -lm

$(CHOICE_TESTS): test/%: test/%.c qx_cli_dust_choice.c qx_cli_dust_choice.h \
		$(ENGINE)/qx_json.c $(ENGINE)/qx_text.c $(LIBFT)/libft.a
	$(CC) $(CFLAGS) $(INC) -I$(LIBFT) -o $@ $< qx_cli_dust_choice.c \
	    $(ENGINE)/qx_json.c $(ENGINE)/qx_text.c $(LIBFT)/libft.a -lm

$(PARSER_TESTS): test/%: test/%.c $(PARSER_UNITS:=.c) $(PARSER_UNITS:=.h) \
		$(LIBFT)/libft.a
	$(CC) $(CFLAGS) $(INC) -I$(LIBFT) -o $@ $< $(PARSER_UNITS:=.c) \
	    $(LIBFT)/libft.a -lm

$(FRAME_TESTS): test/%: test/%.c $(FRAME_UNITS_ON_TLS_HASHES:=.c) \
		$(FRAME_UNITS_ON_TLS_HASHES:=.h) $(LIBFT)/libft.a \
		$(MBEDTLS_ARCHIVES) | mbedtls-3.6
	$(CC) $(CFLAGS) $(TLS_CFLAGS) $(INC) -I$(LIBFT) -o $@ $< \
	    $(FRAME_UNITS_ON_TLS_HASHES:=.c) $(LIBFT)/libft.a $(TLS_LIBS) -lm

CLIENT_UNITS = qx_cli_client qx_cli_connection qx_cli_http qx_cli_address \
	qx_cli_trust
REPLY_IDLE_TIMEOUT_MS_IN_TESTS = 300
$(CLIENT_TESTS): test/%: test/%.c $(CLIENT_UNITS:=.c) $(CLIENT_UNITS:=.h) \
		$(LIBFT)/libft.a $(MBEDTLS_ARCHIVES) | mbedtls-3.6
	$(CC) $(CFLAGS) $(THREADS) $(TLS_CFLAGS) $(INC) -I$(LIBFT) \
	    -DREPLY_IDLE_TIMEOUT_MS=$(REPLY_IDLE_TIMEOUT_MS_IN_TESTS) -o $@ $< \
	    $(CLIENT_UNITS:=.c) $(LIBFT)/libft.a $(TLS_LIBS) -lm

POSTING_ENGINE_SOURCES = $(ENGINE)/qx_json.c $(ENGINE)/qx_text.c
$(POSTING_TESTS): test/%: test/%.c qx_cli_tasks.c qx_cli_tasks.h \
		$(POSTING_ENGINE_SOURCES) $(LIBFT)/libft.a
	$(CC) $(CFLAGS) $(INC) -I$(LIBFT) -o $@ $< qx_cli_tasks.c \
	    $(POSTING_ENGINE_SOURCES) $(LIBFT)/libft.a -lm

ENGINE_OBJ_ON_A_FAKE_GPU = $(addprefix $(BUILD)/engine/,$(addsuffix .o,ftweb \
	$(filter-out qx_net_gpu_none,$(QX_UNITS))))
test/qx_cli_dust_trace: test/qx_cli_dust_trace.c $(ENGINE_OBJ_ON_A_FAKE_GPU) \
		$(LIBFT)/libft.a
	$(CC) $(CFLAGS) $(INC) -o $@ $< $(ENGINE_OBJ_ON_A_FAKE_GPU) \
	    $(LIBFT)/libft.a -lm

QX_ON_THE_SYNTHETIC_MICROCODE_LIST = test/qx_on_the_synthetic_microcode_list
MICROCODE_CHECK_WITHOUT_ITS_LIST = $(BUILD)/test/ft_microcode_without_its_list.o
$(MICROCODE_CHECK_WITHOUT_ITS_LIST): $(LIBFT)/core/ft_microcode.c
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(INC) -Dft_microcode_tested=ft_microcode_list_left_out \
	    -Dft_microcode_tested_count=ft_microcode_list_left_out_count \
	    -c -o $@ $<

$(QX_ON_THE_SYNTHETIC_MICROCODE_LIST): test/qx_cli_synthetic_microcode_list.c \
		$(MICROCODE_CHECK_WITHOUT_ITS_LIST) $(BUILD)/qx.o $(CLI_OBJ) \
		$(GPU_OBJ) $(ENGINE_OBJ) $(LIBFT)/libft.a $(MBEDTLS_ARCHIVES)
	$(CC) $(CFLAGS) $(THREADS) $(INC) -o $@ $(BUILD)/qx.o $(CLI_OBJ) \
	    $(GPU_OBJ) $(ENGINE_OBJ) $(MICROCODE_CHECK_WITHOUT_ITS_LIST) $< \
	    $(LIBFT)/libft.a $(TLS_LIBS) $(WGPU_LIBS) -lm

test: $(TESTS)
	@for t in $(TESTS); do $(ONCE) ./$$t || exit 1; done

ifndef LIBFT_BUILT
$(LIBFT)/libft.a: FORCE
	$(MAKE) -C $(LIBFT) libft.a
endif

clean:
	rm -rf qx $(BUILD) $(TESTS) test/qx_cli_dust_trace \
	    $(QX_ON_THE_SYNTHETIC_MICROCODE_LIST)

FORCE:
.PHONY: all prefix test clean FORCE

-include $(CLI_OBJ:.o=.d) $(BUILD)/qx.d $(ENGINE_OBJ:.o=.d) $(GPU_OBJ:.o=.d)
