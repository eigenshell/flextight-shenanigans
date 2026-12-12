/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_NET_H
#define SC_NET_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define SC_NET_AGAIN (-2)

typedef uintptr_t sc_net_handle;

typedef struct sc_net {
  void* context;
  bool (*take_accepted_or_false)(void* context, sc_net_handle* handle_out);
  int32_t (*peek_first_byte)(void* context, sc_net_handle handle,
                             uint8_t* byte_out);
  int32_t (*receive)(void* context, sc_net_handle handle, uint8_t* bytes,
                     size_t n);
  int32_t (*send)(void* context, sc_net_handle handle, const uint8_t* bytes,
                  size_t n);
  void (*set_unacknowledged_data_timeout)(void* context, sc_net_handle handle,
                                          uint32_t ms);
  uint32_t (*local_ipv4_network_order)(void* context, sc_net_handle handle);
  void (*flush_or_null)(void* context, sc_net_handle handle);
  void (*close)(void* context, sc_net_handle handle, bool is_graceful);
  void (*stop_sending_or_null)(void* context, sc_net_handle handle);
} sc_net;

#endif
