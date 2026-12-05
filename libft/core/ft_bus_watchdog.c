/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ft_bus_watchdog.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define ISR_CODE_SEGMENT 0x312Fu
#define IMAGE_LOAD_SEGMENT 0x3000u
#define PARAGRAPH_BYTES 16u
#define ISR_SEGMENT_START_IN_IMAGE \
  ((ISR_CODE_SEGMENT - IMAGE_LOAD_SEGMENT) * PARAGRAPH_BYTES)
#define DATA_SEGMENT 0x4000u

#define STOCK_TICK_ISR_IP 0x1C71u
#define STOCK_SCSI_ISR_IP 0x146Fu
#define TICK_IRQ 10u
#define SCSI_IRQ 13u
#define TICK_VECTOR_INSTALL_AT 0x1EC8u
#define SCSI_VECTOR_INSTALL_AT 0x1EAAu
#define INSTALL_ISR_IP_OFFSET_IN_PUSHES 6u
#define SCSI_STATE_BACK_TO_IDLE_AFTER_A_BUS_RESET_AT 0x27CEu

#define SCSI_TARGET_STATE_WORD 0x8F36u
#define SCSI_TARGET_STATE_SELECTION_ENABLED 2u

#define CAVE_START_IN_IMAGE 0xE000u
#define CAVE_CAPACITY_BYTES 192u
#define CAVE_START_IP (CAVE_START_IN_IMAGE - ISR_SEGMENT_START_IN_IMAGE)
#define UNUSED_IMAGE_FILL 0xFFu
#define COUNT_LOW_WORD_IP CAVE_START_IP
#define COUNT_HIGH_WORD_IP (CAVE_START_IP + 2u)
#define TICKS_PER_HIGH_WORD_STEP 65536u
#define COUNT_HIGH_WORD_THAT_RESTARTS                               \
  (FT_BUS_WATCHDOG_TICKS_HOLDING_THE_BUS_WITHOUT_A_SCSI_INTERRUPT / \
   TICKS_PER_HIGH_WORD_STEP)
#define LARGEST_SIGN_EXTENDED_IMM8 127u

#define SCSI_CHIP_COMMAND_PORT 0x323u
#define SCSI_CHIP_COMMAND_RESET_CHIP 0x02u
#define TIMER_CONTROL_PORT 0xF043u
#define TIMER1_MODE0_HOLDS_ITS_OUTPUT_LOW_UNTIL_A_COUNT 0x70u
#define MASTER_PIC_MASK_PORT 0xF021u
#define SLAVE_PIC_MASK_PORT 0xF0A1u
#define PIC_MASK_EVERY_LINE 0xFFu
#define MASTER_PIC_COMMAND_PORT 0xF020u
#define SLAVE_PIC_COMMAND_PORT 0xF0A0u
#define PIC_END_OF_INTERRUPT 0x20u
#define LOADER_RESET_VECTOR_SEGMENT 0xF000u
#define LOADER_RESET_VECTOR_OFFSET 0xFFF0u

#define OPCODE_PUSH_AX 0x50u
#define OPCODE_POP_AX 0x58u
#define OPCODE_PUSH_DS 0x1Eu
#define OPCODE_POP_DS 0x1Fu
#define OPCODE_PUSH_IMM8 0x6Au
#define OPCODE_PUSH_IMM16 0x68u
#define OPCODE_MOV_AX_IMM16 0xB8u
#define OPCODE_MOV_DX_IMM16 0xBAu
#define OPCODE_MOV_AL_IMM8 0xB0u
#define OPCODE_OUT_DX_AL 0xEEu
#define OPCODE_MOV_SEGMENT_REGISTER 0x8Eu
#define MODRM_DS_FROM_AX 0xD8u
#define OPCODE_WORD_ARITHMETIC_IMM8 0x83u
#define MODRM_ADD_DIRECT 0x06u
#define MODRM_ADC_DIRECT 0x16u
#define MODRM_CMP_DIRECT 0x3Eu
#define OPCODE_MOV_WORD_IMM16 0xC7u
#define MODRM_MOV_DIRECT 0x06u
#define PREFIX_CODE_SEGMENT 0x2Eu
#define PREFIX_OPERAND_SIZE 0x66u
#define OPCODE_PUSH_ALL 0x60u
#define OPCODE_JE_SHORT 0x74u
#define OPCODE_JAE_SHORT 0x73u
#define OPCODE_JMP_SHORT 0xEBu
#define OPCODE_JMP_NEAR 0xE9u
#define OPCODE_JMP_FAR 0xEAu
#define NEAR_JUMP_BYTES 3u

