/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef MAINT_H
#define MAINT_H

#include <stddef.h>
#include <stdint.h>

#include "ft.h"

#define MAINT_HEADER_BYTES 10
#define MAINT_MAX_DATA_BYTES 0x7c
#define MAINT_MAX_PEEK_BYTES 0x400

#define MAINT_SEGMENT_MICROCODE 0x3000u
#define MAINT_SEGMENT_DATA 0x4000u
#define MAINT_SEGMENT_LOADER_ROM 0xc000u
#define MAINT_SEGMENT_PARAMETER_FLASH 0xe000u
#define MAINT_SEGMENT_RESET_STUB_FLASH 0xf000u
#define MAINT_LOADER_ROM_BYTES 0x8000u

#define MAINT_TIMING_TABLE_SEGMENT MAINT_SEGMENT_DATA
#define MAINT_TIMING_TABLE_START 0x7640u
#define MAINT_TIMING_TABLE_PAST_END 0x76bcu

int32_t cli_build_port_write(uint32_t port, uint8_t value,
                             uint8_t write_buffer_command[10], uint8_t* packet,
                             size_t packet_capacity_bytes, ft_err* error);

int32_t cli_build_memory_write(uint32_t segment, uint32_t offset,
                               const uint8_t* data, size_t data_length_bytes,
                               uint8_t write_buffer_command[10],
                               uint8_t* packet, size_t packet_capacity_bytes,
                               ft_err* error);

int32_t cli_build_memory_read(uint32_t segment, uint32_t offset,
                              size_t length_bytes,
                              uint8_t read_buffer_command[10], ft_err* error);

int32_t cli_build_live_write(uint32_t offset_in_data_segment,
                             const uint8_t* data_in_memory_order,
                             size_t data_length_bytes,
                             uint8_t write_buffer_command[10], uint8_t* packet,
                             size_t packet_capacity_bytes, ft_err* error);

#endif
