/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef LWIP_ARCH_CC_H
#define LWIP_ARCH_CC_H

#include <stdio.h>
#include <stdlib.h>

#define LWIP_PLATFORM_DIAG(message) \
  do {                              \
    printf message;                 \
  } while(0)

#define LWIP_PLATFORM_ASSERT(message)              \
  do {                                             \
    fprintf(stderr, "lwIP assert: %s\n", message); \
    abort();                                       \
  } while(0)

#define LWIP_RAND() ((u32_t)rand())

#endif
