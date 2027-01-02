# SPDX-License-Identifier: GPL-2.0-or-later
CC ?= cc
PLAIN_CFLAGS = -std=c99 -O2 -Wall -Wextra -Wpedantic
CFLAGS ?= $(PLAIN_CFLAGS)
.DEFAULT_GOAL := all
LIBFT = ../../libft
include $(LIBFT)/libft.mk
SANCHO = ..
include $(SANCHO)/sources.mk
include ../../mk/mbedtls.mk
include ../../mk/archive.mk
include ../../mk/objects.mk
include ../../mk/once.mk
SRC = ftwebd.c http.c file_write.c control.c platform.c net_posix.c addresses.c \
	flash_file.c holders_dir.c
SCSI_DRIVER = io_scsi_posix.c io_host_posix.c sgio.c
SETUP_FAKE = test/scripted_wifi.c
SIMULATED_MAIN = test/ftwebd_simulated.c
SANCHO_OUT = $(SANCHO)/$(OUT)
LIBSANCHO = $(SANCHO_OUT)libsancho.a
LIBSANCHO_APP = $(SANCHO_OUT)libsancho_app.a
LIBFT_A = $(LIBFT)/$(OUT)libft.a
CHECKED_THREAD = $(SANCHO_OUT)posix/sc_thread_checked.o
SANCHO_INC = -I$(SANCHO)/core -I$(SANCHO)/api -I$(SANCHO)/setup \
	-I$(SANCHO)/app -I$(SANCHO)/holders
UNIT_CFLAGS = $(TLS_CFLAGS) $(LIBFT_INC) $(SANCHO_INC) -I. -I$(LIBFT)
$(OUT)test/test_sgio.o: UNIT_CFLAGS = -I. -I$(LIBFT)/test

objects_of = $(addprefix $(OUT),$(1:.c=.o))
objects_in_sancho = $(addprefix $(SANCHO_OUT),$(1:.c=.o))
SIMULATED_SCANNER = $(call objects_in_sancho,$(SANCHO_SIMULATED_SCANNER))
EMULATED_SCANNER = $(call objects_in_sancho,$(SANCHO_EMULATED_SCANNER))
PICO_SCSI_ON_THE_EMULATED_BUS = $(call objects_in_sancho, \
	$(SANCHO_PICO_SCSI_ON_THE_EMULATED_BUS) $(SANCHO_EMULATED_HOST))
SERVERS = ftwebd ftwebd_simulated ftwebd_emulated ftwebd_pico_emulated
link_server = $(link_prerequisites) $(TLS_LIBS) -lm -pthread

all: $(OUT)ftwebd

$(addprefix $(OUT),$(SERVERS)): $(call objects_of,$(SRC))
$(OUT)ftwebd: $(call objects_of,main.c $(SCSI_DRIVER))
$(OUT)ftwebd_simulated: $(call objects_of,$(SIMULATED_MAIN) $(SETUP_FAKE)) \
	$(SIMULATED_SCANNER) $(CHECKED_THREAD)
$(OUT)ftwebd_emulated: $(OUT)main.o $(EMULATED_SCANNER)
$(OUT)ftwebd_pico_emulated: $(OUT)main.o $(PICO_SCSI_ON_THE_EMULATED_BUS)
$(addprefix $(OUT),$(SERVERS)): $(LIBSANCHO_APP) $(LIBSANCHO) $(LIBFT_A) \
		$(MBEDTLS_ARCHIVES) | mbedtls-3.6
	$(link_server)

TESTS = test/test_file_write test/test_http test/test_sgio
$(OUT)test/test_file_write: $(OUT)file_write.o $(CHECKED_THREAD)
$(OUT)test/test_http: $(OUT)http.o $(CHECKED_THREAD)
$(OUT)test/test_sgio: $(OUT)sgio.o
$(addprefix $(OUT),$(TESTS)): %: %.o $(LIBSANCHO) $(LIBFT_A) $(MBEDTLS_ARCHIVES)
	$(link_server)

PICO_STATIC_RAM_BUDGET_BYTES = 198032
ram-budget: $(OUT)ftwebd
	python3 ../../tools/ram_budget.py $< \
		--budget $(PICO_STATIC_RAM_BUDGET_BYTES) \
		$(addprefix --leave-out ,$(MBEDTLS_ARCHIVES))

test: $(addprefix $(OUT),$(TESTS)) $(if $(IS_SANITIZER_BUILD),,ram-budget)
	$(ONCE) ./$(OUT)test/test_sgio
	$(ONCE) ./$(OUT)test/test_file_write
	$(ONCE) ./$(OUT)test/test_http

OWN_SOURCES = main.c $(SRC) $(SCSI_DRIVER) $(SETUP_FAKE) $(SIMULATED_MAIN) \
	$(TESTS:=.c)
units:
	@echo $(addprefix posix/,$(OWN_SOURCES))

$(LIBSANCHO) $(LIBSANCHO_APP) $(CHECKED_THREAD) &: FORCE
	$(MAKE) -C $(SANCHO) $(OUT)libsancho.a $(OUT)libsancho_app.a \
		$(OUT)posix/sc_thread_checked.o

$(sort $(SIMULATED_SCANNER) $(EMULATED_SCANNER) \
		$(PICO_SCSI_ON_THE_EMULATED_BUS)): FORCE
	$(MAKE) -C $(SANCHO) $(@:$(SANCHO)/%=%)

ifndef LIBFT_BUILT
$(LIBFT_A): FORCE
	$(MAKE) -C $(LIBFT) $(OUT)libft.a
endif

OWN_OBJ = $(OWN_SOURCES:.c=.o)
clean:
	rm -rf build
	rm -f $(SERVERS) $(TESTS) $(OWN_OBJ) $(OWN_OBJ:.o=.d)

FORCE:
.PHONY: all test clean ram-budget units FORCE

-include $(OWN_OBJ:.o=.d) $(addprefix $(OUT),$(OWN_OBJ:.o=.d))
