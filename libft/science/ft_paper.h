/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The papers a roll can be printed on (<roll>.print's paper): ids and
 * names are all a user sees. Without one an emulsion prints on its own
 * stock's print; a paper changes that print. Only for emulsions whose
 * print is finish (ft_pm.h), and only for the film types it was made for
 * (colour negative, slide or b&w).
 *
 * A paper is a change to the stock's finish, measured (OKLab, against
 * the neutral print) on the strips each emulsion was made from:
 *   contrast, channel contrast, hardness, saturation, band chroma: x
 *   band hue, cast: +
 *   tints: added as OKLab a, b vectors
 *   paper black: the paper's own when > 0; b&w tone: the paper's when set
 * The print then keeps to finish's guard (ft_pm.h: ft_guard_finish), so
 * no stock-and-paper pair blows a colour out. Change an entry and bump
 * FT_EMULSION_REV. Pure C99. */
#ifndef FT_PAPER_H
#define FT_PAPER_H

#include <stdint.h>

#include "ft.h"
#include "ft_pm.h"
#include "ft_print.h"

/* the bit in ft_paper.films for a film type */
#define FT_PAPER_PRINTS(mode) (1u << (uint32_t)(mode))

/* One paper. */
typedef struct ft_paper {
  /* the .print file's name: "kodak-endura" */
  const char* id;
  /* shown to users: "Kodak Endura Premier" */
  const char* name;
  /* the film types it prints: FT_PAPER_PRINTS(mode) bits */
  uint32_t films;
  /* its change to the stock's finish (see above) */
  ft_finish_parameters change;
} ft_paper;

/* Find a paper by id. Returns NULL when no paper has that id. */
const ft_paper* ft_find_paper(const char* id);

/* The index-th paper (from 0); NULL past the last. */
const ft_paper* ft_get_paper_at(uint32_t index);

/* Can emulsion print on paper? Returns 0, or -1 with error filled
 * ("Ilfochrome Classic prints slides; kodak-gold-200 is colour
 * negative"). */
int32_t ft_check_paper(const ft_paper* paper, const ft_emulsion* emulsion,
                       ft_err* error);

/* The stock's finish with a paper's change (the rules above). */
void ft_change_finish(const ft_finish_parameters* stock,
                      const ft_finish_parameters* change,
                      ft_finish_parameters* out);

/* The emulsion as it prints on paper (NULL = its own print): out is
 * emulsion, its print parameters then finish (which must outlive out).
 * Returns 0, or -1 with error filled when the paper does not suit. */
int32_t ft_get_paper_emulsion(const ft_emulsion* emulsion,
                              const ft_paper* paper, ft_emulsion* out,
                              ft_finish_parameters* finish, ft_err* error);

#endif
