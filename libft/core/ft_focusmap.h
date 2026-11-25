/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The focus map: Sancho keeps it (focusmap.txt); the page plans from it.
 * Per holder + resolution bucket (notes/specs/2026-11-16-focus-trust-
 * design.md) one focus offset and the live edge check's history; per
 * holder x bucket x 5 mm block the measured cells archive mode plans
 * from (notes/specs/2026-11-14-focus-map-design.md, archive-mode-design).
 * Text, one line per record:
 *
 *   # focusmap 3
 *   24x217 6300 peaks -785/20261124/5/370/312/66000 -700/20261125/2/40/0/0
 *   24x217 4000 offset -350 3 20261116
 *   24x217 4000 edge 6 120 23000 1500000000
 *   24x217 6300 12 -350 3 20261114
 *   24x217 6300 20 -410 1 20261113 suspect
 *
 * peaks: the focus search's newest results (notes/specs/2026-11-25-
 * focus-search-design.md rule 6), each offset/date/crops/miss/width/top
 * (width: measured k / the model's, thousandths; top: the in-focus
 * score, millionths; 0 none; an entry without top reads as 0), the record's
 * offset their median; offset: an old (version 2) offset conf date, kept
 * until the first peak; edge: strips blocks mean_nm m2_nm2; a cell:
 * block offset conf date [suspect]. A version 1 file (cells only) still
 * reads: each holder + bucket's measured cells give it its offset, their
 * median (the migration).
 *
 * Scanner tier (libft/test/purity_scanner.sh): no heap, no stdio, no
 * strtod; integers are read and written here. */
#ifndef FT_FOCUSMAP_H
#define FT_FOCUSMAP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ft.h"
#include "ft_edgeband.h"
#include "ft_image.h"

/* the format's version (its first line: "# focusmap 3"); versions 1
 * (cells only) and 2 (no peaks lines) are read too */
#define FT_FOCUSMAP_VERSION 3
/* cells a map holds (the spec's 3 holders x 3 buckets x 44 blocks = 396) */
#define FT_FOCUSMAP_CELLS_MAX 1024
/* holder + bucket records (offset, edge history) a map holds */
#define FT_FOCUSMAP_TRUSTS_MAX 64
/* a holder key, NUL included: [A-Za-z0-9._-], 1..31 (the holder type,
 * ft_holder's name; a map read may hold older ids too) */
#define FT_FOCUSMAP_HOLDER_MAX 32
/* one formatted cell line, '\n' and NUL included */
#define FT_FOCUSMAP_LINE_MAX 96
/* results a holder + bucket keeps (the focus search's history, spec
 * 2026-11-25 rule 6), the newest last */
#define FT_FOCUSMAP_PEAKS_MAX 8
/* one formatted peaks line, '\n' and NUL included */
#define FT_FOCUSMAP_PEAKS_LINE_MAX 320
/* the whole map's text at its longest, NUL included */
#define FT_FOCUSMAP_TEXT_MAX                             \
  (FT_FOCUSMAP_CELLS_MAX * FT_FOCUSMAP_LINE_MAX +        \
   FT_FOCUSMAP_TRUSTS_MAX * 2 * FT_FOCUSMAP_LINE_MAX +   \
   FT_FOCUSMAP_TRUSTS_MAX * FT_FOCUSMAP_PEAKS_LINE_MAX + \
   256)
/* a peak's bounds: crops a search took, its miss (steps), its width
 * ratio (thousandths) */
#define FT_FOCUSMAP_CROPS_MAX 99
#define FT_FOCUSMAP_MISS_MAX 999999
#define FT_FOCUSMAP_WIDTH_MAX 99999
/* a peak's in-focus score, in millionths */
#define FT_FOCUSMAP_TOP_MAX 9999999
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
/* an edge line's bounds: strips, blocks, mean (nm), m2 (nm^2) */
#define FT_FOCUSMAP_STRIPS_MAX 9999
#define FT_FOCUSMAP_BLOCKS_MAX 999999999
#define FT_FOCUSMAP_MEAN_NM_MAX 999999999
#define FT_FOCUSMAP_M2_MAX 999999999999999999
/* the crops of a check around the offset and of a sweep from 0 */
#define FT_FOCUSMAP_CHECK_CROPS 3
#define FT_FOCUSMAP_SWEEP_CROPS 5
/* the calibration median needs this many measured cells */
#define FT_FOCUSMAP_MEDIAN_CELLS_MIN 3

