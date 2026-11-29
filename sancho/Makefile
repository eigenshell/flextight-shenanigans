# SPDX-License-Identifier: GPL-2.0-or-later
# Sancho, the scanner bridge: talks to the scanner through ftio's SCSI
# seam (ftio/io_scsi.h) and hands results back to its caller. Builds
# libsancho.a; a program that uses it also links ftio
# (ftio/io_scsi_posix.c + ftio/sgio.c) and libft.
CC ?= cc
CFLAGS ?= -std=c99 -O2 -Wall -Wextra -Wpedantic
LIBFT = ../libft
FTIO = ../ftio
# libft's core only: the layering promise (libft/test/layering.sh)
INC = -I$(FTIO) -I$(LIBFT)/core

SRC = sc_connect.c sc_commands.c sc_firmware.c sc_message.c sc_motion.c \
	sc_stream.c sc_scan.c sc_run.c sc_safety.c \
	sc_window.c sc_holder_code.c sc_thread.c sc_task.c sc_queue.c \
	sc_ledger.c sc_session.c sc_focusmap.c sc_data.c sc_http.c sc_ws.c \
	sc_body.c sc_api_reply.c sc_api.c sc_api_socket.c sc_events.c sc_caps.c \
	sc_conn.c
OBJ = $(SRC:.c=.o)
# mbedTLS: sc_ws's accept key (SHA-1, base64); the Pico links it for TLS
TLS_PKG = mbedtls mbedx509 mbedcrypto
TLS_CFLAGS = $(shell pkg-config --cflags $(TLS_PKG) 2>/dev/null)
TLS_LIBS = $(shell pkg-config --libs $(TLS_PKG) 2>/dev/null || \
	echo -lmbedtls -lmbedx509 -lmbedcrypto)
# libft's scanner tier (SCANNER in libft/sources.mk)
SCANNER_A = $(LIBFT)/libft_scanner.a

all: libsancho.a check-core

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

$(LIBFT)/libft_scanner.a: FORCE
	$(MAKE) -C $(LIBFT) libft_scanner.a

# -MMD writes sc_x.d beside sc_x.o: the headers sc_x.c included (its
# own, ftio's, libft's), as make rules read back at the end of this
# file. -MP adds an empty rule per header, so deleting one is no error.
DEPFLAGS = -MMD -MP
%.o: %.c
	$(CC) $(CFLAGS) $(DEPFLAGS) $(INC) -c -o $@ $<

sc_ws.o: sc_ws.c
	$(CC) $(CFLAGS) $(TLS_CFLAGS) $(DEPFLAGS) $(INC) -c -o $@ $<

# the tests, on ftio's scripted fake scanner (ftio/test/ftio_fake.c):
# each test_window mode runs in a fresh process (sc_run's first-scan hold
# and the fake's virtual clock are per process) and compares the fake's
# CDB log with one captured from ft, <mode>.cdb in SC_FIXTURES. Those
# logs are kept out of the repository: a missing one is skipped (said),
# the scan's own checks still run.
SC_FIXTURES ?= ../notes/fixtures/sancho
TEST_INC = $(INC) -I. -I$(LIBFT)
FAKE = $(FTIO)/test/ftio_fake.c
TEST_LIBS = libsancho.a $(SCANNER_A) $(TLS_LIBS) -lm -pthread
FAKE_ENV = FTIO_FAKE_DEVS=micro-scan FTIO_FAKE_IMAGE=
WINDOW_LOG = test/window.log
TESTS = test/test_window test/test_ledger test/test_session test/test_queue \
	test/test_focusmap test/test_data test/test_http test/test_ws test/test_body \
	test/test_api test/test_events test/test_caps
WINDOW_CASES = share detail preview crop

$(TESTS): test/%: test/%.c $(FAKE) libsancho.a $(SCANNER_A) \
		$(LIBFT)/test/ftest.h
	$(CC) $(CFLAGS) $(TEST_INC) -o $@ $< $(FAKE) $(TEST_LIBS)

include sources.mk

# the Wi-Fi setup core (SANCHO_SETUP_UNITS, setup spec Part A), on its
# own: no libsancho, no ftio; a RAM flash (test/flash_ram.h) and a
# scripted radio. Its page, portal/setup.html, as C bytes (sc_portal.h;
# the Pico's CMake runs the same command), never kept in git.
PORTAL_PAGE = portal/sc_portal_page.c
SETUP_TESTS = test/test_record test/test_config test/test_setup
SETUP_HEADERS = sc_flash.h sc_record.h sc_config.h sc_setup.h sc_portal.h \
	test/flash_ram.h $(LIBFT)/test/ftest.h

