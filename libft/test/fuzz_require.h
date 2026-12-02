/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FUZZ_REQUIRE_H
#define FUZZ_REQUIRE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size);

static inline void fuzz_require(bool holds, const char* broken_promise) {
  if(holds) return;
  fprintf(stderr, "fuzz: broken promise: %s\n", broken_promise);
  abort();
}

static inline bool is_text_ended_within(const char* text, size_t capacity) {
  return memchr(text, 0, capacity) != NULL;
}

#endif
