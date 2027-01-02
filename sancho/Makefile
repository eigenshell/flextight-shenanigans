# SPDX-License-Identifier: GPL-2.0-or-later
CC ?= cc
PLAIN_CFLAGS = -std=c99 -O2 -Wall -Wextra -Wpedantic
CFLAGS ?= $(PLAIN_CFLAGS)
.DEFAULT_GOAL := all
LIBFT = ../libft
BASE_INC = -I$(LIBFT)/core
CORE_INC = $(BASE_INC) -Icore
API_INC = $(CORE_INC) -Iapi

CORE = $(addprefix core/,sc_connect.c sc_commands.c sc_microcode_upload.c \
	sc_message.c sc_motion.c sc_stream.c sc_scan.c sc_drum.c sc_run.c sc_safety.c \
	sc_window.c sc_holder_code.c sc_task.c sc_queue.c sc_ledger.c \
	sc_session.c sc_data.c sc_motor_positions.c)
POSIX = posix/sc_thread.c
BROWSER_THREAD = browser/sc_thread_browser.c
LOCK_CHECKS_CFLAGS = -DSC_LOCK_CHECKS
API = $(addprefix api/,sc_http.c sc_ws.c sc_body.c sc_api_reply.c sc_api.c \
	sc_api_socket.c sc_events.c sc_caps.c sc_conn.c sc_api_holders.c)
SRC = $(CORE) $(POSIX) $(API)
PORTAL_PAGE = setup/portal/sc_portal_page.c
HOLDERS_EMBEDDED = holders/sc_holders_embedded.c

include sources.mk
include ../mk/mbedtls.mk
include ../mk/archive.mk
include ../mk/objects.mk
include ../mk/once.mk

SCANNER_A = $(LIBFT)/$(OUT)libft_scanner.a
LIBFT_A = $(LIBFT)/$(OUT)libft.a
LIBSANCHO_A = $(OUT)libsancho.a
LIBSANCHO_APP_A = $(OUT)libsancho_app.a
CHECKED_THREAD = $(OUT)posix/sc_thread_checked.o
objects_of = $(addprefix $(OUT),$(1:.c=.o))

all: $(LIBSANCHO_A) check-core contract layering built prefix

$(LIBSANCHO_A): $(call objects_of,$(SRC))
	$(archive_from_prerequisites)

$(LIBSANCHO_APP_A): $(call objects_of,$(SANCHO_APP_UNITS) \
		$(SANCHO_APP_SETUP_UNITS) $(PORTAL_PAGE) $(HOLDERS_EMBEDDED))
	$(archive_from_prerequisites)

