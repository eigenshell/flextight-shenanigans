# SPDX-License-Identifier: GPL-2.0-or-later
.DEFAULT_GOAL := all
SANCHO = ..
LIBFT = ../../libft
include $(LIBFT)/libft.mk
include ../../mk/once.mk
include $(LIBFT)/sources.mk
include $(SANCHO)/sources.mk
WASI_SDK ?= $(HOME)/.local/opt/wasi-sdk-34.0-x86_64-linux
WASM_OPT ?= wasm-opt
NODE ?= node
WCC = $(WASI_SDK)/bin/clang
WAR = $(WASI_SDK)/bin/llvm-ar
MAIN_STACK_BYTES = 1048576
WCFLAGS = --target=wasm32-wasip1 --sysroot=$(WASI_SDK)/share/wasi-sysroot \
	-std=c99 -O2 -Wall -Wextra -Wpedantic -DSC_THREAD_BROWSER -DSC_LOCK_CHECKS
WLDFLAGS = -mexec-model=reactor -Wl,-z,stack-size=$(MAIN_STACK_BYTES)
ASYNCIFIED_OPTIMISATION ?= -O2
ASYNCIFY_FLAGS = --asyncify --pass-arg=asyncify-imports@sc_fiber.suspend \
	$(ASYNCIFIED_OPTIMISATION)
TOOLS_HINT = run: eval "$$(tools/site/deps.sh)"
define check_tools
@test -x "$(WCC)" || { echo 'no clang in WASI_SDK; $(TOOLS_HINT)'; exit 2; }
@command -v "$(WASM_OPT)" >/dev/null || { echo 'no $(WASM_OPT); $(TOOLS_HINT)'; exit 2; }
endef
define asyncify_first_prerequisite
$(WASM_OPT) $(ASYNCIFY_FLAGS) -o $@ $<
endef

FIBER_UNITS = sc_fiber.c sc_thread_browser.c
FIBER_SOURCES = $(FIBER_UNITS) sc_fiber_stack.S
FIBER_HEADERS = sc_fiber.h $(SANCHO)/core/sc_thread.h
PLATFORM_UNITS = main_browser.c net_browser.c platform_browser.c \
	flash_in_memory.c
TEST_FIBERS = test/test_fibers.wasm
TEST_WASI = test/test_wasi.wasm

SERVER = ftwebd_browser.wasm
SERVER_ASYNCIFIED = ftwebd_browser.asyncified.wasm
WASM_BUILD = build/wasm
FTIO_FAKE_IGNORES_SIGPIPE = -D_WASI_EMULATED_SIGNAL
MBEDTLS_WASM_CONFIG = \
	-DMBEDTLS_USER_CONFIG_FILE='"mbedtls_wasm_config.h"' -I. \
	-I$(MBEDTLS_36_DIR)/include
WASM_INC = $(LIBFT_INC) -I$(SANCHO)/core -I$(SANCHO)/api \
	-I$(SANCHO)/setup -I$(SANCHO)/app -I$(SANCHO)/holders $(MBEDTLS_WASM_CONFIG)
PORTAL_PAGE = $(SANCHO)/setup/portal/sc_portal_page.c
HOLDERS_EMBEDDED = $(SANCHO)/holders/sc_holders_embedded.c
SANCHO_UNITS = $(addprefix $(SANCHO)/,$(sort $(SANCHO_APP_UNITS) \
	$(SANCHO_APP_SETUP_UNITS)))
