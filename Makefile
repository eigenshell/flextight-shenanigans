# SPDX-License-Identifier: GPL-2.0-or-later
DIRECTORIES_ON_LIBFT = sancho ft sancho/server quixote/engine

all: libft $(DIRECTORIES_ON_LIBFT)

libft:
	$(MAKE) -C libft

$(DIRECTORIES_ON_LIBFT): libft
	$(MAKE) -C $@ LIBFT_BUILT=1

ft sancho/server: sancho

test: all
	quixote/lint-timers.sh
	$(MAKE) -C libft test
	$(MAKE) -C sancho test LIBFT_BUILT=1
	$(MAKE) -C sancho/server test LIBFT_BUILT=1
	$(MAKE) -C sancho/pico/test
	$(MAKE) -C ft test LIBFT_BUILT=1
	$(MAKE) -C quixote/engine test LIBFT_BUILT=1

lint:
	$(MAKE) -C quixote/lint

check-comments:
	python3 .forgejo/comments.py check

clean:
	$(MAKE) -C libft clean
	$(MAKE) -C sancho clean
	$(MAKE) -C ft clean
	$(MAKE) -C sancho/server clean
	$(MAKE) -C quixote/engine clean

.PHONY: all test lint check-comments clean libft $(DIRECTORIES_ON_LIBFT)
