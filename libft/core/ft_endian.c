/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ft_endian.h"

#include <stdint.h>

uint32_t ft_read_big_endian32(const uint8_t* buffer, uint32_t offset) {
  uint32_t value = 0;
  for(uint32_t index = 0; index < 4; index++) {
    value = (value << 8) | buffer[offset + index];
  }
  return value;
}

void ft_write_big_endian16(uint8_t* buffer, uint32_t offset, uint32_t value) {
  buffer[offset] = (uint8_t)(value >> 8);
  buffer[offset + 1] = (uint8_t)value;
}

void ft_write_big_endian32(uint8_t* buffer, uint32_t offset, uint32_t value) {
  buffer[offset] = (uint8_t)(value >> 24);
  buffer[offset + 1] = (uint8_t)(value >> 16);
  buffer[offset + 2] = (uint8_t)(value >> 8);
  buffer[offset + 3] = (uint8_t)value;
}

void ft_write_little_endian16(uint8_t* buffer, uint32_t value) {
  buffer[0] = (uint8_t)value;
  buffer[1] = (uint8_t)(value >> 8);
}

void ft_write_little_endian32(uint8_t* buffer, uint32_t value) {
  buffer[0] = (uint8_t)value;
  buffer[1] = (uint8_t)(value >> 8);
  buffer[2] = (uint8_t)(value >> 16);
  buffer[3] = (uint8_t)(value >> 24);
}

uint32_t ft_read_little_endian16(const uint8_t* buffer) {
  return (uint32_t)buffer[0] | (uint32_t)buffer[1] << 8;
}

uint32_t ft_read_little_endian32(const uint8_t* buffer) {
  return (uint32_t)buffer[0] |
         (uint32_t)buffer[1] << 8 |
         (uint32_t)buffer[2] << 16 |
         (uint32_t)buffer[3] << 24;
}
