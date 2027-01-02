# SPDX-License-Identifier: GPL-2.0-or-later
DIRECTORIES_ON_LIBFT = sancho sancho/posix quixote/engine quixote/cli

all: libft $(DIRECTORIES_ON_LIBFT)

libft:
	$(MAKE) -C libft

$(DIRECTORIES_ON_LIBFT): libft
	$(MAKE) -C $@ LIBFT_BUILT=1

sancho/posix: sancho
quixote/cli: sancho/posix quixote/engine

test: all
	quixote/lint-timers.sh
	quixote/sancho-only-over-http.sh
	$(MAKE) -C libft test
	$(MAKE) -C sancho test LIBFT_BUILT=1
	$(MAKE) -C sancho/posix test LIBFT_BUILT=1
	$(MAKE) -C sancho/pico/test
	$(MAKE) -C quixote/engine test LIBFT_BUILT=1
	$(MAKE) -C quixote/cli test LIBFT_BUILT=1

lint:
	$(MAKE) -C quixote/lint

check-comments:
	python3 .forgejo/comments.py check

clean:
	$(MAKE) -C libft clean
	$(MAKE) -C sancho clean
	$(MAKE) -C sancho/posix clean
	$(MAKE) -C sancho/browser clean
	$(MAKE) -C quixote/engine clean
	$(MAKE) -C quixote/cli clean

.PHONY: all test lint check-comments clean libft $(DIRECTORIES_ON_LIBFT)
