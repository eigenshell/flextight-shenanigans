# SPDX-License-Identifier: GPL-2.0-or-later
# Sancho, the scanner bridge: talks to the scanner through ftio's SCSI
# seam (ftio/io_scsi.h) and hands results back to its caller. One folder
# per component; where a file sits says what it is and where it runs:
#   core/    the scanner core: the SCSI conversation, the queue, the data
#            path, and the platform seams' headers (sc_thread.h,
#            sc_flash.h). Runs anywhere (Linux, the Pico); pure by the
#            scanner tier's rules (purity-core)
#   posix/   sc_thread.h on pthreads (ft, ftwebd); the Pico's is pico/'s
#   api/     the HTTP API core: routes, replies, events, WebSocket. Runs
#            anywhere (ftwebd, the Pico)
#   setup/   the Wi-Fi setup and the microcode step, their pages (portal/)
#   update/  Sancho's own update
#   server/  ftwebd, on Linux (its own Makefile)
#   pico/    the Pico firmware (pico/CMakeLists.txt)
# Which component may include which: test/layering.sh (layering). Each
# component's tests sit in its test/.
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

all: libsancho.a check-core purity-core layering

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

# core/ by the scanner tier's rules (test/purity_core.sh): no heap,
# files, stdio streams, clock or exit; past libft's tier only its seams
# and snprintf. The check must also reject each kind in a sample object
# (test/bad/core_bad.c), as libft's purity-scanner does.
CORE_BAD = malloc free fopen fprintf time exit pthread_mutex_lock \
	io_host_init
test/bad/core_bad.o: test/bad/core_bad.c
	$(CC) $(CFLAGS) -c -o $@ $<

purity-core: $(CORE_OBJ) $(SCANNER_A) test/bad/core_bad.o
	@sh test/purity_core.sh $(SCANNER_A) $(CORE_OBJ)
	@out=$$(sh test/purity_core.sh $(SCANNER_A) test/bad/core_bad.o); \
	test $$? -eq 1 || \
	    { echo "purity-core: the check passed core_bad.o"; exit 1; }; \
	for symbol in $(CORE_BAD); do \
	    echo "$$out" | grep -Eq "[ _]$${symbol}(_chk)?( |$$)" || \
	    { echo "purity-core: the check did not reject $$symbol"; exit 1; }; \
	done

# which component includes which (test/layering.sh); the check must
# also reject each crossing in test/bad/ (a core file that includes api,
# server, libft's science and ftio's host side, and a header by path)
LAYERING_BAD = "core/sc_layering_bad.c includes api/sc_api.h" \
	"core/sc_layering_bad.c includes server/outputs.h" \
	"core/sc_layering_bad.c includes science/ft_dmax_text.h" \
	"core/sc_layering_bad.c includes io_host.h" \
	"core/sc_layering_bad.c includes ../api/sc_conn.h (by path)" \
	"api/sc_layering_bad.c includes setup/sc_setup.h"
layering:
	@sh test/layering.sh
	@out=$$(sh test/layering.sh test/bad); \
	test $$? -eq 1 || \
	    { echo "layering: the check passed test/bad/"; exit 1; }; \
	for line in $(LAYERING_BAD); do \
	    echo "$$out" | grep -Fq "$$line" || \
	    { echo "layering: the check did not reject: $$line"; exit 1; }; \
	done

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

include sources.mk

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

setup/test/test_microcode: setup/test/test_microcode.c \
		$(SANCHO_MICROCODE_UNITS) setup/sc_record.c $(MICROCODE_LIBFT) \
		$(MICROCODE_HEADERS) $(MICROCODE_PAGE)
	$(CC) $(CFLAGS) $(SETUP_INC) -I$(LIBFT)/core -o $@ $< \
		$(SANCHO_MICROCODE_UNITS) setup/sc_record.c $(MICROCODE_LIBFT) \
		$(MICROCODE_PAGE)

test-setup: $(SETUP_TESTS) setup/test/test_microcode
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

update/test/test_update: update/test/test_update.c $(SANCHO_UPDATE_UNITS) \
		$(SANCHO_UPDATE_PSA_UNITS) $(LIBFT)/core/ft.c $(UPDATE_HEADERS)
	$(CC) $(CFLAGS) $(PSA_CFLAGS) -Icore -Iupdate -I$(LIBFT) \
		-I$(LIBFT)/core -o $@ $< $(SANCHO_UPDATE_UNITS) \
		$(SANCHO_UPDATE_PSA_UNITS) $(LIBFT)/core/ft.c $(PSA_LIBS)

test-update: update/test/test_update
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
		$(SETUP_TESTS) $(PORTAL_PAGE) setup/test/test_microcode \
		$(MICROCODE_PAGE) update/test/test_update test/bad/core_bad.o

FORCE:
.PHONY: all check-core purity-core layering test test-setup test-update \
	clean FORCE

# the header dependencies -MMD wrote (none before the first build)
-include $(OBJ:.o=.d)
