# SPDX-License-Identifier: GPL-2.0-or-later
# The whole project, one directory after the other. Each directory keeps
# its own Makefile (make -C libft test etc. work on their own); this one
# only calls them, lowest layer first. CC=clang on the command line
# reaches every one of them.
#
#   make          build everything native (not the wasm: make -C quixote/engine wasm)
#   make test     the C tests and the libft / sancho checks
#   make lint     ESLint on the page's scripts (quixote/lint, needs npm)
#   make clean    remove what make built

# ft, sancho and the others each build libft first: run one directory
# at a time, also under make -j, so two never build libft at once
.NOTPARALLEL:

# each directory's default target, as CI builds it
all:
	$(MAKE) -C libft
	$(MAKE) -C sancho
	$(MAKE) -C ft
	$(MAKE) -C sancho/server
	$(MAKE) -C quixote/engine

# libft test: its suites, purity, purity-web, purity-scanner and layering;
# sancho check-core: Sancho calls only libft's scanner tier; contract:
# what each portable component's objects may import; layering: which
# component includes which, what sits at the top; built: every source
# built and every test run;
# sancho test: each component's tests (core, api, setup, update);
# sancho/server test: ftwebd's JSON reader and writer;
# sancho/pico/test: the Pico's SCSI initiator and upload path, on the host;
# ft test: the sg result mapping, the maintenance packets and the fake
# scanner build; lint-timers: no bare timer in the page;
# quixote/engine test: the engine's own modules (qx_*.c), the page's logic
test:
	quixote/lint-timers.sh
	$(MAKE) -C libft test
	$(MAKE) -C sancho check-core contract layering built
	$(MAKE) -C sancho test
	$(MAKE) -C sancho/server test
	$(MAKE) -C sancho/pico/test
	$(MAKE) -C ft test
	$(MAKE) -C quixote/engine test

lint:
	$(MAKE) -C quixote/lint

clean:
	$(MAKE) -C libft clean
	$(MAKE) -C sancho clean
	$(MAKE) -C ft clean
	$(MAKE) -C sancho/server clean
	$(MAKE) -C quixote/engine clean

.PHONY: all test lint clean
