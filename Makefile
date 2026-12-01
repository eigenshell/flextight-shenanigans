# SPDX-License-Identifier: GPL-2.0-or-later
# ft, sancho and the others each build libft first: run one directory
# at a time, also under make -j, so two never build libft at once
.NOTPARALLEL:

all:
	$(MAKE) -C libft
	$(MAKE) -C sancho
	$(MAKE) -C ft
	$(MAKE) -C sancho/server
	$(MAKE) -C quixote/engine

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

check-comments:
	python3 .forgejo/comments.py check

clean:
	$(MAKE) -C libft clean
	$(MAKE) -C sancho clean
	$(MAKE) -C ft clean
	$(MAKE) -C sancho/server clean
	$(MAKE) -C quixote/engine clean

.PHONY: all test lint check-comments clean
