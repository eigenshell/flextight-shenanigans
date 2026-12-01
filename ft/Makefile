# SPDX-License-Identifier: GPL-2.0-or-later
CC ?= cc
# the usage text is one long string (fine for gcc, past C99's minimum)
CFLAGS ?= -std=c99 -O2 -Wall -Wextra -Wpedantic -Wno-overlength-strings
LIBFT = ../libft
include $(LIBFT)/libft.mk
FTIO = ../ftio
SANCHO = ../sancho
LIBSANCHO = $(SANCHO)/libsancho.a
SANCHO_H = $(wildcard $(SANCHO)/core/*.h)
FT_SRC = main.c load.c report.c cmd_maint.c cmd_scanner.c microcode.c \
	run_scan.c live.c hooks.c maint.c
FT_H = cli_internal.h maint.h
SRC = $(FT_SRC) $(FTIO)/io_scsi_posix.c $(FTIO)/io_host_posix.c $(FTIO)/sgio.c
INC = $(LIBFT_INC) -I$(FTIO) -I$(SANCHO)/core
LIBS = $(LIBSANCHO) $(LIBFT)/libft.a -lm -pthread

ft: $(SRC) $(FT_H) $(FTIO)/*.h $(SANCHO_H) $(LIBFT_H) $(LIBSANCHO) \
		$(LIBFT)/libft.a
	$(CC) $(CFLAGS) $(INC) -o $@ $(SRC) $(LIBS)

$(FTIO)/test/test_sgio: $(FTIO)/test/test_sgio.c $(FTIO)/sgio.c $(FTIO)/sgio.h
	$(CC) $(CFLAGS) -I$(FTIO) -I$(LIBFT)/test -o $@ $(FTIO)/test/test_sgio.c $(FTIO)/sgio.c

test/test_maint: test/test_maint.c maint.c maint.h $(LIBFT)/test/ftest.h \
		$(LIBFT)/libft.a
	$(CC) $(CFLAGS) $(LIBFT_INC) -I. -I$(LIBFT) -o $@ test/test_maint.c \
	    maint.c $(LIBFT)/libft.a

ft_fake: $(FT_SRC) $(FT_H) $(FTIO)/test/ftio_fake.c $(FTIO)/*.h \
		$(SANCHO_H) $(LIBSANCHO) $(LIBFT)/libft.a
	$(CC) $(CFLAGS) $(INC) -o $@ $(FT_SRC) $(FTIO)/test/ftio_fake.c $(LIBS)

test: $(FTIO)/test/test_sgio test/test_maint ft_fake
	$(FTIO)/test/test_sgio
	./test/test_maint

$(LIBSANCHO): FORCE
	$(MAKE) -C $(SANCHO) libsancho.a

$(LIBFT)/libft.a: FORCE
	$(MAKE) -C $(LIBFT) libft.a

clean:
	rm -f ft ft_fake $(FTIO)/test/test_sgio test/test_maint

FORCE:
.PHONY: test clean FORCE
