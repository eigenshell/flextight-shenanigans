/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The share text formats into streams (ft_share_cut_io.c; Sancho's side:
 * stdio). The formats are ft_share_cut.h's. */
#ifndef FT_SHARE_CUT_IO_H
#define FT_SHARE_CUT_IO_H

#include <stdint.h>
#include <stdio.h>

#include "ft_job.h"
#include "ft_share_cut.h"

/* Append the share keys for group of job to the scan's .txt.
 * Returns 0, or -1 on a write error. */
int32_t ft_write_share_metadata(FILE* file, const ft_job* job, int32_t group);

/* Write the sidecar text (ft_format_share_sidecar) into a stream.
 * Returns 0, or -1. */
int32_t ft_write_share_sidecar(FILE* file, const ft_share_metadata* metadata,
                               const ft_share_cut_frame* frame);

#endif
