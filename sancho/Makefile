# SPDX-License-Identifier: GPL-2.0-or-later
CC ?= cc
PLAIN_CFLAGS = -std=c99 -O2 -Wall -Wextra -Wpedantic
CFLAGS ?= $(PLAIN_CFLAGS)
.DEFAULT_GOAL := all
LIBFT = ../libft
FTIO = ../ftio
BASE_INC = -I$(FTIO) -I$(LIBFT)/core
CORE_INC = $(BASE_INC) -Icore
API_INC = $(CORE_INC) -Iapi

CORE = $(addprefix core/,sc_connect.c sc_commands.c sc_firmware.c \
	sc_message.c sc_motion.c sc_stream.c sc_scan.c sc_run.c sc_safety.c \
	sc_window.c sc_holder_code.c sc_task.c sc_queue.c sc_ledger.c \
	sc_session.c sc_focusmap.c sc_data.c)
POSIX = posix/sc_thread.c
BROWSER_THREAD = browser/sc_thread_browser.c
LOCK_CHECKS_CFLAGS = -DSC_LOCK_CHECKS
IS_SANITIZER_BUILD = $(findstring -fsanitize,$(CFLAGS))
CHECKED_THREAD = posix/sc_thread_checked.o
API = $(addprefix api/,sc_http.c sc_ws.c sc_body.c sc_api_reply.c sc_api.c \
	sc_api_socket.c sc_events.c sc_caps.c sc_conn.c)
SRC = $(CORE) $(POSIX) $(API)
OBJ = $(SRC:.c=.o)
CORE_OBJ = $(CORE:.c=.o)
TLS_PKG = mbedtls mbedx509 mbedcrypto
TLS_CFLAGS = $(shell pkg-config --cflags $(TLS_PKG) 2>/dev/null)
TLS_LIBS = $(shell pkg-config --libs $(TLS_PKG) 2>/dev/null || \
	echo -lmbedtls -lmbedx509 -lmbedcrypto)
SCANNER_A = $(LIBFT)/libft_scanner.a

include sources.mk
include browser/browser.mk
include ../mk/archive.mk

all: libsancho.a check-core contract layering built prefix

libsancho.a: $(OBJ)
	$(archive_from_prerequisites)

check-core: libsancho.a $(SCANNER_A)
	@nm --defined-only $(SCANNER_A) | awk '{print $$3}' | LC_ALL=C sort -u > scanner.syms
	@missing=$$(nm -u libsancho.a $(SCANNER_A) | awk '/ ft_/{print $$2}' | \
	    LC_ALL=C sort -u | LC_ALL=C comm -23 - scanner.syms); rm -f scanner.syms; \
	if [ -n "$$missing" ]; then \
	    echo "check-core: sancho calls libft outside the scanner tier:" $$missing; \
	    exit 1; fi; \
	echo "check-core: ok (libft's scanner tier only)"

fails_saying_each_line = out=$$($(2)); \
	test $$? -eq 1 || { echo "$(1): the check passed its bad sample"; exit 1; }; \
	for line in $(3); do \
	    echo "$$out" | grep -Fq -- "$$line" || \
	    { echo "$(1): the check did not reject: $$line"; exit 1; }; \
	done
FORTIFY_CHK_SUFFIX = (_chk)?
fails_importing_each_symbol = out=$$($(2)); \
	test $$? -eq 1 || { echo "$(1): the check passed its bad sample"; exit 1; }; \
	for symbol in $(3); do \
	    echo "$$out" | grep -Eq "[ _]$${symbol}$(FORTIFY_CHK_SUFFIX)( |$$)" || \
	    { echo "$(1): the check did not reject $$symbol"; exit 1; }; \
	done

CHECK = build/check
checked = $(addprefix $(CHECK)/,$(1))
CORE_OBJ_PLAIN = $(call checked,$(CORE_OBJ))
API_OBJ_PLAIN = $(call checked,$(API:.c=.o))
POSIX_OBJ_PLAIN = $(call checked,$(POSIX:.c=.o))
BROWSER_OBJ_PLAIN = $(call checked,$(BROWSER_THREAD:.c=.o))
SETUP_OBJ_PLAIN = $(call checked,$(SANCHO_SETUP_UNITS:.c=.o) \
	$(SANCHO_MICROCODE_UNITS:.c=.o) setup/sc_portal_page.o \
	setup/sc_microcode_page.o)
