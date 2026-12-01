# SPDX-License-Identifier: GPL-2.0-or-later
# The initiator (sc_pico_scsi.c) on the host, against a simulated target;
# and the microcode upload as the Pico runs it (libsancho's sc_firmware
# over io_scsi_pico and the initiator) against a simulated scanner.
#   make            build and run both
#   make sanitize   the same with ASan + UBSan
CC ?= cc
CFLAGS ?= -std=c99 -O2 -g -Wall -Wextra -Wpedantic
SANITIZE = -fsanitize=address,undefined -fno-sanitize-recover=all
INC = -I.. -I../../../libft
SOURCES = test_scsi.c ../sc_pico_scsi.c
HEADERS = ../sc_pico_scsi.h ../../../libft/test/ftest.h
# libsancho's upload path, unchanged, and the libft it calls
UPLOAD_INC = $(INC) -I../../core -I../../../ftio -I../../../libft/core
UPLOAD_SOURCES = test_upload.c ../io_scsi_pico.c ../sc_pico_scsi.c \
	../../core/sc_firmware.c ../../core/sc_commands.c ../../core/sc_connect.c \
	../../core/sc_message.c ../../../libft/core/ft_upload.c ../../../libft/core/ft.c
UPLOAD_HEADERS = $(HEADERS) ../io_scsi_pico.h ../../../ftio/io_scsi.h \
	../../core/sc_firmware.h ../../core/sc_commands.h ../../core/sc_internal.h \
	../../core/sancho.h ../../../libft/core/ft_upload.h

test: test_scsi test_upload
	./test_scsi
	./test_upload

sanitize: test_scsi_sanitized test_upload_sanitized
	./test_scsi_sanitized
	./test_upload_sanitized

test_scsi: $(SOURCES) $(HEADERS)
	$(CC) $(CFLAGS) $(INC) -o $@ $(SOURCES)

test_scsi_sanitized: $(SOURCES) $(HEADERS)
	$(CC) $(CFLAGS) $(SANITIZE) $(INC) -o $@ $(SOURCES)

test_upload: $(UPLOAD_SOURCES) $(UPLOAD_HEADERS)
	$(CC) $(CFLAGS) $(UPLOAD_INC) -o $@ $(UPLOAD_SOURCES)

test_upload_sanitized: $(UPLOAD_SOURCES) $(UPLOAD_HEADERS)
	$(CC) $(CFLAGS) $(SANITIZE) $(UPLOAD_INC) -o $@ $(UPLOAD_SOURCES)

clean:
	rm -f test_scsi test_scsi_sanitized test_upload test_upload_sanitized

.PHONY: test sanitize clean
