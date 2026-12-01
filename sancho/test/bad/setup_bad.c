/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdio.h>
#include <stdlib.h>

void* setup_bad_allocate(size_t size) { return malloc(size); }
int setup_bad_say(char* text, size_t size, int value) {
  return snprintf(text, size, "%d", value);
}