UPDATE_OBJ_PLAIN = $(call checked,$(SANCHO_UPDATE_UNITS:.c=.o) \
	$(SANCHO_UPDATE_PSA_UNITS:.c=.o))
CONTRACT_OBJ_PLAIN = $(CORE_OBJ_PLAIN) $(API_OBJ_PLAIN) $(POSIX_OBJ_PLAIN) \
	$(BROWSER_OBJ_PLAIN) \
	$(SETUP_OBJ_PLAIN) $(UPDATE_OBJ_PLAIN)
CONTRACT = sh test/contract.sh
prefix: $(CONTRACT_OBJ_PLAIN)
	@sh $(LIBFT)/test/prefix.sh 'sc_|SC_' $(CONTRACT_OBJ_PLAIN)
CONTRACT_DEFINERS = $(SCANNER_A) $(CORE_OBJ_PLAIN) --
CONTRACT_BAD = $(call checked,test/bad/core_bad.o test/bad/api_bad.o \
	test/bad/setup_bad.o test/bad/update_bad.o test/bad/posix_bad.o)
CORE_BAD = malloc free fopen fprintf time exit pthread_mutex_lock \
	io_host_init
API_BAD = malloc fopen pthread_mutex_lock
SETUP_BAD = malloc snprintf
UPDATE_BAD = malloc mbedtls_base64_encode
POSIX_BAD = "$(CHECK)/test/bad/posix_bad.o defines sc_thread_count"
BROWSER_BAD = "$(CHECK)/test/bad/posix_bad.o defines sc_thread_count" \
	"$(CHECK)/test/bad/posix_bad.o: pthread_mutex_lock"
contract: $(SCANNER_A) $(CONTRACT_OBJ_PLAIN) $(CONTRACT_BAD)
	@$(CONTRACT) core $(CONTRACT_DEFINERS) $(CORE_OBJ_PLAIN)
	@$(CONTRACT) api $(CONTRACT_DEFINERS) $(API_OBJ_PLAIN)
	@$(CONTRACT) setup $(CONTRACT_DEFINERS) $(SETUP_OBJ_PLAIN)
	@$(CONTRACT) update $(CONTRACT_DEFINERS) $(UPDATE_OBJ_PLAIN)
	@$(CONTRACT) posix $(CONTRACT_DEFINERS) $(POSIX_OBJ_PLAIN)
	@$(CONTRACT) browser $(CONTRACT_DEFINERS) $(BROWSER_OBJ_PLAIN)
	@$(call fails_importing_each_symbol,contract (core),\
	    $(CONTRACT) core $(CONTRACT_DEFINERS) \
	    $(CHECK)/test/bad/core_bad.o,$(CORE_BAD))
	@$(call fails_importing_each_symbol,contract (api),\
	    $(CONTRACT) api $(CONTRACT_DEFINERS) \
	    $(CHECK)/test/bad/api_bad.o,$(API_BAD))
	@$(call fails_importing_each_symbol,contract (setup),\
	    $(CONTRACT) setup $(CONTRACT_DEFINERS) \
	    $(CHECK)/test/bad/setup_bad.o,$(SETUP_BAD))
	@$(call fails_importing_each_symbol,contract (update),\
	    $(CONTRACT) update $(CONTRACT_DEFINERS) \
	    $(CHECK)/test/bad/update_bad.o,$(UPDATE_BAD))
	@$(call fails_saying_each_line,contract (posix),\
	    $(CONTRACT) posix $(CONTRACT_DEFINERS) \
	    $(CHECK)/test/bad/posix_bad.o,$(POSIX_BAD))
	@$(call fails_saying_each_line,contract (browser),\
	    $(CONTRACT) browser $(CONTRACT_DEFINERS) \
	    $(CHECK)/test/bad/posix_bad.o,$(BROWSER_BAD))

purity-core: contract

LAYERING_BAD = "stray.c sits at the top" "util/ is no component" \
	"two headers named sc_twice.h: core/sc_twice.h api/sc_twice.h" \
	"two headers named test/helper.h: core/test/helper.h api/test/helper.h" \
	"setup/ft.h has the name of libft's core/ft.h" \
	"core/sc_layering_bad.c includes api/sc_api.h" \
	"core/sc_layering_bad.c includes server/outputs.h" \
	"core/sc_layering_bad.c includes science/ft_dmax_text.h" \
	"core/sc_layering_bad.c includes io_host.h" \
	"core/sc_layering_bad.c includes ../api/sc_conn.h (by path)" \
	"api/sc_layering_bad.c includes setup/sc_setup.h"
