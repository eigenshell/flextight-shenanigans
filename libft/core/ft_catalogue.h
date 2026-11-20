/* SPDX-License-Identifier: GPL-2.0-or-later */
/* What a user can pick for a roll: film stocks by the names on the box,
 * and looks (how the roll is printed). Names and ids only, no science:
 * Sancho checks a strip's choices against these tables, and they are
 * small enough for the RP2350's flash. The science behind them lives in
 * libft/science (ft_emulsion.c: the emulsion a film prints with,
 * ft_pm_finish.c: a look's paper and colour).
 *
 * Many films share one emulsion ("Kodak Gold 200" and "Fujifilm 200"
 * print alike); a film is one entry for every format (135, 120, sheet).
 * A strip stores the film's id, never the emulsion, so a film can get an
 * emulsion of its own later without touching old strips. Pure C99. */
#ifndef FT_CATALOGUE_H
#define FT_CATALOGUE_H

#include <stdbool.h>
#include <stdint.h>

/* How a film is processed, as far as printing it goes. */
typedef enum ft_film_process {
  /* colour negative (C-41, ECN-2) */
  FT_PROCESS_COLOUR_NEGATIVE,
  /* colour or b&w slide (E-6, K-14, b&w reversal) */
  FT_PROCESS_SLIDE,
  /* black and white negative, chromogenic b&w included */
  FT_PROCESS_BW
} ft_film_process;

/* A film a user can pick. */
typedef struct ft_film_stock {
  /* stored in strip.print: "kodak-gold-200" */
  const char* id;
  /* shown to users: "Kodak Gold 200" */
  const char* name;
  /* for grouping the list: "Kodak" */
  const char* brand;
  ft_film_process process;
  /* the emulsion it prints with (ft_emulsion.h) */
  const char* emulsion;
} ft_film_stock;

/* What a look is, for grouping the list. */
typedef enum ft_finish_group {
  /* the plain print for this kind of film */
  FT_FINISH_GROUP_STANDARD,
  /* a darkroom paper */
  FT_FINISH_GROUP_PAPER,
  /* how a lab scanner prints */
  FT_FINISH_GROUP_LAB,
  /* exposure and process: overexposed, pushed, faded, projected */
  FT_FINISH_GROUP_PROCESS
} ft_finish_group;

/* A look a user can pick. */
typedef struct ft_finish_name {
  /* stored in strip.print: "kodak-endura" */
  const char* id;
  /* shown to users: "Kodak Endura" */
  const char* name;
  ft_finish_group group;
  /* the processes it suits: bit (1 << ft_film_process) */
  uint32_t processes;
} ft_finish_name;

/* the look every process has: the plain print */
#define FT_FINISH_STANDARD "standard"

/* Find a film by id; NULL when no film has that id. */
const ft_film_stock* ft_find_film_stock(const char* id);

/* The index-th film (from 0); NULL past the last. */
const ft_film_stock* ft_get_film_stock_at(uint32_t index);

/* Find a look by id; NULL when no look has that id. */
const ft_finish_name* ft_find_finish_name(const char* id);

/* The index-th look (from 0); NULL past the last. */
const ft_finish_name* ft_get_finish_name_at(uint32_t index);

/* Can a film of this process be printed with this look? */
bool ft_does_finish_suit(const ft_finish_name* finish, ft_film_process process);

#endif
