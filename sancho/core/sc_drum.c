/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "sc_drum.h"

#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>

#include "ft_endian.h"
#include "ft_focus.h"
#include "io_scsi.h"
#include "sc_commands.h"
#include "sc_internal.h"
#include "sc_safety.h"

#define DRUM_SEEK_MODE_THEN_ENABLE 0x7557
#define RING_FLUSH_REQUEST 0x7632
#define MOTOR_SPEED 0x8ece
#define DRUM_POSITION 0x8ed0
#define DRUM_TARGET 0x8ed4
#define CCD_POSITION 0x8ed8
#define CCD_TARGET 0x8edc
#define LENS_POSITION 0x8ee0
#define LENS_TARGET 0x8ee4
#define DRUM_OFFSET_BE32_OFFSET 64
#define DRUM_OFFSET_MULTIPLIER 3
#define RESOLUTION_FIELD_PER_PPI_X10 1000
#define MOVE_POLL_MS 20
#define MOVE_TIMEOUT_MS 60000

static uint32_t read_little_endian32(const uint8_t bytes[4]) {
  return (uint32_t)bytes[0] |
         ((uint32_t)bytes[1] << 8) |
         ((uint32_t)bytes[2] << 16) |
         ((uint32_t)bytes[3] << 24);
}

static int32_t write_variable(io_scanner_handle scanner, uint16_t offset,
                              const uint8_t* value, uint8_t length,
                              const sc_message_target* message) {
  int32_t response =
    sc_write_microcode_variable(scanner, offset, value, length);
  if(response >= 0) return 0;
  sc_say(message, SC_MESSAGE_OUT, "write %04x: %s\n", (unsigned)offset,
         io_describe_last_failure(response));
  return -1;
}

static int32_t write_variable32(io_scanner_handle scanner, uint16_t offset,
                                uint32_t value,
                                const sc_message_target* message) {
  uint8_t bytes[4] = {(uint8_t)value, (uint8_t)(value >> 8),
                      (uint8_t)(value >> 16), (uint8_t)(value >> 24)};
  return write_variable(scanner, offset, bytes, sizeof bytes, message);
}

static int32_t read_variable32(io_scanner_handle scanner, uint16_t offset,
                               uint32_t* value,
                               const sc_message_target* message) {
  uint8_t bytes[4];
  int32_t response =
    sc_read_microcode_variable(scanner, offset, bytes, sizeof bytes);
  if(response < 0) {
    sc_say(message, SC_MESSAGE_OUT, "read %04x: %s\n", (unsigned)offset,
           io_describe_last_failure(response));
    return -1;
  }
  *value = read_little_endian32(bytes);
  return 0;
}

static int32_t wait_for_position(io_scanner_handle scanner, uint16_t offset,
                                 uint32_t wanted, sc_atomic_flag* abort,
                                 const sc_message_target* message) {
  uint32_t start_ms = io_monotonic_ms();
  for(;;) {
    if(sc_atomic_flag_is_set(abort)) {
      sc_say(message, SC_MESSAGE_OUT, "\ninterrupted\n");
      return -1;
    }
    uint32_t position = 0;
    if(read_variable32(scanner, offset, &position, message) != 0) return -1;
    if(position == wanted) return 0;
    if(io_monotonic_ms() - start_ms > MOVE_TIMEOUT_MS) {
      sc_say(message, SC_MESSAGE_ERROR,
             "motor %04x stands at %" PRId32 ", not at %" PRId32 "\n",
             (unsigned)offset, (int32_t)position, (int32_t)wanted);
      return -1;
    }
    io_sleep_ms(MOVE_POLL_MS);
  }
}

int64_t sc_get_drum_zero_units(
  const uint8_t descriptor[SC_SET_WINDOW_DESCRIPTOR_BYTES]) {
  return (int64_t)DRUM_OFFSET_MULTIPLIER *
         ft_read_big_endian32(descriptor, DRUM_OFFSET_BE32_OFFSET);
}

int64_t sc_get_drum_units_of_line(int64_t zero_units, int64_t line,
                                  uint32_t resolution_ppi_x10000) {
  return zero_units + line *
                        SC_DRUM_UNITS_PER_INCH_X10 *
                        RESOLUTION_FIELD_PER_PPI_X10 /
                        resolution_ppi_x10000;
}

static int32_t set_drum_mode(io_scanner_handle scanner, bool is_seeking,
                             bool is_moving, const sc_message_target* message) {
  uint8_t mode[2] = {is_seeking ? 1 : 0, is_moving ? 1 : 0};
  return write_variable(scanner, DRUM_SEEK_MODE_THEN_ENABLE, mode, sizeof mode,
                        message);
}

int32_t sc_drum_stop(io_scanner_handle scanner,
                     const sc_message_target* message) {
  return set_drum_mode(scanner, false, false, message);
}

int32_t sc_drum_run_at_scan_speed(io_scanner_handle scanner,
                                  const sc_message_target* message) {
  return set_drum_mode(scanner, false, true, message);
}

static int32_t set_motor_speed(io_scanner_handle scanner, uint8_t speed,
                               const sc_message_target* message) {
  return write_variable(scanner, MOTOR_SPEED, &speed, 1, message);
}

