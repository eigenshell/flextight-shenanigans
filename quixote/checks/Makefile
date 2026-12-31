# SPDX-License-Identifier: GPL-2.0-or-later
WASI_SDK ?= $(firstword $(wildcard $(HOME)/.local/opt/wasi-sdk*) /opt/wasi-sdk)

node: built
	node run.mjs $(CHECK)

built:
	$(MAKE) -C ../../sancho/posix ftwebd_simulated
	$(MAKE) -C ../engine ftweb_on_cpu_for_node_without_webgpu.wasm WASI_SDK=$(WASI_SDK)

.PHONY: node built
