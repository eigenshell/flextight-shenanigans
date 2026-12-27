# SPDX-License-Identifier: GPL-2.0-or-later
CC ?= cc
CFLAGS ?= -std=c99 -O2 -g -Wall -Wextra -Wpedantic
SANITIZE = -fsanitize=address,undefined -fno-sanitize-recover=all
INC = -I.. -I../../../libft
SOURCES = test_scsi.c ../sc_pico_scsi.c
HEADERS = ../sc_pico_scsi.h ../../../libft/test/ftest.h
DIARY_SOURCES = test_bus_diary.c ../sc_pico_bus_diary.c
DIARY_HEADERS = ../sc_pico_bus_diary.h ../sc_pico_platform.h ../sc_pico_runtime.h \
	../../api/sc_platform.h $(HEADERS)
UPLOAD_INC = $(INC) -I../../core -I../../../libft/core
UPLOAD_SOURCES = test_upload.c ../io_scsi_pico.c ../sc_pico_scsi.c \
	../sc_pico_bus_diary.c \
	../../core/sc_microcode_upload.c ../../core/sc_commands.c ../../core/sc_connect.c \
	../../core/sc_message.c ../../../libft/core/ft_upload.c ../../../libft/core/ft.c \
	../../../libft/core/ft_bus_watchdog.c \
	../../../libft/core/ft_format.c ../../../libft/core/ft_decimal.c
UPLOAD_HEADERS = $(HEADERS) ../io_scsi_pico.h ../sc_pico_bus_diary.h ../../core/io_scsi.h \
	../../core/sc_microcode_upload.h ../../core/sc_commands.h ../../core/sc_internal.h \
	../../core/sancho.h ../../../libft/core/ft_upload.h \
	../../../libft/core/ft_bus_watchdog.h
