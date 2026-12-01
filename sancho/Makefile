# SPDX-License-Identifier: GPL-2.0-or-later
# Sancho, the scanner bridge: talks to the scanner through ftio's SCSI
# seam (ftio/io_scsi.h) and hands results back to its caller. One folder
# per component; where a file sits says what it is and where it runs:
#   core/    the scanner core: the SCSI conversation, the queue, the data
#            path, and the platform seams' headers (sc_thread.h,
#            sc_flash.h). Runs anywhere (Linux, the Pico); pure by the
#            scanner tier's rules (contract)
#   posix/   sc_thread.h on pthreads (ft, ftwebd); the Pico's is pico/'s
#   api/     the HTTP API core: routes, replies, events, WebSocket. Runs
#            anywhere (ftwebd, the Pico)
#   setup/   the Wi-Fi setup and the microcode step, their pages (portal/)
#   update/  Sancho's own update
#   server/  ftwebd, on Linux (its own Makefile)
#   pico/    the Pico firmware (pico/CMakeLists.txt)
# Which component may include which, and what sits at the top:
# test/layering.sh (layering); that every file is built: test/built.sh
# (built); what each portable component's objects may import:
# test/contract.sh (contract). Each component's tests sit in its test/.
#
# Builds libsancho.a (core, posix, api); a program that uses it also
# links ftio (ftio/io_scsi_posix.c + ftio/sgio.c) and libft.
CC ?= cc
CFLAGS ?= -std=c99 -O2 -Wall -Wextra -Wpedantic
LIBFT = ../libft
FTIO = ../ftio
# libft's core only: the layering promise (test/layering.sh). Each
# component sees its own headers and core's; api core's too.
BASE_INC = -I$(FTIO) -I$(LIBFT)/core
CORE_INC = $(BASE_INC) -Icore
API_INC = $(CORE_INC) -Iapi

CORE = $(addprefix core/,sc_connect.c sc_commands.c sc_firmware.c \
	sc_message.c sc_motion.c sc_stream.c sc_scan.c sc_run.c sc_safety.c \
	sc_window.c sc_holder_code.c sc_task.c sc_queue.c sc_ledger.c \
	sc_session.c sc_focusmap.c sc_data.c)
POSIX = posix/sc_thread.c
API = $(addprefix api/,sc_http.c sc_ws.c sc_body.c sc_api_reply.c sc_api.c \
	sc_api_socket.c sc_events.c sc_caps.c sc_conn.c)
SRC = $(CORE) $(POSIX) $(API)
OBJ = $(SRC:.c=.o)
CORE_OBJ = $(CORE:.c=.o)
# mbedTLS: sc_ws's accept key (SHA-1, base64); the Pico links it for TLS
TLS_PKG = mbedtls mbedx509 mbedcrypto
TLS_CFLAGS = $(shell pkg-config --cflags $(TLS_PKG) 2>/dev/null)
TLS_LIBS = $(shell pkg-config --libs $(TLS_PKG) 2>/dev/null || \
	echo -lmbedtls -lmbedx509 -lmbedcrypto)
# libft's scanner tier (SCANNER in libft/sources.mk)
SCANNER_A = $(LIBFT)/libft_scanner.a

include sources.mk

all: libsancho.a check-core contract layering built

# removed first: ar would keep a member that has left SRC, and
# check-core would still see its calls
libsancho.a: $(OBJ)
	rm -f $@
	$(AR) rcs $@ $(OBJ)

# Sancho links only libft's scanner tier, the core units libft's
# purity-scanner keeps free of heap, files, stdio, clock and exit: every
# ft_* that Sancho or the tier itself calls is defined in the tier
check-core: libsancho.a $(SCANNER_A)
	@nm --defined-only $(SCANNER_A) | awk '{print $$3}' | LC_ALL=C sort -u > scanner.syms
	@missing=$$(nm -u libsancho.a $(SCANNER_A) | awk '/ ft_/{print $$2}' | \
	    LC_ALL=C sort -u | LC_ALL=C comm -23 - scanner.syms); rm -f scanner.syms; \
	if [ -n "$$missing" ]; then \
	    echo "check-core: sancho calls libft outside the scanner tier:" $$missing; \
	    exit 1; fi; \
	echo "check-core: ok (libft's scanner tier only)"

