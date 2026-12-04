# SPDX-License-Identifier: GPL-2.0-or-later
CC ?= cc
CFLAGS ?= -std=c99 -O2 -Wall -Wextra -Wpedantic
.DEFAULT_GOAL := all
LIBFT = ../../libft
include $(LIBFT)/libft.mk
SANCHO = ..
FTIO = ../../ftio
SRC = ftwebd.c ftwebd_core.c http.c task.c outputs.c scanner.c control.c \
	focusmap.c platform.c loop.c tls.c microcode.c
TLS_PKG = mbedtls mbedx509 mbedcrypto
TLS_CFLAGS = $(shell pkg-config --cflags $(TLS_PKG) 2>/dev/null)
TLS_LIBS = $(shell pkg-config --libs $(TLS_PKG) 2>/dev/null || \
	echo -lmbedtls -lmbedx509 -lmbedcrypto)
FTIO_POSIX = $(FTIO)/io_scsi_posix.c $(FTIO)/io_host_posix.c $(FTIO)/sgio.c
FTIO_FAKE = $(FTIO)/test/ftio_fake.c
LIBSANCHO = $(SANCHO)/libsancho.a
CHECKED_THREAD = $(SANCHO)/posix/sc_thread_checked.o
SANCHO_INC = -I$(SANCHO)/core -I$(SANCHO)/api -I$(SANCHO)/setup \
	-I$(SANCHO)/update
INC = $(LIBFT_INC) -I$(FTIO) $(SANCHO_INC)
LIBS = $(LIBSANCHO) $(LIBFT)/libft.a $(TLS_LIBS) -lm -pthread
HEADERS_WITHOUT_THE_FAKES_VERSION_STAMP = \
	$(filter-out sc_version.h,$(wildcard *.h))
