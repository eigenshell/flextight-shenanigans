# SPDX-License-Identifier: GPL-2.0-or-later
CC ?= cc
CFLAGS ?= -std=c99 -O2 -Wall -Wextra -Wpedantic
LIBFT = ../libft
include $(LIBFT)/libft.mk
DETAIL = $(LIBFT)/host
SRC = ftdev.c detail.c util.c render_flags.c share.c stock.c print.c plan.c \
	dmax.c \
	$(DETAIL)/ring.c $(DETAIL)/worker.c

ftdev: $(SRC) *.h $(DETAIL)/ring.h $(DETAIL)/worker.h \
		$(LIBFT)/libft.a
	$(CC) $(CFLAGS) $(LIBFT_INC) -I. -o $@ $(SRC) \
	    $(LIBFT)/libft.a -lm -pthread

$(LIBFT)/libft.a: FORCE
	$(MAKE) -C $(LIBFT) libft.a

clean:
	rm -f ftdev

FORCE:
.PHONY: clean FORCE