# Each check must also reject a deliberately bad sample.
# $(call rejects,CHECK,COMMAND,LINES): COMMAND fails (1) and says each
# of LINES (fixed text, each in "")
rejects = out=$$($(2)); \
	test $$? -eq 1 || { echo "$(1): the check passed its bad sample"; exit 1; }; \
	for line in $(3); do \
	    echo "$$out" | grep -Fq -- "$$line" || \
	    { echo "$(1): the check did not reject: $$line"; exit 1; }; \
	done
# $(call rejects_imports,CHECK,COMMAND,SYMBOLS): the same for imports
# nm reads, each SYMBOL also by its _FORTIFY_SOURCE name
rejects_imports = out=$$($(2)); \
	test $$? -eq 1 || { echo "$(1): the check passed its bad sample"; exit 1; }; \
	for symbol in $(3); do \
	    echo "$$out" | grep -Eq "[ _]$${symbol}(_chk)?( |$$)" || \
	    { echo "$(1): the check did not reject $$symbol"; exit 1; }; \
	done

# What each portable component's objects may import (test/contract.sh):
# past libft's scanner tier rules, the tier's, core's and its own names
# and a few more each. setup/ and update/ are not in libsancho.a: their
# objects are made for the check alone, setup's with its pages' (they
# import nothing; setup's units call them). Not a prerequisite of test:
# a sanitizer's runtime would be an import.
SETUP_OBJ = $(SANCHO_SETUP_UNITS:.c=.o) $(SANCHO_MICROCODE_UNITS:.c=.o)
# setup/portal/'s generated pages, their objects beside setup's own
PAGE_OBJ = setup/sc_portal_page.o setup/sc_microcode_page.o
UPDATE_OBJ = $(SANCHO_UPDATE_UNITS:.c=.o) $(SANCHO_UPDATE_PSA_UNITS:.c=.o)
POSIX_OBJ = $(POSIX:.c=.o)
API_OBJ = $(API:.c=.o)
CONTRACT = sh test/contract.sh
BELOW = $(SCANNER_A) $(CORE_OBJ) --
# the bad samples (test/bad/), one per contract: calls of each kind that
# component must not make; posix's a public name sc_thread.h lacks
CONTRACT_BAD = test/bad/core_bad.o test/bad/api_bad.o \
	test/bad/setup_bad.o test/bad/update_bad.o test/bad/posix_bad.o
CORE_BAD = malloc free fopen fprintf time exit pthread_mutex_lock \
	io_host_init
API_BAD = malloc fopen pthread_mutex_lock
SETUP_BAD = malloc snprintf
UPDATE_BAD = malloc mbedtls_base64_encode
POSIX_BAD = "test/bad/posix_bad.o defines sc_thread_count"
contract: $(SCANNER_A) $(CORE_OBJ) $(API_OBJ) $(POSIX_OBJ) $(SETUP_OBJ) \
		$(PAGE_OBJ) $(UPDATE_OBJ) $(CONTRACT_BAD)
	@$(CONTRACT) core $(BELOW) $(CORE_OBJ)
	@$(CONTRACT) api $(BELOW) $(API_OBJ)
	@$(CONTRACT) setup $(BELOW) $(SETUP_OBJ) $(PAGE_OBJ)
	@$(CONTRACT) update $(BELOW) $(UPDATE_OBJ)
	@$(CONTRACT) posix $(BELOW) $(POSIX_OBJ)
	@$(call rejects_imports,contract (core),\
	    $(CONTRACT) core $(BELOW) test/bad/core_bad.o,$(CORE_BAD))
	@$(call rejects_imports,contract (api),\
	    $(CONTRACT) api $(BELOW) test/bad/api_bad.o,$(API_BAD))
	@$(call rejects_imports,contract (setup),\
	    $(CONTRACT) setup $(BELOW) test/bad/setup_bad.o,$(SETUP_BAD))
	@$(call rejects_imports,contract (update),\
	    $(CONTRACT) update $(BELOW) test/bad/update_bad.o,$(UPDATE_BAD))
	@$(call rejects,contract (posix),\
	    $(CONTRACT) posix $(BELOW) test/bad/posix_bad.o,$(POSIX_BAD))

# core's contract by its old name (the top Makefile's make test)
purity-core: contract

test/bad/%.o: test/bad/%.c
	$(CC) $(CFLAGS) -c -o $@ $<