layering:
	@sh test/layering.sh
	@$(call fails_saying_each_line,layering,sh test/layering.sh test/bad_tree,$(LAYERING_BAD))

PICO_CMAKE_SOURCES_LISTS = /^set\([A-Z_]*SOURCES$$/,/^\)/
PICO_UNITS_IN_CMAKE_SOURCES_LISTS = sed -n -E \
	'$(PICO_CMAKE_SOURCES_LISTS)s/^[[:space:]]+([a-z0-9_]+\.c)$$/pico\/\1/p' \
	pico/CMakeLists.txt
TESTS_RUN_BY_RECIPE = tr ' ;' '\n\n' | sed -n 's|^\./||p'
DRY_RUN = $(MAKE) -n -s --no-print-directory
BUILT_LISTS = core: $(CORE) $(CORE_TESTS:=.c) posix: $(POSIX) \
	browser: $$($(MAKE) -s --no-print-directory -C browser units) \
	api: $(API) $(API_TESTS:=.c) $(API_FUZZ:=.c) \
	setup: $(SANCHO_SETUP_UNITS) $(SANCHO_MICROCODE_UNITS) \
	$(SETUP_TESTS:=.c) $(MICROCODE_TESTS:=.c) $(SETUP_FUZZ:=.c) \
	update: $(SANCHO_UPDATE_UNITS) $(SANCHO_UPDATE_PSA_UNITS) \
	$(UPDATE_TESTS:=.c) \
	server: $$($(MAKE) -s --no-print-directory -C server units) \
	pico: $$($(PICO_UNITS_IN_CMAKE_SOURCES_LISTS)) \
	run: $$($(DRY_RUN) test | $(TESTS_RUN_BY_RECIPE)) \
	$$($(DRY_RUN) -C server test | $(TESTS_RUN_BY_RECIPE) | sed 's|^|server/|') \
	$$($(DRY_RUN) -C browser test | $(TESTS_RUN_BY_RECIPE) | \
	sed 's|\.wasm$$||; s|^|browser/|')
BUILT_BAD = "core/sc_gone.c is listed but missing" \
	"api lists core/sc_layering_bad.c, which sits in core/" \
	"core/sc_layering_bad.c is in none of core's build lists" \
	"api/sc_layering_bad.c is in none of api's build lists" \
	"core/test/test_never is listed but make test never runs it"
built:
	@sh test/built.sh . $(BUILT_LISTS)
	@$(call fails_saying_each_line,built,sh test/built.sh test/bad_tree \
	    core: core/sc_gone.c core/test/test_never.c \
	    api: core/sc_layering_bad.c run:,$(BUILT_BAD))

ifndef LIBFT_BUILT
$(LIBFT)/libft_scanner.a: FORCE
	$(MAKE) -C $(LIBFT) libft_scanner.a
endif

WRITE_HEADER_DEPENDENCIES_AS_RULES = -MMD
ADD_EMPTY_RULE_PER_HEADER_SO_A_DELETED_ONE_IS_NO_ERROR = -MP
DEPFLAGS = $(WRITE_HEADER_DEPENDENCIES_AS_RULES) \
	$(ADD_EMPTY_RULE_PER_HEADER_SO_A_DELETED_ONE_IS_NO_ERROR)
core/%.o: core/%.c
	$(CC) $(CFLAGS) $(DEPFLAGS) $(CORE_INC) -c -o $@ $<

posix/%.o: posix/%.c
	$(CC) $(CFLAGS) $(if $(IS_SANITIZER_BUILD),$(LOCK_CHECKS_CFLAGS)) \
		$(DEPFLAGS) $(CORE_INC) -c -o $@ $<

$(CHECKED_THREAD): posix/sc_thread.c
	$(CC) $(CFLAGS) $(LOCK_CHECKS_CFLAGS) $(DEPFLAGS) $(CORE_INC) -c -o $@ $<

api/%.o: api/%.c
	$(CC) $(CFLAGS) $(DEPFLAGS) $(API_INC) -c -o $@ $<

