/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "sc_pico_bridge.h"

#include <hardware/watchdog.h>
#include <pico/bootrom.h>
#include <pico/time.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "sancho_bridge_wire.h"
#include "sc_pico_buffer.h"
#include "sc_pico_log.h"
#include "sc_pico_scsi.h"
#include "sc_pico_wifi.h"
#include "sc_version.h"
#include "tusb.h"

#define OWN_ID SC_PICO_SCSI_OWN_ID
#define NAME_MAX_CHARACTERS (SB_HELLO_TEXT_LENGTH - 1)
#define NETWORK_POLL_INTERVAL_US 2000
#define BOOTSEL_REPLY_SEND_MAX_MS 500
#define REQUEST_MAX_BYTES (SB_EXEC_REQUEST + SB_MAX_DATA)
#define BOOTSEL_TOUCH_BAUD 1200
#define CAPS_WITHOUT_RST_AND_ATN_DRIVERS 0

#define SANCHO_PICO_NAME "scanner-pico " SC_VERSION

_Static_assert(SC_PICO_SCSI_DATA_NONE == SB_DIR_NONE, "direction numbers");
_Static_assert(SC_PICO_SCSI_DATA_IN == SB_DIR_IN, "direction numbers");
_Static_assert(SC_PICO_SCSI_DATA_OUT == SB_DIR_OUT, "direction numbers");
_Static_assert(SC_PICO_SCSI_OK == SB_RESULT_OK, "result numbers");
_Static_assert(SC_PICO_SCSI_NO_SELECT == SB_RESULT_NO_SELECT, "result numbers");
_Static_assert(SC_PICO_SCSI_TIMEOUT == SB_RESULT_TIMEOUT, "result numbers");
_Static_assert(SC_PICO_SCSI_PARITY == SB_RESULT_PARITY, "result numbers");
_Static_assert(SC_PICO_SCSI_OVERRUN == SB_RESULT_OVERRUN, "result numbers");
_Static_assert(SC_PICO_SCSI_PHASE == SB_RESULT_PHASE, "result numbers");
_Static_assert(SC_PICO_SCSI_BAD_REQUEST == SB_RESULT_BAD_REQUEST,
               "result numbers");
_Static_assert(SC_PICO_SCSI_BAD_REQUEST <= UINT8_MAX,
               "every outcome fits the result byte");
_Static_assert(SC_PICO_SCSI_NO_BYTE == SB_EXEC_NONE_CAME,
               "the wire's 'none came' byte");
_Static_assert(SC_PICO_SCSI_AUTOSENSE_BYTES <= SB_EXEC_SENSE_MAX,
               "the autosense fits the reply");
_Static_assert(SC_PICO_SCSI_CDB_MAX_BYTES == SB_EXEC_CDB_LENGTH_MAX,
               "the longest cdb fits the command");
_Static_assert(SC_PICO_SCSI_DEFAULT_TIMEOUT_MS == SB_EXEC_TIMEOUT_MS_WHEN_0,
               "timeout 0 means the wire's default");
_Static_assert(SC_PICO_BUFFER_BYTES == SB_MAX_DATA,
               "the shared buffer holds the longest data phase");
_Static_assert(SB_LOG_MAX <= SB_MAX_DATA, "a LOG reply fits the buffer");

typedef struct request_state {
  uint8_t head[SB_HEADER + SB_EXEC_REQUEST];
  uint32_t head_bytes;
  uint32_t stored_data_bytes;
  uint32_t bytes_to_discard;
} request_state;

static request_state request;
static uint8_t reply_head[SB_HEADER + SB_EXEC_REPLY];
static bool is_bootsel_requested = false;
static bool is_everything_written_sent = true;
static uint32_t host_sessions_ended_by_dtr_drop = 0;
static uint32_t last_network_poll_us = 0;
static const sc_pico_scsi_bus_ops* bus_ops = NULL;

static uint32_t read_little_endian_u32(const uint8_t* bytes) {
  return (uint32_t)bytes[0] |
         ((uint32_t)bytes[1] << 8) |
         ((uint32_t)bytes[2] << 16) |
         ((uint32_t)bytes[3] << 24);
}

static void write_little_endian_u32(uint8_t* bytes, uint32_t value) {
  bytes[0] = (uint8_t)value;
  bytes[1] = (uint8_t)(value >> 8);
  bytes[2] = (uint8_t)(value >> 16);
  bytes[3] = (uint8_t)(value >> 24);
}

static void write_little_endian_u16(uint8_t* bytes, uint16_t value) {
  bytes[0] = (uint8_t)value;
  bytes[1] = (uint8_t)(value >> 8);
}

static void reset_request(void) {
  request.head_bytes = 0;
  request.stored_data_bytes = 0;
  request.bytes_to_discard = 0;
}

