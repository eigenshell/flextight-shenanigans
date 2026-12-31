# SPDX-License-Identifier: GPL-2.0-or-later
ESLINT = node_modules/.bin/eslint

lint: $(ESLINT) no-tick-box-in-the-shell
	cd .. && lint/$(ESLINT) -c lint/eslint.config.js www checks

no-tick-box-in-the-shell:
	@if grep -inE 'type=.?(checkbox|radio)' $(PAGE_SHELL); then \
	  echo "no-tick-box: index.html has a native checkbox or radio: use <button class=\"tog\" aria-pressed=\"false\"> and toggleWire / toggleSet from toggle.js"; \
	  exit 1; \
	fi

$(ESLINT): package.json package-lock.json
	npm ci --no-audit --no-fund
	@touch $@

FIRST_PACKET_BYTES = 14336
PAGE_SHELL = ../www/index.html

first-packet:
	@bytes=$$(wc -c < $(PAGE_SHELL)); \
	if [ $$bytes -ge $(FIRST_PACKET_BYTES) ]; then \
	  echo "first-packet: index.html is $$bytes bytes, the first packet holds $(FIRST_PACKET_BYTES): move script into its own .js file"; \
	  exit 1; \
	fi; \
	echo "first-packet: index.html $$bytes of $(FIRST_PACKET_BYTES) bytes"

.PHONY: lint first-packet no-tick-box-in-the-shell
