# SPDX-License-Identifier: GPL-2.0-or-later
CC ?= cc
CFLAGS ?= -std=c99 -O2 -g -Wall -Wextra -Wpedantic
SANITIZE = -fsanitize=address,undefined -fno-sanitize-recover=all
INC = -I.. -I../../../libft
SOURCES = test_scsi.c ../sc_pico_scsi.c
HEADERS = ../sc_pico_scsi.h ../../../libft/test/ftest.h
UPLOAD_INC = $(INC) -I../../core -I../../../ftio -I../../../libft/core
UPLOAD_SOURCES = test_upload.c ../io_scsi_pico.c ../sc_pico_scsi.c \
	../../core/sc_firmware.c ../../core/sc_commands.c ../../core/sc_connect.c \
	../../core/sc_message.c ../../../libft/core/ft_upload.c ../../../libft/core/ft.c \
	../../../libft/core/ft_format.c ../../../libft/core/ft_decimal.c
UPLOAD_HEADERS = $(HEADERS) ../io_scsi_pico.h ../../../ftio/io_scsi.h \
	../../core/sc_firmware.h ../../core/sc_commands.h ../../core/sc_internal.h \
	../../core/sancho.h ../../../libft/core/ft_upload.h
THREAD_INC = -DSC_THREAD_PICO -Isdk -I.. -I../../core -I../../../libft
THREAD_SOURCES = test_thread_pico.c ../sc_thread_pico.c
THREAD_HEADERS = ../../core/sc_thread.h ../sc_pico_flash.h ../sc_pico_runtime.h \
	../../../libft/test/ftest.h $(wildcard sdk/*/*.h)

test: test_scsi test_upload test_thread_pico
	./test_scsi
	./test_upload
	./test_thread_pico

sanitize: test_scsi_sanitized test_upload_sanitized test_thread_pico_sanitized
	./test_scsi_sanitized
	./test_upload_sanitized
	./test_thread_pico_sanitized

test_scsi: $(SOURCES) $(HEADERS)
	$(CC) $(CFLAGS) $(INC) -o $@ $(SOURCES)

test_scsi_sanitized: $(SOURCES) $(HEADERS)
	$(CC) $(CFLAGS) $(SANITIZE) $(INC) -o $@ $(SOURCES)

test_upload: $(UPLOAD_SOURCES) $(UPLOAD_HEADERS)
	$(CC) $(CFLAGS) $(UPLOAD_INC) -o $@ $(UPLOAD_SOURCES)

test_upload_sanitized: $(UPLOAD_SOURCES) $(UPLOAD_HEADERS)
	$(CC) $(CFLAGS) $(SANITIZE) $(UPLOAD_INC) -o $@ $(UPLOAD_SOURCES)

test_thread_pico: $(THREAD_SOURCES) $(THREAD_HEADERS)
	$(CC) $(CFLAGS) $(THREAD_INC) -o $@ $(THREAD_SOURCES)

test_thread_pico_sanitized: $(THREAD_SOURCES) $(THREAD_HEADERS)
	$(CC) $(CFLAGS) $(SANITIZE) $(THREAD_INC) -o $@ $(THREAD_SOURCES)

clean:
	rm -f test_scsi test_scsi_sanitized test_upload test_upload_sanitized \
		test_thread_pico test_thread_pico_sanitized

.PHONY: test sanitize clean
