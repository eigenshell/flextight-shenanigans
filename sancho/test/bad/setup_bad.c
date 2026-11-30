/* SPDX-License-Identifier: GPL-2.0-or-later */
/* contract.sh's negative sample for setup/ (make contract): heap, and
 * text formatting, which core and api may do and setup may not. Never
 * linked. */
#include <stdio.h>
#include <stdlib.h>

/* each call in a function of its own so none is optimised away */
void* setup_bad_allocate(size_t size) { return malloc(size); }
int setup_bad_say(char* text, size_t size, int value) {
  return snprintf(text, size, "%d", value);
}
