/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qx_cli_address.h"

#include <stdio.h>
#include <string.h>

#define HTTPS_PREFIX "https://"
#define HTTP_PREFIX "http://"
#define HTTPS_DEFAULT_PORT "443"
#define HTTP_DEFAULT_PORT "80"
#define PORT_MAX 65535
#define PORT_DIGITS_MAX 5

static bool starts_with(const char* text, const char* prefix) {
  return strncmp(text, prefix, strlen(prefix)) == 0;
}

static bool is_port(const char* text) {
  size_t digits = strlen(text);
  if(digits == 0 || digits > PORT_DIGITS_MAX) return false;
  uint32_t value = 0;
  for(size_t index = 0; index < digits; index++) {
    if(text[index] < '0' || text[index] > '9') return false;
    value = value * 10 + (uint32_t)(text[index] - '0');
  }
  return value >= 1 && value <= PORT_MAX;
}

static int32_t split_host_and_port(const char* authority, size_t length,
                                   qx_cli_address* address, ft_err* error) {
  const char* host = authority;
  size_t host_length = length;
  const char* port_or_null = NULL;
  size_t port_length = 0;
  if(length > 0 && authority[0] == '[') {
    const char* close = memchr(authority, ']', length);
    if(close == NULL) return ft_fail(error, "an IPv6 address without ']'");
    host = authority + 1;
    host_length = (size_t)(close - host);
    const char* after = close + 1;
    size_t after_length = length - (size_t)(after - authority);
    if(after_length > 0) {
      if(after[0] != ':') return ft_fail(error, "junk after ']'");
      port_or_null = after + 1;
      port_length = after_length - 1;
    }
  } else {
    const char* colon = memchr(authority, ':', length);
    if(colon != NULL) {
      host_length = (size_t)(colon - authority);
      port_or_null = colon + 1;
      port_length = length - host_length - 1;
    }
  }
  if(host_length == 0) return ft_fail(error, "no host");
  if(host_length >= sizeof address->host) {
    return ft_fail(error, "host too long");
  }
  memcpy(address->host, host, host_length);
  address->host[host_length] = '\0';
  const char* default_port =
    address->is_tls ? HTTPS_DEFAULT_PORT : HTTP_DEFAULT_PORT;
  if(port_or_null == NULL) {
    snprintf(address->port, sizeof address->port, "%s", default_port);
  } else {
    if(port_length >= sizeof address->port) return ft_fail(error, "bad port");
    memcpy(address->port, port_or_null, port_length);
    address->port[port_length] = '\0';
    if(is_port(address->port) == false) return ft_fail(error, "bad port");
  }
  memcpy(address->authority, authority, length);
  address->authority[length] = '\0';
  return 0;
}

int32_t qx_cli_address_parse(const char* url, qx_cli_address* address,
                             ft_err* error) {
  memset(address, 0, sizeof *address);
  const char* rest = NULL;
  if(starts_with(url, HTTPS_PREFIX)) {
    address->is_tls = true;
    rest = url + strlen(HTTPS_PREFIX);
  } else if(starts_with(url, HTTP_PREFIX)) {
    rest = url + strlen(HTTP_PREFIX);
  } else {
    return ft_fail(error, "%s: not an https:// or http:// address", url);
  }
  size_t authority_length = strcspn(rest, "/");
  const char* path = rest + authority_length;
  if(strcmp(path, "") != 0 && strcmp(path, "/") != 0) {
    return ft_fail(error, "%s: give the address without a path", url);
  }
  if(authority_length >= sizeof address->authority) {
    return ft_fail(error, "%s: the host is too long", url);
  }
  ft_err reason = {""};
  if(split_host_and_port(rest, authority_length, address, &reason) != 0) {
    return ft_fail(error, "%s: %s", url, reason.message);
  }
  return 0;
}
