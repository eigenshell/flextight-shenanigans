# SPDX-License-Identifier: GPL-2.0-or-later
# Sancho, the scanner bridge: talks to the scanner through ftio's SCSI
# seam (ftio/io_scsi.h) and hands results back to its caller. Builds
# libsancho.a; a program that uses it also links ftio
# (ftio/io_scsi_posix.c + ftio/sgio.c) and libft.
CC ?= cc
CFLAGS ?= -std=c99 -O2 -Wall -Wextra -Wpedantic
LIBFT = ../libft
FTIO = ../ftio
# libft's core only: the layering promise (libft/test/layering.sh)
INC = -I$(FTIO) -I$(LIBFT)/core

SRC = sc_connect.c sc_commands.c sc_firmware.c sc_message.c sc_motion.c \
	sc_stream.c sc_scan.c sc_run.c sc_safety.c \
	sc_window.c sc_holder_code.c sc_thread.c sc_task.c sc_queue.c \
	sc_ledger.c sc_session.c sc_focusmap.c sc_data.c
OBJ = $(SRC:.c=.o)
# libft's scanner tier (SCANNER in libft/sources.mk)
SCANNER_A = $(LIBFT)/libft_scanner.a

all: libsancho.a check-core

# removed first: ar would keep a member that has left SRC, and
# check-core would still see its calls
libsancho.a: $(OBJ)
	rm -f $@
	$(AR) rcs $@ $(OBJ)

# Sancho links only libft's scanner tier, the core units libft's
# purity-scanner keeps free of heap, files, stdio, clock and exit: every
# ft_* that Sancho or the tier itself calls is defined in the tier
check-core: libsancho.a $(SCANNER_A)
	@nm --defined-only $(SCANNER_A) | awk '{print $$3}' | LC_ALL=C sort -u > scanner.syms
	@missing=$$(nm -u libsancho.a $(SCANNER_A) | awk '/ ft_/{print $$2}' | \
	    LC_ALL=C sort -u | LC_ALL=C comm -23 - scanner.syms); rm -f scanner.syms; \
	if [ -n "$$missing" ]; then \
	    echo "check-core: sancho calls libft outside the scanner tier:" $$missing; \
	    exit 1; fi; \
	echo "check-core: ok (libft's scanner tier only)"

$(LIBFT)/libft_scanner.a: FORCE
	$(MAKE) -C $(LIBFT) libft_scanner.a

# -MMD writes sc_x.d beside sc_x.o: the headers sc_x.c included (its
# own, ftio's, libft's), as make rules read back at the end of this
# file. -MP adds an empty rule per header, so deleting one is no error.
DEPFLAGS = -MMD -MP
%.o: %.c
	$(CC) $(CFLAGS) $(DEPFLAGS) $(INC) -c -o $@ $<

# the tests, on ftio's scripted fake scanner (ftio/test/ftio_fake.c):
# each test_window mode runs in a fresh process (sc_run's first-scan hold
# and the fake's virtual clock are per process) and compares the fake's
# CDB log with one captured from ft, <mode>.cdb in SC_FIXTURES. Those
# logs are kept out of the repository: a missing one is skipped (said),
# the scan's own checks still run.
SC_FIXTURES ?= ../notes/fixtures/sancho
TEST_INC = $(INC) -I. -I$(LIBFT)
FAKE = $(FTIO)/test/ftio_fake.c
TEST_LIBS = libsancho.a $(SCANNER_A) -lm -pthread
FAKE_ENV = FTIO_FAKE_DEVS=micro-scan FTIO_FAKE_IMAGE=
WINDOW_LOG = test/window.log
TESTS = test/test_window test/test_ledger test/test_session test/test_queue \
	test/test_focusmap test/test_data
WINDOW_CASES = share detail preview crop

$(TESTS): test/%: test/%.c $(FAKE) libsancho.a $(SCANNER_A) \
		$(LIBFT)/test/ftest.h
	$(CC) $(CFLAGS) $(TEST_INC) -o $@ $< $(FAKE) $(TEST_LIBS)

test: $(TESTS)
	./test/test_ledger
	./test/test_session
	./test/test_queue
	./test/test_focusmap
	./test/test_data
	./test/test_window pins
	rm -f $(WINDOW_LOG)
	$(FAKE_ENV) FTIO_FAKE_LOG=$(WINDOW_LOG) ./test/test_window refuse
	@for c in $(WINDOW_CASES); do \
	    rm -f $(WINDOW_LOG); \
	    $(FAKE_ENV) FTIO_FAKE_LOG=$(WINDOW_LOG) \
	        ./test/test_window $$c $(SC_FIXTURES)/$$c.cdb || exit 1; \
	done
	rm -f $(WINDOW_LOG)

clean:
	rm -f $(OBJ) $(OBJ:.o=.d) libsancho.a scanner.syms $(TESTS) $(WINDOW_LOG)

FORCE:
.PHONY: all check-core test clean FORCE

# the header dependencies -MMD wrote (none before the first build)
-include $(OBJ:.o=.d)