$(PORTAL_PAGE): portal/setup.html portal/embed.py
	python3 portal/embed.py portal/setup.html $@

$(SETUP_TESTS): test/%: test/%.c $(SANCHO_SETUP_UNITS) $(SETUP_HEADERS) \
		$(PORTAL_PAGE)
	$(CC) $(CFLAGS) -I. -I$(LIBFT) -o $@ $< $(SANCHO_SETUP_UNITS) $(PORTAL_PAGE)

# the microcode step (SANCHO_MICROCODE_UNITS, setup spec Part C) on the
# same RAM flash, with libft's check; its page, portal/microcode.html, as
# C bytes (sc_microcode_page.h) by the same script
MICROCODE_PAGE = portal/sc_microcode_page.c
MICROCODE_LIBFT = $(LIBFT)/core/ft_sha256.c $(LIBFT)/core/ft_microcode.c
MICROCODE_HEADERS = sc_flash.h sc_record.h sc_setup.h sc_microcode.h \
	sc_microcode_store.h sc_microcode_page.h test/flash_ram.h \
	$(LIBFT)/core/ft_microcode.h $(LIBFT)/core/ft_sha256.h \
	$(LIBFT)/test/ftest.h

$(MICROCODE_PAGE): portal/microcode.html portal/embed.py
	python3 portal/embed.py portal/microcode.html $@ sc_microcode_page \
		sc_microcode_page.h

test/test_microcode: test/test_microcode.c $(SANCHO_MICROCODE_UNITS) \
		sc_record.c $(MICROCODE_LIBFT) $(MICROCODE_HEADERS) $(MICROCODE_PAGE)
	$(CC) $(CFLAGS) -I. -I$(LIBFT) -I$(LIBFT)/core -o $@ $< \
		$(SANCHO_MICROCODE_UNITS) sc_record.c $(MICROCODE_LIBFT) \
		$(MICROCODE_PAGE)

test-setup: $(SETUP_TESTS) test/test_microcode
	./test/test_record
	./test/test_config
	./test/test_setup
	./test/test_microcode

# Sancho's own update (SANCHO_UPDATE_UNITS, update spec) on its own: a
# RAM flash of its own and the idle gate scripted; SHA-256 and the
# signature on mbedTLS's PSA (SANCHO_UPDATE_PSA_UNITS), 3.6 or 4.x as
# ftwebd's TLS (another install: PKG_CONFIG_PATH=...)
PSA_CFLAGS = $(shell pkg-config --cflags mbedcrypto 2>/dev/null)
PSA_LIBS = $(shell pkg-config --libs mbedcrypto 2>/dev/null || \
	echo -lmbedcrypto)
UPDATE_HEADERS = sc_flash.h sc_slot.h sc_update.h sc_update_psa.h \
	$(LIBFT)/core/ft.h $(LIBFT)/test/ftest.h

test/test_update: test/test_update.c $(SANCHO_UPDATE_UNITS) \
		$(SANCHO_UPDATE_PSA_UNITS) $(LIBFT)/core/ft.c $(UPDATE_HEADERS)
	$(CC) $(CFLAGS) $(PSA_CFLAGS) -I. -I$(LIBFT) -I$(LIBFT)/core -o $@ $< \
		$(SANCHO_UPDATE_UNITS) $(SANCHO_UPDATE_PSA_UNITS) $(LIBFT)/core/ft.c \
		$(PSA_LIBS)

test-update: test/test_update
	./test/test_update

test: $(TESTS) test-setup test-update
	./test/test_ledger
	./test/test_session
	./test/test_queue
	./test/test_focusmap
	./test/test_data
	./test/test_http
	./test/test_ws
	./test/test_body
	./test/test_api
	./test/test_events
	./test/test_caps
	./test/test_window pins
	rm -f $(WINDOW_LOG)
	$(FAKE_ENV) FTIO_FAKE_LOG=$(WINDOW_LOG) ./test/test_window refuse
	@for c in $(WINDOW_CASES); do \
	    rm -f $(WINDOW_LOG); \
	    $(FAKE_ENV) FTIO_FAKE_LOG=$(WINDOW_LOG) \
	        ./test/test_window $$c $(SC_FIXTURES)/$$c.cdb || exit 1; \
	done
	rm -f $(WINDOW_LOG)

clean:
	rm -f $(OBJ) $(OBJ:.o=.d) libsancho.a scanner.syms $(TESTS) $(WINDOW_LOG) \
		$(SETUP_TESTS) $(PORTAL_PAGE) test/test_microcode $(MICROCODE_PAGE) \
		test/test_update

FORCE:
.PHONY: all check-core test test-setup test-update clean FORCE

# the header dependencies -MMD wrote (none before the first build)
-include $(OBJ:.o=.d)