void tud_cdc_tx_complete_cb(uint8_t interface) {
  (void)interface;
  if(tud_cdc_write_available() == CFG_TUD_CDC_TX_BUFSIZE)
    is_everything_written_sent = true;
}

void tud_cdc_line_coding_cb(uint8_t interface,
                            const cdc_line_coding_t* coding) {
  (void)interface;
  if(coding->bit_rate == BOOTSEL_TOUCH_BAUD) is_bootsel_requested = true;
}

static void drop_the_closed_programs_leftovers_before_a_reopen_sends_more(
  void) {
  host_sessions_ended_by_dtr_drop++;
  tud_cdc_read_flush();
  tud_cdc_write_clear();
  reset_request();
}

void tud_cdc_line_state_cb(uint8_t interface, bool dtr, bool rts) {
  (void)interface;
  (void)rts;
  bool has_last_program_closed_the_port = dtr == false;
  if(has_last_program_closed_the_port)
    drop_the_closed_programs_leftovers_before_a_reopen_sends_more();
}

void sc_pico_bridge_serve_usb_wifi_and_watchdog(void) {
  watchdog_update();
  tud_task();
  uint32_t now_us = time_us_32();
  if(now_us - last_network_poll_us >= NETWORK_POLL_INTERVAL_US) {
    last_network_poll_us = now_us;
    sc_pico_wifi_poll_network();
  }
}

static void reboot_to_bootsel(void) {
  sc_pico_log("bridge: rebooting into the USB bootloader");
  reset_usb_boot(0, 0);
}

static void send_all_unless_host_gone(const uint8_t* bytes, uint32_t length) {
  uint32_t started_session = host_sessions_ended_by_dtr_drop;
  while(length > 0 &&
        tud_mounted() &&
        tud_cdc_connected() &&
        started_session == host_sessions_ended_by_dtr_drop) {
    uint32_t room = tud_cdc_write_available();
    if(room > 0) {
      uint32_t written = tud_cdc_write(bytes, length < room ? length : room);
      bytes += written;
      length -= written;
    }
    tud_cdc_write_flush();
    sc_pico_bridge_serve_usb_wifi_and_watchdog();
  }
}

static void write_reply_header(uint8_t op, uint8_t tag, uint32_t length) {
  reply_head[SB_HEADER_MAGIC] = SB_MAGIC0;
  reply_head[SB_HEADER_KIND] = SB_REPLY;
  reply_head[SB_HEADER_OP] = op;
  reply_head[SB_HEADER_TAG] = tag;
  write_little_endian_u32(reply_head + SB_HEADER_LENGTH, length);
}

static void send_result(uint8_t op, uint8_t tag, uint8_t result) {
  write_reply_header(op, tag, SB_RESULT_REPLY);
  reply_head[SB_HEADER] = result;
  send_all_unless_host_gone(reply_head, SB_HEADER + SB_RESULT_REPLY);
}

static void answer_bootsel_then_reboot(uint8_t tag) {
  is_everything_written_sent = false;
  send_result(SB_OP_BOOTSEL, tag, SB_RESULT_OK);
  absolute_time_t until = make_timeout_time_ms(BOOTSEL_REPLY_SEND_MAX_MS);
  while(is_everything_written_sent == false &&
        tud_cdc_connected() &&
        time_reached(until) == false) {
    watchdog_update();
    tud_task();
  }
  reboot_to_bootsel();
}

static void answer_hello(uint8_t tag) {
  uint8_t* fields = reply_head + SB_HEADER;
  write_reply_header(SB_OP_HELLO, tag, SB_HELLO_REPLY);
  memset(fields, 0, SB_HELLO_REPLY);
  write_little_endian_u16(fields + SB_HELLO_VERSION, SB_VERSION);
  fields[SB_HELLO_OWN_ID] = OWN_ID;
  fields[SB_HELLO_CAPS] = CAPS_WITHOUT_RST_AND_ATN_DRIVERS;
  write_little_endian_u32(fields + SB_HELLO_MAX_DATA, SB_MAX_DATA);
  const char* name = SANCHO_PICO_NAME;
  uint32_t length = (uint32_t)strlen(name);
  if(length > NAME_MAX_CHARACTERS) length = NAME_MAX_CHARACTERS;
  memcpy(fields + SB_HELLO_TEXT, name, length);
  send_all_unless_host_gone(reply_head, SB_HEADER + SB_HELLO_REPLY);
}

