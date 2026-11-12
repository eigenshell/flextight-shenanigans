# SPDX-License-Identifier: GPL-2.0-or-later
# ft on Linux: SG_IO on the scanner's /dev/sgN (ftio/ftio_posix.c).
# Windows: build.bat (ftio/ftio_win.c).
CC ?= cc
# the usage text is one long string (fine for gcc, past C99's minimum)
CFLAGS ?= -std=c99 -O2 -Wall -Wextra -Wpedantic -Wno-overlength-strings
LIBFT = ../libft
include $(LIBFT)/libft.mk
DETAIL = $(LIBFT)/host
FTIO = ../ftio
SANCHO = ../sancho
# Sancho, the scanner bridge (sancho/); ft links its sources directly
SANCHO_SRC = $(SANCHO)/sc_connect.c $(SANCHO)/sc_commands.c \
	$(SANCHO)/sc_firmware.c $(SANCHO)/sc_message.c $(SANCHO)/sc_motion.c \
	$(SANCHO)/sc_stream.c $(SANCHO)/sc_scan.c $(SANCHO)/sc_run.c \
	$(SANCHO)/sc_safety.c \
	$(SANCHO)/sc_maint.c \
	$(SANCHO)/sc_live.c
SANCHO_H = $(SANCHO)/sancho.h $(SANCHO)/sc_internal.h $(SANCHO)/sc_commands.h \
	$(SANCHO)/sc_firmware.h $(SANCHO)/sc_maint.h $(SANCHO)/sc_safety.h $(SANCHO)/sc_scan.h $(SANCHO)/sc_run.h $(SANCHO)/sc_stream.h $(SANCHO)/sc_motion.h $(SANCHO)/sc_live.h
# ft's own files (ft/); cli_internal.h is their shared header
FT_SRC = main.c strip_png.c load.c report.c cmd_maint.c cmd_scanner.c microcode.c run_scan.c run_focus.c run_detail.c run_share.c cmd_job.c
SRC = $(FT_SRC) $(SANCHO_SRC) $(FTIO)/ftio_posix.c $(FTIO)/sgio.c $(DETAIL)/ring.c $(DETAIL)/worker.c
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
