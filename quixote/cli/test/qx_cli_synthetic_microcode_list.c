/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdint.h>

#include "ft_microcode.h"

const ft_microcode_entry ft_microcode_tested[] = {
  {"3440e61717dec13601fb882c503bc3b9ecbed60732dfabdac2d4c24c5103bae4",
   "synthetic (tests only)", "the simulated scanner"},
};

const uint32_t ft_microcode_tested_count =
  sizeof ft_microcode_tested / sizeof ft_microcode_tested[0];
