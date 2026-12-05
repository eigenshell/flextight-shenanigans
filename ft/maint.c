/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "maint.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define HEADER_COMMAND_INDEX 0
#define HEADER_FLAGS_INDEX 9
#define LOADER_COMMAND_WRITE 0x01
#define FLAGS_MEMORY 0x00
#define FLAG_IO_PORT 0x01
#define FLAG_KEEP_PORT 0x04
#define ALLOWED_PORT_344 0x344u
#define SEGMENT_BYTES 0x10000u

#define WRITE_BUFFER_OPCODE 0x3b
#define WRITE_BUFFER_MODE_VENDOR_SPECIFIC 0x01
#define READ_BUFFER_OPCODE 0x3c

#define LIVE_DRUM_SEEK_MODE_THEN_DRUM_ENABLED 0x7557
#define LIVE_DRUM_TARGET 0x8ed4
#define LIVE_CCD_TARGET 0x8edc
#define LIVE_LENS_TARGET 0x8ee4
#define LIVE_STORED_BUT_NEVER_READ_TEST_TARGET 0x8eee

#define COUNT_OF(array) (sizeof(array) / sizeof((array)[0]))

typedef char packet_with_most_data_fits_int32
  [MAINT_HEADER_BYTES + MAINT_MAX_DATA_BYTES <= INT32_MAX ? 1 : -1];
typedef char packet_with_uint8_data_length_fits_int32
  [MAINT_HEADER_BYTES + UINT8_MAX <= INT32_MAX ? 1 : -1];

static void put_big_endian16(uint8_t* bytes, uint32_t value) {
  bytes[0] = (uint8_t)(value >> 8);
  bytes[1] = (uint8_t)value;
}

static void build_write_header(uint8_t* packet, uint32_t word1, uint32_t word2,
                               uint8_t flags) {
  memset(packet, 0, MAINT_HEADER_BYTES);
  packet[HEADER_COMMAND_INDEX] = LOADER_COMMAND_WRITE;
  put_big_endian16(packet + 1, word1);
  put_big_endian16(packet + 3, word2);
  packet[HEADER_FLAGS_INDEX] = flags;
}

static void put_transfer_length_in_bytes_6_to_8(uint8_t command[10],
                                                size_t length) {
  command[6] = (uint8_t)(length >> 16);
  command[7] = (uint8_t)(length >> 8);
  command[8] = (uint8_t)length;
}

static void build_write_buffer_command(uint8_t command[10], size_t length) {
  memset(command, 0, 10);
  command[0] = WRITE_BUFFER_OPCODE;
  command[1] = WRITE_BUFFER_MODE_VENDOR_SPECIFIC;
  put_transfer_length_in_bytes_6_to_8(command, length);
}

int32_t cli_build_port_write(uint32_t port, uint8_t value,
                             uint8_t write_buffer_command[10], uint8_t* packet,
                             size_t packet_capacity_bytes, ft_err* error) {
  if(port != ALLOWED_PORT_344) {
    return ft_fail(error,
                   "maint: I/O port 0x%x not allowed (only 0x344; the line "
                   "period 0x342 is scan --line-period-byte)",
                   (unsigned)port);
  }
  if(packet_capacity_bytes < MAINT_HEADER_BYTES + 1) {
    return ft_fail(error, "maint: buffer too small");
  }
  build_write_header(packet, port, 0, FLAG_IO_PORT | FLAG_KEEP_PORT);
  packet[MAINT_HEADER_BYTES] = value;
  build_write_buffer_command(write_buffer_command, MAINT_HEADER_BYTES + 1);
  return MAINT_HEADER_BYTES + 1;
}

int32_t cli_build_memory_write(uint32_t segment, uint32_t offset,
                               const uint8_t* data, size_t data_length_bytes,
                               uint8_t write_buffer_command[10],
                               uint8_t* packet, size_t packet_capacity_bytes,
                               ft_err* error) {
  if(segment != MAINT_TIMING_TABLE_SEGMENT) {
    return ft_fail(error, "maint: segment 0x%x not allowed (only 4000)",
                   (unsigned)segment);
  }
  if(data_length_bytes == 0 || data_length_bytes > MAINT_MAX_DATA_BYTES) {
    return ft_fail(error, "maint: %u bytes (1..%u allowed)",
                   (unsigned)data_length_bytes, (unsigned)MAINT_MAX_DATA_BYTES);
  }
  if(offset < MAINT_TIMING_TABLE_START ||
     offset + data_length_bytes > MAINT_TIMING_TABLE_PAST_END) {
    return ft_fail(error,
                   "maint: 4000:%04x+%u outside the timing table "
                   "4000:7640..76bb",
                   (unsigned)offset, (unsigned)data_length_bytes);
  }
  if(packet_capacity_bytes < MAINT_HEADER_BYTES + data_length_bytes) {
    return ft_fail(error, "maint: buffer too small");
  }
  build_write_header(packet, segment, offset, FLAGS_MEMORY);
  memcpy(packet + MAINT_HEADER_BYTES, data, data_length_bytes);
  build_write_buffer_command(write_buffer_command,
                             MAINT_HEADER_BYTES + data_length_bytes);
  size_t packet_length_with_at_most_max_data =
    MAINT_HEADER_BYTES + data_length_bytes;
  return (int32_t)packet_length_with_at_most_max_data;
}