static bool is_exec_request_valid(const uint8_t* fixed, uint32_t length) {
  uint8_t target = fixed[SB_EXEC_TARGET];
  uint8_t direction = fixed[SB_EXEC_DIR];
  uint8_t cdb_length = fixed[SB_EXEC_CDB_LENGTH];
  uint32_t data_length = read_little_endian_u32(fixed + SB_EXEC_DATA_LENGTH);
  if(target > SB_EXEC_TARGET_MAX || target == OWN_ID) return false;
  if(cdb_length < SB_EXEC_CDB_LENGTH_MIN) return false;
  if(cdb_length > SB_EXEC_CDB_LENGTH_MAX) return false;
  if(direction > SB_DIR_OUT) return false;
  if(data_length > SB_MAX_DATA) return false;
  uint32_t expected = SB_EXEC_REQUEST;
  if(direction == SB_DIR_OUT) expected += data_length;
  return length == expected;
}

static uint32_t count_trusted_data_in_bytes(const sc_pico_scsi_command* command,
                                            const sc_pico_scsi_result* run) {
  if(command->direction != SC_PICO_SCSI_DATA_IN) return 0;
  if(run->outcome == SC_PICO_SCSI_PARITY) return 0;
  return run->transferred_bytes;
}

static void answer_exec(uint8_t tag, uint32_t length,
                        uint8_t* data_one_way_per_command) {
  const uint8_t* fixed = request.head + SB_HEADER;
  uint8_t* fields = reply_head + SB_HEADER;
  if(length < SB_EXEC_REQUEST) {
    send_result(SB_OP_EXEC, tag, SB_RESULT_BAD_REQUEST);
    return;
  }
  memset(fields, 0, SB_EXEC_REPLY);
  fields[SB_EXEC_STATUS] = SC_PICO_SCSI_NO_BYTE;
  fields[SB_EXEC_LAST_MESSAGE] = SC_PICO_SCSI_NO_BYTE;
  if(is_exec_request_valid(fixed, length) == false) {
    fields[SB_EXEC_RESULT] = SB_RESULT_BAD_REQUEST;
    write_reply_header(SB_OP_EXEC, tag, SB_EXEC_REPLY);
    send_all_unless_host_gone(reply_head, SB_HEADER + SB_EXEC_REPLY);
    return;
  }

  uint8_t flags = fixed[SB_EXEC_FLAGS];
  sc_pico_scsi_command command;
  memset(&command, 0, sizeof command);
  command.target_id = fixed[SB_EXEC_TARGET];
  command.cdb_length = fixed[SB_EXEC_CDB_LENGTH];
  memcpy(command.cdb, fixed + SB_EXEC_CDB, command.cdb_length);
  uint8_t validated_direction = fixed[SB_EXEC_DIR];
  command.direction = (sc_pico_scsi_direction)validated_direction;
  command.data_in = data_one_way_per_command;
  command.data_out = data_one_way_per_command;
  command.data_length = read_little_endian_u32(fixed + SB_EXEC_DATA_LENGTH);
  command.check_parity = (flags & SB_FLAG_PARITY) != 0;
  command.autosense = (flags & SB_FLAG_AUTOSENSE) != 0;
  command.timeout_ms = read_little_endian_u32(fixed + SB_EXEC_TIMEOUT_MS);
  sc_pico_scsi_result run = sc_pico_scsi_run(&command);

  uint32_t data_back = count_trusted_data_in_bytes(&command, &run);
  fields[SB_EXEC_RESULT] = (uint8_t)run.outcome;
  fields[SB_EXEC_STATUS] = run.status;
  fields[SB_EXEC_SENSE_LENGTH] = run.sense_length;
  fields[SB_EXEC_LAST_MESSAGE] = run.last_message;
  write_little_endian_u32(fields + SB_EXEC_TRANSFERRED, run.transferred_bytes);
  write_little_endian_u32(fields + SB_EXEC_ELAPSED_US, run.elapsed_us);
  memcpy(fields + SB_EXEC_SENSE, run.sense, run.sense_length);
  write_reply_header(SB_OP_EXEC, tag, SB_EXEC_REPLY + data_back);
  send_all_unless_host_gone(reply_head, SB_HEADER + SB_EXEC_REPLY);
  send_all_unless_host_gone(data_one_way_per_command, data_back);
}

static void answer_log(uint8_t tag, uint8_t* log_text) {
  uint32_t length = sc_pico_log_read(log_text, SB_LOG_MAX);
  write_reply_header(SB_OP_LOG, tag, length);
  send_all_unless_host_gone(reply_head, SB_HEADER);
  send_all_unless_host_gone(log_text, length);
}

static void dispatch(uint8_t op, uint8_t tag, uint32_t length,
                     uint8_t* data_one_way_per_command) {
  switch(op) {
    case SB_OP_HELLO:
      answer_hello(tag);
      break;
    case SB_OP_EXEC:
      answer_exec(tag, length, data_one_way_per_command);
      break;
    case SB_OP_BUS_RESET:
      send_result(op, tag, SB_RESULT_UNSUPPORTED);
      break;
    case SB_OP_BOOTSEL:
      answer_bootsel_then_reboot(tag);
      break;
    case SB_OP_LOG:
      answer_log(tag, data_one_way_per_command);
      break;
    default:
      send_result(op, tag, SB_RESULT_BAD_REQUEST);
      break;
  }
}

