# SPDX-License-Identifier: GPL-2.0-or-later
CC ?= cc
CFLAGS ?= -std=c99 -O2 -Wall -Wextra -Wpedantic
.DEFAULT_GOAL := all
LIBFT = ../../libft
ENGINE = ../engine
include $(LIBFT)/libft.mk
include ../../mk/mbedtls.mk
include ../../mk/archive.mk

all: qx prefix

PARSER_UNITS = qx_cli_http qx_cli_sse qx_cli_address qx_cli_trust
NETWORK_UNITS = qx_cli_connection qx_cli_client qx_cli_session
CLI_UNITS = $(PARSER_UNITS) $(NETWORK_UNITS)
ENGINE_UNITS_READING_JSON = qx_json qx_text
BUILD = build
CLI_OBJ = $(addprefix $(BUILD)/,$(CLI_UNITS:=.o))
PARSER_OBJ = $(addprefix $(BUILD)/,$(PARSER_UNITS:=.o))
ENGINE_OBJ = $(addprefix $(BUILD)/engine/,$(ENGINE_UNITS_READING_JSON:=.o))
INC = $(LIBFT_INC) -I$(ENGINE) -I.
WRITE_HEADER_DEPENDENCY_FILES = -MMD -MP

$(BUILD)/%.o: %.c | mbedtls-3.6
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(TLS_CFLAGS) $(WRITE_HEADER_DEPENDENCY_FILES) $(INC) \
	    -c -o $@ $<

$(BUILD)/engine/%.o: $(ENGINE)/%.c
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(WRITE_HEADER_DEPENDENCY_FILES) $(INC) -c -o $@ $<

qx: $(BUILD)/qx.o $(CLI_OBJ) $(ENGINE_OBJ) $(LIBFT)/libft.a \
		$(MBEDTLS_ARCHIVES)
	$(CC) $(CFLAGS) -o $@ $(BUILD)/qx.o $(CLI_OBJ) $(ENGINE_OBJ) \
	    $(LIBFT)/libft.a $(TLS_LIBS) -lm

prefix: $(CLI_OBJ)
	@sh $(LIBFT)/test/prefix.sh 'qx_cli_|QX_CLI_' $(CLI_OBJ)

TESTS = test/test_qx_cli_http test/test_qx_cli_sse test/test_qx_cli_trust
$(TESTS): test/%: test/%.c $(PARSER_UNITS:=.c) $(PARSER_UNITS:=.h) \
		$(LIBFT)/libft.a
	$(CC) $(CFLAGS) $(INC) -I$(LIBFT) -o $@ $< $(PARSER_UNITS:=.c) \
	    $(LIBFT)/libft.a -lm

test: $(TESTS)
	@for t in $(TESTS); do ./$$t || exit 1; done

ifndef LIBFT_BUILT
$(LIBFT)/libft.a: FORCE
	$(MAKE) -C $(LIBFT) libft.a
endif

clean:
	rm -rf qx $(BUILD) $(TESTS)

FORCE:
.PHONY: all prefix test clean FORCE

-include $(CLI_OBJ:.o=.d) $(BUILD)/qx.d $(ENGINE_OBJ:.o=.d)
