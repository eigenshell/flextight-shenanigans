/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The focus map (notes/specs/2026-11-14-focus-map-design.md): measured
 * focus offsets per holder x scale bucket x 5 mm block along the strip.
 * Sancho keeps it (focusmap.txt); the page plans from it. Text, one line
 * per measured cell:
 *
 *   # focusmap 1
 *   # holder scale block offset conf date
 *   24x217 4000 12 -350 3 20261114
 *   24x217 4000 20 -410 1 20261113 suspect
 *
 * Scanner tier (libft/test/purity_scanner.sh): no heap, no stdio, no
 * strtod; integers are read and written here. */
#ifndef FT_FOCUSMAP_H
#define FT_FOCUSMAP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ft.h"
#include "ft_image.h"

/* the format's version (its first line: "# focusmap 1") */
#define FT_FOCUSMAP_VERSION 1
/* cells a map holds (the spec's 3 holders x 3 buckets x 44 blocks = 396) */
#define FT_FOCUSMAP_CELLS_MAX 1024
/* a holder id, NUL included: [A-Za-z0-9._-], 1..31 */
#define FT_FOCUSMAP_HOLDER_MAX 32
/* one formatted cell line, '\n' and NUL included */
#define FT_FOCUSMAP_LINE_MAX 96
/* the whole map's text at its longest, NUL included */
#define FT_FOCUSMAP_TEXT_MAX \
  (FT_FOCUSMAP_CELLS_MAX * FT_FOCUSMAP_LINE_MAX + 128)
/* a block's length along the strip */
#define FT_FOCUSMAP_BLOCK_MM 5.0
/* the largest block and bucket a line may name */
#define FT_FOCUSMAP_BLOCK_MAX 999
#define FT_FOCUSMAP_BUCKET_MAX 99950
/* conf saturates here */
#define FT_FOCUSMAP_CONF_MAX 9999
/* |offset| a line may hold (a format bound: measurements stay inside the
 * sweep's reach, FT_BRACKET_MAX_STEPS or its own span) */
#define FT_FOCUSMAP_OFFSET_MAX 999999
/* the bow fill needs this many measured blocks */
#define FT_FOCUSMAP_FIT_BLOCKS_MIN 3
/* the calibration median needs this many measured cells */
#define FT_FOCUSMAP_MEDIAN_CELLS_MIN 3

/* One measured cell. */
typedef struct ft_focusmap_cell {
  /* the holder's id */
  char holder[FT_FOCUSMAP_HOLDER_MAX];
  /* 50 x round(ppi x bin / 50) */
  int32_t bucket;
  /* floor(y_mm / 5) along the strip from the holder's origin */
  int32_t block;
  /* the measured offset from the curve, tandem steps */
  int64_t offset;
  /* passed checks counted (1 after a sweep); 0: suspect */
  uint32_t conf;
  /* YYYYMMDD of the last measurement or pass */
  uint32_t date;
  /* suspect: conf 0 or the word on its line; planning treats it as
   * empty (a sweep) */
  bool is_suspect;
} ft_focusmap_cell;

/* The map: cells in key order (holder, bucket, block). */
typedef struct ft_focusmap {
  ft_focusmap_cell cells[FT_FOCUSMAP_CELLS_MAX];
  uint32_t count;
} ft_focusmap;

/* What a parse, merge or record did. */
typedef enum ft_focusmap_result {
  /* done */
  FT_FOCUSMAP_OK = 0,
  /* a bad line or argument: nothing changed (a parse: the map emptied) */
  FT_FOCUSMAP_BAD = -1,
  /* more than FT_FOCUSMAP_CELLS_MAX cells: nothing changed */
  FT_FOCUSMAP_FULL = -2
} ft_focusmap_result;

/* The scale bucket: the nearest 50 of ppi x bin. Each bucket is its own
 * calibration; there is no interpolation across buckets. */
int32_t ft_get_focusmap_bucket(double ppi, int32_t bin);

/* The block of y_mm: floor(y_mm / 5); -1 when y_mm is negative, not a
 * number, or past FT_FOCUSMAP_BLOCK_MAX. */
int32_t ft_get_focusmap_block(double y_mm);

/* Whether id is a holder id: 1..31 of [A-Za-z0-9._-]. NULL: no. */
bool ft_is_focusmap_holder(const char* id);

/* Read a map's text: the first line "# focusmap 1", then cell lines;
 * '#' lines and blank lines skipped; a key twice: the later line. An
 * empty text (length 0) is an empty map.
 *
 * Returns FT_FOCUSMAP_OK, or FT_FOCUSMAP_BAD with error filled ("focusmap
 * line N: ...") and the map emptied (a corrupt file is an empty map). */
ft_focusmap_result ft_parse_focusmap(ft_focusmap* map, const char* text,
                                     size_t length, ft_err* error);

