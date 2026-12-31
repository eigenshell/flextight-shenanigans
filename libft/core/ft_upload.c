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
#define INQUIRY_VERSION_OFFSET 32
#define INQUIRY_VERSION_BYTES 4
#define LOADER_RESET_VECTOR_SEGMENT 0xf000
#define LOADER_RESET_VECTOR_OFFSET 0xfff0
#define MICROCODE_ENTRY_SEGMENT 0x3001
#define MICROCODE_ENTRY_OFFSET 0x000e

static const char LOADER_PRODUCT[] = "SCSI Loader";
static const char LOADER_WHOSE_RESTART_IS_KNOWN[] = "L302";
static const char MICROCODE_WHOSE_RESTART_IS_KNOWN[] = "M333";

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

static void write_big_endian16(uint8_t* at, uint32_t value) {
  at[0] = (uint8_t)(value >> 8);
  at[1] = (uint8_t)value;
}

static int32_t build_short_packet(uint8_t cdb_out[10], uint8_t* packet_out,
                                  size_t data_capacity, size_t packet_bytes,
                                  uint8_t loader_command, uint32_t segment,
                                  uint32_t offset, ft_err* error) {
  if(data_capacity < packet_bytes) {
    return ft_fail(error, "upload: buffer too small");
  }
  memset(packet_out, 0, packet_bytes);
  packet_out[0] = loader_command;
  write_big_endian16(packet_out + 1, segment);
  write_big_endian16(packet_out + 3, offset);
  build_write_buffer_command(cdb_out, packet_bytes);
  return (int32_t)packet_bytes;
}

int32_t ft_build_upload_run_trailer(uint8_t cdb_out[10], uint8_t* header_out,
                                    size_t data_capacity, ft_err* error) {
  return build_short_packet(
    cdb_out, header_out, data_capacity, PACKET_HEADER_BYTES, LOADER_COMMAND_RUN,
    MICROCODE_ENTRY_SEGMENT, MICROCODE_ENTRY_OFFSET, error);
}

int32_t ft_build_forget_the_loaders_last_opcode(uint8_t cdb_out[10],
                                                uint8_t* packet_out,
                                                size_t data_capacity,
                                                ft_err* error) {
  return build_short_packet(
    cdb_out, packet_out, data_capacity, FT_RESTART_PACKET_MAX_BYTES,
    LOADER_COMMAND_WRITE_MEMORY, FT_LOADER_VARIABLES_SEGMENT,
    FT_LOADER_LAST_OPCODE_OFFSET, error);
}

int32_t ft_build_restart_into_the_loader(uint8_t cdb_out[10],
                                         uint8_t* packet_out,
                                         size_t data_capacity, ft_err* error) {
  return build_short_packet(
    cdb_out, packet_out, data_capacity, PACKET_HEADER_BYTES, LOADER_COMMAND_RUN,
    LOADER_RESET_VECTOR_SEGMENT, LOADER_RESET_VECTOR_OFFSET, error);
}

static bool has_version(const uint8_t* inquiry_data,
                        size_t inquiry_length_bytes, const char* version) {
  return inquiry_length_bytes >=
           INQUIRY_VERSION_OFFSET + INQUIRY_VERSION_BYTES &&
         memcmp(inquiry_data + INQUIRY_VERSION_OFFSET, version,
                INQUIRY_VERSION_BYTES) == 0;
}

bool ft_is_microcode_whose_restart_is_known(const uint8_t* inquiry_data,
                                            size_t inquiry_length_bytes) {
  return ft_is_loader(inquiry_data, inquiry_length_bytes) == false &&
         has_version(inquiry_data, inquiry_length_bytes,
                     MICROCODE_WHOSE_RESTART_IS_KNOWN);
}

bool ft_is_loader_whose_restart_is_known(const uint8_t* inquiry_data,
                                         size_t inquiry_length_bytes) {
  return ft_is_loader(inquiry_data, inquiry_length_bytes) &&
         has_version(inquiry_data, inquiry_length_bytes,
                     LOADER_WHOSE_RESTART_IS_KNOWN);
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
