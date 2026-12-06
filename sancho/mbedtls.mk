# SPDX-License-Identifier: GPL-2.0-or-later
MBEDTLS_MK_DIR := $(patsubst %/,%,$(dir $(lastword $(MAKEFILE_LIST))))
MBEDTLS_BUILD = $(MBEDTLS_MK_DIR)/build/mbedtls
MBEDTLS_VERSION_PROBE = $(MBEDTLS_BUILD)/version_probe
MBEDTLS_NEEDS_3_6 = sancho needs mbedTLS 3.6: install it, or make \
	MBEDTLS_36_DIR=<a 3.6 source tree, e.g. $$PICO_SDK_PATH/lib/mbedtls>

ifdef MBEDTLS_36_DIR
TLS_CFLAGS = -I$(MBEDTLS_36_DIR)/include
MBEDTLS_ARCHIVES = $(addprefix $(MBEDTLS_BUILD)/,libmbedtls.a libmbedx509.a \
	libmbedcrypto.a)
TLS_LIBS = $(MBEDTLS_ARCHIVES)
PSA_CFLAGS = $(TLS_CFLAGS)
PSA_LIBS = $(MBEDTLS_BUILD)/libmbedcrypto.a
else
TLS_PKG = mbedtls mbedx509 mbedcrypto
TLS_CFLAGS := $(shell pkg-config --cflags $(TLS_PKG) 2>/dev/null)
TLS_LIBS := $(shell pkg-config --libs $(TLS_PKG) 2>/dev/null || \
	echo -lmbedtls -lmbedx509 -lmbedcrypto)
PSA_CFLAGS := $(shell pkg-config --cflags mbedcrypto 2>/dev/null)
PSA_LIBS := $(shell pkg-config --libs mbedcrypto 2>/dev/null || \
	echo -lmbedcrypto)
MBEDTLS_ARCHIVES =
endif

mbedtls-3.6:
	@mkdir -p $(MBEDTLS_BUILD)
	@printf '%s\n' '#include <mbedtls/build_info.h>' \
	    'typedef char is_3_6[MBEDTLS_VERSION_MAJOR == 3 && MBEDTLS_VERSION_MINOR >= 6 ? 1 : -1];' \
	    > $(MBEDTLS_VERSION_PROBE).c
	@$(CC) $(TLS_CFLAGS) -c -o $(MBEDTLS_VERSION_PROBE).o \
	    $(MBEDTLS_VERSION_PROBE).c 2>/dev/null || \
	    { echo '$(MBEDTLS_NEEDS_3_6)' >&2; exit 1; }

ifdef MBEDTLS_36_DIR
MBEDTLS_SOURCES := $(notdir $(wildcard $(MBEDTLS_36_DIR)/library/*.c))
MBEDTLS_X509_SOURCES := $(filter x509%.c pkcs7.c,$(MBEDTLS_SOURCES))
MBEDTLS_TLS_SOURCES := $(filter ssl_%.c mps_%.c debug.c net_sockets.c,\
	$(MBEDTLS_SOURCES))
MBEDTLS_CRYPTO_SOURCES := $(filter-out $(MBEDTLS_X509_SOURCES) \
	$(MBEDTLS_TLS_SOURCES),$(MBEDTLS_SOURCES))
mbedtls_objects = $(addprefix $(MBEDTLS_BUILD)/,$(1:.c=.o))
MBEDTLS_TREE_DEFAULT_CONFIG_CFLAGS = -O2 -D_FILE_OFFSET_BITS=64 \
	-I$(MBEDTLS_36_DIR)/include -I$(MBEDTLS_36_DIR)/library

$(MBEDTLS_BUILD)/%.o: $(MBEDTLS_36_DIR)/library/%.c | mbedtls-3.6
	$(CC) $(MBEDTLS_TREE_DEFAULT_CONFIG_CFLAGS) -c -o $@ $<

$(MBEDTLS_BUILD)/libmbedcrypto.a: \
	$(call mbedtls_objects,$(MBEDTLS_CRYPTO_SOURCES))
$(MBEDTLS_BUILD)/libmbedx509.a: $(call mbedtls_objects,$(MBEDTLS_X509_SOURCES))
$(MBEDTLS_BUILD)/libmbedtls.a: $(call mbedtls_objects,$(MBEDTLS_TLS_SOURCES))
$(MBEDTLS_ARCHIVES): ARCHIVE_BUILD_DIR = $(MBEDTLS_BUILD)/archive
$(MBEDTLS_ARCHIVES):
	$(archive_from_prerequisites)
endif

.PHONY: mbedtls-3.6
