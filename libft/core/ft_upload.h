/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FT_UPLOAD_H
#define FT_UPLOAD_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ft.h"

#define FT_UPLOAD_CHUNK_BYTES 4096
#define FT_UPLOAD_CHUNK_COUNT 16
#define FT_RESTART_PACKET_MAX_BYTES 11
#define FT_LOADER_VARIABLES_SEGMENT 0x2100
#define FT_LOADER_LAST_OPCODE_OFFSET 0x0079
#define FT_LOADER_INQUIRY_TEMPLATE_SEGMENT 0xc000
#define FT_LOADER_INQUIRY_TEMPLATE_OFFSET 0x0200
#define FT_LOADER_INQUIRY_TEMPLATE_BYTES 36
#define FT_MICROCODE_FILE "MICROCOD.3XX"
#define FT_UPLOAD_PATH_BYTES 520

int32_t ft_build_upload_chunk(uint32_t chunk_index_0_to_15,
                              const uint8_t code[FT_UPLOAD_CHUNK_BYTES],
                              uint8_t cdb_out[10], uint8_t* header_and_code_out,
                              size_t data_capacity, ft_err* error);

int32_t ft_build_upload_run_trailer(uint8_t cdb_out[10], uint8_t* header_out,
                                    size_t data_capacity, ft_err* error);

int32_t ft_build_forget_the_loaders_last_opcode(uint8_t cdb_out[10],
                                                uint8_t* packet_out,
                                                size_t data_capacity,
                                                ft_err* error);

int32_t ft_build_restart_into_the_loader(uint8_t cdb_out[10],
                                         uint8_t* packet_out,
                                         size_t data_capacity, ft_err* error);

bool ft_is_loader(const uint8_t* inquiry_data, size_t inquiry_length_bytes);

bool ft_is_microcode_whose_restart_is_known(const uint8_t* inquiry_data,
                                            size_t inquiry_length_bytes);

bool ft_is_loader_whose_restart_is_known(const uint8_t* inquiry_data,
                                         size_t inquiry_length_bytes);

uint32_t ft_find_microcode_paths(
  const char* given_or_null, const char* program_path_or_null,
  char paths_in_search_order[2][FT_UPLOAD_PATH_BYTES]);

#endif