api/sc_ws.o: api/sc_ws.c
	$(CC) $(CFLAGS) $(TLS_CFLAGS) $(DEPFLAGS) $(API_INC) -c -o $@ $<

$(CHECK)/core/%.o $(CHECK)/posix/%.o: UNIT_INC = $(CORE_INC)
$(CHECK)/browser/%.o: UNIT_INC = -DSC_THREAD_BROWSER -DSC_LOCK_CHECKS \
	$(CORE_INC) -Ibrowser
$(CHECK)/api/%.o: UNIT_INC = $(API_INC)
$(CHECK)/api/sc_ws.o: UNIT_INC = $(TLS_CFLAGS) $(API_INC)
$(CHECK)/setup/%.o: UNIT_INC = -Icore -Isetup -I$(LIBFT)/core
$(CHECK)/update/%.o: UNIT_INC = -Icore -Iupdate -I$(LIBFT)/core
$(CHECK)/update/sc_update_psa.o: UNIT_INC = $(PSA_CFLAGS) -Icore -Iupdate \
	-I$(LIBFT)/core
$(CHECK)/%.o: %.c
	@mkdir -p $(@D)
	$(CC) $(PLAIN_CFLAGS) $(DEPFLAGS) $(UNIT_INC) -c -o $@ $<

$(CHECK)/setup/%_page.o: setup/portal/%_page.c
	@mkdir -p $(@D)
	$(CC) $(PLAIN_CFLAGS) -Isetup -c -o $@ $<

SC_FIXTURES ?= ../notes/fixtures/sancho
FAKE = $(FTIO)/test/ftio_fake.c
TEST_LIBS = $(CHECKED_THREAD) libsancho.a $(SCANNER_A) $(TLS_LIBS) -lm \
	-pthread
FAKE_ENV = FTIO_FAKE_DEVS=micro-scan FTIO_FAKE_IMAGE=
WINDOW_LOG = core/test/window.log
CORE_TESTS = core/test/test_window core/test/test_ledger \
	core/test/test_session core/test/test_queue core/test/test_focusmap \
	core/test/test_data core/test/test_lock
API_TESTS = api/test/test_http api/test/test_ws api/test/test_body \
	api/test/test_api api/test/test_events api/test/test_caps
TESTS = $(CORE_TESTS) $(API_TESTS)

FUZZ_REPLAY = $(LIBFT)/test/fuzz_replay.c
FUZZ_REQUIRE = $(LIBFT)/test/fuzz_require.h
FUZZ_INC = -I$(LIBFT)/test
API_FUZZ = api/test/fuzz_http api/test/fuzz_ws api/test/fuzz_body \
	api/test/fuzz_api_socket
SETUP_FUZZ = setup/test/fuzz_record
FUZZ = $(API_FUZZ) $(SETUP_FUZZ)
FUZZ_CC = clang
FUZZ_CFLAGS = -std=c99 -O1 -g -fno-omit-frame-pointer \
	-fsanitize=fuzzer,address,undefined -fno-sanitize-recover=all \
	$(LOCK_CHECKS_CFLAGS)
FUZZ_SECONDS ?= 60
FUZZ_BUILD = build/fuzz

TEST_PREREQUISITES = $(FAKE) $(CHECKED_THREAD) libsancho.a $(SCANNER_A) \
	$(LIBFT)/test/ftest.h
$(CORE_TESTS): %: %.c $(TEST_PREREQUISITES)
	$(CC) $(CFLAGS) $(LOCK_CHECKS_CFLAGS) $(CORE_INC) -I$(LIBFT) -o $@ $< \
		$(FAKE) $(TEST_LIBS)

$(API_TESTS): %: %.c $(TEST_PREREQUISITES)
	$(CC) $(CFLAGS) $(LOCK_CHECKS_CFLAGS) $(API_INC) -I$(LIBFT) -o $@ $< \
		$(FAKE) $(TEST_LIBS)

SETUP_INC = -Icore -Isetup -I$(LIBFT)
PORTAL_PAGE = setup/portal/sc_portal_page.c
SETUP_TESTS = setup/test/test_record setup/test/test_config \
	setup/test/test_setup
SETUP_HEADERS = core/sc_flash.h setup/sc_record.h setup/sc_config.h \
	setup/sc_setup.h setup/sc_portal.h setup/test/flash_ram.h \
	$(LIBFT)/test/ftest.h