THREAD_INC = -DSC_THREAD_PICO -Isdk -I.. -I../../core -I../../../libft
THREAD_SOURCES = test_thread_pico.c ../sc_thread_pico.c
THREAD_HEADERS = ../../core/sc_thread.h ../sc_pico_flash.h ../sc_pico_runtime.h \
	../../../libft/test/ftest.h $(wildcard sdk/*/*.h)
LWIP = $(PICO_SDK_PATH)/lib/lwip/src
DHCP_INC = -Ilwip -Isdk -I$(LWIP)/include -I.. -I../../setup -I../../core \
	-I../../../libft
DHCP_SOURCES = test_dhcp.c ../sc_pico_dhcp.c \
	$(addprefix $(LWIP)/core/,init.c def.c mem.c memp.c netif.c pbuf.c udp.c \
		ip.c inet_chksum.c ipv4/ip4.c ipv4/ip4_addr.c)
DHCP_HEADERS = ../sc_pico_net.h lwip/lwipopts.h lwip/arch/cc.h \
	../../../libft/test/ftest.h
USB_NET_INC = -Ilwip_usb_net -Ilwip -Isdk -I$(LWIP)/include -I.. \
	-I../../setup -I../../core -I../../../libft
USB_NET_SOURCES = test_usb_net.c ../sc_pico_usb_net.c ../sc_pico_dhcp.c \
	$(addprefix $(LWIP)/core/,init.c def.c mem.c memp.c netif.c pbuf.c udp.c \
		ip.c inet_chksum.c ipv4/ip4.c ipv4/ip4_addr.c ipv4/etharp.c \
		ipv4/igmp.c) \
	$(LWIP)/netif/ethernet.c
USB_NET_HEADERS = ../sc_pico_usb_net.h ../sc_pico_net.h ../sc_pico_log.h \
	lwip_usb_net/lwipopts.h lwip/arch/cc.h sdk/tusb.h sdk/pico/unique_id.h \
	../../../libft/test/ftest.h
NET_TCP_INC = -Ilwip_tcp -Ilwip -Isdk -I$(LWIP)/include -I.. -I../../app \
	-I../../../libft
NET_TCP_SOURCES = test_net_tcp.c ../sc_pico_net_tcp.c \
	$(addprefix $(LWIP)/core/,init.c def.c mem.c memp.c netif.c pbuf.c ip.c \
		inet_chksum.c timeouts.c tcp.c tcp_in.c tcp_out.c ipv4/ip4.c \
		ipv4/ip4_addr.c)
NET_TCP_HEADERS = ../sc_pico_net_tcp.h ../../app/sc_net.h lwip_tcp/lwipopts.h \
	lwip/arch/cc.h sdk/pico/time.h ../../../libft/test/ftest.h
include ../../../mk/archive.mk
include ../../../mk/once.mk
PICO_MBEDTLS = $(PICO_SDK_PATH)/lib/mbedtls
TLS_CONFIG = -DMBEDTLS_CONFIG_FILE='"mbedtls_test_config.h"' -Itls \
	-I$(PICO_MBEDTLS)/include
TLS_OBJECT_DIR = build/mbedtls_as_on_the_pico
TLS_OBJECTS = $(patsubst $(PICO_MBEDTLS)/library/%.c,$(TLS_OBJECT_DIR)/%.o, \
	$(wildcard $(PICO_MBEDTLS)/library/*.c))
TLS_ARCHIVE = $(TLS_OBJECT_DIR)/libmbedtls.a
TLS_INC = $(TLS_CONFIG) -I../../app -I../../api -I../../core \
	-I../../../libft/core -I../../../libft
TLS_SOURCES = test_tls_buffers.c ../../app/sc_tls.c ../../app/sc_tls_buffers.c
TLS_HEADERS = tls/mbedtls_test_config.h ../mbedtls_config.h ../../app/sc_tls.h \
	../../app/sc_tls_buffers.h ../../../libft/test/ftest.h
TLS_LINK = $(TLS_ARCHIVE) -Wl,--wrap=malloc,--wrap=calloc,--wrap=free
NO_LWIP = PICO_SDK_PATH holds no lib/lwip
ifeq ($(CI),)
say_not_run = @echo "$(1): not run, $(NO_LWIP)"
else
say_not_run = @echo "$(1): not run, $(NO_LWIP): CI is set, so this fails:" \
	"run it in a job with the pico-sdk action" >&2; exit 1
endif
ifneq ($(wildcard $(LWIP)/core/udp.c),)
DHCP_TEST = test_dhcp
DHCP_RUN = $(ONCE) ./test_dhcp
DHCP_RUN_SANITIZED = $(ONCE) ./test_dhcp_sanitized
USB_NET_TEST = test_usb_net
USB_NET_AFTER_WIFI = after-a-wifi-start-that-ran-lwip-init
USB_NET_RUN = $(ONCE) ./test_usb_net && $(ONCE) ./test_usb_net $(USB_NET_AFTER_WIFI)
USB_NET_RUN_SANITIZED = $(ONCE) ./test_usb_net_sanitized && \
	$(ONCE) ./test_usb_net_sanitized $(USB_NET_AFTER_WIFI)
NET_TCP_TEST = test_net_tcp
NET_TCP_RUN = $(ONCE) ./test_net_tcp
NET_TCP_RUN_SANITIZED = $(ONCE) ./test_net_tcp_sanitized
TLS_TEST = test_tls_buffers
TLS_RUN = $(ONCE) ./test_tls_buffers
TLS_RUN_SANITIZED = $(ONCE) ./test_tls_buffers_sanitized
else
DHCP_TEST = no_lwip_for_test_dhcp
USB_NET_TEST = no_lwip_for_test_usb_net
NET_TCP_TEST = no_lwip_for_test_net_tcp
TLS_TEST = no_lwip_for_test_tls_buffers
endif

test: test_scsi test_bus_diary test_upload test_thread_pico $(DHCP_TEST) \
		$(USB_NET_TEST) $(NET_TCP_TEST) $(TLS_TEST)
	$(ONCE) ./test_scsi
	$(ONCE) ./test_bus_diary
	$(ONCE) ./test_upload
	$(ONCE) ./test_thread_pico
	$(DHCP_RUN)
	$(USB_NET_RUN)
	$(NET_TCP_RUN)
	$(TLS_RUN)

sanitize: test_scsi_sanitized test_bus_diary_sanitized test_upload_sanitized \
		test_thread_pico_sanitized $(DHCP_TEST:%=%_sanitized) \
		$(USB_NET_TEST:%=%_sanitized) $(NET_TCP_TEST:%=%_sanitized) \
		$(TLS_TEST:%=%_sanitized)
	$(ONCE) ./test_scsi_sanitized
	$(ONCE) ./test_bus_diary_sanitized
	$(ONCE) ./test_upload_sanitized
	$(ONCE) ./test_thread_pico_sanitized
	$(DHCP_RUN_SANITIZED)
	$(USB_NET_RUN_SANITIZED)
	$(NET_TCP_RUN_SANITIZED)
	$(TLS_RUN_SANITIZED)

test_scsi: $(SOURCES) $(HEADERS)
	$(CC) $(CFLAGS) $(INC) -o $@ $(SOURCES)

test_scsi_sanitized: $(SOURCES) $(HEADERS)
	$(CC) $(CFLAGS) $(SANITIZE) $(INC) -o $@ $(SOURCES)

test_bus_diary: $(DIARY_SOURCES) $(DIARY_HEADERS)
	$(CC) $(CFLAGS) $(INC) -I../../api -o $@ $(DIARY_SOURCES)

test_bus_diary_sanitized: $(DIARY_SOURCES) $(DIARY_HEADERS)
	$(CC) $(CFLAGS) $(SANITIZE) $(INC) -I../../api -o $@ $(DIARY_SOURCES)

test_upload: $(UPLOAD_SOURCES) $(UPLOAD_HEADERS)
	$(CC) $(CFLAGS) $(UPLOAD_INC) -o $@ $(UPLOAD_SOURCES)

test_upload_sanitized: $(UPLOAD_SOURCES) $(UPLOAD_HEADERS)
	$(CC) $(CFLAGS) $(SANITIZE) $(UPLOAD_INC) -o $@ $(UPLOAD_SOURCES)

test_thread_pico: $(THREAD_SOURCES) $(THREAD_HEADERS)
	$(CC) $(CFLAGS) $(THREAD_INC) -o $@ $(THREAD_SOURCES)

test_thread_pico_sanitized: $(THREAD_SOURCES) $(THREAD_HEADERS)
	$(CC) $(CFLAGS) $(SANITIZE) $(THREAD_INC) -o $@ $(THREAD_SOURCES)

test_dhcp: $(DHCP_SOURCES) $(DHCP_HEADERS)
	$(CC) $(CFLAGS) $(DHCP_INC) -o $@ $(DHCP_SOURCES)

test_dhcp_sanitized: $(DHCP_SOURCES) $(DHCP_HEADERS)
	$(CC) $(CFLAGS) $(SANITIZE) $(DHCP_INC) -o $@ $(DHCP_SOURCES)

test_usb_net: $(USB_NET_SOURCES) $(USB_NET_HEADERS)
	$(CC) $(CFLAGS) $(USB_NET_INC) -o $@ $(USB_NET_SOURCES)

test_usb_net_sanitized: $(USB_NET_SOURCES) $(USB_NET_HEADERS)
	$(CC) $(CFLAGS) $(SANITIZE) $(USB_NET_INC) -o $@ $(USB_NET_SOURCES)

test_net_tcp: $(NET_TCP_SOURCES) $(NET_TCP_HEADERS)
	$(CC) $(CFLAGS) $(NET_TCP_INC) -o $@ $(NET_TCP_SOURCES)

test_net_tcp_sanitized: $(NET_TCP_SOURCES) $(NET_TCP_HEADERS)
	$(CC) $(CFLAGS) $(SANITIZE) $(NET_TCP_INC) -o $@ $(NET_TCP_SOURCES)

$(TLS_OBJECT_DIR)/%.o: $(PICO_MBEDTLS)/library/%.c ../mbedtls_config.h \
		tls/mbedtls_test_config.h
	@mkdir -p $(@D)
	$(CC) -O2 $(TLS_CONFIG) -I.. -I$(PICO_MBEDTLS)/library -c -o $@ $<

$(TLS_ARCHIVE): ARCHIVE_BUILD_DIR = $(TLS_OBJECT_DIR)/archive
$(TLS_ARCHIVE): $(TLS_OBJECTS)
	$(archive_from_prerequisites)

test_tls_buffers: $(TLS_SOURCES) $(TLS_HEADERS) $(TLS_ARCHIVE)
	$(CC) $(CFLAGS) $(TLS_INC) -o $@ $(TLS_SOURCES) $(TLS_LINK)

test_tls_buffers_sanitized: $(TLS_SOURCES) $(TLS_HEADERS) $(TLS_ARCHIVE)
	$(CC) $(CFLAGS) $(SANITIZE) $(TLS_INC) -o $@ $(TLS_SOURCES) $(TLS_LINK)

no_lwip_for_test_dhcp no_lwip_for_test_dhcp_sanitized:
	$(call say_not_run,test_dhcp)

no_lwip_for_test_usb_net no_lwip_for_test_usb_net_sanitized:
	$(call say_not_run,test_usb_net)

no_lwip_for_test_net_tcp no_lwip_for_test_net_tcp_sanitized:
	$(call say_not_run,test_net_tcp)

no_lwip_for_test_tls_buffers no_lwip_for_test_tls_buffers_sanitized:
	$(call say_not_run,test_tls_buffers)

clean:
	rm -f test_scsi test_scsi_sanitized test_bus_diary test_bus_diary_sanitized \
		test_upload test_upload_sanitized \
		test_thread_pico test_thread_pico_sanitized \
		test_dhcp test_dhcp_sanitized test_usb_net test_usb_net_sanitized \
		test_net_tcp test_net_tcp_sanitized \
		test_tls_buffers test_tls_buffers_sanitized
	rm -rf $(TLS_OBJECT_DIR)

.PHONY: test sanitize clean no_lwip_for_test_dhcp no_lwip_for_test_dhcp_sanitized \
	no_lwip_for_test_usb_net no_lwip_for_test_usb_net_sanitized \
	no_lwip_for_test_net_tcp no_lwip_for_test_net_tcp_sanitized \
	no_lwip_for_test_tls_buffers no_lwip_for_test_tls_buffers_sanitized