# which component includes which, and what sits at the top
# (test/layering.sh); the check must also reject each in test/bad_tree/:
# a loose file and a folder at the top, header names twice and one of
# libft's, a core file that includes api, server, libft's science,
# ftio's host side and a header by path, an api file that includes setup
LAYERING_BAD = "stray.c sits at the top" "util/ is no component" \
	"two headers named sc_twice.h: core/sc_twice.h api/sc_twice.h" \
	"two headers named test/helper.h: core/test/helper.h api/test/helper.h" \
	"setup/ft.h has the name of libft's core/ft.h" \
	"core/sc_layering_bad.c includes api/sc_api.h" \
	"core/sc_layering_bad.c includes server/outputs.h" \
	"core/sc_layering_bad.c includes science/ft_dmax_text.h" \
	"core/sc_layering_bad.c includes io_host.h" \
	"core/sc_layering_bad.c includes ../api/sc_conn.h (by path)" \
	"api/sc_layering_bad.c includes setup/sc_setup.h"
layering:
	@sh test/layering.sh
	@$(call rejects,layering,sh test/layering.sh test/bad_tree,$(LAYERING_BAD))

# every source built, as its folder's component, and every test run
# (test/built.sh). The server's lists are its Makefile's (make -C server
# units), pico/'s the bare names in its CMakeLists.txt's *_SOURCES
# lists; what make test runs, each ./ word make -n prints.
PICO_LISTS = /^set\([A-Z_]*SOURCES$$/,/^\)/
PICO_UNITS = sed -n -E \
	'$(PICO_LISTS)s/^[[:space:]]+([a-z0-9_]+\.c)$$/pico\/\1/p' \
	pico/CMakeLists.txt
RUNS = tr ' ;' '\n\n' | sed -n 's|^\./||p'
DRY = $(MAKE) -n -s --no-print-directory
BUILT_LISTS = core: $(CORE) $(CORE_TESTS:=.c) posix: $(POSIX) \
	api: $(API) $(API_TESTS:=.c) \
	setup: $(SANCHO_SETUP_UNITS) $(SANCHO_MICROCODE_UNITS) \
	$(SETUP_TESTS:=.c) $(MICROCODE_TESTS:=.c) \
	update: $(SANCHO_UPDATE_UNITS) $(SANCHO_UPDATE_PSA_UNITS) \
	$(UPDATE_TESTS:=.c) \
	server: $$($(MAKE) -s --no-print-directory -C server units) \
	pico: $$($(PICO_UNITS)) \
	run: $$($(DRY) test | $(RUNS)) \
	$$($(DRY) -C server test | $(RUNS) | sed 's|^|server/|')
# the check must also reject test/bad_tree/'s: a file listed but
# missing, one listed as another component's, files no list names, a
# test listed but never run
BUILT_BAD = "core/sc_gone.c is listed but missing" \
	"api lists core/sc_layering_bad.c, which sits in core/" \
	"core/sc_layering_bad.c is in none of core's build lists" \
	"api/sc_layering_bad.c is in none of api's build lists" \
	"core/test/test_never is listed but make test never runs it"
built:
	@sh test/built.sh . $(BUILT_LISTS)
	@$(call rejects,built,sh test/built.sh test/bad_tree \
	    core: core/sc_gone.c core/test/test_never.c \
	    api: core/sc_layering_bad.c run:,$(BUILT_BAD))

$(LIBFT)/libft_scanner.a: FORCE
	$(MAKE) -C $(LIBFT) libft_scanner.a

# -MMD writes x.d beside x.o: the headers x.c included (its own, ftio's,
# libft's), as make rules read back at the end of this file. -MP adds an
# empty rule per header, so deleting one is no error.
DEPFLAGS = -MMD -MP
core/%.o: core/%.c
	$(CC) $(CFLAGS) $(DEPFLAGS) $(CORE_INC) -c -o $@ $<

posix/%.o: posix/%.c
	$(CC) $(CFLAGS) $(DEPFLAGS) $(CORE_INC) -c -o $@ $<

api/%.o: api/%.c
	$(CC) $(CFLAGS) $(DEPFLAGS) $(API_INC) -c -o $@ $<

api/sc_ws.o: api/sc_ws.c
	$(CC) $(CFLAGS) $(TLS_CFLAGS) $(DEPFLAGS) $(API_INC) -c -o $@ $<

# setup's and update's objects, for their contracts alone (their tests
# and ftwebd_fake compile the sources)
setup/%.o: setup/%.c
	$(CC) $(CFLAGS) $(DEPFLAGS) -Icore -Isetup -I$(LIBFT)/core -c -o $@ $<

