/* SPDX-License-Identifier: GPL-2.0-or-later */
/* net.h on Windows (build.bat): no network output. The scanner box is
 * Debian; ftwebd.exe only refuses a target's connect. */
#include <stdio.h>

#include "net.h"

static int32_t refuse(void* context, const char* host, uint16_t port, bool tls,
                      bool lan_only, uint32_t timeout_ms,
                      char reason[SC_REASON_MAX]) {
  (void)context, (void)host, (void)port, (void)tls, (void)lan_only;
  (void)timeout_ms;
  snprintf(reason, SC_REASON_MAX, "network output: not built on Windows");
  return -2;
}

static int32_t no_send(void* context, const uint8_t* bytes, size_t length,
                       uint32_t timeout_ms) {
  (void)context, (void)bytes, (void)length, (void)timeout_ms;
  return -1;
}

static int32_t no_receive(void* context, uint8_t* bytes, size_t capacity,
                          uint32_t timeout_ms) {
  (void)context, (void)bytes, (void)capacity, (void)timeout_ms;
  return -1;
}

static void no_close(void* context) { (void)context; }

static uint32_t now_ms(void* context) {
  (void)context;
  return GetTickCount();
}

static void sleep_ms(void* context, uint32_t ms) {
  (void)context;
  Sleep(ms);
}

sc_net_ops net_posix_ops(const char* ca_file) {
  (void)ca_file;
  sc_net_ops ops = {NULL,     refuse, no_send, no_receive,
                    no_close, now_ms, sleep_ms};
  return ops;
}

int32_t net_try_hold(void) { return 0; }

sc_net_ops net_held_ops(const char* ca_file) { return net_posix_ops(ca_file); }

void net_release(void) {}

bool net_is_lan_address(const struct sockaddr* address) {
  (void)address;
  return false;
}
