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
SRC = ftwebd.c http.c task.c body.c outputs.c scanner.c control.c focusmap.c \
	target.c net.c tls.c ws.c caps.c data_socket.c strip_holder.c
# TLS for https targets (output spec 4) and ftwebd's own https (tls.c):
# mbedTLS 3.6 (Debian trixie, the pico-sdk) or 4.x (net.c and tls.c
# guard the RNG). Another install:
# PKG_CONFIG_PATH=/usr/lib/mbedtls3/pkgconfig make ...
TLS_PKG = mbedtls mbedx509 mbedcrypto
TLS_CFLAGS = -DFTWEBD_TLS $(shell pkg-config --cflags $(TLS_PKG) 2>/dev/null)
TLS_LIBS = $(shell pkg-config --libs $(TLS_PKG) 2>/dev/null || \
	echo -lmbedtls -lmbedx509 -lmbedcrypto)
FTIO_POSIX = $(FTIO)/io_scsi_posix.c $(FTIO)/io_host_posix.c $(FTIO)/sgio.c
FTIO_FAKE = $(FTIO)/test/ftio_fake.c
LIBSANCHO = $(SANCHO)/libsancho.a
INC = $(LIBFT_INC) -I$(FTIO) -I$(SANCHO)
LIBS = $(LIBSANCHO) $(LIBFT)/libft.a $(TLS_LIBS) -lm -pthread
DEPS = $(SRC) *.h $(FTIO)/*.h $(SANCHO)/*.h $(LIBSANCHO) $(LIBFT)/libft.a

all: ftwebd

ftwebd: $(DEPS) $(FTIO_POSIX)
	$(CC) $(CFLAGS) $(TLS_CFLAGS) $(INC) -o $@ $(SRC) $(FTIO_POSIX) $(LIBS)

# -DFTWEBD_FAKE: the tests' hooks (FTWEBD_FAKE_KEEP_LINES,
# FTWEBD_FAKE_ROW_DELAY_MS, FTWEBD_FAKE_AUTO_ACK=1: each data record
# freed as it is pushed), never in ftwebd
ftwebd_fake: $(DEPS) $(FTIO_FAKE)
	$(CC) $(CFLAGS) -DFTWEBD_FAKE $(TLS_CFLAGS) $(INC) -o $@ $(SRC) \
		$(FTIO_FAKE) $(LIBS)

# the JSON reader and writer (body.c) on their own
test/test_body: test/test_body.c body.c body.h $(LIBSANCHO) $(LIBFT)/libft.a
	$(CC) $(CFLAGS) $(INC) -I. -I$(LIBFT) -o $@ test/test_body.c body.c $(LIBS)

# the SAN check (tls.c) on its own: a certificate remade when an
# address is not in it
test/test_tls: test/test_tls.c tls.c tls.h http.c http.h
	$(CC) $(CFLAGS) $(TLS_CFLAGS) $(INC) -I. -I$(LIBFT) -o $@ test/test_tls.c \
		tls.c http.c $(TLS_LIBS) -pthread

# the WebSocket codec (ws.c) on its own: RFC 6455's vectors, refusals
test/test_ws: test/test_ws.c ws.c ws.h
	$(CC) $(CFLAGS) $(TLS_CFLAGS) $(INC) -I. -I$(LIBFT) -o $@ test/test_ws.c \
		ws.c $(TLS_LIBS)

# the whole-file writes (task.c) on their own
test/test_task: test/test_task.c task.c task.h body.c http.c $(LIBSANCHO) \
		$(LIBFT)/libft.a
	$(CC) $(CFLAGS) $(INC) -I. -I$(LIBFT) -o $@ test/test_task.c task.c \
		body.c http.c $(LIBS)

# the transport (net.c) on its own: LAN addresses, a loopback connection
test/test_net: test/test_net.c net.c net.h tls.c tls.h http.c $(SANCHO)/sc_net.h
	$(CC) $(CFLAGS) $(TLS_CFLAGS) $(INC) -I. -I$(LIBFT) -o $@ test/test_net.c \
		net.c tls.c http.c $(TLS_LIBS) -pthread

# the target's store (target.c) on its own: the probe's finding only
# onto the target probed
test/test_target: test/test_target.c target.c target.h task.c body.c http.c \
		net.c tls.c $(LIBSANCHO) $(LIBFT)/libft.a
	$(CC) $(CFLAGS) $(TLS_CFLAGS) $(INC) -I. -I$(LIBFT) -o $@ \
		test/test_target.c target.c task.c body.c http.c net.c tls.c $(LIBS)

# the quick-scan relay (target.c's upload) over the fake WebDAV server
test/test_upload: test/test_upload.c target.c target.h task.c body.c http.c \
		net.c tls.c $(SANCHO)/test/fake_dav.h $(LIBSANCHO) $(LIBFT)/libft.a
	$(CC) $(CFLAGS) $(TLS_CFLAGS) $(INC) -I. -I$(LIBFT) -I$(SANCHO)/test \
		-o $@ test/test_upload.c target.c task.c body.c http.c net.c tls.c \
		$(LIBS)

# the pool of long-lived connections (caps.c) on its own
test/test_caps: test/test_caps.c caps.c caps.h $(LIBSANCHO)
	$(CC) $(CFLAGS) $(INC) -I. -I$(LIBFT) -o $@ test/test_caps.c caps.c \
		$(LIBSANCHO) -pthread

# the request head and the plain receive that does not wait (http.c)
test/test_http: test/test_http.c http.c http.h
	$(CC) $(CFLAGS) $(INC) -I. -I$(LIBFT) -o $@ test/test_http.c http.c

# strip.scan after a preview (strip_holder.c) on its own
test/test_strip_holder: test/test_strip_holder.c strip_holder.c \
		strip_holder.h task.c body.c http.c $(LIBSANCHO) $(LIBFT)/libft.a
	$(CC) $(CFLAGS) $(INC) -I. -I$(LIBFT) -o $@ test/test_strip_holder.c \
		strip_holder.c task.c body.c http.c $(LIBS)

test: test/test_body test/test_task test/test_net test/test_target \
		test/test_tls test/test_ws test/test_upload test/test_caps test/test_http \
		test/test_strip_holder
	./test/test_body
	./test/test_task
	./test/test_net
	./test/test_target
	./test/test_tls
	./test/test_ws
	./test/test_upload
	./test/test_caps
	./test/test_http
	./test/test_strip_holder

$(LIBSANCHO): FORCE
	$(MAKE) -C $(SANCHO) libsancho.a

$(LIBFT)/libft.a: FORCE
	$(MAKE) -C $(LIBFT) libft.a

clean:
	rm -f ftwebd ftwebd_fake test/test_body test/test_task test/test_net \
		test/test_target test/test_tls test/test_ws test/test_upload \
		test/test_caps test/test_http test/test_strip_holder

FORCE:
.PHONY: all test clean FORCE
