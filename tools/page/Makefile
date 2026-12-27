include ../../mk/once.mk
PAGE = node page.mjs
WASI_SDK ?= $(firstword $(wildcard $(HOME)/.local/opt/wasi-sdk*) /opt/wasi-sdk)

built:
	$(MAKE) -C ../../sancho/posix ftwebd_simulated
	$(MAKE) -C ../../quixote/engine www WASI_SDK=$(WASI_SDK)

check: built
	$(PAGE) start
	$(ONCE) $(PAGE) check; status=$$?; $(PAGE) stop; exit $$status

check-fails-on-a-broken-map: built
	@$(PAGE) start >/dev/null
	@if PAGE_FEATURES=test/broken_features.json $(PAGE) check >/dev/null; then \
	  $(PAGE) stop >/dev/null; \
	  echo "page: the broken feature map passed: the checker is blind"; exit 1; \
	fi
	@$(PAGE) stop >/dev/null
	@echo "page: a broken feature map fails the check"

.PHONY: built check check-fails-on-a-broken-map
