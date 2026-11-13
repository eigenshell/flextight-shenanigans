# SPDX-License-Identifier: GPL-2.0-or-later
# ft on Linux: SG_IO on the scanner's /dev/sgN (ftio/io_scsi_posix.c,
# ftio/io_host_posix.c). Windows: build.bat (ftio/io_scsi_win.c,
# ftio/io_host_win.c).
CC ?= cc
# the usage text is one long string (fine for gcc, past C99's minimum)
CFLAGS ?= -std=c99 -O2 -Wall -Wextra -Wpedantic -Wno-overlength-strings
LIBFT = ../libft
include $(LIBFT)/libft.mk
DETAIL = $(LIBFT)/host
FTIO = ../ftio
SANCHO = ../sancho
# Sancho, the scanner bridge (sancho/); ft compiles its sources itself.
# SANCHO_UNITS (sancho/sources.mk) names them relative to sancho/.
include $(SANCHO)/sources.mk
SANCHO_SRC = $(addprefix $(SANCHO)/,$(SANCHO_UNITS))
SANCHO_H = $(wildcard $(SANCHO)/*.h)
# ft's own files (ft/); cli_internal.h is their shared header
FT_SRC = main.c strip_png.c load.c report.c cmd_maint.c cmd_scanner.c microcode.c run_scan.c run_focus.c run_detail.c run_share.c cmd_job.c
SRC = $(FT_SRC) $(SANCHO_SRC) $(FTIO)/io_scsi_posix.c $(FTIO)/io_host_posix.c $(FTIO)/sgio.c $(DETAIL)/ring.c $(DETAIL)/worker.c
INC = $(LIBFT_INC) -I$(FTIO) -I$(SANCHO)

ft: $(SRC) cli_internal.h $(FTIO)/*.h $(SANCHO_H) $(DETAIL)/ring.h $(DETAIL)/worker.h $(LIBFT_H) $(LIBFT)/libft.a
	$(CC) $(CFLAGS) $(INC) -o $@ $(SRC) $(LIBFT)/libft.a -lm -pthread

# no hardware: the sg result mapping, and ft's commands against a
# scripted fake transport (tests/test_ft_posix.py drives the latter)
$(FTIO)/test/test_sgio: $(FTIO)/test/test_sgio.c $(FTIO)/sgio.c $(FTIO)/sgio.h
	$(CC) $(CFLAGS) -I$(FTIO) -I$(LIBFT)/test -o $@ $(FTIO)/test/test_sgio.c $(FTIO)/sgio.c

ft_fake: $(FT_SRC) cli_internal.h $(SANCHO_SRC) $(FTIO)/test/ftio_fake.c \
		$(DETAIL)/ring.c $(DETAIL)/worker.c \
		$(FTIO)/*.h $(SANCHO_H) $(LIBFT)/libft.a
	$(CC) $(CFLAGS) $(INC) -o $@ $(FT_SRC) $(SANCHO_SRC) \
	    $(FTIO)/test/ftio_fake.c \
	    $(DETAIL)/ring.c $(DETAIL)/worker.c $(LIBFT)/libft.a -lm -pthread

test: $(FTIO)/test/test_sgio ft_fake
	$(FTIO)/test/test_sgio

$(LIBFT)/libft.a: FORCE
	$(MAKE) -C $(LIBFT) libft.a

clean:
	rm -f ft ft_fake $(FTIO)/test/test_sgio

FORCE:
.PHONY: test clean FORCE
