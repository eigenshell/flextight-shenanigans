# SPDX-License-Identifier: GPL-2.0-or-later
# ftpoc on Linux: SG_IO on the scanner's /dev/sgN (ftio/ftio_posix.c).
# Windows: build.bat (ftio/ftio_win.c).
CC ?= cc
# the usage text is one long string (fine for gcc, past C99's minimum)
CFLAGS ?= -std=c99 -O2 -Wall -Wextra -Wpedantic -Wno-overlength-strings
LIBFT = ../../libft
DETAIL = ../detail
FTIO = ../../ftio
SANCHO = ../../sancho
# Sancho, the scanner bridge (sancho/); ftpoc links its sources directly
SANCHO_SRC = $(SANCHO)/sc_connect.c $(SANCHO)/sc_commands.c \
	$(SANCHO)/sc_firmware.c $(SANCHO)/sc_message.c $(SANCHO)/sc_motion.c \
	$(SANCHO)/sc_stream.c $(SANCHO)/sc_scan.c \
	$(SANCHO)/sc_safety.c \
	$(SANCHO)/sc_maint.c \
	$(SANCHO)/sc_live.c
SANCHO_H = $(SANCHO)/sancho.h $(SANCHO)/sc_internal.h $(SANCHO)/sc_commands.h \
	$(SANCHO)/sc_firmware.h $(SANCHO)/sc_maint.h $(SANCHO)/sc_safety.h $(SANCHO)/sc_scan.h $(SANCHO)/sc_stream.h $(SANCHO)/sc_motion.h $(SANCHO)/sc_live.h
SRC = ftpoc.c $(SANCHO_SRC) $(FTIO)/ftio_posix.c $(FTIO)/sgio.c $(DETAIL)/ring.c $(DETAIL)/worker.c
INC = -I$(LIBFT) -I$(DETAIL) -I$(FTIO) -I$(SANCHO)

ftpoc: $(SRC) $(FTIO)/*.h $(SANCHO_H) $(DETAIL)/ring.h $(DETAIL)/worker.h $(LIBFT)/libft.a
	$(CC) $(CFLAGS) $(INC) -o $@ $(SRC) $(LIBFT)/libft.a -lm -pthread

# no hardware: the sg result mapping, and ftpoc's commands against a
# scripted fake transport (tests/test_ftpoc_posix.py drives the latter)
$(FTIO)/test/test_sgio: $(FTIO)/test/test_sgio.c $(FTIO)/sgio.c $(FTIO)/sgio.h
	$(CC) $(CFLAGS) -I$(FTIO) -I$(LIBFT)/test -o $@ $(FTIO)/test/test_sgio.c $(FTIO)/sgio.c

ftpoc_fake: ftpoc.c $(SANCHO_SRC) $(FTIO)/test/ftio_fake.c \
		$(DETAIL)/ring.c $(DETAIL)/worker.c \
		$(FTIO)/*.h $(SANCHO_H) $(LIBFT)/libft.a
	$(CC) $(CFLAGS) $(INC) -o $@ ftpoc.c $(SANCHO_SRC) \
	    $(FTIO)/test/ftio_fake.c \
	    $(DETAIL)/ring.c $(DETAIL)/worker.c $(LIBFT)/libft.a -lm -pthread

test: $(FTIO)/test/test_sgio ftpoc_fake
	$(FTIO)/test/test_sgio

$(LIBFT)/libft.a: FORCE
	$(MAKE) -C $(LIBFT) libft.a

clean:
	rm -f ftpoc ftpoc_fake $(FTIO)/test/test_sgio

FORCE:
.PHONY: test clean FORCE