$(PORTAL_PAGE): setup/portal/setup.html setup/portal/embed.py
	python3 setup/portal/embed.py setup/portal/setup.html $@

$(SETUP_TESTS): %: %.c $(SANCHO_SETUP_UNITS) $(SETUP_HEADERS) $(PORTAL_PAGE)
	$(CC) $(CFLAGS) $(SETUP_INC) -o $@ $< $(SANCHO_SETUP_UNITS) $(PORTAL_PAGE)

MICROCODE_PAGE = setup/portal/sc_microcode_page.c
MICROCODE_LIBFT = $(LIBFT)/core/ft_sha256.c $(LIBFT)/core/ft_microcode.c
MICROCODE_HEADERS = core/sc_flash.h setup/sc_record.h setup/sc_setup.h \
	setup/sc_microcode.h setup/sc_microcode_store.h \
	setup/sc_microcode_page.h setup/test/flash_ram.h \
	$(LIBFT)/core/ft_microcode.h $(LIBFT)/core/ft_sha256.h \
	$(LIBFT)/test/ftest.h

$(MICROCODE_PAGE): setup/portal/microcode.html setup/portal/embed.py
	python3 setup/portal/embed.py setup/portal/microcode.html $@ \
		sc_microcode_page_gzip sc_microcode_page.h

MICROCODE_TESTS = setup/test/test_microcode
$(MICROCODE_TESTS): %: %.c \
		$(SANCHO_MICROCODE_UNITS) setup/sc_record.c $(MICROCODE_LIBFT) \
		$(MICROCODE_HEADERS) $(MICROCODE_PAGE)
	$(CC) $(CFLAGS) $(SETUP_INC) -I$(LIBFT)/core -o $@ $< \
		$(SANCHO_MICROCODE_UNITS) setup/sc_record.c $(MICROCODE_LIBFT) \
		$(MICROCODE_PAGE)

test-setup: $(SETUP_TESTS) $(MICROCODE_TESTS)
	./setup/test/test_record
	./setup/test/test_config
	./setup/test/test_setup
	./setup/test/test_microcode

PSA_CFLAGS = $(shell pkg-config --cflags mbedcrypto 2>/dev/null)
PSA_LIBS = $(shell pkg-config --libs mbedcrypto 2>/dev/null || \
	echo -lmbedcrypto)
UPDATE_HEADERS = core/sc_flash.h update/sc_slot.h update/sc_update.h \
	update/sc_update_psa.h $(LIBFT)/core/ft.h $(LIBFT)/test/ftest.h

UPDATE_TESTS = update/test/test_update
$(UPDATE_TESTS): %: %.c $(SANCHO_UPDATE_UNITS) \
		$(SANCHO_UPDATE_PSA_UNITS) $(LIBFT)/core/ft.c \
		$(LIBFT)/core/ft_format.c $(LIBFT)/core/ft_decimal.c \
		$(UPDATE_HEADERS)
	$(CC) $(CFLAGS) $(PSA_CFLAGS) -Icore -Iupdate -I$(LIBFT) \
		-I$(LIBFT)/core -o $@ $< $(SANCHO_UPDATE_UNITS) \
		$(SANCHO_UPDATE_PSA_UNITS) $(LIBFT)/core/ft.c \
		$(LIBFT)/core/ft_format.c $(LIBFT)/core/ft_decimal.c $(PSA_LIBS)

test-update: $(UPDATE_TESTS)
	./update/test/test_update

$(API_FUZZ): %: %.c $(FUZZ_REPLAY) $(FUZZ_REQUIRE) $(TEST_PREREQUISITES)
	$(CC) $(CFLAGS) $(LOCK_CHECKS_CFLAGS) $(API_INC) $(FUZZ_INC) -o $@ $< \
		$(FUZZ_REPLAY) $(FAKE) $(TEST_LIBS)

$(SETUP_FUZZ): %: %.c $(FUZZ_REPLAY) $(FUZZ_REQUIRE) setup/sc_record.c \
	$(SETUP_HEADERS)
	$(CC) $(CFLAGS) $(SETUP_INC) $(FUZZ_INC) -o $@ $< $(FUZZ_REPLAY) \
		setup/sc_record.c

fuzz-replay: $(FUZZ)
	@for f in $(FUZZ); do \
	  ./$$f $$(dirname $$f)/seeds/$$(basename $$f) || exit 1; \
	done