#define GUARD_CAPACITY_BYTES 8u

typedef char restart_count_is_whole_high_word_steps
  [FT_BUS_WATCHDOG_TICKS_HOLDING_THE_BUS_WITHOUT_A_SCSI_INTERRUPT %
         TICKS_PER_HIGH_WORD_STEP ==
       0
     ? 1
     : -1];
typedef char restart_high_word_fits_a_sign_extended_imm8
  [COUNT_HIGH_WORD_THAT_RESTARTS >= 1 &&
       COUNT_HIGH_WORD_THAT_RESTARTS <= LARGEST_SIGN_EXTENDED_IMM8
     ? 1
     : -1];
typedef char cave_fits_the_image[CAVE_START_IN_IMAGE + CAVE_CAPACITY_BYTES <=
                                     FT_BUS_WATCHDOG_IMAGE_BYTES
                                   ? 1
                                   : -1];

typedef struct cave_writer {
  uint8_t bytes[CAVE_CAPACITY_BYTES];
  uint32_t length;
  bool has_overflowed;
} cave_writer;

typedef struct cave {
  cave_writer code;
  uint16_t tick_hook_ip;
  uint16_t scsi_hook_ip;
} cave;

typedef struct guard {
  uint8_t bytes[GUARD_CAPACITY_BYTES];
  uint32_t length;
} guard;

static uint8_t low_byte(uint32_t value) { return (uint8_t)(value & 0xFFu); }

static uint8_t high_byte(uint32_t value) {
  return (uint8_t)((value >> 8) & 0xFFu);
}

static void put_byte(cave_writer* writer, uint32_t value) {
  if(writer->length >= CAVE_CAPACITY_BYTES) {
    writer->has_overflowed = true;
    return;
  }
  writer->bytes[writer->length] = low_byte(value);
  writer->length++;
}

static void put_word(cave_writer* writer, uint32_t value) {
  put_byte(writer, low_byte(value));
  put_byte(writer, high_byte(value));
}

static uint16_t next_ip(const cave_writer* writer) {
  return (uint16_t)(CAVE_START_IP + writer->length);
}

static void put_code_segment_arithmetic(cave_writer* writer, uint32_t modrm,
                                        uint32_t address, uint32_t imm8) {
  put_byte(writer, PREFIX_CODE_SEGMENT);
  put_byte(writer, OPCODE_WORD_ARITHMETIC_IMM8);
  put_byte(writer, modrm);
  put_word(writer, address);
  put_byte(writer, imm8);
}

static void put_code_segment_store(cave_writer* writer, uint32_t address,
                                   uint32_t value) {
  put_byte(writer, PREFIX_CODE_SEGMENT);
  put_byte(writer, OPCODE_MOV_WORD_IMM16);
  put_byte(writer, MODRM_MOV_DIRECT);
  put_word(writer, address);
  put_word(writer, value);
}

static void put_zero_count(cave_writer* writer) {
  put_code_segment_store(writer, COUNT_LOW_WORD_IP, 0);
  put_code_segment_store(writer, COUNT_HIGH_WORD_IP, 0);
}

static uint32_t put_short_jump_landing_later(cave_writer* writer,
                                             uint32_t opcode) {
  put_byte(writer, opcode);
  uint32_t displacement_at = writer->length;
  put_byte(writer, 0);
  return displacement_at;
}

static void land_short_jump_here(cave_writer* writer,
                                 uint32_t displacement_at) {
  uint32_t next_after_jump = displacement_at + 1u;
  if(displacement_at >= CAVE_CAPACITY_BYTES ||
     writer->length - next_after_jump > LARGEST_SIGN_EXTENDED_IMM8) {
    writer->has_overflowed = true;
    return;
  }
  writer->bytes[displacement_at] = low_byte(writer->length - next_after_jump);
}

static void put_near_jump(cave_writer* writer, uint16_t target_ip) {
  put_byte(writer, OPCODE_JMP_NEAR);
  uint16_t ip_after_jump = (uint16_t)(next_ip(writer) + 2u);
  put_word(writer, (uint16_t)(target_ip - ip_after_jump));
}

static void put_out_byte(cave_writer* writer, uint32_t port, uint32_t value) {
  put_byte(writer, OPCODE_MOV_DX_IMM16);
  put_word(writer, port);
  put_byte(writer, OPCODE_MOV_AL_IMM8);
  put_byte(writer, value);
  put_byte(writer, OPCODE_OUT_DX_AL);
}