SANCHO_CORE_AND_API = $(wildcard $(SANCHO)/core/*.c $(SANCHO)/api/*.c)
SIMULATED_SCANNER = $(SANCHO)/$(SANCHO_SIMULATED_SCANNER)
SERVER_C = $(PLATFORM_UNITS) $(FIBER_UNITS) $(SANCHO_UNITS) \
	$(SANCHO_CORE_AND_API) $(SIMULATED_SCANNER) $(PORTAL_PAGE) \
	$(HOLDERS_EMBEDDED)
SERVER_OBJ = $(addprefix $(WASM_BUILD)/,$(notdir $(SERVER_C:.c=.o)) \
	sc_fiber_stack.o)
LIBFT_WASM_OBJ = $(addprefix $(WASM_BUILD)/libft/,$(CORE:.c=.o) \
	$(CODEC:.c=.o) $(SCIENCE:.c=.o) $(PLAN:.c=.o))
LIBFT_WASM = $(WASM_BUILD)/libft.a
MBEDTLS_WASM_BUILD = $(WASM_BUILD)/mbedtls
MBEDTLS_WASM_OBJ = $(addprefix $(MBEDTLS_WASM_BUILD)/,$(notdir \
	$(patsubst %.c,%.o,$(wildcard $(MBEDTLS_36_DIR)/library/*.c))))
MBEDTLS_WASM_A = $(WASM_BUILD)/libmbedtls_wasm.a
MBEDTLS_NEEDS_A_3_6_TREE = the browser build compiles mbedTLS 3.6 to wasm: \
	MBEDTLS_36_DIR=<a 3.6 source tree, e.g. $$PICO_SDK_PATH/lib/mbedtls>; \
	$(TOOLS_HINT)
FIBER_EXPORTS = sc_fiber_enter
comma = ,
vpath %.c $(sort $(dir $(SERVER_C)))

all: $(TEST_FIBERS) $(TEST_WASI) $(SERVER_ASYNCIFIED)

units:
	@echo $(addprefix browser/,$(PLATFORM_UNITS) $(FIBER_UNITS)) \
		browser/test/test_fibers.c browser/test/test_wasi.c

test/test_fibers.linked.wasm: test/test_fibers.c $(FIBER_SOURCES) \
		$(FIBER_HEADERS)
	$(check_tools)
	$(WCC) $(WCFLAGS) -I. -I$(SANCHO)/core $(WLDFLAGS) -o $@ \
		test/test_fibers.c $(FIBER_SOURCES)

$(TEST_FIBERS): test/test_fibers.linked.wasm
	$(asyncify_first_prerequisite)

$(TEST_WASI): test/test_wasi.c
	$(check_tools)
	$(WCC) $(WCFLAGS) -o $@ test/test_wasi.c

$(WASM_BUILD)/%.o: %.c
	@mkdir -p $(@D)
	$(WCC) $(WCFLAGS) $(FTIO_FAKE_IGNORES_SIGPIPE) -MMD -MP $(WASM_INC) \
		-c -o $@ $<

$(WASM_BUILD)/sc_fiber_stack.o: sc_fiber_stack.S
	@mkdir -p $(@D)
	$(WCC) $(WCFLAGS) -c -o $@ $<

$(WASM_BUILD)/libft/%.o: $(LIBFT)/%.c
	@mkdir -p $(@D)
	$(WCC) $(WCFLAGS) -MMD -MP $(LIBFT_INC) -c -o $@ $<

$(LIBFT_WASM): $(LIBFT_WASM_OBJ)
	rm -f $@
	$(WAR) rcs $@ $^

mbedtls-3.6-tree:
	@test -f "$(MBEDTLS_36_DIR)/include/mbedtls/build_info.h" || \
	    { echo '$(MBEDTLS_NEEDS_A_3_6_TREE)'; exit 2; }

$(MBEDTLS_WASM_BUILD)/%.o: $(MBEDTLS_36_DIR)/library/%.c mbedtls_wasm_config.h
	@mkdir -p $(@D)
	$(WCC) --target=wasm32-wasip1 --sysroot=$(WASI_SDK)/share/wasi-sysroot \
		-O2 $(MBEDTLS_WASM_CONFIG) -I$(MBEDTLS_36_DIR)/library -c -o $@ $<

$(MBEDTLS_WASM_A): $(MBEDTLS_WASM_OBJ)
	rm -f $@
	$(WAR) rcs $@ $^

$(PORTAL_PAGE): FORCE
	$(MAKE) -C $(SANCHO) setup/portal/sc_portal_page.c

$(HOLDERS_EMBEDDED): FORCE
	$(MAKE) -C $(SANCHO) holders/sc_holders_embedded.c

$(SERVER_OBJ) $(MBEDTLS_WASM_OBJ): | mbedtls-3.6-tree

$(SERVER): $(SERVER_OBJ) $(LIBFT_WASM) $(MBEDTLS_WASM_A)
	$(check_tools)
	$(WCC) $(WCFLAGS) $(WLDFLAGS) -Wl,--gc-sections \
		$(addprefix -Wl$(comma)--export=,$(FIBER_EXPORTS)) -o $@ \
		$(SERVER_OBJ) $(LIBFT_WASM) $(MBEDTLS_WASM_A) \
		-lwasi-emulated-signal -lm

$(SERVER_ASYNCIFIED): $(SERVER)
	$(asyncify_first_prerequisite)

test: $(TEST_FIBERS) $(TEST_WASI)
	$(ONCE) $(NODE) test/run_test_fibers.mjs ./$(TEST_FIBERS)
	$(ONCE) $(NODE) test/run_test_wasi.mjs ./$(TEST_WASI)

clean:
	rm -f test/test_fibers.linked.wasm $(TEST_FIBERS) $(TEST_WASI) \
		$(SERVER) $(SERVER_ASYNCIFIED) $(LIBFT_WASM) $(SERVER_OBJ) \
		$(SERVER_OBJ:.o=.d) $(LIBFT_WASM_OBJ) $(LIBFT_WASM_OBJ:.o=.d) \
		$(MBEDTLS_WASM_A) $(MBEDTLS_WASM_OBJ)

FORCE:
.PHONY: all units test clean mbedtls-3.6-tree FORCE

-include $(SERVER_OBJ:.o=.d) $(LIBFT_WASM_OBJ:.o=.d)
