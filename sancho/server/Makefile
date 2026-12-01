# SPDX-License-Identifier: GPL-2.0-or-later
# ftwebd on Linux (the Debian scanner box, tests).
# ftwebd links libsancho.a (the queue, ledger and session run in
# ftwebd's own process) and ftio's SG_IO side; ftwebd_fake the same with
# ftio's scripted fake scanner instead (tests/test_ftwebd.py), as ft and
# ft_fake are built.
CC ?= cc
CFLAGS ?= -std=c99 -O2 -Wall -Wextra -Wpedantic
LIBFT = ../../libft
include $(LIBFT)/libft.mk
SANCHO = ..
FTIO = ../../ftio
SRC = ftwebd.c http.c task.c outputs.c scanner.c control.c focusmap.c platform.c loop.c \
	tls.c microcode.c
# TLS for ftwebd's own https (tls.c): mbedTLS 3.6 (Debian trixie, the
# pico-sdk) or 4.x (tls.c guards the RNG). Another install:
# PKG_CONFIG_PATH=/usr/lib/mbedtls3/pkgconfig make ...
TLS_PKG = mbedtls mbedx509 mbedcrypto
TLS_CFLAGS = $(shell pkg-config --cflags $(TLS_PKG) 2>/dev/null)
TLS_LIBS = $(shell pkg-config --libs $(TLS_PKG) 2>/dev/null || \
	echo -lmbedtls -lmbedx509 -lmbedcrypto)
FTIO_POSIX = $(FTIO)/io_scsi_posix.c $(FTIO)/io_host_posix.c $(FTIO)/sgio.c
FTIO_FAKE = $(FTIO)/test/ftio_fake.c
LIBSANCHO = $(SANCHO)/libsancho.a
# sancho's components ftwebd builds on (sancho/test/layering.sh)
SANCHO_INC = -I$(SANCHO)/core -I$(SANCHO)/api -I$(SANCHO)/setup \
	-I$(SANCHO)/update
INC = $(LIBFT_INC) -I$(FTIO) $(SANCHO_INC)
LIBS = $(LIBSANCHO) $(LIBFT)/libft.a $(TLS_LIBS) -lm -pthread
# the stamp (sc_version.h, below) is ftwebd_fake's alone: ftwebd neither
# includes it nor runs release.py for it
DEPS = $(SRC) $(filter-out sc_version.h,$(wildcard *.h)) $(FTIO)/*.h \
	$(SANCHO)/core/*.h $(SANCHO)/api/*.h $(SANCHO)/setup/*.h \
	$(SANCHO)/update/*.h $(LIBSANCHO) $(LIBFT)/libft.a

all: ftwebd

ftwebd: $(DEPS) $(FTIO_POSIX)
	$(CC) $(CFLAGS) $(TLS_CFLAGS) $(INC) -o $@ $(SRC) $(FTIO_POSIX) $(LIBS)

# the Wi-Fi setup portal (Part A, the Pico's): in ftwebd_fake only, on
# a scripted radio and a flash file; the setup core is portable C from
# sancho/setup/ (SANCHO_SETUP_UNITS), its page made there (sc_portal.h)
include $(SANCHO)/sources.mk
PORTAL_PAGE = $(SANCHO)/setup/portal/sc_portal_page.c
SETUP_FAKE = setup_fake.c flash_file.c \
	$(addprefix $(SANCHO)/,$(SANCHO_SETUP_UNITS)) $(PORTAL_PAGE)

# -DFTWEBD_FAKE: the tests' hook (FTWEBD_FAKE_AUTO_ACK=1: each data
# record freed as it is pushed), never in ftwebd. The fake alone also
# rehearses Sancho's own update (update.c, --update-dir): sancho/update/'s
# units on mbedTLS's PSA, and the running version and build
# stamped from git (sc_version.h)
UPDATE_FAKE = update.c $(addprefix $(SANCHO)/,$(SANCHO_UPDATE_UNITS) \
	$(SANCHO_UPDATE_PSA_UNITS))
ftwebd_fake: $(DEPS) $(FTIO_FAKE) $(SETUP_FAKE) $(UPDATE_FAKE) sc_version.h
	$(CC) $(CFLAGS) -DFTWEBD_FAKE $(TLS_CFLAGS) $(INC) -o $@ $(SRC) \
		$(SETUP_FAKE) $(UPDATE_FAKE) $(FTIO_FAKE) $(LIBS)

$(PORTAL_PAGE): FORCE
	$(MAKE) -C $(SANCHO) setup/portal/sc_portal_page.c

# The version and build a manifest's are compared with (update.c):
# tools/release/release.py stamp, the same git describe and commit count
# release.py signs into the manifest. Run by every make, the file
# rewritten only when they changed (then ftwebd_fake is relinked); never
# kept in git.
sc_version.h: FORCE
	python3 ../../tools/release/release.py stamp $@

# the SAN check (tls.c) on its own: a certificate remade when an
# address is not in it
test/test_tls: test/test_tls.c tls.c tls.h http.c http.h $(LIBSANCHO)
	$(CC) $(CFLAGS) $(TLS_CFLAGS) $(INC) -I. -I$(LIBFT) -o $@ test/test_tls.c \
		tls.c http.c $(LIBSANCHO) $(TLS_LIBS) -pthread

# the whole-file writes (task.c) on their own
test/test_task: test/test_task.c task.c task.h $(LIBSANCHO) \
		$(LIBFT)/libft.a
	$(CC) $(CFLAGS) $(INC) -I. -I$(LIBFT) -o $@ test/test_task.c task.c \
		$(LIBS)

# a parsed head as ftwebd's request, the body's limits, the page's files
# as replies (http.c)
test/test_http: test/test_http.c http.c http.h $(LIBSANCHO)
	$(CC) $(CFLAGS) $(INC) -I. -I$(LIBFT) -o $@ test/test_http.c http.c \
		$(LIBSANCHO)

# the static RAM (.bss + .data) of what the Pico will run, from this
# host build (tools/ram_budget.py; the Pico port, Part A): each trim
# lowers it, so a buffer that grows back fails the test. +88 (Part D):
# the connections' shared sc_conn_config; +24: the microcode and update
# events' numbers (sc_events) and microcode.c's pointer to them
RAM_BUDGET = 217868
ram-budget: ftwebd
	python3 ../../tools/ram_budget.py ftwebd --budget $(RAM_BUDGET)

TESTS = test/test_task test/test_tls test/test_http
test: $(TESTS) ram-budget
	./test/test_task
	./test/test_tls
	./test/test_http

# what this Makefile compiles of server/ (paths from sancho/), for
# sancho's check that every file is built (sancho/test/built.sh)
units:
	@echo $(addprefix server/,$(filter-out $(SANCHO)/%,$(SRC) $(SETUP_FAKE) \
		$(UPDATE_FAKE)) $(TESTS:=.c))

$(LIBSANCHO): FORCE
	$(MAKE) -C $(SANCHO) libsancho.a

$(LIBFT)/libft.a: FORCE
	$(MAKE) -C $(LIBFT) libft.a

clean:
	rm -f ftwebd ftwebd_fake sc_version.h $(TESTS)

FORCE:
.PHONY: all test clean ram-budget units FORCE
