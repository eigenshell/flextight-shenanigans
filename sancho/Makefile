# SPDX-License-Identifier: GPL-2.0-or-later
# Sancho, the scanner bridge: talks to the scanner through ftio and
# hands results back to its caller. Builds libsancho.a; a program that
# uses it also links ftio (ftio/ftio_posix.c + ftio/sgio.c) and libft.
CC ?= cc
CFLAGS ?= -std=c99 -O2 -Wall -Wextra -Wpedantic
LIBFT = ../libft
FTIO = ../ftio
INC = -I$(FTIO) -I$(LIBFT)

OBJ = sc_connect.o sc_commands.o sc_firmware.o sc_message.o sc_motion.o sc_stream.o sc_scan.o sc_safety.o sc_maint.o sc_live.o

libsancho.a: $(OBJ)
	$(AR) rcs $@ $(OBJ)

sc_connect.o: sc_connect.c sancho.h sc_internal.h $(FTIO)/ftio.h $(LIBFT)/ft_upload.h
	$(CC) $(CFLAGS) $(INC) -c -o $@ sc_connect.c

sc_commands.o: sc_commands.c sc_commands.h sc_internal.h $(FTIO)/ftio.h
	$(CC) $(CFLAGS) $(INC) -c -o $@ sc_commands.c

sc_firmware.o: sc_firmware.c sc_firmware.h sancho.h sc_commands.h sc_internal.h $(FTIO)/ftio.h $(LIBFT)/ft_upload.h
	$(CC) $(CFLAGS) $(INC) -c -o $@ sc_firmware.c

sc_message.o: sc_message.c sc_internal.h sancho.h $(FTIO)/ftio.h $(LIBFT)/ft_endian.h $(LIBFT)/ft_upload.h sc_commands.h
	$(CC) $(CFLAGS) $(INC) -c -o $@ sc_message.c

sc_motion.o: sc_motion.c sc_motion.h sc_internal.h sancho.h $(FTIO)/ftio.h $(LIBFT)/ft_endian.h $(LIBFT)/ft_upload.h sc_commands.h
	$(CC) $(CFLAGS) $(INC) -c -o $@ sc_motion.c

sc_stream.o: sc_stream.c sc_stream.h sc_internal.h sancho.h $(FTIO)/ftio.h $(LIBFT)/ft_endian.h $(LIBFT)/ft_upload.h sc_commands.h
	$(CC) $(CFLAGS) $(INC) -c -o $@ sc_stream.c

sc_scan.o: sc_scan.c sc_scan.h sc_internal.h sancho.h $(FTIO)/ftio.h $(LIBFT)/ft_endian.h $(LIBFT)/ft_preview.h $(LIBFT)/ft_upload.h sc_commands.h
	$(CC) $(CFLAGS) $(INC) -c -o $@ sc_scan.c

sc_safety.o: sc_safety.c sc_safety.h sc_internal.h sancho.h $(FTIO)/ftio.h $(LIBFT)/ft_endian.h $(LIBFT)/ft_focus.h $(LIBFT)/ft_geom.h $(LIBFT)/ft_plan.h $(LIBFT)/ft_preview.h $(LIBFT)/ft_upload.h sc_commands.h
	$(CC) $(CFLAGS) $(INC) -c -o $@ sc_safety.c

sc_maint.o: sc_maint.c sc_maint.h sc_internal.h sancho.h $(FTIO)/ftio.h $(LIBFT)/ft_endian.h $(LIBFT)/ft_maint.h $(LIBFT)/ft_upload.h sc_commands.h
	$(CC) $(CFLAGS) $(INC) -c -o $@ sc_maint.c

sc_live.o: sc_live.c sc_live.h $(FTIO)/ftio.h $(LIBFT)/ft_maint.h $(LIBFT)/ft.h
	$(CC) $(CFLAGS) $(INC) -c -o $@ sc_live.c

clean:
	rm -f $(OBJ) libsancho.a

.PHONY: clean
