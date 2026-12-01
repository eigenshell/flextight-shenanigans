/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "sc_motion.h"

#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "ft_endian.h"
#include "io_scsi.h"
#include "sc_commands.h"
#include "sc_internal.h"

#define MOVE_TIMEOUT_MS 60000
#define UNBROKEN_IDLE_SETTLED_MS 3000
#define SETTLE_POLL_MS 150
#define FLEXCOLOR_MOVE_POLL_MS 265
#define MOVE_BY_MAX_STEPS 50
#define MOVE_BY_MAX_STEP_DELTA 5000000

static int64_t g_commanded_resolution_field = -1;
static int32_t g_is_commanded_resolution_field_known = 0;

static const uint8_t FLEXCOLOR_IDLE_HEARTBEAT_SESSION4_SEQ67521[] = {
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x4c, 0x00, 0x00, 0x00, 0x89,
  0x54, 0x40, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x07, 0xce, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x04, 0x00, 0x02, 0x00, 0x01, 0x00, 0x06, 0xb7, 0x31,
  0x00, 0x0d, 0xa8, 0xe4, 0x00, 0x00, 0x64, 0xc8, 0x00, 0x00, 0x00, 0x03,
  0x00, 0x00, 0x1e, 0x00, 0x01, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0xb4,
};
typedef char FLEXCOLOR_IDLE_HEARTBEAT_is_84
  [sizeof FLEXCOLOR_IDLE_HEARTBEAT_SESSION4_SEQ67521 == 84 ? 1 : -1];
static const uint8_t FLEXCOLOR_SHUTDOWN_SESSION4_SEQ67705[] = {
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x4c, 0x00, 0x00, 0x02, 0x25,
  0x51, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x01, 0x00, 0x02, 0x00, 0x01, 0x00, 0x06, 0xb7, 0x31,
  0x00, 0x0d, 0xa8, 0xe4, 0x00, 0x00, 0x5f, 0xb4, 0x00, 0x00, 0x00, 0x02,
  0x00, 0x00, 0x1e, 0x00, 0x01, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0xb4,
};
typedef char FLEXCOLOR_SHUTDOWN_is_84
  [sizeof FLEXCOLOR_SHUTDOWN_SESSION4_SEQ67705 == 84 ? 1 : -1];

void sc_copy_idle_window(uint8_t descriptor[SC_SET_WINDOW_DESCRIPTOR_BYTES]) {
  memcpy(descriptor, FLEXCOLOR_IDLE_HEARTBEAT_SESSION4_SEQ67521,
         sizeof FLEXCOLOR_IDLE_HEARTBEAT_SESSION4_SEQ67521);
}

static int64_t read_resolution_field(const uint8_t* descriptor) {
  return ft_read_big_endian32(descriptor, SC_RESOLUTION_FIELD_BE32_OFFSET);
}

static void write_resolution_field(uint8_t* descriptor,
                                   uint32_t position_within_max) {
  ft_write_big_endian32(descriptor, SC_RESOLUTION_FIELD_BE32_OFFSET,
                        position_within_max);
}

int32_t sc_wait_settled(io_scanner_handle scanner, uint32_t timeout_ms,
                        const sc_message_target* message) {
  uint32_t start_ms = io_monotonic_ms();
  int32_t last = -1;
  bool seen_busy = false;
  for(;;) {
    int32_t status = sc_poll_scanner_ready(scanner);
    if(status < 0) return status;
    uint32_t elapsed_ms = io_monotonic_ms() - start_ms;
    if(status != last) {
      sc_say(message, SC_MESSAGE_OUT, "  ... %04" PRIx32 " %s (%lu ms)\n",
             (uint32_t)status, sc_name_scanner_ready_status((uint32_t)status),
             (unsigned long)elapsed_ms);
    }
    last = status;
    if(status != 0x0000) {
      seen_busy = true;
    } else if(seen_busy || elapsed_ms > UNBROKEN_IDLE_SETTLED_MS) {
      return 0;
    }
    if(elapsed_ms > timeout_ms) return SC_NOT_SETTLED;
    io_sleep_ms(SETTLE_POLL_MS);
  }
}

int32_t sc_wait_move(io_scanner_handle scanner, uint32_t min_ms,
                     uint32_t timeout_ms, const char* what,
                     const sc_message_target* message) {
  uint32_t start_ms = io_monotonic_ms();
  int32_t last = -1;
  for(;;) {
    io_sleep_ms(FLEXCOLOR_MOVE_POLL_MS);
    int32_t status = sc_poll_scanner_ready(scanner);
    if(status < 0) {
      sc_say(message, SC_MESSAGE_OUT, "poll: %s\n",
             io_describe_last_failure(status));
      return -1;
    }
    if(status != last) {
      sc_say(message, SC_MESSAGE_OUT, "  ... %04" PRIx32 " %s (%lu ms)\n",
             (uint32_t)status, sc_name_scanner_ready_status((uint32_t)status),
             (unsigned long)(io_monotonic_ms() - start_ms));
    }
    last = status;
    if(status == 0x0000 && io_monotonic_ms() - start_ms >= min_ms) return 0;
    if(io_monotonic_ms() - start_ms > timeout_ms) {
      sc_say(message, SC_MESSAGE_OUT, "%s: carriage never went idle\n", what);
      return -1;
    }
  }
}

