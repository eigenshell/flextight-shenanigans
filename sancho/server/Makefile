# SPDX-License-Identifier: GPL-2.0-or-later
CC ?= cc
CFLAGS ?= -std=c99 -O2 -Wall -Wextra -Wpedantic
.DEFAULT_GOAL := all
LIBFT = ../../libft
include $(LIBFT)/libft.mk
SANCHO = ..
include $(SANCHO)/sources.mk
FTIO = ../../ftio
SRC = ftwebd.c http.c task.c control.c focusmap.c platform.c loop.c tls.c \
	flash_file.c $(addprefix $(SANCHO)/,$(SANCHO_APP_UNITS) \
	$(SANCHO_APP_SETUP_UNITS))
TLS_PKG = mbedtls mbedx509 mbedcrypto
TLS_CFLAGS = $(shell pkg-config --cflags $(TLS_PKG) 2>/dev/null)
TLS_LIBS = $(shell pkg-config --libs $(TLS_PKG) 2>/dev/null || \
	echo -lmbedtls -lmbedx509 -lmbedcrypto)
FTIO_POSIX = $(FTIO)/io_scsi_posix.c $(FTIO)/io_host_posix.c $(FTIO)/sgio.c
FTIO_FAKE = $(FTIO)/test/ftio_fake.c
LIBSANCHO = $(SANCHO)/libsancho.a
CHECKED_THREAD = $(SANCHO)/posix/sc_thread_checked.o
SANCHO_INC = -I$(SANCHO)/core -I$(SANCHO)/api -I$(SANCHO)/setup \
	-I$(SANCHO)/update -I$(SANCHO)/app
INC = $(LIBFT_INC) -I$(FTIO) $(SANCHO_INC)
LIBS = $(LIBSANCHO) $(LIBFT)/libft.a $(TLS_LIBS) -lm -pthread
HEADERS_WITHOUT_THE_FAKES_VERSION_STAMP = \
	$(filter-out sc_version.h,$(wildcard *.h))
DEPS = $(SRC) $(HEADERS_WITHOUT_THE_FAKES_VERSION_STAMP) $(FTIO)/*.h \
	$(SANCHO)/core/*.h $(SANCHO)/api/*.h $(SANCHO)/setup/*.h \
	$(SANCHO)/update/*.h $(SANCHO)/app/*.h $(LIBSANCHO) $(LIBFT)/libft.a

all: ftwebd

ftwebd: $(DEPS) $(FTIO_POSIX)
	$(CC) $(CFLAGS) $(TLS_CFLAGS) $(INC) -o $@ $(SRC) $(FTIO_POSIX) $(LIBS)

PORTAL_PAGE = $(SANCHO)/setup/portal/sc_portal_page.c
SETUP_FAKE = setup_fake.c $(addprefix $(SANCHO)/,$(filter-out \
	$(SANCHO_APP_SETUP_UNITS),$(SANCHO_SETUP_UNITS))) $(PORTAL_PAGE)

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
		$(UPDATE_FAKE)) $(TESTS:=.c))

$(LIBSANCHO): FORCE
	$(MAKE) -C $(SANCHO) libsancho.a

$(CHECKED_THREAD): FORCE
	$(MAKE) -C $(SANCHO) posix/sc_thread_checked.o

ifndef LIBFT_BUILT
$(LIBFT)/libft.a: FORCE
	$(MAKE) -C $(LIBFT) libft.a
endif

clean:
	rm -f ftwebd ftwebd_fake sc_version.h $(TESTS)

FORCE:
.PHONY: all test clean ram-budget units FORCE