/* One measured cell. */
typedef struct ft_focusmap_cell {
  /* the holder type (ft_holder's name) */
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

/* One focus search's result (spec 2026-11-25 rule 6). */
typedef struct ft_focusmap_peak {
  /* the focus found, tandem steps from the curve */
  int64_t offset;
  /* YYYYMMDD */
  uint32_t date;
  /* crops the search took; 0: carried over from an old offset line */
  uint32_t crops;
  /* |the focus - the prior the search started from|, steps */
  uint32_t miss;
  /* the curve's measured k / the model's, in thousandths; 0: none */
  uint32_t width_milli;
  /* the band's in-focus score, in millionths; 0: none */
  uint32_t top_millionths;
} ft_focusmap_peak;

/* One holder + bucket: its focus offset (rule 1) and its edge history
 * (rule 3). */
typedef struct ft_focusmap_trust {
  char holder[FT_FOCUSMAP_HOLDER_MAX];
  int32_t bucket;
  /* the offset: the median of the peaks below when there are any (conf:
   * their count, date: the newest); else an old offset line's (set by a
   * sweep, conf 1, or a passed check, conf + 1) */
  bool has_offset;
  int64_t offset;
  uint32_t conf;
  /* YYYYMMDD of the last sweep or check */
  uint32_t date;
  /* the focus search's results, the newest last */
  uint32_t peak_count;
  ft_focusmap_peak peaks[FT_FOCUSMAP_PEAKS_MAX];
  /* the edge check's history (strips 0 and count 0: none) */
  ft_edgeband edges;
} ft_focusmap_trust;

/* The map: cells in key order (holder, bucket, block), the holder +
 * bucket records in key order (holder, bucket). */
typedef struct ft_focusmap {
  ft_focusmap_cell cells[FT_FOCUSMAP_CELLS_MAX];
  uint32_t count;
  ft_focusmap_trust trusts[FT_FOCUSMAP_TRUSTS_MAX];
  uint32_t trust_count;
  /* the last parse read a version 1 file and gave its holder + buckets
   * their offsets (Sancho stores the map again) */
  bool is_migrated;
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

/* Whether id may be a map key: 1..31 of [A-Za-z0-9._-]. NULL: no. The
 * reader keeps any such key; the ft_record_* and ft_mark_* functions
 * write only a holder type ft_find_holder knows. */
bool ft_is_focusmap_holder(const char* id);

/* Read a map's text: the first line "# focusmap 2" (or 1), then record
 * lines; '#' lines and blank lines skipped; a key twice: the later line.
 * An empty text (length 0) is an empty map. Version 1: each holder +
 * bucket with measured cells and no offset gets their median (an even
 * count: the mean of the middle two, toward zero), conf 1, the latest
 * cell's date; is_migrated then.
 *
 * Returns FT_FOCUSMAP_OK, or FT_FOCUSMAP_BAD with error filled ("focusmap
 * line N: ...") and the map emptied (a corrupt file is an empty map). */
ft_focusmap_result ft_parse_focusmap(ft_focusmap* map, const char* text,
                                     size_t length, ft_err* error);

/* The map's text (the header, then the holder + bucket lines, then one
 * line per cell) into text, NUL-terminated when capacity > 0. Returns the
 * length it needs (>= capacity: cut short). */
size_t ft_format_focusmap(const ft_focusmap* map, char* text, size_t capacity);

/* One cell's line ('\n' ended, NUL-terminated); its length. */
size_t ft_format_focusmap_cell(const ft_focusmap_cell* cell,
                               char line[FT_FOCUSMAP_LINE_MAX]);

/* An empty map. */
void ft_clear_focusmap(ft_focusmap* map);

/* Merge a PUT body: each line replaces what has its key (a cell; a
 * holder + bucket's offset or edge history), "<holder> <scale> <block>
 * -", "<holder> <scale> offset -" and "<holder> <scale> edge -" delete
 * it, '#' and blank lines are skipped. All lines or none: every line is
 * checked first.
 *
 * changed  receives the records set or deleted
 *
 * Returns FT_FOCUSMAP_OK; FT_FOCUSMAP_BAD (error: "focusmap line N:
 * ...") or FT_FOCUSMAP_FULL (the new keys would pass
 * FT_FOCUSMAP_CELLS_MAX or FT_FOCUSMAP_TRUSTS_MAX, counted before any
 * delete) with the map unchanged. */
ft_focusmap_result ft_merge_focusmap(ft_focusmap* map, const char* text,
                                     size_t length, uint32_t* changed,
                                     ft_err* error);

/* The cell with that key, suspect or not; NULL: none. */
const ft_focusmap_cell* ft_find_focusmap_cell(const ft_focusmap* map,
                                              const char* holder,
                                              int32_t bucket, int32_t block);

/* A sweep's peak: offset, conf 1, date (YYYYMMDD), not suspect; the
 * cell as written into *written. FT_FOCUSMAP_BAD: a bad holder (not a
 * holder type ft_find_holder knows), bucket, block, offset or date. */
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

/* the most blocks ft_get_focusmap_block_median looks at */
#define FT_FOCUSMAP_MEDIAN_BLOCKS_MAX 64

/* The median offset of holder's measured (not suspect) cells at bucket
 * in blocks first_block..last_block (the archive spec's per-frame rule,
 * decision 7; with 10 mm sweep blocks often 1-4 cells); an even count:
 * the mean of the middle two, toward zero. Returns the cells counted
 * (at most FT_FOCUSMAP_MEDIAN_BLOCKS_MAX); *median untouched when 0. */
uint32_t ft_get_focusmap_block_median(const ft_focusmap* map,
                                      const char* holder, int32_t bucket,
                                      int32_t first_block, int32_t last_block,
                                      int64_t* median);

/* The calibration rule (b): at least FT_FOCUSMAP_MEDIAN_CELLS_MIN
 * measured cells at bucket and |median| > dof95 (the 95 % depth of
 * field at the bucket's scale, bin 1). *median: the median (0 when
 * none); may be NULL. */
bool ft_needs_focus_calibration(const ft_focusmap* map, int32_t bucket,
                                double dof95, int64_t* median);

/* The holder + bucket's record; NULL: none. */
const ft_focusmap_trust* ft_find_focusmap_trust(const ft_focusmap* map,
                                                const char* holder,
                                                int32_t bucket);

/* A window's focus (rule 1 and 2): the crops it scans first and
 * *centre, the offset it scans at or checks around: the holder +
 * bucket's stored offset, else the holder's nearest measured bucket's
 * (|scale difference|; a tie: the lower), else 0 (the built-in curve:
 * the holder never measured). No crops (0) unless is_peek:
 * FT_FOCUSMAP_CHECK_CROPS around *centre, or FT_FOCUSMAP_SWEEP_CROPS
 * around 0 when the holder was never measured. is_peek: the peek switch
 * is on and this is the strip's first window not yet checked. Nothing
 * here depends on the resolution but through the bucket. */
uint32_t ft_plan_focusmap(const ft_focusmap* map, const char* holder,
                          int32_t bucket, bool is_peek, int64_t* centre);

/* A sweep's peak as the holder + bucket's offset: conf 1, date; its
 * edge history kept. *written: the record. FT_FOCUSMAP_BAD: a bad
 * holder (not a holder type ft_find_holder knows), bucket, offset or
 * date; FT_FOCUSMAP_FULL: no room. */
ft_focusmap_result ft_record_focusmap_offset(ft_focusmap* map,
                                             const char* holder, int32_t bucket,
                                             int64_t offset, uint32_t date,
                                             ft_focusmap_trust* written);

/* A passed check (rule 2): its peak the new offset, conf + 1 (at most
 * FT_FOCUSMAP_CONF_MAX), date. FT_FOCUSMAP_BAD: no offset stored yet,
 * or a bad offset or date. */
ft_focusmap_result ft_record_focusmap_check(ft_focusmap* map,
                                            const char* holder, int32_t bucket,
                                            int64_t offset, uint32_t date,
                                            ft_focusmap_trust* written);

/* The holder + bucket's edge history replaced by edges (the counts at
 * most the format's bounds). FT_FOCUSMAP_BAD: a bad key or values. */
ft_focusmap_result ft_record_focusmap_edges(ft_focusmap* map,
                                            const char* holder, int32_t bucket,
                                            const ft_edgeband* edges,
                                            ft_focusmap_trust* written);

/* A record's offset line, and its edge line ('\n' ended,
 * NUL-terminated); the length (0, line "": it has none). */
size_t ft_format_focusmap_offset(const ft_focusmap_trust* trust,
                                 char line[FT_FOCUSMAP_LINE_MAX]);
size_t ft_format_focusmap_edges(const ft_focusmap_trust* trust,
                                char line[FT_FOCUSMAP_LINE_MAX]);

/* A focus search's result into the holder + bucket's history: the
 * newest FT_FOCUSMAP_PEAKS_MAX kept (an old offset line's offset first
 * becomes the oldest peak, crops 0), the offset their median.
 * *written: the record. FT_FOCUSMAP_BAD: a bad holder (not a holder type
 * ft_find_holder knows), bucket, offset, date or bounds;
 * FT_FOCUSMAP_FULL: no room. */
ft_focusmap_result ft_record_focusmap_peak(ft_focusmap* map, const char* holder,
                                           int32_t bucket,
                                           const ft_focusmap_peak* peak,
                                           ft_focusmap_trust* written);

/* A record's peaks line ('\n' ended, NUL-terminated):
 *   holder scale peaks offset/date/crops/miss/width/top ...
 * the length (0, line "": it has none). */
size_t ft_format_focusmap_peaks(const ft_focusmap_trust* trust,
                                char line[FT_FOCUSMAP_PEAKS_LINE_MAX]);

/* Where a holder + bucket's base focus (spec rule 2) came from. */
typedef enum ft_focusmap_base_source {
  /* its own offset (its peaks' median, or an old offset line) */
  FT_FOCUSMAP_BASE_OWN,
  /* linear between the holder's nearest measured buckets below and
   * above, by scale */
  FT_FOCUSMAP_BASE_BETWEEN,
  /* the holder's nearest measured bucket (past the ends) */
  FT_FOCUSMAP_BASE_NEAREST,
  /* nothing measured for the holder: 0, the built-in curve */
  FT_FOCUSMAP_BASE_CURVE
} ft_focusmap_base_source;

/* Rule 2's base for holder at bucket into *base (steps); where it came
 * from. */
ft_focusmap_base_source ft_get_focusmap_base(const ft_focusmap* map,
                                             const char* holder, int32_t bucket,
                                             int64_t* base);

/* The holder + bucket's measured width: the median of its peaks' width
 * ratios (measured k / the model's); 0 when none was measured. */
double ft_get_focusmap_width(const ft_focusmap* map, const char* holder,
                             int32_t bucket);

/* The holder + bucket's typical in-focus score (rule 4c): the median of
 * its peaks' scores, else of the holder's nearest bucket with scores; 0
 * when none has one. */
double ft_get_focusmap_typical(const ft_focusmap* map, const char* holder,
                               int32_t bucket);

/* rule 9: the newest searches looked at, and the fewest that decide */
#define FT_FOCUSMAP_SKIP_RECENT 20
#define FT_FOCUSMAP_SKIP_MIN 8

/* Rule 9: whether a peek frame may skip its crops at a bucket with this
 * 95 % depth of field: the holder's newest FT_FOCUSMAP_SKIP_RECENT
 * searched results (any bucket; at least FT_FOCUSMAP_SKIP_MIN) missed
 * their prior by at most dof95_steps / 4 at the 90th percentile. */
bool ft_can_skip_focus_crops(const ft_focusmap* map, const char* holder,
                             double dof95_steps);

/* The holder decoder's hook (a later module reads the developed preview).
 * Returns 0 with id, or -1 "unknown" (id ""): the page's dropdown is
 * used. No decoder yet: always -1. */
int32_t ft_identify_holder(const ft_image* preview,
                           char id[FT_FOCUSMAP_HOLDER_MAX]);

#endif