static void put_restart_into_the_loader(cave_writer* writer) {
  put_out_byte(writer, SCSI_CHIP_COMMAND_PORT, SCSI_CHIP_COMMAND_RESET_CHIP);
  put_out_byte(writer, TIMER_CONTROL_PORT,
               TIMER1_MODE0_HOLDS_ITS_OUTPUT_LOW_UNTIL_A_COUNT);
  put_out_byte(writer, MASTER_PIC_MASK_PORT, PIC_MASK_EVERY_LINE);
  put_out_byte(writer, SLAVE_PIC_MASK_PORT, PIC_MASK_EVERY_LINE);
  put_out_byte(writer, SLAVE_PIC_COMMAND_PORT, PIC_END_OF_INTERRUPT);
  put_out_byte(writer, MASTER_PIC_COMMAND_PORT, PIC_END_OF_INTERRUPT);
  put_zero_count(writer);
  put_byte(writer, OPCODE_JMP_FAR);
  put_word(writer, LOADER_RESET_VECTOR_OFFSET);
  put_word(writer, LOADER_RESET_VECTOR_SEGMENT);
}

static void put_tick_hook(cave_writer* writer, uint32_t* jump_to_restart_at) {
  put_byte(writer, OPCODE_PUSH_AX);
  put_byte(writer, OPCODE_PUSH_DS);
  put_byte(writer, OPCODE_MOV_AX_IMM16);
  put_word(writer, DATA_SEGMENT);
  put_byte(writer, OPCODE_MOV_SEGMENT_REGISTER);
  put_byte(writer, MODRM_DS_FROM_AX);
  put_byte(writer, OPCODE_WORD_ARITHMETIC_IMM8);
  put_byte(writer, MODRM_CMP_DIRECT);
  put_word(writer, SCSI_TARGET_STATE_WORD);
  put_byte(writer, SCSI_TARGET_STATE_SELECTION_ENABLED);
  uint32_t jump_when_idle =
    put_short_jump_landing_later(writer, OPCODE_JE_SHORT);
  put_code_segment_arithmetic(writer, MODRM_ADD_DIRECT, COUNT_LOW_WORD_IP, 1);
  put_code_segment_arithmetic(writer, MODRM_ADC_DIRECT, COUNT_HIGH_WORD_IP, 0);
  put_code_segment_arithmetic(writer, MODRM_CMP_DIRECT, COUNT_HIGH_WORD_IP,
                              COUNT_HIGH_WORD_THAT_RESTARTS);
  *jump_to_restart_at = put_short_jump_landing_later(writer, OPCODE_JAE_SHORT);
  uint32_t jump_to_stock_isr =
    put_short_jump_landing_later(writer, OPCODE_JMP_SHORT);
  land_short_jump_here(writer, jump_when_idle);
  put_zero_count(writer);
  land_short_jump_here(writer, jump_to_stock_isr);
  put_byte(writer, OPCODE_POP_DS);
  put_byte(writer, OPCODE_POP_AX);
  put_near_jump(writer, STOCK_TICK_ISR_IP);
}

static void build_cave(cave* built) {
  memset(built, 0, sizeof *built);
  cave_writer* writer = &built->code;
  put_word(writer, 0);
  put_word(writer, 0);
  built->tick_hook_ip = next_ip(writer);
  uint32_t jump_to_restart_at = 0;
  put_tick_hook(writer, &jump_to_restart_at);
  built->scsi_hook_ip = next_ip(writer);
  put_zero_count(writer);
  put_near_jump(writer, STOCK_SCSI_ISR_IP);
  land_short_jump_here(writer, jump_to_restart_at);
  put_restart_into_the_loader(writer);
}

static void put_guard_byte(guard* expected, uint32_t value) {
  if(expected->length >= GUARD_CAPACITY_BYTES) return;
  expected->bytes[expected->length] = low_byte(value);
  expected->length++;
}

static void put_guard_word(guard* expected, uint32_t value) {
  put_guard_byte(expected, low_byte(value));
  put_guard_byte(expected, high_byte(value));
}

static bool image_holds(const uint8_t* whole_image, uint32_t at,
                        const guard* expected) {
  return memcmp(whole_image + at, expected->bytes, expected->length) == 0;
}

static bool installs_vector(const uint8_t* whole_image, uint32_t at,
                            uint32_t irq, uint32_t isr_ip) {
  guard expected = {{0}, 0};
  put_guard_byte(&expected, OPCODE_PUSH_IMM8);
  put_guard_byte(&expected, irq);
  put_guard_byte(&expected, OPCODE_PUSH_IMM16);
  put_guard_word(&expected, ISR_CODE_SEGMENT);
  put_guard_byte(&expected, OPCODE_PUSH_IMM16);
  put_guard_word(&expected, isr_ip);
  return image_holds(whole_image, at, &expected);
}

