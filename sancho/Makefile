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

# SANCHO_UNITS: the sources (sources.mk, shared with ft/Makefile)
include sources.mk
OBJ = $(SANCHO_UNITS:.c=.o)
# libft's scanner tier (SCANNER in libft/sources.mk)
SCANNER_A = $(LIBFT)/libft_scanner.a

all: libsancho.a check-core

libsancho.a: $(OBJ)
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

clean:
	rm -f $(OBJ) $(OBJ:.o=.d) libsancho.a scanner.syms

FORCE:
.PHONY: all check-core clean FORCE

# the header dependencies -MMD wrote (none before the first build)
-include $(OBJ:.o=.d)