$(API_FUZZ:%=$(FUZZ_BUILD)/%): $(FUZZ_BUILD)/%: %.c $(SRC) $(FUZZ_REQUIRE) \
	$(SCANNER_A)
	@mkdir -p $(@D)
	$(FUZZ_CC) $(FUZZ_CFLAGS) $(TLS_CFLAGS) $(API_INC) $(FUZZ_INC) \
		-I$(LIBFT) -o $@ $< $(SRC) $(FAKE) $(SCANNER_A) $(TLS_LIBS) -lm \
		-pthread

$(SETUP_FUZZ:%=$(FUZZ_BUILD)/%): $(FUZZ_BUILD)/%: %.c setup/sc_record.c \
	$(FUZZ_REQUIRE) $(SETUP_HEADERS)
	@mkdir -p $(@D)
	$(FUZZ_CC) $(FUZZ_CFLAGS) $(SETUP_INC) $(FUZZ_INC) -o $@ $< \
		setup/sc_record.c

FUZZ_ONLY ?= $(FUZZ)
fuzz: $(FUZZ_ONLY:%=$(FUZZ_BUILD)/%)
	@for f in $(FUZZ_ONLY); do \
	  name=$$(basename $$f); corpus=$(FUZZ_BUILD)/corpus/$$name; \
	  mkdir -p $$corpus; \
	  for seed in $$(dirname $$f)/seeds/$$name/*.hex; do \
	    xxd -r -p $$seed > $$corpus/$$(basename $$seed .hex); \
	  done; \
	  $(FUZZ_BUILD)/$$f -max_total_time=$(FUZZ_SECONDS) \
	    -artifact_prefix=$(FUZZ_BUILD)/$$name- $$corpus || exit 1; \
	done

fuzz-keep:
	@test -n "$(INPUT)" || { echo "fuzz-keep: INPUT=build/fuzz/<harness>-crash-..."; exit 2; }
	@name=$$(basename $(INPUT) | sed -E 's/-(crash|leak|timeout|oom|slow-unit)-.*//'); \
	harness=$$(echo $(FUZZ) | tr ' ' '\n' | grep "/$$name$$"); \
	test -n "$$harness" || { echo "fuzz-keep: no harness $$name"; exit 2; }; \
	seeds=$$(dirname $$harness)/seeds/$$name; \
	kept=$$seeds/found-$$(sha1sum < $(INPUT) | cut -c1-12).hex; \
	xxd -p $(INPUT) > $$kept && echo "fuzz-keep: $$kept"

test: $(TESTS) test-setup test-update contract fuzz-replay
	./core/test/test_ledger
	./core/test/test_session
	./core/test/test_queue
	./core/test/test_focusmap
	./core/test/test_lock
	./core/test/test_data
	./api/test/test_http
	./api/test/test_ws
	./api/test/test_body
	./api/test/test_api
	./api/test/test_events
	./api/test/test_caps
	./core/test/test_window pins
	rm -f $(WINDOW_LOG)
	$(FAKE_ENV) FTIO_FAKE_LOG=$(WINDOW_LOG) ./core/test/test_window refuse
	$(FAKE_ENV) FTIO_FAKE_LOG=$(WINDOW_LOG) \
		./core/test/test_window windows $(SC_FIXTURES)
	rm -f $(WINDOW_LOG)

clean:
	rm -rf build
	rm -f $(OBJ) $(OBJ:.o=.d) $(CHECKED_THREAD) $(CHECKED_THREAD:.o=.d) \
		libsancho.a scanner.syms $(TESTS) $(WINDOW_LOG) \
		$(SETUP_TESTS) $(PORTAL_PAGE) $(MICROCODE_TESTS) \
		$(MICROCODE_PAGE) $(UPDATE_TESTS) $(FUZZ)

FORCE:
.PHONY: prefix all check-core contract purity-core layering built test test-setup \
	fuzz fuzz-replay fuzz-keep \
	test-update clean FORCE

HEADER_DEPENDENCY_RULES_IF_BUILT = $(OBJ:.o=.d) $(CHECKED_THREAD:.o=.d) \
	$(CONTRACT_OBJ_PLAIN:.o=.d)
-include $(HEADER_DEPENDENCY_RULES_IF_BUILT)
