/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FT_FOCUSMAP_H
#define FT_FOCUSMAP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ft.h"
#include "ft_edgeband.h"

#define FT_FOCUSMAP_VERSION 3
#define FT_FOCUSMAP_TRUSTS_MAX 64
#define FT_FOCUSMAP_HOLDER_MAX 32
#define FT_FOCUSMAP_LINE_BYTES 96
#define FT_FOCUSMAP_PEAKS_MAX 8
#define FT_FOCUSMAP_PEAKS_LINE_BYTES 384
#define FT_FOCUSMAP_TEXT_BYTES                             \
  (FT_FOCUSMAP_TRUSTS_MAX * 2 * FT_FOCUSMAP_LINE_BYTES +   \
   FT_FOCUSMAP_TRUSTS_MAX * FT_FOCUSMAP_PEAKS_LINE_BYTES + \
   256)
#define FT_FOCUSMAP_CROPS_MAX 99
#define FT_FOCUSMAP_MISS_MAX_STEPS 999999
#define FT_FOCUSMAP_WIDTH_MAX_THOUSANDTHS 99999
#define FT_FOCUSMAP_TOP_MAX_MILLIONTHS 9999999
#define FT_FOCUSMAP_BUCKET_MAX 99950
#define FT_FOCUSMAP_CONF_MAX 9999
#define FT_FOCUSMAP_OFFSET_MAX_STEPS 999999
#define FT_FOCUSMAP_STRIPS_MAX 9999
#define FT_FOCUSMAP_BLOCKS_MAX 999999999
#define FT_FOCUSMAP_MEAN_NM_MAX 999999999
#define FT_FOCUSMAP_M2_MAX_NM2 999999999999999999
#define FT_FOCUSMAP_MEDIAN_MIN 3

typedef struct ft_focusmap_peak {
  int64_t offset_from_curve_steps;
  uint32_t date_yyyymmdd;
  uint32_t crop_count;
  uint32_t miss_from_prior_steps;
  uint32_t measured_k_per_model_thousandths_or_0;
  uint32_t in_focus_score_millionths_or_0;
} ft_focusmap_peak;

typedef struct ft_focusmap_trust {
  char holder[FT_FOCUSMAP_HOLDER_MAX];
  int32_t bucket;
  bool has_offset;
  int64_t offset_steps;
  uint32_t conf;
  uint32_t date_yyyymmdd;
  uint32_t peak_count;
  ft_focusmap_peak peaks_newest_last[FT_FOCUSMAP_PEAKS_MAX];
  ft_edgeband_history edges;
} ft_focusmap_trust;

typedef struct ft_focusmap {
  ft_focusmap_trust trusts[FT_FOCUSMAP_TRUSTS_MAX];
  uint32_t trust_count;
} ft_focusmap;

typedef enum ft_focusmap_result {
  FT_FOCUSMAP_OK = 0,
  FT_FOCUSMAP_BAD = -1,
  FT_FOCUSMAP_FULL = -2
} ft_focusmap_result;

int32_t ft_get_focusmap_bucket(double ppi, int32_t bin);

bool ft_is_focusmap_holder(const char* id);

ft_focusmap_result ft_parse_focusmap(ft_focusmap* map, const char* text,
                                     size_t length, ft_err* error);

size_t ft_format_focusmap(const ft_focusmap* map, char* text, size_t capacity);

#define FT_FOCUSMAP_PIECE_BYTES \
  (FT_FOCUSMAP_PEAKS_LINE_BYTES + 2 * FT_FOCUSMAP_LINE_BYTES)

size_t ft_format_focusmap_piece(const ft_focusmap* map, uint32_t piece_index,
                                char out[FT_FOCUSMAP_PIECE_BYTES]);

void ft_clear_focusmap(ft_focusmap* map);

ft_focusmap_result ft_merge_focusmap(ft_focusmap* map, const char* text,
                                     size_t length,
                                     uint32_t* changed_record_count,
                                     ft_err* error);

uint32_t ft_get_focusmap_median(const ft_focusmap* map, int32_t bucket,
                                int64_t* median);

bool ft_needs_focus_calibration(const ft_focusmap* map, int32_t bucket,
                                double dof95_at_bin_1_steps,
                                int64_t* median_or_null);

const ft_focusmap_trust* ft_find_focusmap_trust(const ft_focusmap* map,
                                                const char* holder,
                                                int32_t bucket);

ft_focusmap_result ft_record_focusmap_edges(ft_focusmap* map,
                                            const char* holder, int32_t bucket,
                                            const ft_edgeband_history* edges,
                                            ft_focusmap_trust* written);

size_t ft_format_focusmap_offset(const ft_focusmap_trust* trust,
                                 char line[FT_FOCUSMAP_LINE_BYTES]);
size_t ft_format_focusmap_edges(const ft_focusmap_trust* trust,
                                char line[FT_FOCUSMAP_LINE_BYTES]);

ft_focusmap_result ft_record_focusmap_peak(ft_focusmap* map, const char* holder,
                                           int32_t bucket,
                                           const ft_focusmap_peak* peak,
                                           ft_focusmap_trust* written);

size_t ft_format_focusmap_peaks(const ft_focusmap_trust* trust,
                                char line[FT_FOCUSMAP_PEAKS_LINE_BYTES]);

typedef enum ft_focusmap_base_source {
  FT_FOCUSMAP_BASE_OWN,
  FT_FOCUSMAP_BASE_BETWEEN,
  FT_FOCUSMAP_BASE_NEAREST,
  FT_FOCUSMAP_BASE_CURVE
} ft_focusmap_base_source;

ft_focusmap_base_source ft_get_focusmap_base(const ft_focusmap* map,
                                             const char* holder, int32_t bucket,
                                             int64_t* base_steps);

double ft_get_focusmap_width(const ft_focusmap* map, const char* holder,
                             int32_t bucket);

double ft_get_focusmap_typical(const ft_focusmap* map, const char* holder,
                               int32_t bucket);

#define FT_FOCUSMAP_SKIP_NEWEST_SEARCHES 20
#define FT_FOCUSMAP_SKIP_MIN_SEARCHES 8

bool ft_can_skip_focus_crops(const ft_focusmap* map, const char* holder,
                             double dof95_steps);
#endif
