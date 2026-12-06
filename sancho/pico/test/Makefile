# SPDX-License-Identifier: GPL-2.0-or-later
CC ?= cc
CFLAGS ?= -std=c99 -O2 -g -Wall -Wextra -Wpedantic
SANITIZE = -fsanitize=address,undefined -fno-sanitize-recover=all
INC = -I.. -I../../../libft
SOURCES = test_scsi.c ../sc_pico_scsi.c
HEADERS = ../sc_pico_scsi.h ../../../libft/test/ftest.h
UPLOAD_INC = $(INC) -I../../core -I../../../ftio -I../../../libft/core
UPLOAD_SOURCES = test_upload.c ../io_scsi_pico.c ../sc_pico_scsi.c \
	../../core/sc_firmware.c ../../core/sc_commands.c ../../core/sc_connect.c \
	../../core/sc_message.c ../../../libft/core/ft_upload.c ../../../libft/core/ft.c \
	../../../libft/core/ft_bus_watchdog.c \
	../../../libft/core/ft_format.c ../../../libft/core/ft_decimal.c
UPLOAD_HEADERS = $(HEADERS) ../io_scsi_pico.h ../../../ftio/io_scsi.h \
	../../core/sc_firmware.h ../../core/sc_commands.h ../../core/sc_internal.h \
	../../core/sancho.h ../../../libft/core/ft_upload.h \
	../../../libft/core/ft_bus_watchdog.h
THREAD_INC = -DSC_THREAD_PICO -Isdk -I.. -I../../core -I../../../libft
THREAD_SOURCES = test_thread_pico.c ../sc_thread_pico.c
THREAD_HEADERS = ../../core/sc_thread.h ../sc_pico_flash.h ../sc_pico_runtime.h \
	../../../libft/test/ftest.h $(wildcard sdk/*/*.h)
SCANNER_INC = -DSC_THREAD_PICO -Isdk -I.. -I../../core -I../../api \
	-I../../setup -I../../app -I../../../ftio -I../../../libft \
	-I../../../libft/core
SCANNER_SOURCES = test_scanner_start.c ../sc_pico_scanner.c
SCANNER_HEADERS = ../sc_pico_scanner.h ../../app/sc_microcode.h \
	../../core/sc_queue.h ../../app/sc_scanner.h \
	../../../libft/test/ftest.h $(wildcard sdk/*/*.h)
LWIP = $(PICO_SDK_PATH)/lib/lwip/src
DHCP_INC = -Ilwip -I$(LWIP)/include -I.. -I../../setup -I../../core \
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
ifneq ($(wildcard $(LWIP)/core/udp.c),)
DHCP_TEST = test_dhcp
DHCP_RUN = ./test_dhcp
DHCP_RUN_SANITIZED = ./test_dhcp_sanitized
USB_NET_TEST = test_usb_net
USB_NET_AFTER_WIFI = after-a-wifi-start-that-ran-lwip-init
USB_NET_RUN = ./test_usb_net && ./test_usb_net $(USB_NET_AFTER_WIFI)
USB_NET_RUN_SANITIZED = ./test_usb_net_sanitized && \
	./test_usb_net_sanitized $(USB_NET_AFTER_WIFI)
else
DHCP_TEST = no_lwip_for_test_dhcp
USB_NET_TEST = no_lwip_for_test_usb_net
endif

test: test_scsi test_upload test_thread_pico test_scanner_start \
		$(DHCP_TEST) $(USB_NET_TEST)
	./test_scsi
	./test_upload
	./test_thread_pico
	./test_scanner_start
	$(DHCP_RUN)
	$(USB_NET_RUN)

sanitize: test_scsi_sanitized test_upload_sanitized test_thread_pico_sanitized \
		test_scanner_start_sanitized \
		$(DHCP_TEST:%=%_sanitized) $(USB_NET_TEST:%=%_sanitized)
	./test_scsi_sanitized
	./test_upload_sanitized
	./test_thread_pico_sanitized
	./test_scanner_start_sanitized
	$(DHCP_RUN_SANITIZED)
	$(USB_NET_RUN_SANITIZED)

test_scsi: $(SOURCES) $(HEADERS)
	$(CC) $(CFLAGS) $(INC) -o $@ $(SOURCES)

test_scsi_sanitized: $(SOURCES) $(HEADERS)
	$(CC) $(CFLAGS) $(SANITIZE) $(INC) -o $@ $(SOURCES)

test_upload: $(UPLOAD_SOURCES) $(UPLOAD_HEADERS)
	$(CC) $(CFLAGS) $(UPLOAD_INC) -o $@ $(UPLOAD_SOURCES)

test_upload_sanitized: $(UPLOAD_SOURCES) $(UPLOAD_HEADERS)
	$(CC) $(CFLAGS) $(SANITIZE) $(UPLOAD_INC) -o $@ $(UPLOAD_SOURCES)

test_thread_pico: $(THREAD_SOURCES) $(THREAD_HEADERS)
	$(CC) $(CFLAGS) $(THREAD_INC) -o $@ $(THREAD_SOURCES)

test_thread_pico_sanitized: $(THREAD_SOURCES) $(THREAD_HEADERS)
	$(CC) $(CFLAGS) $(SANITIZE) $(THREAD_INC) -o $@ $(THREAD_SOURCES)

test_scanner_start: $(SCANNER_SOURCES) $(SCANNER_HEADERS)
	$(CC) $(CFLAGS) $(SCANNER_INC) -o $@ $(SCANNER_SOURCES)

test_scanner_start_sanitized: $(SCANNER_SOURCES) $(SCANNER_HEADERS)
	$(CC) $(CFLAGS) $(SANITIZE) $(SCANNER_INC) -o $@ $(SCANNER_SOURCES)

test_dhcp: $(DHCP_SOURCES) $(DHCP_HEADERS)
	$(CC) $(CFLAGS) $(DHCP_INC) -o $@ $(DHCP_SOURCES)

test_dhcp_sanitized: $(DHCP_SOURCES) $(DHCP_HEADERS)
	$(CC) $(CFLAGS) $(SANITIZE) $(DHCP_INC) -o $@ $(DHCP_SOURCES)

test_usb_net: $(USB_NET_SOURCES) $(USB_NET_HEADERS)
	$(CC) $(CFLAGS) $(USB_NET_INC) -o $@ $(USB_NET_SOURCES)

test_usb_net_sanitized: $(USB_NET_SOURCES) $(USB_NET_HEADERS)
	$(CC) $(CFLAGS) $(SANITIZE) $(USB_NET_INC) -o $@ $(USB_NET_SOURCES)

no_lwip_for_test_dhcp no_lwip_for_test_dhcp_sanitized:
	@echo "test_dhcp: not run, PICO_SDK_PATH holds no lib/lwip"

no_lwip_for_test_usb_net no_lwip_for_test_usb_net_sanitized:
	@echo "test_usb_net: not run, PICO_SDK_PATH holds no lib/lwip"

clean:
	rm -f test_scsi test_scsi_sanitized test_upload test_upload_sanitized \
		test_thread_pico test_thread_pico_sanitized \
		test_scanner_start test_scanner_start_sanitized \
		test_dhcp test_dhcp_sanitized test_usb_net test_usb_net_sanitized

.PHONY: test sanitize clean no_lwip_for_test_dhcp no_lwip_for_test_dhcp_sanitized \
	no_lwip_for_test_usb_net no_lwip_for_test_usb_net_sanitized
