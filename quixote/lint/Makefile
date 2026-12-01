# SPDX-License-Identifier: GPL-2.0-or-later
# ESLint on the page's scripts (quixote/www/*.js), eslint.config.js's
# rules. The versions are pinned in package-lock.json; npm ci fetches
# them into node_modules the first time (not in git).
#
#   make lint     (this directory's default) lint every script

ESLINT = node_modules/.bin/eslint

lint: $(ESLINT)
	cd .. && lint/$(ESLINT) -c lint/eslint.config.js www

$(ESLINT): package.json package-lock.json
	npm ci --no-audit --no-fund
	@touch $@

.PHONY: lint
