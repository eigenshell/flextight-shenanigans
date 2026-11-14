# SPDX-License-Identifier: GPL-2.0-or-later
# ftwebd on Linux (the Debian scanner box, tests). Windows: build.bat.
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
SRC = ftwebd.c http.c task.c body.c outputs.c scanner.c control.c focusmap.c
FTIO_POSIX = $(FTIO)/io_scsi_posix.c $(FTIO)/io_host_posix.c $(FTIO)/sgio.c
FTIO_FAKE = $(FTIO)/test/ftio_fake.c
LIBSANCHO = $(SANCHO)/libsancho.a
INC = $(LIBFT_INC) -I$(FTIO) -I$(SANCHO)
LIBS = $(LIBSANCHO) $(LIBFT)/libft.a -lm -pthread
DEPS = $(SRC) *.h $(FTIO)/*.h $(SANCHO)/*.h $(LIBSANCHO) $(LIBFT)/libft.a

all: ftwebd

ftwebd: $(DEPS) $(FTIO_POSIX)
	$(CC) $(CFLAGS) $(INC) -o $@ $(SRC) $(FTIO_POSIX) $(LIBS)

ftwebd_fake: $(DEPS) $(FTIO_FAKE)
	$(CC) $(CFLAGS) $(INC) -o $@ $(SRC) $(FTIO_FAKE) $(LIBS)

# the JSON reader and writer (body.c) on their own
test/test_body: test/test_body.c body.c body.h $(LIBSANCHO) $(LIBFT)/libft.a
	$(CC) $(CFLAGS) $(INC) -I. -I$(LIBFT) -o $@ test/test_body.c body.c $(LIBS)

test: test/test_body
	./test/test_body

$(LIBSANCHO): FORCE
	$(MAKE) -C $(SANCHO) libsancho.a

$(LIBFT)/libft.a: FORCE
	$(MAKE) -C $(LIBFT) libft.a

clean:
	rm -f ftwebd ftwebd_fake test/test_body

FORCE:
.PHONY: all test clean FORCE
