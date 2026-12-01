/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ft_upload.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define PACKET_HEADER_BYTES 10
#define LOADER_COMMAND_RUN 0x00
#define LOADER_COMMAND_WRITE_MEMORY 0x01
#define FIRST_CHUNK_SEGMENT_HIGH_BYTE 0x30
#define WRITE_BUFFER_OPCODE 0x3b
#define WRITE_BUFFER_MODE_VENDOR_SPECIFIC 0x01
#define INQUIRY_PRODUCT_OFFSET 16

static const char LOADER_PRODUCT[] = "SCSI Loader";

static void build_write_buffer_command(uint8_t command[10],
                                       size_t data_length_big_endian_at_6) {
  size_t length = data_length_big_endian_at_6;
  memset(command, 0, 10);
  command[0] = WRITE_BUFFER_OPCODE;
  command[1] = WRITE_BUFFER_MODE_VENDOR_SPECIFIC;
  command[6] = (uint8_t)(length >> 16);
  command[7] = (uint8_t)(length >> 8);
  command[8] = (uint8_t)length;
}

int32_t ft_build_upload_chunk(uint32_t chunk_index_0_to_15,
                              const uint8_t code[FT_UPLOAD_CHUNK_BYTES],
                              uint8_t cdb_out[10], uint8_t* header_and_code_out,
                              size_t data_capacity, ft_err* error) {
  uint8_t* data = header_and_code_out;
  if(chunk_index_0_to_15 >= FT_UPLOAD_CHUNK_COUNT) {
    return ft_fail(error, "upload: chunk %u (0..15)",
                   (unsigned)chunk_index_0_to_15);
  }
  if(data_capacity < PACKET_HEADER_BYTES + FT_UPLOAD_CHUNK_BYTES) {
    return ft_fail(error, "upload: buffer too small");
  }
  memset(data, 0, PACKET_HEADER_BYTES);
  data[0] = LOADER_COMMAND_WRITE_MEMORY;
  data[1] = (uint8_t)(FIRST_CHUNK_SEGMENT_HIGH_BYTE + chunk_index_0_to_15);
  memcpy(data + PACKET_HEADER_BYTES, code, FT_UPLOAD_CHUNK_BYTES);
  build_write_buffer_command(cdb_out,
                             PACKET_HEADER_BYTES + FT_UPLOAD_CHUNK_BYTES);
  return PACKET_HEADER_BYTES + FT_UPLOAD_CHUNK_BYTES;
}

int32_t ft_build_upload_run_trailer(uint8_t cdb_out[10], uint8_t* header_out,
                                    size_t data_capacity, ft_err* error) {
  static const uint8_t RUN_FROM_3001_000E_HEADER[PACKET_HEADER_BYTES] = {
    LOADER_COMMAND_RUN, 0x30, 0x01, 0x00, 0x0e, 0, 0, 0, 0, 0};
  if(data_capacity < PACKET_HEADER_BYTES) {
    return ft_fail(error, "upload: buffer too small");
  }
  memcpy(header_out, RUN_FROM_3001_000E_HEADER, PACKET_HEADER_BYTES);
  build_write_buffer_command(cdb_out, PACKET_HEADER_BYTES);
  return PACKET_HEADER_BYTES;
}

bool ft_is_loader(const uint8_t* inquiry_data, size_t inquiry_length_bytes) {
  size_t product_length = sizeof LOADER_PRODUCT - 1;
  return inquiry_length_bytes >= INQUIRY_PRODUCT_OFFSET + product_length &&
         memcmp(inquiry_data + INQUIRY_PRODUCT_OFFSET, LOADER_PRODUCT,
                product_length) == 0;
}

static bool join_prefix_and_name_if_it_fits(char* path, const char* prefix,
                                            size_t prefix_length,
                                            const char* name) {
  size_t name_length = strlen(name);
  if(prefix_length + name_length >= FT_UPLOAD_PATH_BYTES) return false;
  memcpy(path, prefix, prefix_length);
  size_t name_with_its_nul_bytes = name_length + 1;
  memcpy(path + prefix_length, name, name_with_its_nul_bytes);
  return true;
}

static size_t directory_length_with_last_separator(const char* path_or_null) {
  size_t directory_length = 0;
  for(size_t index = 0; path_or_null != NULL && path_or_null[index] != '\0';
      index++) {
    if(path_or_null[index] == '\\' || path_or_null[index] == '/') {
      directory_length = index + 1;
    }
  }
  return directory_length;
}

uint32_t ft_find_microcode_paths(
  const char* given_or_null, const char* program_path_or_null,
  char paths_in_search_order[2][FT_UPLOAD_PATH_BYTES]) {
  char (*paths)[FT_UPLOAD_PATH_BYTES] = paths_in_search_order;
  if(given_or_null != NULL) {
    if(given_or_null[0] != '\0' &&
       join_prefix_and_name_if_it_fits(paths[0], "", 0, given_or_null)) {
      return 1;
    }
    return 0;
  }

  size_t directory_length =
    directory_length_with_last_separator(program_path_or_null);

  uint32_t path_count = 0;
  if(directory_length > 0 &&
     join_prefix_and_name_if_it_fits(paths[path_count], program_path_or_null,
                                     directory_length, FT_MICROCODE_FILE)) {
    path_count++;
  }
  if(join_prefix_and_name_if_it_fits(paths[path_count], "", 0,
                                     FT_MICROCODE_FILE)) {
    path_count++;
  }
  return path_count;
}