setup/%_page.o: setup/portal/%_page.c
	$(CC) $(CFLAGS) -Isetup -c -o $@ $<

update/%.o: update/%.c
	$(CC) $(CFLAGS) $(DEPFLAGS) -Icore -Iupdate -I$(LIBFT)/core -c -o $@ $<

update/sc_update_psa.o: update/sc_update_psa.c
	$(CC) $(CFLAGS) $(PSA_CFLAGS) $(DEPFLAGS) -Icore -Iupdate \
		-I$(LIBFT)/core -c -o $@ $<

# the tests, on ftio's scripted fake scanner (ftio/test/ftio_fake.c):
# each test_window mode runs in a fresh process (sc_run's first-scan hold
# and the fake's virtual clock are per process) and compares the fake's
# CDB log with one captured from ft, <mode>.cdb in SC_FIXTURES. Those
# logs are kept out of the repository: a missing one is skipped (said),
# the scan's own checks still run.
SC_FIXTURES ?= ../notes/fixtures/sancho
FAKE = $(FTIO)/test/ftio_fake.c
TEST_LIBS = libsancho.a $(SCANNER_A) $(TLS_LIBS) -lm -pthread
FAKE_ENV = FTIO_FAKE_DEVS=micro-scan FTIO_FAKE_IMAGE=
WINDOW_LOG = core/test/window.log
CORE_TESTS = core/test/test_window core/test/test_ledger \
	core/test/test_session core/test/test_queue core/test/test_focusmap \
	core/test/test_data
API_TESTS = api/test/test_http api/test/test_ws api/test/test_body \
	api/test/test_api api/test/test_events api/test/test_caps
TESTS = $(CORE_TESTS) $(API_TESTS)
WINDOW_CASES = share detail preview crop

$(CORE_TESTS): %: %.c $(FAKE) libsancho.a $(SCANNER_A) $(LIBFT)/test/ftest.h
	$(CC) $(CFLAGS) $(CORE_INC) -I$(LIBFT) -o $@ $< $(FAKE) $(TEST_LIBS)

$(API_TESTS): %: %.c $(FAKE) libsancho.a $(SCANNER_A) $(LIBFT)/test/ftest.h
	$(CC) $(CFLAGS) $(API_INC) -I$(LIBFT) -o $@ $< $(FAKE) $(TEST_LIBS)

# the Wi-Fi setup core (SANCHO_SETUP_UNITS, setup spec Part A), on its
# own: no libsancho, no ftio; a RAM flash (setup/test/flash_ram.h) and a
# scripted radio. Its page, setup/portal/setup.html, as C bytes
# (sc_portal.h; the Pico's CMake runs the same command), never kept in
# git.
SETUP_INC = -Icore -Isetup -I$(LIBFT)
PORTAL_PAGE = setup/portal/sc_portal_page.c
SETUP_TESTS = setup/test/test_record setup/test/test_config \
	setup/test/test_setup
SETUP_HEADERS = core/sc_flash.h setup/sc_record.h setup/sc_config.h \
	setup/sc_setup.h setup/sc_portal.h setup/test/flash_ram.h \
	$(LIBFT)/test/ftest.h

$(PORTAL_PAGE): setup/portal/setup.html setup/portal/embed.py
	python3 setup/portal/embed.py setup/portal/setup.html $@

$(SETUP_TESTS): %: %.c $(SANCHO_SETUP_UNITS) $(SETUP_HEADERS) $(PORTAL_PAGE)
	$(CC) $(CFLAGS) $(SETUP_INC) -o $@ $< $(SANCHO_SETUP_UNITS) $(PORTAL_PAGE)

# the microcode step (SANCHO_MICROCODE_UNITS, setup spec Part C) on the
# same RAM flash, with libft's check; its page, setup/portal/microcode.html,
# as C bytes (sc_microcode_page.h) by the same script
MICROCODE_PAGE = setup/portal/sc_microcode_page.c
MICROCODE_LIBFT = $(LIBFT)/core/ft_sha256.c $(LIBFT)/core/ft_microcode.c
MICROCODE_HEADERS = core/sc_flash.h setup/sc_record.h setup/sc_setup.h \
	setup/sc_microcode.h setup/sc_microcode_store.h \
	setup/sc_microcode_page.h setup/test/flash_ram.h \
	$(LIBFT)/core/ft_microcode.h $(LIBFT)/core/ft_sha256.h \
	$(LIBFT)/test/ftest.h

