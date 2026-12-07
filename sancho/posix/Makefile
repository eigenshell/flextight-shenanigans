# SPDX-License-Identifier: GPL-2.0-or-later
CC ?= cc
CFLAGS ?= -std=c99 -O2 -Wall -Wextra -Wpedantic
.DEFAULT_GOAL := all
LIBFT = ../../libft
include $(LIBFT)/libft.mk
SANCHO = ..
include $(SANCHO)/sources.mk
include $(SANCHO)/mbedtls.mk
include ../../mk/archive.mk
FTIO = ../../ftio
SRC = ftwebd.c http.c file_write.c control.c platform.c net_posix.c addresses.c \
	flash_file.c $(addprefix $(SANCHO)/,$(SANCHO_APP_UNITS) \
	$(SANCHO_APP_SETUP_UNITS))
FTIO_POSIX = $(FTIO)/io_scsi_posix.c $(FTIO)/io_host_posix.c $(FTIO)/sgio.c
FTIO_FAKE = $(FTIO)/test/ftio_fake.c
LIBSANCHO = $(SANCHO)/libsancho.a
CHECKED_THREAD = $(SANCHO)/posix/sc_thread_checked.o
SANCHO_INC = -I$(SANCHO)/core -I$(SANCHO)/api -I$(SANCHO)/setup \
	-I$(SANCHO)/app
INC = $(LIBFT_INC) -I$(FTIO) $(SANCHO_INC)
LIBS = $(LIBSANCHO) $(LIBFT)/libft.a $(TLS_LIBS) -lm -pthread
HEADERS_WITHOUT_THE_FAKES_VERSION_STAMP = \
	$(filter-out sc_version.h,$(wildcard *.h))
DEPS = $(SRC) $(HEADERS_WITHOUT_THE_FAKES_VERSION_STAMP) $(FTIO)/*.h \
	$(SANCHO)/core/*.h $(SANCHO)/api/*.h $(SANCHO)/setup/*.h \
	$(SANCHO)/app/*.h $(LIBSANCHO) $(LIBFT)/libft.a \
	$(MBEDTLS_ARCHIVES)

all: ftwebd

ftwebd: $(DEPS) main.c $(FTIO_POSIX) | mbedtls-3.6
	$(CC) $(CFLAGS) $(TLS_CFLAGS) $(INC) -o $@ main.c $(SRC) $(FTIO_POSIX) \
		$(LIBS)

PORTAL_PAGE = $(SANCHO)/setup/portal/sc_portal_page.c
SETUP_FAKE = $(addprefix $(SANCHO)/,$(filter-out \
	$(SANCHO_APP_SETUP_UNITS),$(SANCHO_SETUP_UNITS)) \
	$(SANCHO_APP_PORTAL_UNITS) $(SANCHO_APP_FAKE_PORTAL_UNITS)) $(PORTAL_PAGE)
FAKE_MAIN = test/ftwebd_fake.c

ftwebd_fake: $(DEPS) $(FAKE_MAIN) $(FTIO_FAKE) $(SETUP_FAKE) sc_version.h \
		$(CHECKED_THREAD) | mbedtls-3.6
	$(CC) $(CFLAGS) $(TLS_CFLAGS) $(INC) -I. -o $@ $(FAKE_MAIN) $(SRC) \
		$(SETUP_FAKE) $(FTIO_FAKE) $(CHECKED_THREAD) $(LIBS)

$(PORTAL_PAGE): FORCE
	$(MAKE) -C $(SANCHO) setup/portal/sc_portal_page.c

sc_version.h: FORCE
	python3 ../../tools/release/release.py stamp $@

test/test_file_write: test/test_file_write.c file_write.c file_write.h $(CHECKED_THREAD) \
		$(LIBSANCHO) $(LIBFT)/libft.a $(MBEDTLS_ARCHIVES)
	$(CC) $(CFLAGS) $(INC) -I. -I$(LIBFT) -o $@ test/test_file_write.c file_write.c \
		$(CHECKED_THREAD) $(LIBS)

test/test_http: test/test_http.c http.c http.h $(CHECKED_THREAD) $(LIBSANCHO)
	$(CC) $(CFLAGS) $(INC) -I. -I$(LIBFT) -o $@ test/test_http.c http.c \
		$(CHECKED_THREAD) $(LIBSANCHO) -pthread

PICO_STATIC_RAM_BUDGET_BYTES = 216184
ram-budget: ftwebd
	python3 ../../tools/ram_budget.py ftwebd \
		--budget $(PICO_STATIC_RAM_BUDGET_BYTES) \
		$(addprefix --leave-out ,$(MBEDTLS_ARCHIVES))

TESTS = test/test_file_write test/test_http
IS_SANITIZER_BUILD = $(findstring -fsanitize,$(CFLAGS))

FTIO_SGIO_TEST = $(FTIO)/test/test_sgio

$(FTIO_SGIO_TEST): $(FTIO)/test/test_sgio.c $(FTIO)/sgio.c $(FTIO)/sgio.h
	$(CC) $(CFLAGS) -I$(FTIO) -I$(LIBFT)/test -o $@ $(FTIO)/test/test_sgio.c \
		$(FTIO)/sgio.c

test: $(TESTS) $(FTIO_SGIO_TEST) $(if $(IS_SANITIZER_BUILD),,ram-budget)
	$(FTIO_SGIO_TEST)
	./test/test_file_write
	./test/test_http

units:
	@echo $(addprefix posix/,$(filter-out $(SANCHO)/%,main.c $(SRC) $(SETUP_FAKE) \
		$(FAKE_MAIN)) \
		$(TESTS:=.c))

$(LIBSANCHO): FORCE
	$(MAKE) -C $(SANCHO) libsancho.a

$(CHECKED_THREAD): FORCE
	$(MAKE) -C $(SANCHO) posix/sc_thread_checked.o

ifndef LIBFT_BUILT
$(LIBFT)/libft.a: FORCE
	$(MAKE) -C $(LIBFT) libft.a
endif

clean:
	rm -f ftwebd ftwebd_fake sc_version.h $(TESTS) $(FTIO_SGIO_TEST)

FORCE:
.PHONY: all test clean ram-budget units FORCE
