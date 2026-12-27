# SPDX-License-Identifier: GPL-2.0-or-later
ONCE_MK_DIR := $(patsubst %/,%,$(dir $(lastword $(MAKEFILE_LIST))))
ONCE = FT_TEST_CFLAGS='$(CFLAGS)' $(ONCE_MK_DIR)/../tools/green.sh once
