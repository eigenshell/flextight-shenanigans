/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdio.h>

int web_bad(const char* path) {
  FILE* f = fopen(path, "rb");
  return f ? fclose(f) : -1;
}
