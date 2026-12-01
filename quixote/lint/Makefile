# SPDX-License-Identifier: GPL-2.0-or-later
ESLINT = node_modules/.bin/eslint

lint: $(ESLINT)
	cd .. && lint/$(ESLINT) -c lint/eslint.config.js www

$(ESLINT): package.json package-lock.json
	npm ci --no-audit --no-fund
	@touch $@

.PHONY: lint
