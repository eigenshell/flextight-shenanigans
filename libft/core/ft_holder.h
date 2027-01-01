/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FT_HOLDER_H
#define FT_HOLDER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define FT_HOLDER_ID_MAX 32
#define FT_HOLDER_LABEL_MAX 64
#define FT_HOLDER_REASON_MAX 160
#ifndef FT_HOLDER_COUNT_MAX
#define FT_HOLDER_COUNT_MAX 16
#endif
#define FT_HOLDER_CENTRE_LINE_ACROSS_MM 16.0

typedef struct ft_holder {
  char id[FT_HOLDER_ID_MAX];
  char label[FT_HOLDER_LABEL_MAX];
  double ppi;
  double end_mm;
  double width_mm;
} ft_holder;

typedef struct ft_holder_file {
  const char* name;
  const uint8_t* bytes;
  size_t length;
} ft_holder_file;

bool ft_is_holder_file_name(const char* name);

int32_t ft_read_holder_definition(const char* id, const char* text,
                                  size_t length, ft_holder* holder,
                                  char reason[FT_HOLDER_REASON_MAX]);

int32_t ft_load_holders(const ft_holder_file* files, uint32_t count);

const char* ft_get_holder_id_at(uint32_t index);

const ft_holder* ft_find_holder(const char* id);

int32_t ft_check_holder(const char* id, char reason[FT_HOLDER_REASON_MAX]);

const uint8_t* ft_get_holder_text(const char* id, size_t* length);

double ft_get_holder_scale_ceiling_ppi(const ft_holder* holder);

double ft_get_holder_across_offset_mm(const ft_holder* holder);

int32_t ft_get_holder_across_offset_um(const ft_holder* holder);

int32_t ft_get_holder_width_um(const ft_holder* holder);

int32_t ft_get_holder_end_um(const ft_holder* holder);

double ft_get_ccd_pixel_from_holder_mm(const ft_holder* holder,
                                       double across_mm, double scale_ppi,
                                       int32_t ccd_centre_pixel);

void ft_get_holder_ccd_reach_mm(const ft_holder* holder, double ppi,
                                int32_t bin, int32_t ccd_centre_pixel,
                                double* first_across_mm,
                                double* last_across_mm);

bool ft_can_holder_scan_ppi(const ft_holder* holder, double ppi);

extern const int32_t ft_listed_ppis[];
extern const uint32_t ft_listed_ppi_count;

int32_t ft_get_holder_highest_listed_ppi(const ft_holder* holder);

#endif
