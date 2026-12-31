/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FT_FOCUS_SWEEP_H
#define FT_FOCUS_SWEEP_H

#include <stddef.h>
#include <stdint.h>

#include "ft.h"
#include "ft_focus.h"

#define FT_FOCUS_SWEEP_SCALE_COUNT 3
#define FT_FOCUS_SWEEP_FIRST_CROPS 9
#define FT_FOCUS_SWEEP_CROPS_MAX 32

extern const double
  FT_FOCUS_SWEEP_SCALES_ASCENDING_PPI[FT_FOCUS_SWEEP_SCALE_COUNT];

typedef struct ft_focus_sweep {
  int64_t crop_spacing_steps;
  int64_t lowest_motor_offset_steps;
  int64_t highest_motor_offset_steps;
  uint32_t crop_count;
  int64_t ascending_offsets_steps[FT_FOCUS_SWEEP_CROPS_MAX];
  double scores[FT_FOCUS_SWEEP_CROPS_MAX];
} ft_focus_sweep;

typedef enum ft_focus_sweep_outcome {
  FT_FOCUS_SWEEP_MEASURE,
  FT_FOCUS_SWEEP_FOUND,
  FT_FOCUS_SWEEP_NO_TEXTURE,
  FT_FOCUS_SWEEP_OUT_OF_REACH
} ft_focus_sweep_outcome;

typedef struct ft_focus_sweep_verdict {
  ft_focus_sweep_outcome outcome;
  uint32_t next_count;
  int64_t next_offsets_steps[FT_FOCUS_SWEEP_FIRST_CROPS];
  double peak_steps;
} ft_focus_sweep_verdict;

int32_t ft_begin_focus_sweep(ft_focus_sweep* sweep, const ft_lens* lens,
                             double scale_ppi, ft_err* error);

int32_t ft_add_focus_sweep_crop(ft_focus_sweep* sweep, int64_t offset_steps,
                                double score, ft_err* error);

ft_focus_sweep_verdict ft_judge_focus_sweep(const ft_focus_sweep* sweep);

int32_t ft_correct_lens(ft_lens* lens,
                        const double peaks_steps[FT_FOCUS_SWEEP_SCALE_COUNT],
                        ft_err* error);

size_t ft_write_lens(const ft_lens* lens, char* text, size_t capacity);

#endif