static bool starts_an_isr(const uint8_t* whole_image, uint32_t isr_ip) {
  guard expected = {{0}, 0};
  put_guard_byte(&expected, PREFIX_OPERAND_SIZE);
  put_guard_byte(&expected, OPCODE_PUSH_ALL);
  return image_holds(whole_image, ISR_SEGMENT_START_IN_IMAGE + isr_ip,
                     &expected);
}

static bool sets_scsi_state_idle(const uint8_t* whole_image, uint32_t at) {
  guard expected = {{0}, 0};
  put_guard_byte(&expected, OPCODE_MOV_WORD_IMM16);
  put_guard_byte(&expected, MODRM_MOV_DIRECT);
  put_guard_word(&expected, SCSI_TARGET_STATE_WORD);
  put_guard_word(&expected, SCSI_TARGET_STATE_SELECTION_ENABLED);
  return image_holds(whole_image, at, &expected);
}

static bool is_cave_unused(const uint8_t* whole_image) {
  for(uint32_t index = 0; index < CAVE_CAPACITY_BYTES; index++) {
    if(whole_image[CAVE_START_IN_IMAGE + index] != UNUSED_IMAGE_FILL) {
      return false;
    }
  }
  return true;
}

bool ft_can_add_bus_watchdog(
  const uint8_t whole_image[FT_BUS_WATCHDOG_IMAGE_BYTES]) {
  if(whole_image == NULL) return false;
  return installs_vector(whole_image, TICK_VECTOR_INSTALL_AT, TICK_IRQ,
                         STOCK_TICK_ISR_IP) &&
         installs_vector(whole_image, SCSI_VECTOR_INSTALL_AT, SCSI_IRQ,
                         STOCK_SCSI_ISR_IP) &&
         starts_an_isr(whole_image, STOCK_TICK_ISR_IP) &&
         starts_an_isr(whole_image, STOCK_SCSI_ISR_IP) &&
         sets_scsi_state_idle(whole_image,
                              SCSI_STATE_BACK_TO_IDLE_AFTER_A_BUS_RESET_AT) &&
         is_cave_unused(whole_image);
}

static void copy_into_chunk(uint32_t chunk_index, uint8_t* chunk_code,
                            uint32_t image_at, const uint8_t* bytes,
                            uint32_t length) {
  uint32_t chunk_start = chunk_index * FT_UPLOAD_CHUNK_BYTES;
  uint32_t chunk_end = chunk_start + FT_UPLOAD_CHUNK_BYTES;
  for(uint32_t index = 0; index < length; index++) {
    uint32_t at = image_at + index;
    if(at >= chunk_start && at < chunk_end) {
      chunk_code[at - chunk_start] = bytes[index];
    }
  }
}

static void copy_word_into_chunk(uint32_t chunk_index, uint8_t* chunk_code,
                                 uint32_t image_at, uint16_t value) {
  uint8_t bytes[2] = {low_byte(value), high_byte(value)};
  copy_into_chunk(chunk_index, chunk_code, image_at, bytes, sizeof bytes);
}

bool ft_add_bus_watchdog_to_chunk(
  const uint8_t whole_image[FT_BUS_WATCHDOG_IMAGE_BYTES],
  uint32_t chunk_index_0_to_15, uint8_t chunk_code[FT_UPLOAD_CHUNK_BYTES]) {
  if(chunk_code == NULL || chunk_index_0_to_15 >= FT_UPLOAD_CHUNK_COUNT) {
    return false;
  }
  if(ft_can_add_bus_watchdog(whole_image) == false) return false;
  cave built;
  build_cave(&built);
  if(built.code.has_overflowed) return false;
  copy_into_chunk(chunk_index_0_to_15, chunk_code, CAVE_START_IN_IMAGE,
                  built.code.bytes, built.code.length);
  copy_word_into_chunk(chunk_index_0_to_15, chunk_code,
                       TICK_VECTOR_INSTALL_AT + INSTALL_ISR_IP_OFFSET_IN_PUSHES,
                       built.tick_hook_ip);
  copy_word_into_chunk(chunk_index_0_to_15, chunk_code,
                       SCSI_VECTOR_INSTALL_AT + INSTALL_ISR_IP_OFFSET_IN_PUSHES,
                       built.scsi_hook_ip);
  return true;
}
