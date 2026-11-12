# SPDX-License-Identifier: GPL-2.0-or-later
# Sancho, the scanner bridge: talks to the scanner through ftio and
# hands results back to its caller. Builds libsancho.a; a program that
# uses it also links ftio (ftio/ftio_posix.c + ftio/sgio.c) and libft.
CC ?= cc
CFLAGS ?= -std=c99 -O2 -Wall -Wextra -Wpedantic
LIBFT = ../libft
FTIO = ../ftio
# libft's core only: the layering promise (libft/test/layering.sh)
INC = -I$(FTIO) -I$(LIBFT)/core

OBJ = sc_connect.o sc_commands.o sc_firmware.o sc_message.o sc_motion.o sc_stream.o sc_scan.o sc_run.o sc_safety.o sc_maint.o sc_live.o
CORE_A = $(LIBFT)/libft_core.a

all: libsancho.a check-core

libsancho.a: $(OBJ)
	$(AR) rcs $@ $(OBJ)

# Sancho links only libft's core: every ft_* it calls is defined there
check-core: libsancho.a $(CORE_A)
	@nm --defined-only $(CORE_A) | awk '{print $$3}' | LC_ALL=C sort -u > core.syms
	@missing=$$(nm -u libsancho.a | awk '/ ft_/{print $$2}' | LC_ALL=C sort -u | \
	    LC_ALL=C comm -23 - core.syms); rm -f core.syms; \
	if [ -n "$$missing" ]; then \
	    echo "check-core: sancho calls non-core libft:" $$missing; exit 1; fi; \
	echo "check-core: ok"

$(LIBFT)/libft_core.a: FORCE
	$(MAKE) -C $(LIBFT) libft_core.a

sc_connect.o: sc_connect.c sancho.h sc_internal.h $(FTIO)/ftio.h $(LIBFT)/core/ft_upload.h
	$(CC) $(CFLAGS) $(INC) -c -o $@ sc_connect.c

sc_commands.o: sc_commands.c sc_commands.h sc_internal.h $(FTIO)/ftio.h
	$(CC) $(CFLAGS) $(INC) -c -o $@ sc_commands.c

sc_firmware.o: sc_firmware.c sc_firmware.h sancho.h sc_commands.h sc_internal.h $(FTIO)/ftio.h $(LIBFT)/core/ft_upload.h
	$(CC) $(CFLAGS) $(INC) -c -o $@ sc_firmware.c

sc_message.o: sc_message.c sc_internal.h sancho.h $(FTIO)/ftio.h $(LIBFT)/core/ft_endian.h $(LIBFT)/core/ft_upload.h sc_commands.h
	$(CC) $(CFLAGS) $(INC) -c -o $@ sc_message.c

sc_motion.o: sc_motion.c sc_motion.h sc_internal.h sancho.h $(FTIO)/ftio.h $(LIBFT)/core/ft_endian.h $(LIBFT)/core/ft_upload.h sc_commands.h
	$(CC) $(CFLAGS) $(INC) -c -o $@ sc_motion.c

sc_stream.o: sc_stream.c sc_stream.h sc_internal.h sancho.h $(FTIO)/ftio.h $(LIBFT)/core/ft_endian.h $(LIBFT)/core/ft_upload.h sc_commands.h
	$(CC) $(CFLAGS) $(INC) -c -o $@ sc_stream.c

sc_scan.o: sc_scan.c sc_scan.h sc_internal.h sancho.h $(FTIO)/ftio.h $(LIBFT)/core/ft_endian.h $(LIBFT)/core/ft_focus.h $(LIBFT)/core/ft_geom.h $(LIBFT)/core/ft_preview.h $(LIBFT)/core/ft_upload.h sc_commands.h
	$(CC) $(CFLAGS) $(INC) -c -o $@ sc_scan.c

sc_run.o: sc_run.c sc_run.h sc_internal.h sancho.h sc_commands.h sc_motion.h sc_safety.h sc_scan.h sc_stream.h $(FTIO)/ftio.h $(LIBFT)/core/ft.h $(LIBFT)/core/ft_endian.h $(LIBFT)/core/ft_focus.h $(LIBFT)/core/ft_geom.h
	$(CC) $(CFLAGS) $(INC) -c -o $@ sc_run.c

sc_safety.o: sc_safety.c sc_safety.h sc_internal.h sancho.h $(FTIO)/ftio.h $(LIBFT)/core/ft_endian.h $(LIBFT)/core/ft_focus.h $(LIBFT)/core/ft_geom.h $(LIBFT)/core/ft_plan.h $(LIBFT)/core/ft_preview.h $(LIBFT)/core/ft_upload.h sc_commands.h
	$(CC) $(CFLAGS) $(INC) -c -o $@ sc_safety.c

sc_maint.o: sc_maint.c sc_maint.h sc_internal.h sancho.h $(FTIO)/ftio.h $(LIBFT)/core/ft_endian.h $(LIBFT)/core/ft_maint.h $(LIBFT)/core/ft_upload.h sc_commands.h
	$(CC) $(CFLAGS) $(INC) -c -o $@ sc_maint.c

sc_live.o: sc_live.c sc_live.h $(FTIO)/ftio.h $(LIBFT)/core/ft_maint.h $(LIBFT)/core/ft.h
	$(CC) $(CFLAGS) $(INC) -c -o $@ sc_live.c

clean:
	rm -f $(OBJ) libsancho.a core.syms

FORCE:
.PHONY: all check-core clean FORCE
