# SPDX-License-Identifier: GPL-2.0-or-later
SC_BROWSER_DIR := $(dir $(lastword $(MAKEFILE_LIST)))
SC_BROWSER_CC = $(WASI_SDK)/bin/clang
WASM_OPT ?= wasm-opt
SC_BROWSER_MAIN_STACK_BYTES = 1048576
SC_BROWSER_CFLAGS = --target=wasm32-wasip1 \
	--sysroot=$(WASI_SDK)/share/wasi-sysroot -std=c99 -O2 -Wall -Wextra \
	-Wpedantic -DSC_THREAD_BROWSER -DSC_LOCK_CHECKS \
	-I$(SC_BROWSER_DIR) -I$(SC_BROWSER_DIR)../core
SC_BROWSER_LDFLAGS = -mexec-model=reactor \
	-Wl,-z,stack-size=$(SC_BROWSER_MAIN_STACK_BYTES)
SC_BROWSER_UNITS = sc_fiber.c sc_thread_browser.c
SC_BROWSER_SOURCES = $(addprefix $(SC_BROWSER_DIR),$(SC_BROWSER_UNITS) \
	sc_fiber_stack.S)
SC_BROWSER_HEADERS = $(SC_BROWSER_DIR)sc_fiber.h \
	$(SC_BROWSER_DIR)../core/sc_thread.h
SC_BROWSER_ASYNCIFY_FLAGS = --asyncify \
	--pass-arg=asyncify-imports@sc_fiber.suspend -O2
SC_BROWSER_TOOLS_HINT = run: eval "$$(tools/site/deps.sh)"
define sc_browser_check_tools
@test -x "$(SC_BROWSER_CC)" || { echo 'no clang in WASI_SDK; $(SC_BROWSER_TOOLS_HINT)'; exit 2; }
@command -v "$(WASM_OPT)" >/dev/null || { echo 'no $(WASM_OPT); $(SC_BROWSER_TOOLS_HINT)'; exit 2; }
endef
define sc_browser_asyncify_first_prerequisite
$(WASM_OPT) $(SC_BROWSER_ASYNCIFY_FLAGS) -o $@ $<
endef
