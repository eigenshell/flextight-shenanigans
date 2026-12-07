/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stddef.h>

#include "ftwebd.h"

static const ftwebd_variant ON_THIS_LINUX_MACHINE = {
  "/var/lib/ftwebd", true, NULL, NULL, NULL, NULL};

int main(int argc, char** argv) {
  return ftwebd_main(argc, argv, &ON_THIS_LINUX_MACHINE);
}
