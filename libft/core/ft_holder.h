/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FT_HOLDER_H
#define FT_HOLDER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define FT_HOLDER_ID_MAX 32
#define FT_HOLDER_LABEL_MAX 64
#define FT_HOLDER_REASON_MAX 160
#define FT_HOLDER_COUNT_MAX 16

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

#endif
