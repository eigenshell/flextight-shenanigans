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
SRC = ftwebd.c http.c task.c body.c outputs.c scanner.c control.c focusmap.c \
	tls.c ws.c caps.c data_socket.c microcode.c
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
INC = $(LIBFT_INC) -I$(FTIO) -I$(SANCHO)
LIBS = $(LIBSANCHO) $(LIBFT)/libft.a $(TLS_LIBS) -lm -pthread
# the stamp (sc_version.h, below) is ftwebd_fake's alone: ftwebd neither
# includes it nor runs release.py for it
DEPS = $(SRC) $(filter-out sc_version.h,$(wildcard *.h)) $(FTIO)/*.h \
	$(SANCHO)/*.h $(LIBSANCHO) $(LIBFT)/libft.a

all: ftwebd

ftwebd: $(DEPS) $(FTIO_POSIX)
	$(CC) $(CFLAGS) $(TLS_CFLAGS) $(INC) -o $@ $(SRC) $(FTIO_POSIX) $(LIBS)

# the Wi-Fi setup portal (Part A, the Pico's): in ftwebd_fake only, on
# a scripted radio and a flash file; the setup core is portable C from
# sancho/ (SANCHO_SETUP_UNITS), its page made there (sc_portal.h)
include $(SANCHO)/sources.mk
PORTAL_PAGE = $(SANCHO)/portal/sc_portal_page.c
SETUP_FAKE = setup_fake.c flash_file.c \
	$(addprefix $(SANCHO)/,$(SANCHO_SETUP_UNITS)) $(PORTAL_PAGE)

# -DFTWEBD_FAKE: the tests' hook (FTWEBD_FAKE_AUTO_ACK=1: each data
# record freed as it is pushed), never in ftwebd. The fake alone also
# rehearses Sancho's own update (update.c, --update-dir): sancho/'s
# update units on mbedTLS's PSA, and the running version and build
# stamped from git (sc_version.h)
UPDATE_FAKE = update.c $(addprefix $(SANCHO)/,$(SANCHO_UPDATE_UNITS) \
	$(SANCHO_UPDATE_PSA_UNITS))
ftwebd_fake: $(DEPS) $(FTIO_FAKE) $(SETUP_FAKE) $(UPDATE_FAKE) sc_version.h
	$(CC) $(CFLAGS) -DFTWEBD_FAKE $(TLS_CFLAGS) $(INC) -o $@ $(SRC) \
		$(SETUP_FAKE) $(UPDATE_FAKE) $(FTIO_FAKE) $(LIBS)

$(PORTAL_PAGE): FORCE
	$(MAKE) -C $(SANCHO) portal/sc_portal_page.c

# The version and build a manifest's are compared with (update.c):
# tools/release/release.py stamp, the same git describe and commit count
# release.py signs into the manifest. Run by every make, the file
# rewritten only when they changed (then ftwebd_fake is relinked); never
# kept in git.
sc_version.h: FORCE
	python3 ../../tools/release/release.py stamp $@

# the JSON reader and writer (body.c) on their own
test/test_body: test/test_body.c body.c body.h $(LIBSANCHO) $(LIBFT)/libft.a
	$(CC) $(CFLAGS) $(INC) -I. -I$(LIBFT) -o $@ test/test_body.c body.c $(LIBS)

# the SAN check (tls.c) on its own: a certificate remade when an
# address is not in it
test/test_tls: test/test_tls.c tls.c tls.h http.c http.h body.c $(LIBSANCHO)
	$(CC) $(CFLAGS) $(TLS_CFLAGS) $(INC) -I. -I$(LIBFT) -o $@ test/test_tls.c \
		tls.c http.c body.c $(LIBSANCHO) $(TLS_LIBS) -pthread

# the WebSocket codec (ws.c) on its own: RFC 6455's vectors, refusals
test/test_ws: test/test_ws.c ws.c ws.h
	$(CC) $(CFLAGS) $(TLS_CFLAGS) $(INC) -I. -I$(LIBFT) -o $@ test/test_ws.c \
		ws.c $(TLS_LIBS)

# the whole-file writes (task.c) on their own
test/test_task: test/test_task.c task.c task.h body.c $(LIBSANCHO) \
		$(LIBFT)/libft.a
	$(CC) $(CFLAGS) $(INC) -I. -I$(LIBFT) -o $@ test/test_task.c task.c \
		body.c $(LIBS)

# the pool of long-lived connections (caps.c) on its own
test/test_caps: test/test_caps.c caps.c caps.h $(LIBSANCHO)
	$(CC) $(CFLAGS) $(INC) -I. -I$(LIBFT) -o $@ test/test_caps.c caps.c \
		$(LIBSANCHO) -pthread

# the request head and the plain receive that does not wait (http.c)
test/test_http: test/test_http.c http.c http.h body.c $(LIBSANCHO)
	$(CC) $(CFLAGS) $(INC) -I. -I$(LIBFT) -o $@ test/test_http.c http.c \
		body.c $(LIBSANCHO)

# the static RAM (.bss + .data) of what the Pico will run, from this
# host build (tools/ram_budget.py; the Pico port, Part A): each trim
# lowers it, so a buffer that grows back fails the test
RAM_BUDGET = 221163
ram-budget: ftwebd
	python3 ../../tools/ram_budget.py ftwebd --budget $(RAM_BUDGET)

test: test/test_body test/test_task test/test_tls test/test_ws test/test_caps \
		test/test_http ram-budget
	./test/test_body
	./test/test_task
	./test/test_tls
	./test/test_ws
	./test/test_caps
	./test/test_http

$(LIBSANCHO): FORCE
	$(MAKE) -C $(SANCHO) libsancho.a

$(LIBFT)/libft.a: FORCE
	$(MAKE) -C $(LIBFT) libft.a

clean:
	rm -f ftwebd ftwebd_fake sc_version.h test/test_body test/test_task \
		test/test_tls test/test_ws test/test_caps test/test_http

FORCE:
.PHONY: all test clean ram-budget FORCE
