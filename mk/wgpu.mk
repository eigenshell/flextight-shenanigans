# SPDX-License-Identifier: GPL-2.0-or-later
WGPU_NATIVE_VERSION = v29.0.1.1
WGPU_NATIVE_TAG_FILE = $(WGPU_NATIVE_DIR)/wgpu-native-meta/wgpu-native-git-tag
WGPU_NATIVE_NEEDS_THE_PINNED_RELEASE = qx's dust removal is built against \
	wgpu-native $(WGPU_NATIVE_VERSION): WGPU_NATIVE_DIR=$(WGPU_NATIVE_DIR) \
	holds $(or $(WGPU_NATIVE_FOUND_VERSION),no wgpu-native release) \
	(quixote/cli/README.md, "Dust removal")

ifdef WGPU_NATIVE_DIR
WGPU_NATIVE_FOUND_VERSION := $(shell cat $(WGPU_NATIVE_TAG_FILE) 2>/dev/null)
ifneq ($(WGPU_NATIVE_FOUND_VERSION),$(WGPU_NATIVE_VERSION))
$(error $(WGPU_NATIVE_NEEDS_THE_PINNED_RELEASE))
endif
HAS_WGPU = yes
WGPU_CFLAGS = -isystem $(WGPU_NATIVE_DIR)/include
WGPU_LIBS = $(WGPU_NATIVE_DIR)/lib/libwgpu_native.a -ldl -lrt
else ifeq ($(shell pkg-config --modversion wgpu-native 2>/dev/null | \
	sed 's/^/v/'),$(WGPU_NATIVE_VERSION))
HAS_WGPU = yes
WGPU_CFLAGS := $(shell pkg-config --cflags wgpu-native)
WGPU_LIBS := $(shell pkg-config --libs wgpu-native)
else
HAS_WGPU =
WGPU_CFLAGS =
WGPU_LIBS =
endif
