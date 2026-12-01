/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FT_ENDIAN_H
#define FT_ENDIAN_H

#include <stdint.h>

uint32_t ft_read_big_endian32(const uint8_t* buffer, uint32_t offset);

void ft_write_big_endian16(uint8_t* buffer, uint32_t offset, uint32_t value);

void ft_write_big_endian32(uint8_t* buffer, uint32_t offset, uint32_t value);

void ft_write_little_endian16(uint8_t* buffer, uint32_t value);

void ft_write_little_endian32(uint8_t* buffer, uint32_t value);

uint32_t ft_read_little_endian16(const uint8_t* buffer);

uint32_t ft_read_little_endian32(const uint8_t* buffer);

#endif
