# SPDX-License-Identifier: GPL-2.0-or-later
CC ?= cc
CFLAGS ?= -std=c99 -O2 -g -Wall -Wextra -Wpedantic
SANITIZE = -fsanitize=address,undefined -fno-sanitize-recover=all
LIBFT = ../../../libft
LWIP = $(PICO_SDK_PATH)/lib/lwip/src
vpath %.c .. ../../core ../../app $(LIBFT)/core $(LWIP)/core $(LWIP)/core/ipv4 \
	$(LWIP)/netif
.DEFAULT_GOAL := test
include ../../../mk/archive.mk
include ../../../mk/objects.mk
include ../../../mk/once.mk
INC = -I.. -I$(LIBFT)
SOURCES_OF_test_scsi = test_scsi.c sc_pico_scsi.c
CFLAGS_OF_test_scsi = $(INC)
SOURCES_OF_test_bus_diary = test_bus_diary.c sc_pico_bus_diary.c
CFLAGS_OF_test_bus_diary = $(INC) -I../../api
SOURCES_OF_test_upload = test_upload.c io_scsi_pico.c sc_pico_scsi.c \
	sc_pico_bus_diary.c sc_microcode_upload.c sc_commands.c sc_connect.c \
	sc_message.c ft_upload.c ft.c ft_bus_watchdog.c ft_format.c ft_decimal.c
CFLAGS_OF_test_upload = $(INC) -I../../core -I$(LIBFT)/core
SOURCES_OF_test_thread_pico = test_thread_pico.c sc_thread_pico.c
CFLAGS_OF_test_thread_pico = -DSC_THREAD_PICO -Isdk $(INC) -I../../core
LWIP_UNITS = init.c def.c mem.c memp.c netif.c pbuf.c ip.c inet_chksum.c \
	ip4.c ip4_addr.c
LWIP_INC = -Ilwip -Isdk -I$(LWIP)/include $(INC)
SOURCES_OF_test_dhcp = test_dhcp.c sc_pico_dhcp.c udp.c $(LWIP_UNITS)
CFLAGS_OF_test_dhcp = $(LWIP_INC) -I../../setup -I../../core
SOURCES_OF_test_usb_net = test_usb_net.c sc_pico_usb_net.c sc_pico_dhcp.c \
	udp.c etharp.c igmp.c ethernet.c $(LWIP_UNITS)
CFLAGS_OF_test_usb_net = -Ilwip_usb_net $(LWIP_INC) -I../../setup -I../../core
SOURCES_OF_test_net_tcp = test_net_tcp.c sc_pico_net_tcp.c timeouts.c tcp.c \
	tcp_in.c tcp_out.c $(LWIP_UNITS)
CFLAGS_OF_test_net_tcp = -Ilwip_tcp $(LWIP_INC) -I../../app
PICO_MBEDTLS = $(PICO_SDK_PATH)/lib/mbedtls
TLS_CONFIG = -DMBEDTLS_CONFIG_FILE='"mbedtls_test_config.h"' -Itls \
	-I$(PICO_MBEDTLS)/include
TLS_OBJECT_DIR = build/mbedtls_as_on_the_pico
TLS_OBJECTS = $(patsubst $(PICO_MBEDTLS)/library/%.c,$(TLS_OBJECT_DIR)/%.o, \
	$(wildcard $(PICO_MBEDTLS)/library/*.c))
TLS_ARCHIVE = $(TLS_OBJECT_DIR)/libmbedtls.a
SOURCES_OF_test_tls_buffers = test_tls_buffers.c sc_tls.c sc_tls_buffers.c
CFLAGS_OF_test_tls_buffers = $(TLS_CONFIG) $(INC) -I../../app -I../../api \
	-I../../core -I$(LIBFT)/core
LINK_OF_test_tls_buffers = $(TLS_ARCHIVE) \
	-Wl,--wrap=malloc,--wrap=calloc,--wrap=free
TESTS_WITHOUT_THE_SDK = test_scsi test_bus_diary test_upload test_thread_pico
TESTS_ON_THE_SDK = test_dhcp test_usb_net test_net_tcp test_tls_buffers
TESTS = $(TESTS_WITHOUT_THE_SDK) $(TESTS_ON_THE_SDK)
USB_NET_AFTER_WIFI = after-a-wifi-start-that-ran-lwip-init
NO_LWIP = PICO_SDK_PATH holds no lib/lwip
ifeq ($(CI),)
say_not_run = @echo "$(TESTS_ON_THE_SDK): not run, $(NO_LWIP)"
else
say_not_run = @echo "$(TESTS_ON_THE_SDK): not run, $(NO_LWIP): CI is set," \
	"so this fails: run it in a job with the pico-sdk action" >&2; exit 1
endif
run_each = @for t in $(1); do $(ONCE) ./$$t || exit 1; done
ifneq ($(wildcard $(LWIP)/core/udp.c),)
TESTS_TO_RUN = $(TESTS)
define run_tests_with_suffix
$(call run_each,$(TESTS:=$(1)))
$(ONCE) ./test_usb_net$(1) $(USB_NET_AFTER_WIFI)
endef
else
TESTS_TO_RUN = $(TESTS_WITHOUT_THE_SDK)
define run_tests_with_suffix
$(call run_each,$(TESTS_WITHOUT_THE_SDK:=$(1)))
$(say_not_run)
endef
endif

test: $(TESTS_TO_RUN)
	$(call run_tests_with_suffix,)

sanitize: $(TESTS_TO_RUN:=_sanitized)
	$(call run_tests_with_suffix,_sanitized)

define program
build/$(1)$(2)/%.o: %.c
	@mkdir -p $$(@D)
	$$(CC) $$(CFLAGS) $(3) $$(DEPFLAGS) $$(CFLAGS_OF_$(1)) -c -o $$@ $$<

OBJECTS_OF_$(1)$(2) = $$(SOURCES_OF_$(1):%.c=build/$(1)$(2)/%.o)
$(1)$(2): $$(OBJECTS_OF_$(1)$(2))
	$$(CC) $$(CFLAGS) $(3) -o $$@ $$(OBJECTS_OF_$(1)$(2)) $$(LINK_OF_$(1))

-include $$(OBJECTS_OF_$(1)$(2):.o=.d)
endef
$(foreach test,$(TESTS),$(eval $(call program,$(test),,)))
$(foreach test,$(TESTS),$(eval \
	$(call program,$(test),_sanitized,$$(SANITIZE))))

test_tls_buffers test_tls_buffers_sanitized: $(TLS_ARCHIVE)

$(TLS_OBJECT_DIR)/%.o: $(PICO_MBEDTLS)/library/%.c ../mbedtls_config.h \
		tls/mbedtls_test_config.h
	@mkdir -p $(@D)
	$(CC) -O2 $(TLS_CONFIG) -I.. -I$(PICO_MBEDTLS)/library -c -o $@ $<

$(TLS_ARCHIVE): ARCHIVE_BUILD_DIR = $(TLS_OBJECT_DIR)/archive
$(TLS_ARCHIVE): $(TLS_OBJECTS)
	$(archive_from_prerequisites)

clean:
	rm -f $(TESTS) $(TESTS:=_sanitized)
	rm -rf build

.PHONY: test sanitize clean