/* The map's text (the header's two lines, then one line per cell) into
 * text, NUL-terminated when capacity > 0. Returns the length it needs
 * (>= capacity: cut short). */
size_t ft_format_focusmap(const ft_focusmap* map, char* text, size_t capacity);

/* One cell's line ('\n' ended, NUL-terminated); its length. */
size_t ft_format_focusmap_cell(const ft_focusmap_cell* cell,
                               char line[FT_FOCUSMAP_LINE_MAX]);

/* An empty map. */
void ft_clear_focusmap(ft_focusmap* map);

/* Merge a PUT body: cell lines replace the cell with their key,
 * "<holder> <scale> <block> -" deletes it, '#' and blank lines are
 * skipped. All lines or none: every line is checked first.
 *
 * changed  receives the cells set or deleted
 *
 * Returns FT_FOCUSMAP_OK; FT_FOCUSMAP_BAD (error: "focusmap line N:
 * ...") or FT_FOCUSMAP_FULL (the new keys would pass
 * FT_FOCUSMAP_CELLS_MAX, counted before any delete) with the map
 * unchanged. */
ft_focusmap_result ft_merge_focusmap(ft_focusmap* map, const char* text,
                                     size_t length, uint32_t* changed,
                                     ft_err* error);

/* The cell with that key, suspect or not; NULL: none. */
const ft_focusmap_cell* ft_find_focusmap_cell(const ft_focusmap* map,
                                              const char* holder,
                                              int32_t bucket, int32_t block);

/* Whether holder has any cell (suspect ones too) at bucket. */
bool ft_has_focusmap_bucket(const ft_focusmap* map, const char* holder,
                            int32_t bucket);

/* A sweep's peak: offset, conf 1, date (YYYYMMDD), not suspect; the
 * cell as written into *written. FT_FOCUSMAP_BAD: a bad holder, bucket,
 * block, offset or date. */
ft_focusmap_result ft_record_focusmap_sweep(ft_focusmap* map,
                                            const char* holder, int32_t bucket,
                                            int32_t block, int64_t offset,
                                            uint32_t date,
                                            ft_focusmap_cell* written);

/* A passed check: conf + 1 (at most FT_FOCUSMAP_CONF_MAX), date.
 * FT_FOCUSMAP_BAD: no such cell, a suspect one, or a bad date. */
ft_focusmap_result ft_record_focusmap_pass(ft_focusmap* map, const char* holder,
                                           int32_t bucket, int32_t block,
                                           uint32_t date,
                                           ft_focusmap_cell* written);

/* A cell made suspect: conf 0, the word, date; its offset kept (only a
 * new sweep rewrites it). FT_FOCUSMAP_BAD: no such cell or a bad date. */
ft_focusmap_result ft_mark_focusmap_suspect(ft_focusmap* map,
                                            const char* holder, int32_t bucket,
                                            int32_t block, uint32_t date,
                                            ft_focusmap_cell* written);

/* The "fill gaps" setting (off by default): a least-squares quadratic
 * (the film's bow) over holder's measured (not suspect) blocks at
 * bucket, at block. Needs FT_FOCUSMAP_FIT_BLOCKS_MIN of them, measured
 * blocks below and above block, and no measured cell at block. Never
 * across buckets. 0 with *offset (rounded), or -1: no fill. A filled
 * value is never stored as measured. */
int32_t ft_fill_focusmap_gap(const ft_focusmap* map, const char* holder,
                             int32_t bucket, int32_t block, int64_t* offset);

/* The largest minus the smallest measured offset of holder at bucket in
 * blocks first_block..last_block; 0 with fewer than two. The page warns
 * that the film is curled within the frame when it is over DOF95 / 2. */
int64_t ft_get_focusmap_spread(const ft_focusmap* map, const char* holder,
                               int32_t bucket, int32_t first_block,
                               int32_t last_block);

/* The median offset of every measured cell at bucket (all holders and
 * blocks; an even count: the mean of the middle two, toward zero).
 * Returns the cells counted; *median untouched when 0. */
uint32_t ft_get_focusmap_median(const ft_focusmap* map, int32_t bucket,
                                int64_t* median);

/* The calibration rule (b): at least FT_FOCUSMAP_MEDIAN_CELLS_MIN
 * measured cells at bucket and |median| > dof95 (the 95 % depth of
 * field at the bucket's scale, bin 1). *median: the median (0 when
 * none); may be NULL. */
bool ft_needs_focus_calibration(const ft_focusmap* map, int32_t bucket,
                                double dof95, int64_t* median);

/* The holder decoder's hook (a later module reads the developed preview).
 * Returns 0 with id, or -1 "unknown" (id ""): the page's dropdown is
 * used. No decoder yet: always -1. */
int32_t ft_identify_holder(const ft_image* preview,
                           char id[FT_FOCUSMAP_HOLDER_MAX]);

#endif
