/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FT_ICC_H
#define FT_ICC_H

#include <stddef.h>
#include <stdint.h>

#include "ft_output.h"

#define FT_ICC_MAX_BYTES 4096

size_t ft_build_icc_profile(ft_space space, uint8_t* buffer,
                            size_t buffer_capacity_bytes);

void ft_get_bradford_d65_to_d50_matrix(double matrix_row_major[9]);

#endif