int32_t sc_drum_restore_stock_speed(io_scanner_handle scanner,
                                    const sc_message_target* message) {
  return set_motor_speed(scanner, SC_DRUM_SPEED_STOCK, message);
}

static int32_t seek_the_drum(io_scanner_handle scanner, uint32_t target,
                             sc_atomic_flag* abort,
                             const sc_message_target* message) {
  if(write_variable32(scanner, DRUM_TARGET, target, message) != 0 ||
     set_drum_mode(scanner, true, true, message) != 0 ||
     wait_for_position(scanner, DRUM_POSITION, target, abort, message) != 0) {
    return -1;
  }
  return set_drum_mode(scanner, true, false, message);
}

int32_t sc_drum_go_to_and_hold(io_scanner_handle scanner, int64_t target,
                               sc_atomic_flag* abort,
                               const sc_message_target* message) {
  if(target < SC_DRUM_LOWEST_TARGET || target > SC_DRUM_HIGHEST_TARGET) {
    sc_say(message, SC_MESSAGE_ERROR,
           "refusing drum position %" PRId64 " (%d..%d)\n", target,
           SC_DRUM_LOWEST_TARGET, SC_DRUM_HIGHEST_TARGET);
    return -1;
  }
  uint32_t target_within_limits = (uint32_t)target;
  sc_say(message, SC_MESSAGE_OUT, "drum -> %" PRId64 "\n", target);
  int32_t moved = set_motor_speed(scanner, SC_DRUM_SPEED_GENTLE, message);
  if(moved == 0)
    moved = seek_the_drum(scanner, target_within_limits, abort, message);
  if(moved != 0) sc_drum_stop(scanner, message);
  int32_t restored = sc_drum_restore_stock_speed(scanner, message);
  return moved != 0 || restored != 0 ? -1 : 0;
}

static int64_t at_least_the_lowest_target(int64_t units) {
  return units < SC_DRUM_LOWEST_TARGET ? SC_DRUM_LOWEST_TARGET : units;
}

int32_t sc_drum_go_forward_to_and_hold(io_scanner_handle scanner,
                                       int64_t target_units,
                                       sc_atomic_flag* abort,
                                       const sc_message_target* message) {
  uint32_t position = 0;
  if(read_variable32(scanner, DRUM_POSITION, &position, message) != 0)
    return -1;
  int64_t target = at_least_the_lowest_target(target_units);
  if(position > target &&
     sc_drum_go_to_and_hold(
       scanner, at_least_the_lowest_target(target - SC_DRUM_ROLL_BACK_UNITS),
       abort, message) != 0) {
    return -1;
  }
  return sc_drum_go_to_and_hold(scanner, target, abort, message);
}

static int32_t move_optics(io_scanner_handle scanner,
                           const sc_optics_position* to, sc_atomic_flag* abort,
                           const sc_message_target* message) {
  if(sc_are_positions_ok(to->ccd, to->lens, message) == false) return -1;
  uint32_t ccd_inside_safe_range = (uint32_t)to->ccd;
  uint32_t lens_inside_safe_range = (uint32_t)to->lens;
  if(write_variable32(scanner, CCD_TARGET, ccd_inside_safe_range, message) !=
       0 ||
     write_variable32(scanner, LENS_TARGET, lens_inside_safe_range, message) !=
       0 ||
     wait_for_position(scanner, CCD_POSITION, ccd_inside_safe_range, abort,
                       message) != 0) {
    return -1;
  }
  return wait_for_position(scanner, LENS_POSITION, lens_inside_safe_range,
                           abort, message);
}

static int64_t get_smaller(int64_t a, int64_t b) { return a < b ? a : b; }

static int64_t get_approach_steps_inside_the_safe_range(
  const sc_optics_position* to) {
  return get_smaller(SC_OPTICS_APPROACH_STEPS,
                     get_smaller(FT_SCAN_CCD_MAX_STEPS - to->ccd,
                                 FT_SCAN_LENS_MAX_STEPS - to->lens));
}

int32_t sc_move_optics_ending_downward(io_scanner_handle scanner,
                                       const sc_optics_position* from_or_null,
                                       const sc_optics_position* to,
                                       sc_atomic_flag* abort,
                                       const sc_message_target* message) {
  bool is_already_downward = from_or_null != NULL &&
                             from_or_null->ccd > to->ccd &&
                             from_or_null->lens > to->lens;
  if(is_already_downward == false) {
    int64_t approach = get_approach_steps_inside_the_safe_range(to);
    sc_optics_position above = {to->ccd + approach, to->lens + approach};
    if(move_optics(scanner, &above, abort, message) != 0) return -1;
  }
  return move_optics(scanner, to, abort, message);
}

int32_t sc_flush_the_lines_so_far(io_scanner_handle scanner,
                                  const sc_message_target* message) {
  static const uint8_t REQUESTED = 1;
  if(write_variable(scanner, RING_FLUSH_REQUEST, &REQUESTED, 1, message) != 0)
    return -1;
  io_sleep_ms(SC_FLUSH_SETTLE_MS);
  return 0;
}
