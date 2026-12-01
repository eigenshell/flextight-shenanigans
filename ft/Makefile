# SPDX-License-Identifier: GPL-2.0-or-later
# ft: SG_IO on the scanner's /dev/sgN (ftio/io_scsi_posix.c,
# ftio/io_host_posix.c), Sancho from libsancho.a.
CC ?= cc
# the usage text is one long string (fine for gcc, past C99's minimum)
CFLAGS ?= -std=c99 -O2 -Wall -Wextra -Wpedantic -Wno-overlength-strings
LIBFT = ../libft
include $(LIBFT)/libft.mk
FTIO = ../ftio
SANCHO = ../sancho
LIBSANCHO = $(SANCHO)/libsancho.a
# ft uses Sancho's core only (sancho/core/)
SANCHO_H = $(wildcard $(SANCHO)/core/*.h)
# ft's own files (ft/); cli_internal.h is their shared header, maint.h
# the maintenance packets' (maint.c, test/test_maint.c)
FT_SRC = main.c load.c report.c cmd_maint.c cmd_scanner.c microcode.c \
	run_scan.c live.c hooks.c maint.c
FT_H = cli_internal.h maint.h
SRC = $(FT_SRC) $(FTIO)/io_scsi_posix.c $(FTIO)/io_host_posix.c $(FTIO)/sgio.c
INC = $(LIBFT_INC) -I$(FTIO) -I$(SANCHO)/core
LIBS = $(LIBSANCHO) $(LIBFT)/libft.a -lm -pthread

ft: $(SRC) $(FT_H) $(FTIO)/*.h $(SANCHO_H) $(LIBFT_H) $(LIBSANCHO) \
		$(LIBFT)/libft.a
	$(CC) $(CFLAGS) $(INC) -o $@ $(SRC) $(LIBS)

# no hardware: the sg result mapping, the maintenance packets, and ft's
# commands against a scripted fake transport (tests/test_ft_posix.py
# drives the latter)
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
