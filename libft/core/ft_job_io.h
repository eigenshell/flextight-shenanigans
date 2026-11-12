/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The job file through a stream (ft_job_io.c): for the command line
 * tools, not the browser. ft_job.h has the buffer versions. */
#ifndef FT_JOB_IO_H
#define FT_JOB_IO_H

#include <stdint.h>
#include <stdio.h>

#include "ft.h"
#include "ft_job.h"

/* The same as ft_format_job and ft_parse_job, through a stream. Return 0,
 * or -1. */
int32_t ft_write_job(const ft_job* job, FILE* file);
int32_t ft_read_job(ft_job* job, FILE* file, ft_err* error);

#endif