typedef struct live_target {
  uint16_t offset_in_data_segment;
  uint8_t shortest_length_bytes;
  uint8_t longest_length_bytes;
} live_target;

static const live_target LIVE_TARGETS[] = {
  {.offset_in_data_segment = LIVE_DRUM_SEEK_MODE_THEN_DRUM_ENABLED,
   .shortest_length_bytes = 1,
   .longest_length_bytes = 2},
  {.offset_in_data_segment = LIVE_DRUM_TARGET,
   .shortest_length_bytes = 4,
   .longest_length_bytes = 4},
  {.offset_in_data_segment = LIVE_CCD_TARGET,
   .shortest_length_bytes = 4,
   .longest_length_bytes = 4},
  {.offset_in_data_segment = LIVE_LENS_TARGET,
   .shortest_length_bytes = 4,
   .longest_length_bytes = 4},
  {.offset_in_data_segment = LIVE_STORED_BUT_NEVER_READ_TEST_TARGET,
   .shortest_length_bytes = 4,
   .longest_length_bytes = 4},
};

static bool is_live_target(uint32_t offset, size_t length) {
  size_t target_count = COUNT_OF(LIVE_TARGETS);
  for(size_t index = 0; index < target_count; index++) {
    const live_target* target = &LIVE_TARGETS[index];
    if(offset == target->offset_in_data_segment &&
       length >= target->shortest_length_bytes &&
       length <= target->longest_length_bytes) {
      return true;
    }
  }
  return false;
}

int32_t cli_build_live_write(uint32_t offset_in_data_segment,
                             const uint8_t* data_in_memory_order,
                             size_t data_length_bytes,
                             uint8_t write_buffer_command[10], uint8_t* packet,
                             size_t packet_capacity_bytes, ft_err* error) {
  if(is_live_target(offset_in_data_segment, data_length_bytes) == false) {
    return ft_fail(error,
                   "live: 4000:%04x+%u not allowed (only 7557+1/2, "
                   "8ed4+4, 8edc+4, 8ee4+4, 8eee+4)",
                   (unsigned)offset_in_data_segment,
                   (unsigned)data_length_bytes);
  }
  if(packet_capacity_bytes < MAINT_HEADER_BYTES + data_length_bytes) {
    return ft_fail(error, "live: buffer too small");
  }
  build_write_header(packet, MAINT_SEGMENT_DATA, offset_in_data_segment,
                     FLAGS_MEMORY);
  memcpy(packet + MAINT_HEADER_BYTES, data_in_memory_order, data_length_bytes);
  build_write_buffer_command(write_buffer_command,
                             MAINT_HEADER_BYTES + data_length_bytes);
  size_t packet_length_with_uint8_data_length =
    MAINT_HEADER_BYTES + data_length_bytes;
  return (int32_t)packet_length_with_uint8_data_length;
}

static bool is_readable_segment(uint32_t segment) {
  return segment == MAINT_SEGMENT_MICROCODE ||
         segment == MAINT_SEGMENT_DATA ||
         segment == MAINT_SEGMENT_LOADER_ROM ||
         segment == MAINT_SEGMENT_PARAMETER_FLASH ||
         segment == MAINT_SEGMENT_RESET_STUB_FLASH;
}

int32_t cli_build_memory_read(uint32_t segment, uint32_t offset,
                              size_t length_bytes,
                              uint8_t read_buffer_command[10], ft_err* error) {
  if(is_readable_segment(segment) == false) {
    return ft_fail(error,
                   "maint: peek segment 0x%x not allowed (3000, 4000, "
                   "c000, e000, f000)",
                   (unsigned)segment);
  }
  if(length_bytes == 0 || length_bytes > MAINT_MAX_PEEK_BYTES) {
    return ft_fail(error, "maint: peek %u bytes (1..%u allowed)",
                   (unsigned)length_bytes, (unsigned)MAINT_MAX_PEEK_BYTES);
  }
  if(offset > 0xffffu || offset + length_bytes > SEGMENT_BYTES) {
    return ft_fail(error, "maint: peek %04x:%04x+%u wraps the segment",
                   (unsigned)segment, (unsigned)offset, (unsigned)length_bytes);
  }
  if(segment == MAINT_SEGMENT_LOADER_ROM &&
     offset + length_bytes > MAINT_LOADER_ROM_BYTES) {
    return ft_fail(error,
                   "maint: peek %04x:%04x+%u beyond the loader ROM "
                   "C000:0000..7FFF",
                   (unsigned)segment, (unsigned)offset, (unsigned)length_bytes);
  }
  memset(read_buffer_command, 0, 10);
  read_buffer_command[0] = READ_BUFFER_OPCODE;
  put_big_endian16(read_buffer_command + 2, segment);
  put_big_endian16(read_buffer_command + 4, offset);
  put_transfer_length_in_bytes_6_to_8(read_buffer_command, length_bytes);
  return 0;
}
