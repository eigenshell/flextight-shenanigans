# SPDX-License-Identifier: GPL-2.0-or-later
.DEFAULT_GOAL := all
SANCHO = ..
LIBFT = ../../libft
include $(LIBFT)/libft.mk
include $(LIBFT)/sources.mk
include $(SANCHO)/sources.mk
MINGW ?= i686-w64-mingw32
WINCC = $(MINGW)-gcc
WINAR = $(MINGW)-ar
WINDOWS_7_OR_LATER = 0x0601
WINCFLAGS = -std=c99 -O2 -Wall -Wextra -Wpedantic -DSC_THREAD_WINDOWS \
	-D_WIN32_WINNT=$(WINDOWS_7_OR_LATER) -D__USE_MINGW_ANSI_STDIO=1
NO_RUNTIME_DLLS_BESIDE_THE_EXE = -static
WINDOWS_LIBS = -lws2_32 -liphlpapi -lbcrypt -lwinmm -lwinpthread
TOOLS_HINT = install mingw-w64 (Debian: gcc-mingw-w64-i686; Arch: mingw-w64-gcc)
MBEDTLS_NEEDS_A_3_6_TREE = the Windows build compiles mbedTLS 3.6 itself: \
	MBEDTLS_36_DIR=<a 3.6 source tree, e.g. $$PICO_SDK_PATH/lib/mbedtls>
define check_tools
@command -v "$(WINCC)" >/dev/null || { echo 'no $(WINCC): $(TOOLS_HINT)'; exit 2; }
endef

BUILD = build/i686
PLATFORM_UNITS = main_windows.c platform_windows.c net_windows.c \
	addresses_windows.c file_write_windows.c file_reply_windows.c \
	flash_file_windows.c sc_thread_windows.c
SCSI_DRIVER = io_scsi_windows.c
PORTAL_PAGE = $(SANCHO)/setup/portal/sc_portal_page.c
HOLDERS_EMBEDDED = $(SANCHO)/holders/sc_holders_embedded.c
SANCHO_UNITS = $(addprefix $(SANCHO)/,$(sort $(SANCHO_APP_UNITS) \
	$(SANCHO_APP_SETUP_UNITS)))
SANCHO_CORE_AND_API = $(wildcard $(SANCHO)/core/*.c $(SANCHO)/api/*.c)
SIMULATED_SCANNER = $(SANCHO)/$(SANCHO_SIMULATED_SCANNER)
SHARED_C = $(PLATFORM_UNITS) $(SANCHO_UNITS) $(SANCHO_CORE_AND_API) \
	$(PORTAL_PAGE) $(HOLDERS_EMBEDDED)
objects_of = $(addprefix $(BUILD)/,$(notdir $(1:.c=.o)))
SHARED_OBJ = $(call objects_of,$(SHARED_C))
SCSI_DRIVER_OBJ = $(call objects_of,$(SCSI_DRIVER))
SIMULATED_SCANNER_OBJ = $(call objects_of,$(SIMULATED_SCANNER))
LIBFT_OBJ = $(addprefix $(BUILD)/libft/,$(CORE:.c=.o) $(CODEC:.c=.o) \
	$(SCIENCE:.c=.o) $(PLAN:.c=.o))
LIBFT_A = $(BUILD)/libft.a
MBEDTLS_BUILD = $(BUILD)/mbedtls
MBEDTLS_OBJ = $(addprefix $(MBEDTLS_BUILD)/,$(notdir \
	$(patsubst %.c,%.o,$(wildcard $(MBEDTLS_36_DIR)/library/*.c))))
MBEDTLS_A = $(BUILD)/libmbedtls_windows.a
INC = $(LIBFT_INC) -I$(SANCHO)/core -I$(SANCHO)/api -I$(SANCHO)/setup \
	-I$(SANCHO)/app -I$(SANCHO)/holders -I. -I$(MBEDTLS_36_DIR)/include
vpath %.c $(sort $(dir $(SHARED_C) $(SCSI_DRIVER) $(SIMULATED_SCANNER)))

SERVER = ftwebd.exe
SIMULATED = ftwebd_simulated.exe
DIST = dist/ftwebd
PAGE = ../../quixote/www
PAGE_BUILT = $(PAGE)/ftweb.wasm $(PAGE)/dust_wgsl.js

all: $(SERVER) $(SIMULATED)

units:
	@echo $(addprefix windows/,$(PLATFORM_UNITS) $(SCSI_DRIVER))

$(BUILD)/%.o: %.c
	$(check_tools)
	@mkdir -p $(@D)
	$(WINCC) $(WINCFLAGS) -MMD -MP $(INC) -c -o $@ $<

$(BUILD)/libft/%.o: $(LIBFT)/%.c
	$(check_tools)
	@mkdir -p $(@D)
	$(WINCC) $(WINCFLAGS) -MMD -MP $(LIBFT_INC) -c -o $@ $<

$(LIBFT_A): $(LIBFT_OBJ)
	rm -f $@
	$(WINAR) rcs $@ $^

mbedtls-3.6-tree:
	@test -f "$(MBEDTLS_36_DIR)/include/mbedtls/build_info.h" || \
	    { echo '$(MBEDTLS_NEEDS_A_3_6_TREE)'; exit 2; }

$(MBEDTLS_BUILD)/%.o: $(MBEDTLS_36_DIR)/library/%.c
	$(check_tools)
	@mkdir -p $(@D)
	$(WINCC) -O2 -D_WIN32_WINNT=$(WINDOWS_7_OR_LATER) \
		-I$(MBEDTLS_36_DIR)/include -I$(MBEDTLS_36_DIR)/library -c -o $@ $<

$(MBEDTLS_A): $(MBEDTLS_OBJ)
	rm -f $@
	$(WINAR) rcs $@ $^

$(PORTAL_PAGE): FORCE
	$(MAKE) -C $(SANCHO) setup/portal/sc_portal_page.c

$(HOLDERS_EMBEDDED): FORCE
	$(MAKE) -C $(SANCHO) holders/sc_holders_embedded.c

$(SHARED_OBJ) $(SCSI_DRIVER_OBJ) $(SIMULATED_SCANNER_OBJ) $(MBEDTLS_OBJ): \
	| mbedtls-3.6-tree

link_exe = $(WINCC) $(WINCFLAGS) $(NO_RUNTIME_DLLS_BESIDE_THE_EXE) -s -o $@ \
	$^ $(WINDOWS_LIBS) -lm

$(SERVER): $(SHARED_OBJ) $(SCSI_DRIVER_OBJ) $(LIBFT_A) $(MBEDTLS_A)
	$(link_exe)

$(SIMULATED): $(SHARED_OBJ) $(SIMULATED_SCANNER_OBJ) $(LIBFT_A) $(MBEDTLS_A)
	$(link_exe)

$(PAGE_BUILT):
	$(MAKE) -C ../../quixote/engine www

dist: $(SERVER) $(PAGE_BUILT)
	rm -rf $(DIST)
	mkdir -p $(DIST)
	cp $(SERVER) $(DIST)/
	cp -r $(PAGE) $(DIST)/www
	@echo "$(DIST): copy this folder to the Windows PC"

clean:
	rm -rf build dist $(SERVER) $(SIMULATED)

FORCE:
.PHONY: all units dist clean mbedtls-3.6-tree FORCE

-include $(SHARED_OBJ:.o=.d) $(SCSI_DRIVER_OBJ:.o=.d) \
	$(SIMULATED_SCANNER_OBJ:.o=.d) $(LIBFT_OBJ:.o=.d)
