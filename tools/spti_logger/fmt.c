/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "fmt.h"

#define RECORD_SCRATCH_BYTES 540

static char* append_string(char* p, const char* s) {
  while(*s) *p++ = *s++;
  return p;
}

static char* append_hex_without_leading_zeros(char* p, unsigned long v) {
  char tmp[2 * sizeof(unsigned long)];
  int n = 0;
  int i;
  if(v == 0) {
    *p++ = '0';
    return p;
  }
  while(v != 0) {
    unsigned d = (unsigned)(v & 0xFul);
    tmp[n++] = (char)(d < 10 ? ('0' + d) : ('a' + d - 10));
    v >>= 4;
  }
  for(i = n - 1; i >= 0; i--) *p++ = tmp[i];
  return p;
}

static char* append_decimal(char* p, size_t v) {
  char tmp[3 * sizeof(size_t)];
  int n = 0;
  int i;
  if(v == 0) {
    *p++ = '0';
    return p;
  }
  while(v != 0) {
    tmp[n++] = (char)('0' + (int)(v % 10));
    v /= 10;
  }
  for(i = n - 1; i >= 0; i--) *p++ = tmp[i];
  return p;
}

static char* append_bytes_as_hex(char* p, const unsigned char* b, size_t n) {
  static const char hd[] = "0123456789abcdef";
  size_t i;
  for(i = 0; i < n; i++) {
    *p++ = hd[b[i] >> 4];
    *p++ = hd[b[i] & 0xF];
  }
  return p;
}

int ft_fmt_ioctl_record(char* record_buffer, size_t record_capacity_bytes,
                        unsigned long h_device, unsigned long pid,
                        unsigned long seq, unsigned long tick_count_ms,
                        unsigned long io_code, size_t in_len,
                        const unsigned char* in_head, size_t in_head_len,
                        int success, unsigned long last_error, size_t out_len,
                        const unsigned char* out_head, size_t out_head_len) {
  char tmp[RECORD_SCRATCH_BYTES];
  char* p = tmp;

  if(in_head == (const unsigned char*)0)
    in_head_len = 0;
  else if(in_head_len > FT_HEAD_CAPTURE_BYTES)
    in_head_len = FT_HEAD_CAPTURE_BYTES;
  if(out_head == (const unsigned char*)0)
    out_head_len = 0;
  else if(out_head_len > FT_HEAD_CAPTURE_BYTES)
    out_head_len = FT_HEAD_CAPTURE_BYTES;

  p = append_string(p, "{\"h\":\"0x");
  p = append_hex_without_leading_zeros(p, h_device);
  p = append_string(p, "\",\"pid\":");
  p = append_decimal(p, (size_t)pid);
  p = append_string(p, ",\"seq\":");
  p = append_decimal(p, (size_t)seq);
  p = append_string(p, ",\"t\":");
  p = append_decimal(p, (size_t)tick_count_ms);
  p = append_string(p, ",\"code\":\"0x");
  p = append_hex_without_leading_zeros(p, io_code);
  p = append_string(p, "\",\"in_len\":");
  p = append_decimal(p, in_len);
  p = append_string(p, ",\"in_head\":\"");
  p = append_bytes_as_hex(p, in_head, in_head_len);
  p = append_string(p, "\",\"ok\":");
  *p++ = success ? '1' : '0';
  p = append_string(p, ",\"err\":");
  p = append_decimal(p, (size_t)last_error);
  p = append_string(p, ",\"out_len\":");
  p = append_decimal(p, out_len);
  p = append_string(p, ",\"out_head\":\"");
  p = append_bytes_as_hex(p, out_head, out_head_len);
  p = append_string(p, "\"}");

  {
    size_t len = (size_t)(p - tmp);
    size_t i;
    if(len + 1 > record_capacity_bytes) return -1;
    for(i = 0; i < len; i++) record_buffer[i] = tmp[i];
    record_buffer[len] = '\0';
    return (int)len;
  }
}