static void gather_and_dispatch_one_request_into(
  uint8_t* data_one_way_per_command) {
  for(;;) {
    uint32_t available = tud_cdc_available();
    if(available == 0) return;

    if(request.bytes_to_discard > 0) {
      uint8_t sink[64];
      uint32_t count = request.bytes_to_discard < sizeof sink
                         ? request.bytes_to_discard
                         : sizeof sink;
      request.bytes_to_discard -= tud_cdc_read(sink, count);
      continue;
    }

    if(request.head_bytes < SB_HEADER) {
      uint32_t wanted = SB_HEADER - request.head_bytes;
      if(wanted > available) wanted = available;
      request.head_bytes +=
        tud_cdc_read(request.head + request.head_bytes, wanted);
      bool is_bad_magic = request.head_bytes > SB_HEADER_MAGIC &&
                          request.head[SB_HEADER_MAGIC] != SB_MAGIC0;
      bool is_bad_kind = request.head_bytes > SB_HEADER_KIND &&
                         request.head[SB_HEADER_KIND] != SB_REQUEST;
      if(is_bad_magic || is_bad_kind) {
        request.head_bytes--;
        memmove(request.head, request.head + 1, request.head_bytes);
        continue;
      }
      if(request.head_bytes < SB_HEADER) continue;
    }

    uint8_t op = request.head[SB_HEADER_OP];
    uint8_t tag = request.head[SB_HEADER_TAG];
    uint32_t length = read_little_endian_u32(request.head + SB_HEADER_LENGTH);
    if(length > REQUEST_MAX_BYTES) {
      reset_request();
      request.bytes_to_discard = length;
      send_result(op, tag, SB_RESULT_BAD_REQUEST);
      continue;
    }

    uint32_t payload_bytes =
      request.head_bytes - SB_HEADER + request.stored_data_bytes;
    if(payload_bytes < length) {
      uint32_t wanted = length - payload_bytes;
      uint8_t* into = NULL;
      if(request.head_bytes < sizeof request.head) {
        uint32_t room = sizeof request.head - request.head_bytes;
        if(wanted > room) wanted = room;
        into = request.head + request.head_bytes;
      } else {
        into = data_one_way_per_command + request.stored_data_bytes;
      }
      available = tud_cdc_available();
      if(wanted > available) wanted = available;
      uint32_t got = tud_cdc_read(into, wanted);
      if(request.head_bytes < sizeof request.head) {
        request.head_bytes += got;
      } else {
        request.stored_data_bytes += got;
      }
      payload_bytes += got;
      if(payload_bytes < length) continue;
    }

    reset_request();
    dispatch(op, tag, length, data_one_way_per_command);
    return;
  }
}

static void gather_and_dispatch_one_request(void) {
  uint8_t* data_one_way_per_command =
    sc_pico_buffer_claim(SC_PICO_BUFFER_BRIDGE_REQUEST);
  if(data_one_way_per_command == NULL) return;
  gather_and_dispatch_one_request_into(data_one_way_per_command);
  sc_pico_buffer_release(SC_PICO_BUFFER_BRIDGE_REQUEST);
}

static bool is_buffer_lent_so_requests_wait_in_usb(void) {
  return sc_pico_buffer_owner_of() != SC_PICO_BUFFER_FREE;
}

static void serve_while_bus_waits(void* context) {
  (void)context;
  sc_pico_bridge_serve_usb_wifi_and_watchdog();
}

void sc_pico_bridge_setup_as_initiator(void) {
  reset_request();
  bus_ops = sc_pico_scsi_bus_open(serve_while_bus_waits);
  sc_pico_scsi_init(bus_ops);
  sc_pico_log("bridge: %s, initiator ID %u, waiting for the host",
              SANCHO_PICO_NAME, (unsigned)OWN_ID);
}

void sc_pico_bridge_serve_next_request(void) {
  if(is_bootsel_requested) reboot_to_bootsel();
  if(is_buffer_lent_so_requests_wait_in_usb()) return;
  if(tud_mounted() && tud_cdc_connected()) {
    gather_and_dispatch_one_request();
    return;
  }
  reset_request();
}

const sc_pico_scsi_bus_ops* sc_pico_bridge_get_bus_ops(void) { return bus_ops; }

bool sc_pico_bridge_is_usb_host_connected(void) {
  return tud_mounted() && tud_cdc_connected();
}

uint8_t* sc_pico_bridge_lend_buffer_unless_a_usb_host_has_the_port(
  sc_pico_buffer_owner borrower) {
  if(sc_pico_bridge_is_usb_host_connected()) return NULL;
  return sc_pico_buffer_claim(borrower);
}