check-core: $(LIBSANCHO_A) $(SCANNER_A)
	@nm --defined-only $(SCANNER_A) | awk '{print $$3}' | LC_ALL=C sort -u > scanner.syms
	@missing=$$(nm -u $(LIBSANCHO_A) $(SCANNER_A) | awk '/ ft_/{print $$2}' | \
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

CORE_OBJ = $(CORE:.c=.o)
API_OBJ = $(API:.c=.o)
POSIX_OBJ = $(POSIX:.c=.o)
BROWSER_OBJ = $(BROWSER_THREAD:.c=.o)
SETUP_OBJ = $(SANCHO_APP_SETUP_UNITS:.c=.o) $(PORTAL_PAGE:.c=.o)
APP_OBJ = $(SANCHO_APP_UNITS:.c=.o)
HOLDERS_OBJ = $(HOLDERS_EMBEDDED:.c=.o)
CONTRACT_OBJ = $(CORE_OBJ) $(API_OBJ) $(POSIX_OBJ) $(BROWSER_OBJ) \
	$(SETUP_OBJ) $(APP_OBJ) $(HOLDERS_OBJ)
CONTRACT = sh test/contract.sh
prefix: $(CONTRACT_OBJ)
	@sh $(LIBFT)/test/prefix.sh 'sc_|SC_' $(CONTRACT_OBJ)
CONTRACT_DEFINERS = $(SCANNER_A) $(CORE_OBJ) --
APP_CONTRACT_DEFINERS = $(LIBFT_A) $(CORE_OBJ) $(API_OBJ) \
	$(SETUP_OBJ) $(HOLDERS_OBJ) --
CONTRACT_BAD = test/bad/core_bad.o test/bad/api_bad.o \
	test/bad/setup_bad.o test/bad/posix_bad.o test/bad/app_bad.o
CORE_BAD = malloc free fopen fprintf time exit pthread_mutex_lock \
	io_host_init
API_BAD = malloc fopen pthread_mutex_lock
SETUP_BAD = malloc snprintf
APP_BAD = fopen fprintf pthread_mutex_lock io_host_init
POSIX_BAD = "test/bad/posix_bad.o defines sc_thread_count"
BROWSER_BAD = "test/bad/posix_bad.o defines sc_thread_count" \
	"test/bad/posix_bad.o: pthread_mutex_lock"
contract: $(SCANNER_A) $(LIBFT_A) $(CONTRACT_OBJ) $(CONTRACT_BAD)
	@$(CONTRACT) core $(CONTRACT_DEFINERS) $(CORE_OBJ)
	@$(CONTRACT) api $(CONTRACT_DEFINERS) $(API_OBJ)
	@$(CONTRACT) setup $(CONTRACT_DEFINERS) $(SETUP_OBJ)
	@$(CONTRACT) posix $(CONTRACT_DEFINERS) $(POSIX_OBJ)
	@$(CONTRACT) browser $(CONTRACT_DEFINERS) $(BROWSER_OBJ)
	@$(CONTRACT) app $(APP_CONTRACT_DEFINERS) $(APP_OBJ)
	@$(call fails_importing_each_symbol,contract (core),\
	    $(CONTRACT) core $(CONTRACT_DEFINERS) test/bad/core_bad.o,$(CORE_BAD))
	@$(call fails_importing_each_symbol,contract (api),\
	    $(CONTRACT) api $(CONTRACT_DEFINERS) test/bad/api_bad.o,$(API_BAD))
	@$(call fails_importing_each_symbol,contract (setup),\
	    $(CONTRACT) setup $(CONTRACT_DEFINERS) \
	    test/bad/setup_bad.o,$(SETUP_BAD))
	@$(call fails_importing_each_symbol,contract (app),\
	    $(CONTRACT) app $(APP_CONTRACT_DEFINERS) test/bad/app_bad.o,$(APP_BAD))
	@$(call fails_saying_each_line,contract (posix),\
	    $(CONTRACT) posix $(CONTRACT_DEFINERS) \
	    test/bad/posix_bad.o,$(POSIX_BAD))
	@$(call fails_saying_each_line,contract (browser),\
	    $(CONTRACT) browser $(CONTRACT_DEFINERS) \
	    test/bad/posix_bad.o,$(BROWSER_BAD))

purity-core: contract

LAYERING_BAD = "stray.c sits at the top" "util/ is no component" \
	"two headers named sc_twice.h: core/sc_twice.h api/sc_twice.h" \
	"two headers named test/helper.h: core/test/helper.h api/test/helper.h" \
	"setup/ft.h has the name of libft's core/ft.h" \
	"app/sc_conditional_bad.c:2 has a preprocessor conditional" \
	"app/sc_conditional_bad.h:4 has a preprocessor conditional" \
	"core/sc_layering_bad.c includes api/sc_api.h" \
	"core/sc_layering_bad.c includes app/sc_outputs.h (core: core only)" \
	"core/sc_layering_bad.c includes science/ft_dmax_text.h" \
	"core/sc_layering_bad.c includes io_host.h" \
	"core/sc_layering_bad.c includes ../api/sc_conn.h (by path)" \
	"api/sc_layering_bad.c includes setup/sc_setup.h" \
	"app/sc_layering_bad.c includes io_host.h (app: io_host.h is the host side's: posix, browser, simulated and emulated only)" \
	"app/sc_layering_bad.c includes posix/net_posix.h (app: app core api setup holders only)" \
	"app/sc_layering_bad.c includes pico/sc_pico_store.h (app: app core api setup holders only)" \
	"posix/sc_layering_bad.c includes sc_queue.h: scan behaviour lives in app/" \
	"posix/sc_layering_bad.c includes sc_scan.h: scan behaviour lives in app/" \
	"posix/sc_layering_bad.c includes sc_window.h: scan behaviour lives in app/" \
	"pico/sc_layering_bad.c includes sc_queue.h: scan behaviour lives in app/" \
	"browser/sc_layering_bad.c includes sc_scan.h: scan behaviour lives in app/" \
	"browser/sc_layering_bad.c includes posix/net_posix.h (browser: browser core api setup app only)"
layering:
	@sh test/layering.sh
	@$(call fails_saying_each_line,layering,sh test/layering.sh test/bad_tree,$(LAYERING_BAD))

PICO_CMAKE_SOURCES_LISTS = /^set\([A-Z_]*SOURCES$$/,/^\)/
PICO_UNITS_IN_CMAKE_SOURCES_LISTS = sed -n -E \
	'$(PICO_CMAKE_SOURCES_LISTS)s/^[[:space:]]+([a-z0-9_]+\.c)$$/pico\/\1/p' \
	pico/CMakeLists.txt
TESTS_RUN_BY_RECIPE = tr ' ;' '\n\n' | sed -n 's|^\./$(OUT)||p'
DRY_RUN = $(MAKE) -n -s --no-print-directory
BUILT_LISTS = core: $(CORE) $(CORE_TESTS:=.c) posix: $(POSIX) \
	api: $(API) $(API_TESTS:=.c) $(API_FUZZ:=.c) \
	setup: $(SANCHO_SETUP_UNITS) $(SANCHO_MICROCODE_UNITS) \
	$(SETUP_TESTS:=.c) $(SETUP_FUZZ:=.c) \
	app: $(SANCHO_APP_UNITS) $(APP_TESTS:=.c) \
	simulated: $(SANCHO_SIMULATED_SCANNER) \
	emulated: $(SANCHO_EMULATED_SCANNER) \
	posix: $$($(MAKE) -s --no-print-directory -C posix units) \
	browser: $$($(MAKE) -s --no-print-directory -C browser units) \
	$(BROWSER_TESTS:=.c) \
	windows: $$($(MAKE) -s --no-print-directory -C windows units) \
	pico: $$($(PICO_UNITS_IN_CMAKE_SOURCES_LISTS)) \
	run: $$($(DRY_RUN) test | $(TESTS_RUN_BY_RECIPE)) \
	$$($(DRY_RUN) -C posix test | $(TESTS_RUN_BY_RECIPE) | sed 's|^|posix/|') \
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
$(SCANNER_A) $(LIBFT_A) &: FORCE
	$(MAKE) -C $(LIBFT) $(OUT)libft_scanner.a $(OUT)libft.a
endif

WASM_IMPORTS_AND_EXPORTS_THE_HOST_IGNORES = -Wno-attributes
APP_INC = $(TLS_CFLAGS) $(API_INC) -Isetup -Iapp -Iholders -I$(LIBFT)/science
SETUP_INC = $(CORE_INC) -Isetup
TEST_INC = $(LOCK_CHECKS_CFLAGS) -I$(LIBFT) -I$(LIBFT)/test
in_both_builds = $(sort $(1) $(addprefix $(OUT),$(1)))
$(call in_both_builds,core/%.o posix/%.o): UNIT_CFLAGS = $(CORE_INC)
$(call in_both_builds,api/%.o): UNIT_CFLAGS = $(API_INC)
$(call in_both_builds,api/sc_ws.o): UNIT_CFLAGS = $(TLS_CFLAGS) $(API_INC)
$(call in_both_builds,setup/%.o): UNIT_CFLAGS = $(SETUP_INC)
$(call in_both_builds,holders/%.o): UNIT_CFLAGS = $(BASE_INC) -Iholders
$(call in_both_builds,app/%.o): UNIT_CFLAGS = $(APP_INC)
browser/sc_thread_browser.o: UNIT_CFLAGS = -DSC_THREAD_BROWSER \
	$(LOCK_CHECKS_CFLAGS) $(CORE_INC) -Ibrowser
$(OUT)browser/net_browser.o $(OUT)browser/test/%.o: UNIT_CFLAGS = \
	$(WASM_IMPORTS_AND_EXPORTS_THE_HOST_IGNORES) -Ibrowser -Iapp -I$(LIBFT)
$(OUT)core/test/%.o: UNIT_CFLAGS = $(CORE_INC) $(TEST_INC)
$(OUT)api/test/%.o: UNIT_CFLAGS = $(API_INC) $(TEST_INC)
$(OUT)app/test/%.o: UNIT_CFLAGS = $(APP_INC) $(TEST_INC) -Isetup/test
$(OUT)setup/test/%.o: UNIT_CFLAGS = $(SETUP_INC) $(TEST_INC)
$(OUT)simulated/%.o $(OUT)emulated/%.o $(OUT)pico/%.o: \
	UNIT_CFLAGS = $(API_INC) -Ipico
$(call in_both_builds,api/sc_ws.o app/sc_tls.o): | mbedtls-3.6

LOCK_CHECKS_IN_EVERY_SANITIZED_THREAD = $(if $(OUT),$(OUT)posix/sc_thread.o)
$(CHECKED_THREAD) $(LOCK_CHECKS_IN_EVERY_SANITIZED_THREAD): posix/sc_thread.c
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(LOCK_CHECKS_CFLAGS) $(DEPFLAGS) $(CORE_INC) -c -o $@ $<

SC_FIXTURES ?= ../notes/fixtures/sancho
SIMULATED_SCANNER = $(call objects_of,$(SANCHO_SIMULATED_SCANNER))
FAKE_ENV = FTIO_FAKE_DEVS=micro-scan FTIO_FAKE_IMAGE=
WINDOW_LOG = core/test/window.log
CORE_TESTS = core/test/test_window core/test/test_ledger \
	core/test/test_session core/test/test_queue \
	core/test/test_data core/test/test_lock core/test/test_connect
API_TESTS = api/test/test_http api/test/test_ws api/test/test_body \
	api/test/test_api api/test/test_events api/test/test_caps \
	api/test/test_conn
APP_TESTS = app/test/test_outputs app/test/test_scanner \
	app/test/test_app_microcode app/test/test_app app/test/test_tls \
	app/test/test_server app/test/test_machine_names app/test/test_portal \
	app/test/test_portal_wifi
SCANNER_HANDLE_LOG = app/test/test_scanner_handles.log
SCANNER_TEST_ENV = $(FAKE_ENV) FTIO_FAKE_HANDLE_LOG=$(SCANNER_HANDLE_LOG)
APP_COMMAND_LOG = app/test/test_app_commands.log
APP_TEST_ENV = $(FAKE_ENV) FTIO_FAKE_LOG=$(APP_COMMAND_LOG)
BROWSER_TESTS = browser/test/test_net_browser
TESTS = $(CORE_TESTS) $(API_TESTS) $(APP_TESTS) $(BROWSER_TESTS)

FUZZ_REPLAY = $(OUT)test/fuzz_replay.o
HOLDERS_FROM_REPO = $(OUT)test/holders_from_repo.o
$(FUZZ_REPLAY) $(HOLDERS_FROM_REPO): $(OUT)test/%.o: $(LIBFT)/test/%.c
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(DEPFLAGS) $(BASE_INC) -I$(LIBFT) -c -o $@ $<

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

ON_THE_SIMULATED_SCANNER = $(SIMULATED_SCANNER) $(CHECKED_THREAD) \
	$(LIBSANCHO_A) $(SCANNER_A) $(MBEDTLS_ARCHIVES)
link_on_tls = $(link_prerequisites) $(TLS_LIBS) -lm -pthread
$(addprefix $(OUT),$(CORE_TESTS)): $(HOLDERS_FROM_REPO)
$(addprefix $(OUT),$(API_FUZZ)): $(FUZZ_REPLAY)
$(addprefix $(OUT),$(CORE_TESTS) $(API_TESTS) $(API_FUZZ)): %: %.o \
		$(ON_THE_SIMULATED_SCANNER)
	$(link_on_tls)
$(OUT)core/test/test_data: TLS_LIBS += -Wl,--wrap=sc_lock_wait

HOLDER_FILES = $(wildcard ../holders/*)
$(addprefix $(OUT),$(APP_TESTS)): %: %.o $(SIMULATED_SCANNER) \
		$(CHECKED_THREAD) $(LIBSANCHO_APP_A) $(LIBSANCHO_A) $(LIBFT_A) \
		$(MBEDTLS_ARCHIVES)
	$(link_on_tls)

$(addprefix $(OUT),$(BROWSER_TESTS)): %: %.o $(OUT)browser/net_browser.o
	$(link_prerequisites)

SETUP_TESTS = setup/test/test_record setup/test/test_config \
	setup/test/test_setup

$(PORTAL_PAGE): setup/portal/setup.html setup/portal/embed.py
	python3 setup/portal/embed.py setup/portal/setup.html $@

$(HOLDERS_EMBEDDED): holders/embed_holders.py $(HOLDER_FILES) ../holders
	python3 holders/embed_holders.py ../holders $@

$(addprefix $(OUT),$(SETUP_FUZZ)): $(FUZZ_REPLAY)
$(addprefix $(OUT),$(SETUP_TESTS) $(SETUP_FUZZ)): %: %.o $(LIBSANCHO_APP_A)
	$(link_prerequisites)

test-setup: $(addprefix $(OUT),$(SETUP_TESTS))
	$(ONCE) ./$(OUT)setup/test/test_record
	$(ONCE) ./$(OUT)setup/test/test_config
	$(ONCE) ./$(OUT)setup/test/test_setup

fuzz-replay: $(addprefix $(OUT),$(FUZZ))
	@for f in $(FUZZ); do \
	  $(ONCE) ./$(OUT)$$f $$(dirname $$f)/seeds/$$(basename $$f) || exit 1; \
	done

$(API_FUZZ:%=$(FUZZ_BUILD)/%): $(FUZZ_BUILD)/%: %.c $(SRC) $(FUZZ_REQUIRE) \
	$(SCANNER_A) $(MBEDTLS_ARCHIVES) | mbedtls-3.6
	@mkdir -p $(@D)
	$(FUZZ_CC) $(FUZZ_CFLAGS) $(TLS_CFLAGS) $(API_INC) $(FUZZ_INC) \
		-I$(LIBFT) -o $@ $< $(SRC) $(SANCHO_SIMULATED_SCANNER) $(SCANNER_A) $(TLS_LIBS) -lm \
		-pthread

$(SETUP_FUZZ:%=$(FUZZ_BUILD)/%): $(FUZZ_BUILD)/%: %.c setup/sc_record.c \
	$(FUZZ_REQUIRE)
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

test: layering prefix $(addprefix $(OUT),$(TESTS)) test-setup contract fuzz-replay
	$(ONCE) ./$(OUT)core/test/test_ledger
	$(ONCE) ./$(OUT)core/test/test_session
	$(ONCE) ./$(OUT)core/test/test_queue
	$(ONCE) ./$(OUT)core/test/test_lock
	FTIO_FAKE_DEVS=loader $(ONCE) ./$(OUT)core/test/test_connect
	$(ONCE) ./$(OUT)core/test/test_data
	$(ONCE) ./$(OUT)api/test/test_http
	$(ONCE) ./$(OUT)api/test/test_ws
	$(ONCE) ./$(OUT)api/test/test_body
	$(ONCE) ./$(OUT)api/test/test_api
	$(ONCE) ./$(OUT)api/test/test_events
	$(ONCE) ./$(OUT)api/test/test_caps
	$(ONCE) ./$(OUT)api/test/test_conn
	$(ONCE) ./$(OUT)app/test/test_outputs
	rm -f $(SCANNER_HANDLE_LOG)
	$(SCANNER_TEST_ENV) $(ONCE) ./$(OUT)app/test/test_scanner
	rm -f $(SCANNER_HANDLE_LOG)
	$(FAKE_ENV) $(ONCE) ./$(OUT)app/test/test_app_microcode
	rm -f $(APP_COMMAND_LOG)
	$(APP_TEST_ENV) $(ONCE) ./$(OUT)app/test/test_app
	rm -f $(APP_COMMAND_LOG)
	$(ONCE) ./$(OUT)app/test/test_tls
	$(ONCE) ./$(OUT)app/test/test_server
	$(ONCE) ./$(OUT)app/test/test_machine_names
	$(ONCE) ./$(OUT)app/test/test_portal
	$(ONCE) ./$(OUT)app/test/test_portal_wifi
	$(ONCE) ./$(OUT)browser/test/test_net_browser
	$(ONCE) ./$(OUT)core/test/test_window pins
	rm -f $(WINDOW_LOG)
	$(FAKE_ENV) FTIO_FAKE_LOG=$(WINDOW_LOG) $(ONCE) ./$(OUT)core/test/test_window refuse
	$(FAKE_ENV) FTIO_FAKE_LOG=$(WINDOW_LOG) \
		$(ONCE) ./$(OUT)core/test/test_window windows $(SC_FIXTURES)
	$(FAKE_ENV) FTIO_FAKE_LOG=$(WINDOW_LOG) $(ONCE) ./$(OUT)core/test/test_window unplug
	rm -f $(WINDOW_LOG)

PROGRAMS = $(TESTS) $(SETUP_TESTS) $(FUZZ)
OBJ = $(CONTRACT_OBJ) $(CONTRACT_BAD) $(PROGRAMS:=.o) browser/net_browser.o \
	posix/sc_thread_checked.o test/fuzz_replay.o test/holders_from_repo.o \
	$(SANCHO_SIMULATED_SCANNER:.c=.o) $(SANCHO_EMULATED_SCANNER:.c=.o) \
	$(SANCHO_PICO_SCSI_ON_THE_EMULATED_BUS:.c=.o)
clean:
	rm -rf build
	rm -f $(OBJ) $(OBJ:.o=.d) libsancho.a libsancho_app.a scanner.syms \
		$(PROGRAMS) $(WINDOW_LOG) $(SCANNER_HANDLE_LOG) $(APP_COMMAND_LOG) \
		$(PORTAL_PAGE) $(HOLDERS_EMBEDDED)

FORCE:
.PHONY: prefix all check-core contract purity-core layering built test test-setup \
	fuzz fuzz-replay fuzz-keep \
	clean FORCE

HEADER_DEPENDENCY_RULES_IF_BUILT = $(call in_both_builds,$(OBJ:.o=.d))
-include $(HEADER_DEPENDENCY_RULES_IF_BUILT)
