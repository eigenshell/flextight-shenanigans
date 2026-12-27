# SPDX-License-Identifier: GPL-2.0-or-later
CC ?= cc
CFLAGS ?= -std=c99 -O2 -Wall -Wextra -Wpedantic
.DEFAULT_GOAL := all
LIBFT = ../../libft
include $(LIBFT)/libft.mk
SANCHO = ..
include $(SANCHO)/sources.mk
include ../../mk/mbedtls.mk
include ../../mk/archive.mk
include ../../mk/once.mk
PORTAL_PAGE = $(SANCHO)/setup/portal/sc_portal_page.c
HOLDERS_EMBEDDED = $(SANCHO)/holders/sc_holders_embedded.c
SRC = ftwebd.c http.c file_write.c control.c platform.c net_posix.c addresses.c \
	flash_file.c holders_dir.c $(addprefix $(SANCHO)/,$(SANCHO_APP_UNITS) \
	$(SANCHO_APP_SETUP_UNITS)) $(PORTAL_PAGE) $(HOLDERS_EMBEDDED)
SCSI_DRIVER = io_scsi_posix.c io_host_posix.c sgio.c
SIMULATED_SCANNER = $(SANCHO)/$(SANCHO_SIMULATED_SCANNER)
EMULATED_SCANNER = $(addprefix $(SANCHO)/,$(SANCHO_EMULATED_SCANNER))
LIBSANCHO = $(SANCHO)/libsancho.a
CHECKED_THREAD = $(SANCHO)/posix/sc_thread_checked.o
SANCHO_INC = -I$(SANCHO)/core -I$(SANCHO)/api -I$(SANCHO)/setup \
	-I$(SANCHO)/app -I$(SANCHO)/holders
INC = $(LIBFT_INC) $(SANCHO_INC)
LIBS = $(LIBSANCHO) $(LIBFT)/libft.a $(TLS_LIBS) -lm -pthread
HEADERS_WITHOUT_THE_FAKES_VERSION_STAMP = \
	$(filter-out sc_version.h,$(wildcard *.h))
DEPS = $(SRC) $(HEADERS_WITHOUT_THE_FAKES_VERSION_STAMP) \
	$(SANCHO)/core/*.h $(SANCHO)/api/*.h $(SANCHO)/setup/*.h \
	$(SANCHO)/app/*.h $(LIBSANCHO) $(LIBFT)/libft.a \
	$(MBEDTLS_ARCHIVES)

all: ftwebd

ftwebd: $(DEPS) main.c $(SCSI_DRIVER) | mbedtls-3.6
	$(CC) $(CFLAGS) $(TLS_CFLAGS) $(INC) -o $@ main.c $(SRC) $(SCSI_DRIVER) \
		$(LIBS)

SETUP_FAKE = test/scripted_wifi.c
SIMULATED_MAIN = test/ftwebd_simulated.c

ftwebd_simulated: $(DEPS) $(SIMULATED_MAIN) $(SIMULATED_SCANNER) $(SETUP_FAKE) sc_version.h \
		$(CHECKED_THREAD) | mbedtls-3.6
	$(CC) $(CFLAGS) $(TLS_CFLAGS) $(INC) -I. -o $@ $(SIMULATED_MAIN) $(SRC) \
		$(SETUP_FAKE) $(SIMULATED_SCANNER) $(CHECKED_THREAD) $(LIBS)

ftwebd_emulated: $(DEPS) main.c $(EMULATED_SCANNER) | mbedtls-3.6
	$(CC) $(CFLAGS) $(TLS_CFLAGS) $(INC) -o $@ main.c $(SRC) \
		$(EMULATED_SCANNER) $(LIBS)

PICO = $(SANCHO)/pico
PICO_SCSI_ON_THE_EMULATED_BUS = $(PICO)/io_scsi_pico.c $(PICO)/sc_pico_scsi.c \
	$(PICO)/sc_pico_bus_diary.c $(PICO)/test/emulated_bus.c \
	$(SANCHO)/$(SANCHO_EMULATED_HOST)

ftwebd_pico_emulated: $(DEPS) main.c $(PICO_SCSI_ON_THE_EMULATED_BUS) \
		$(PICO)/*.h | mbedtls-3.6
	$(CC) $(CFLAGS) $(TLS_CFLAGS) $(INC) -I$(PICO) -o $@ main.c $(SRC) \
		$(PICO_SCSI_ON_THE_EMULATED_BUS) $(LIBS)

$(PORTAL_PAGE): FORCE
	$(MAKE) -C $(SANCHO) setup/portal/sc_portal_page.c

$(HOLDERS_EMBEDDED): FORCE
	$(MAKE) -C $(SANCHO) holders/sc_holders_embedded.c

sc_version.h: FORCE
	python3 ../../tools/release/release.py stamp $@

test/test_file_write: test/test_file_write.c file_write.c file_write.h $(CHECKED_THREAD) \
		$(LIBSANCHO) $(LIBFT)/libft.a $(MBEDTLS_ARCHIVES)
	$(CC) $(CFLAGS) $(INC) -I. -I$(LIBFT) -o $@ test/test_file_write.c file_write.c \
		$(CHECKED_THREAD) $(LIBS)

test/test_http: test/test_http.c http.c http.h $(CHECKED_THREAD) $(LIBSANCHO)
	$(CC) $(CFLAGS) $(INC) -I. -I$(LIBFT) -o $@ test/test_http.c http.c \
		$(CHECKED_THREAD) $(LIBSANCHO) -pthread

PICO_STATIC_RAM_BUDGET_BYTES = 198032
ram-budget: ftwebd
	python3 ../../tools/ram_budget.py ftwebd \
		--budget $(PICO_STATIC_RAM_BUDGET_BYTES) \
		$(addprefix --leave-out ,$(MBEDTLS_ARCHIVES))

TESTS = test/test_file_write test/test_http test/test_sgio
IS_SANITIZER_BUILD = $(findstring -fsanitize,$(CFLAGS))

test/test_sgio: test/test_sgio.c sgio.c sgio.h
	$(CC) $(CFLAGS) -I. -I$(LIBFT)/test -o $@ test/test_sgio.c sgio.c

test: $(TESTS) $(if $(IS_SANITIZER_BUILD),,ram-budget)
	$(ONCE) ./test/test_sgio
	$(ONCE) ./test/test_file_write
	$(ONCE) ./test/test_http

units:
	@echo $(addprefix posix/,$(filter-out $(SANCHO)/%,main.c $(SRC) $(SCSI_DRIVER) $(SETUP_FAKE) \
		$(SIMULATED_MAIN)) \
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
	rm -f ftwebd ftwebd_simulated ftwebd_emulated ftwebd_pico_emulated sc_version.h $(TESTS)

FORCE:
.PHONY: all test clean ram-budget units FORCE
