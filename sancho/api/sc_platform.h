/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_PLATFORM_H
#define SC_PLATFORM_H

#include <stddef.h>
#include <stdint.h>

#include "sc_api_reply.h"

#define SC_PLATFORM_LONGEST_STATUS_LINE_START "status as the page fell behind: "
#define SC_PLATFORM_STATUS_LINE_MAX 230

typedef struct sc_platform {
  void* context;
  uint32_t (*now_ms)(void* context);
  int32_t (*random)(void* context, uint8_t* unpredictable_bytes, size_t count);
  void (*log)(void* context, const char* line_without_newline);
  int32_t (*store_write_atomically)(void* context, const char* name,
                                    const char* bytes, size_t n);
  void (*reply_record_no_store_or_404)(void* context, sc_api_reply* reply,
                                       const char* name);
  void (*reply_page_or_404)(void* context, sc_api_reply* reply,
                            const char* name,
                            const char* if_none_match_or_empty);
  const char* (*borrow_record_or_null)(void* context, const char* name,
                                       size_t* length_bytes);
  void (*give_back_record_or_null)(void* context, const char* bytes);
  void (*set_aside_record_or_null)(void* context, const char* name);
  void (*wake)(void* context);
  void (*append_status)(void* context, char* out, size_t capacity);
} sc_platform;

#endif
