/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FT_PAPER_H
#define FT_PAPER_H

#include <stdint.h>

#include "ft.h"
#include "ft_pm.h"
#include "ft_print.h"

#define FT_PAPER_FILM_MODE_BIT(mode) (1u << (uint32_t)(mode))

typedef struct ft_paper {
  const char* id;
  const char* display_name;
  uint32_t film_mode_bits;
  ft_finish_parameters change_to_stock_finish;
} ft_paper;

const ft_paper* ft_find_paper(const char* id);

const ft_paper* ft_get_paper_at(uint32_t index);

int32_t ft_check_paper(const ft_paper* paper, const ft_emulsion* emulsion,
                       ft_err* error);

void ft_change_finish(const ft_finish_parameters* stock,
                      const ft_finish_parameters* paper_change,
                      ft_finish_parameters* out);

int32_t ft_get_paper_emulsion(const ft_emulsion* emulsion,
                              const ft_paper* paper_or_null, ft_emulsion* out,
                              ft_finish_parameters* finish_outliving_out,
                              ft_err* error);

#endif