int32_t sc_move_to(io_scanner_handle scanner, int64_t position, const char* why,
                   const sc_message_target* message) {
  if(!(position >= 0 && position <= SC_POSITION_MAX)) {
    sc_say(message, SC_MESSAGE_ERROR,
           "refusing position %" PRId64 " (observed range 0..%ld)\n", position,
           (long)SC_POSITION_MAX);
    return -1;
  }
  uint8_t descriptor[SC_SET_WINDOW_DESCRIPTOR_BYTES];
  memcpy(descriptor, FLEXCOLOR_IDLE_HEARTBEAT_SESSION4_SEQ67521,
         sizeof descriptor);
  uint32_t position_within_max = (uint32_t)position;
  write_resolution_field(descriptor, position_within_max);
  sc_say(message, SC_MESSAGE_OUT, "move -> %" PRId64 " (%s)\n", position, why);
  int32_t response = sc_send_window(scanner, descriptor);
  if(response < 0) {
    sc_say(message, SC_MESSAGE_OUT, "SetWindow: %s\n",
           io_describe_last_failure(response));
    return -1;
  }
  response = sc_wait_settled(scanner, MOVE_TIMEOUT_MS, message);
  if(response != 0) {
    sc_say(message, SC_MESSAGE_OUT,
           "warning: carriage did not report idle (%" PRId32 ")\n", response);
    return -1;
  }
  g_commanded_resolution_field = position;
  g_is_commanded_resolution_field_known = 1;
  sc_say(message, SC_MESSAGE_OUT, "at %" PRId64 ", idle\n", position);
  return 0;
}

int32_t sc_park(io_scanner_handle scanner, const sc_message_target* message) {
  sc_say(message, SC_MESSAGE_OUT,
         "park -> %" PRId64 " (FlexColor shutdown descriptor)\n",
         read_resolution_field(FLEXCOLOR_SHUTDOWN_SESSION4_SEQ67705));
  int32_t response =
    sc_send_window(scanner, FLEXCOLOR_SHUTDOWN_SESSION4_SEQ67705);
  if(response < 0) {
    sc_say(message, SC_MESSAGE_OUT, "SetWindow (park): %s\n",
           io_describe_last_failure(response));
    return -1;
  }
  if(sc_wait_settled(scanner, MOVE_TIMEOUT_MS, message) != 0) {
    sc_say(message, SC_MESSAGE_OUT, "warning: carriage did not report idle\n");
    return -1;
  }
  g_commanded_resolution_field =
    read_resolution_field(FLEXCOLOR_SHUTDOWN_SESSION4_SEQ67705);
  g_is_commanded_resolution_field_known = 1;
  sc_say(message, SC_MESSAGE_OUT, "parked at %" PRId64 ", idle\n",
         g_commanded_resolution_field);
  return 0;
}

int32_t sc_move_by(io_scanner_handle scanner, int64_t delta, int32_t steps,
                   sc_atomic_flag* abort, const sc_message_target* message) {
  if(steps < 1) steps = 1;
  if(steps > MOVE_BY_MAX_STEPS) {
    sc_say(message, SC_MESSAGE_ERROR, "steps capped at 50\n");
    return -1;
  }
  if(!(delta != 0 &&
       delta >= -MOVE_BY_MAX_STEP_DELTA &&
       delta <= MOVE_BY_MAX_STEP_DELTA)) {
    sc_say(message, SC_MESSAGE_ERROR,
           "per-step delta must be within +/-5000000 "
           "(given %" PRId64 ")\n",
           delta);
    return -1;
  }
  if(g_is_commanded_resolution_field_known == 0) {
    sc_say(message, SC_MESSAGE_OUT,
           "position unknown — parking first for a known reference\n");
    if(sc_park(scanner, message) != 0) return -1;
  }
  for(int32_t step = 0; step < steps; step++) {
    if(sc_atomic_flag_is_set(abort)) {
      sc_say(message, SC_MESSAGE_OUT,
             "interrupted after %" PRId32 " of %" PRId32 " steps\n", step,
             steps);
      return -1;
    }
    if(sc_move_to(scanner, g_commanded_resolution_field + delta,
                  "relative step", message) != 0)
      return -1;
  }
  return 0;
}
