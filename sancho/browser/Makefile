# SPDX-License-Identifier: GPL-2.0-or-later
.DEFAULT_GOAL := all
include browser.mk
NODE ?= node
TEST_FIBERS = test/test_fibers.wasm
TEST_WASI = test/test_wasi.wasm

all: $(TEST_FIBERS) $(TEST_WASI)

units:
	@echo $(addprefix browser/,$(SC_BROWSER_UNITS)) \
		browser/test/test_fibers.c browser/test/test_wasi.c

test/test_fibers.linked.wasm: test/test_fibers.c $(SC_BROWSER_SOURCES) \
		$(SC_BROWSER_HEADERS)
	$(sc_browser_check_tools)
	$(SC_BROWSER_CC) $(SC_BROWSER_CFLAGS) $(SC_BROWSER_LDFLAGS) -o $@ \
		test/test_fibers.c $(SC_BROWSER_SOURCES)

$(TEST_FIBERS): test/test_fibers.linked.wasm
	$(sc_browser_asyncify_first_prerequisite)

$(TEST_WASI): test/test_wasi.c
	$(sc_browser_check_tools)
	$(SC_BROWSER_CC) $(SC_BROWSER_CFLAGS) -o $@ test/test_wasi.c

test: $(TEST_FIBERS) $(TEST_WASI)
	$(NODE) test/run_test_fibers.mjs ./$(TEST_FIBERS)
	$(NODE) test/run_test_wasi.mjs ./$(TEST_WASI)

clean:
	rm -f test/test_fibers.linked.wasm $(TEST_FIBERS) $(TEST_WASI)

.PHONY: all units test clean