DEPS = $(SRC) $(HEADERS_WITHOUT_THE_FAKES_VERSION_STAMP) $(FTIO)/*.h \
	$(SANCHO)/core/*.h $(SANCHO)/api/*.h $(SANCHO)/setup/*.h \
	$(SANCHO)/update/*.h $(LIBSANCHO) $(LIBFT)/libft.a

all: ftwebd

ftwebd: $(DEPS) $(FTIO_POSIX)
	$(CC) $(CFLAGS) $(TLS_CFLAGS) $(INC) -o $@ $(SRC) $(FTIO_POSIX) $(LIBS)

include $(SANCHO)/sources.mk
PORTAL_PAGE = $(SANCHO)/setup/portal/sc_portal_page.c
SETUP_FAKE = setup_fake.c flash_file.c \
	$(addprefix $(SANCHO)/,$(SANCHO_SETUP_UNITS)) $(PORTAL_PAGE)

UPDATE_FAKE = update.c $(addprefix $(SANCHO)/,$(SANCHO_UPDATE_UNITS) \
	$(SANCHO_UPDATE_PSA_UNITS))
ftwebd_fake: $(DEPS) $(FTIO_FAKE) $(SETUP_FAKE) $(UPDATE_FAKE) sc_version.h \
		$(CHECKED_THREAD)
	$(CC) $(CFLAGS) -DFTWEBD_FAKE $(TLS_CFLAGS) $(INC) -o $@ $(SRC) \
		$(SETUP_FAKE) $(UPDATE_FAKE) $(FTIO_FAKE) $(CHECKED_THREAD) $(LIBS)

$(PORTAL_PAGE): FORCE
	$(MAKE) -C $(SANCHO) setup/portal/sc_portal_page.c

sc_version.h: FORCE
	python3 ../../tools/release/release.py stamp $@

test/test_tls: test/test_tls.c tls.c tls.h http.c http.h $(CHECKED_THREAD) \
		$(LIBSANCHO)
	$(CC) $(CFLAGS) $(TLS_CFLAGS) $(INC) -I. -I$(LIBFT) -o $@ test/test_tls.c \
		tls.c http.c $(CHECKED_THREAD) $(LIBSANCHO) $(TLS_LIBS) -pthread

test/test_task: test/test_task.c task.c task.h $(CHECKED_THREAD) \
		$(LIBSANCHO) $(LIBFT)/libft.a
	$(CC) $(CFLAGS) $(INC) -I. -I$(LIBFT) -o $@ test/test_task.c task.c \
		$(CHECKED_THREAD) $(LIBS)

test/test_http: test/test_http.c http.c http.h $(CHECKED_THREAD) $(LIBSANCHO)
	$(CC) $(CFLAGS) $(INC) -I. -I$(LIBFT) -o $@ test/test_http.c http.c \
		$(CHECKED_THREAD) $(LIBSANCHO) -pthread

PICO_STATIC_RAM_BUDGET_BYTES = 216184
ram-budget: ftwebd
	python3 ../../tools/ram_budget.py ftwebd \
		--budget $(PICO_STATIC_RAM_BUDGET_BYTES)

TESTS = test/test_task test/test_tls test/test_http
IS_SANITIZER_BUILD = $(findstring -fsanitize,$(CFLAGS))

test: $(TESTS) $(if $(IS_SANITIZER_BUILD),,ram-budget)
	./test/test_task
	./test/test_tls
	./test/test_http

units:
	@echo $(addprefix server/,$(filter-out $(SANCHO)/%,$(SRC) $(SETUP_FAKE) \
		$(UPDATE_FAKE) $(BROWSER_MAIN)) $(TESTS:=.c))

WASI_SDK ?= $(HOME)/.local/opt/wasi-sdk-34.0-x86_64-linux
MBEDTLS_WASM ?= $(WASI_SDK)/../mbedtls-wasm
SANCHO_BROWSER ?= $(SANCHO)/browser
WCC = $(WASI_SDK)/bin/clang --target=wasm32-wasip1
WAR = $(WASI_SDK)/bin/llvm-ar
WASM_BUILD = build/wasm
WCFLAGS = -std=c99 -O2 -Wall -Wextra -Wpedantic -DFTWEBD_FAKE \
	-DSC_THREAD_BROWSER -DSC_LOCK_CHECKS -D_WASI_EMULATED_SIGNAL
WASM_INC = $(INC) -I$(SANCHO_BROWSER) -I$(MBEDTLS_WASM)/include
WASM_LDFLAGS = -mexec-model=reactor -Wl,-z,stack-size=1048576 \
	-Wl,--gc-sections
FIBER_EXPORTS = sc_fiber_enter
comma = ,
BROWSER_MAIN = ftwebd_browser.c
BROWSER_SERVER = $(BROWSER_MAIN) $(filter-out ftwebd.c loop.c tls.c,$(SRC))
SANCHO_PORTABLE = $(wildcard $(SANCHO)/core/*.c $(SANCHO)/api/*.c)
BROWSER_FIBERS = $(wildcard $(SANCHO_BROWSER)/*.c $(SANCHO_BROWSER)/*.S)
WASM_SRC = $(BROWSER_SERVER) $(SETUP_FAKE) $(UPDATE_FAKE) $(FTIO_FAKE) \
	$(SANCHO_PORTABLE) $(BROWSER_FIBERS)
WASM_OBJ = $(addprefix $(WASM_BUILD)/,$(addsuffix .o,$(notdir \
	$(basename $(WASM_SRC)))))
include $(LIBFT)/sources.mk
LIBFT_WASM_OBJ = $(addprefix $(WASM_BUILD)/libft/,$(CORE:.c=.o) \
	$(CODEC:.c=.o) $(SCIENCE:.c=.o) $(PLAN:.c=.o))
LIBFT_WASM = $(WASM_BUILD)/libft.a
vpath %.c $(sort $(dir $(WASM_SRC)))
vpath %.S $(SANCHO_BROWSER)

$(WASM_BUILD)/%.o: %.c
	@mkdir -p $(@D)
	$(WCC) $(WCFLAGS) -MMD -MP $(WASM_INC) -c -o $@ $<

$(WASM_BUILD)/%.o: %.S
	@mkdir -p $(@D)
	$(WCC) $(WCFLAGS) -MMD -MP $(WASM_INC) -c -o $@ $<

$(WASM_BUILD)/libft/%.o: $(LIBFT)/%.c
	@mkdir -p $(@D)
	$(WCC) $(WCFLAGS) -MMD -MP $(LIBFT_INC) -c -o $@ $<

$(WASM_BUILD)/update.o: sc_version.h

$(WASM_BUILD)/sc_portal_page.o: $(PORTAL_PAGE)
	@mkdir -p $(@D)
	$(WCC) $(WCFLAGS) -MMD -MP $(WASM_INC) -c -o $@ $(PORTAL_PAGE)

$(LIBFT_WASM): $(LIBFT_WASM_OBJ)
	rm -f $@
	$(WAR) rcs $@ $^

ftwebd_browser.wasm: $(WASM_OBJ) $(LIBFT_WASM)
	$(WCC) $(WASM_LDFLAGS) \
		$(addprefix -Wl$(comma)--export=,$(FIBER_EXPORTS)) -o $@ \
		$(WASM_OBJ) $(LIBFT_WASM) $(MBEDTLS_WASM)/lib/libmbedcrypto.a \
		-lwasi-emulated-signal -lm

include $(SANCHO_BROWSER)/browser.mk
ftwebd_browser.asyncified.wasm: ftwebd_browser.wasm
	$(sc_browser_asyncify_first_prerequisite)

$(LIBSANCHO): FORCE
	$(MAKE) -C $(SANCHO) libsancho.a

$(CHECKED_THREAD): FORCE
	$(MAKE) -C $(SANCHO) posix/sc_thread_checked.o

ifndef LIBFT_BUILT
$(LIBFT)/libft.a: FORCE
	$(MAKE) -C $(LIBFT) libft.a
endif

clean:
	rm -f ftwebd ftwebd_fake sc_version.h $(TESTS) ftwebd_browser.wasm \
		ftwebd_browser.asyncified.wasm
	rm -rf build

FORCE:
.PHONY: all test clean ram-budget units FORCE

-include $(WASM_OBJ:.o=.d) $(LIBFT_WASM_OBJ:.o=.d)