$(MICROCODE_PAGE): setup/portal/microcode.html setup/portal/embed.py
	python3 setup/portal/embed.py setup/portal/microcode.html $@ \
		sc_microcode_page sc_microcode_page.h

MICROCODE_TESTS = setup/test/test_microcode
$(MICROCODE_TESTS): %: %.c \
		$(SANCHO_MICROCODE_UNITS) setup/sc_record.c $(MICROCODE_LIBFT) \
		$(MICROCODE_HEADERS) $(MICROCODE_PAGE)
	$(CC) $(CFLAGS) $(SETUP_INC) -I$(LIBFT)/core -o $@ $< \
		$(SANCHO_MICROCODE_UNITS) setup/sc_record.c $(MICROCODE_LIBFT) \
		$(MICROCODE_PAGE)

test-setup: $(SETUP_TESTS) $(MICROCODE_TESTS)
	./setup/test/test_record
	./setup/test/test_config
	./setup/test/test_setup
	./setup/test/test_microcode

# Sancho's own update (SANCHO_UPDATE_UNITS, update spec) on its own: a
# RAM flash of its own and the idle gate scripted; SHA-256 and the
# signature on mbedTLS's PSA (SANCHO_UPDATE_PSA_UNITS), 3.6 or 4.x as
# ftwebd's TLS (another install: PKG_CONFIG_PATH=...)
PSA_CFLAGS = $(shell pkg-config --cflags mbedcrypto 2>/dev/null)
PSA_LIBS = $(shell pkg-config --libs mbedcrypto 2>/dev/null || \
	echo -lmbedcrypto)
UPDATE_HEADERS = core/sc_flash.h update/sc_slot.h update/sc_update.h \
	update/sc_update_psa.h $(LIBFT)/core/ft.h $(LIBFT)/test/ftest.h

UPDATE_TESTS = update/test/test_update
$(UPDATE_TESTS): %: %.c $(SANCHO_UPDATE_UNITS) \
		$(SANCHO_UPDATE_PSA_UNITS) $(LIBFT)/core/ft.c $(UPDATE_HEADERS)
	$(CC) $(CFLAGS) $(PSA_CFLAGS) -Icore -Iupdate -I$(LIBFT) \
		-I$(LIBFT)/core -o $@ $< $(SANCHO_UPDATE_UNITS) \
		$(SANCHO_UPDATE_PSA_UNITS) $(LIBFT)/core/ft.c $(PSA_LIBS)

test-update: $(UPDATE_TESTS)
	./update/test/test_update

test: $(TESTS) test-setup test-update
	./core/test/test_ledger
	./core/test/test_session
	./core/test/test_queue
	./core/test/test_focusmap
	./core/test/test_data
	./api/test/test_http
	./api/test/test_ws
	./api/test/test_body
	./api/test/test_api
	./api/test/test_events
	./api/test/test_caps
	./core/test/test_window pins
	rm -f $(WINDOW_LOG)
	$(FAKE_ENV) FTIO_FAKE_LOG=$(WINDOW_LOG) ./core/test/test_window refuse
	@for c in $(WINDOW_CASES); do \
	    rm -f $(WINDOW_LOG); \
	    $(FAKE_ENV) FTIO_FAKE_LOG=$(WINDOW_LOG) \
	        ./core/test/test_window $$c $(SC_FIXTURES)/$$c.cdb || exit 1; \
	done
	rm -f $(WINDOW_LOG)

clean:
	rm -f $(OBJ) $(OBJ:.o=.d) libsancho.a scanner.syms $(TESTS) $(WINDOW_LOG) \
		$(SETUP_TESTS) $(PORTAL_PAGE) $(MICROCODE_TESTS) \
		$(MICROCODE_PAGE) $(UPDATE_TESTS) $(CONTRACT_BAD) \
		$(SETUP_OBJ) $(SETUP_OBJ:.o=.d) $(PAGE_OBJ) \
		$(UPDATE_OBJ) $(UPDATE_OBJ:.o=.d)

FORCE:
.PHONY: all check-core contract purity-core layering built test test-setup \
	test-update clean FORCE

# the header dependencies -MMD wrote (none before the first build)
-include $(OBJ:.o=.d) $(SETUP_OBJ:.o=.d) $(UPDATE_OBJ:.o=.d)
