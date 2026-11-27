/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "sc_pico_bridge.h"

#include <hardware/watchdog.h>
#include <pico/bootrom.h>
#include <pico/time.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "sancho_bridge_wire.h"
#include "sc_pico_log.h"
#include "sc_pico_scsi.h"
#include "sc_pico_wifi.h"
#include "sc_version.h"
#include "tusb.h"

/* the board's own ID on the bus */
#define OWN_ID SC_PICO_SCSI_OWN_ID
/* the HELLO text's longest name, its closing NUL left out */
#define NAME_MAX_CHARACTERS (SB_HELLO_TEXT_LENGTH - 1)
/* lwIP and the CYW43 driver are polled at most this often while the
 * bridge waits (each poll may run timers and servers) */
#define NETWORK_POLL_INTERVAL_US 2000
/* BOOTSEL: the reply and USB's status stage get this long to go out */
#define BOOTSEL_FLUSH_MS 100
/* a request at its longest: EXEC's fixed part and a full data phase */
#define REQUEST_MAX (SB_EXEC_REQUEST + SB_MAX_DATA)

/* HELLO's name: "sancho-pico <version>", the version stamped from git
 * at build time (sc_version.h, the update manifest's) */
#define SANCHO_PICO_NAME "sancho-pico " SC_VERSION

/* The request being gathered. Its first SB_EXEC_REQUEST payload bytes
 * (EXEC's fixed part) go to head, the rest (data-out) to data. */
typedef struct request_state {
  /* the 8-byte header, then EXEC's fixed part */
  uint8_t head[SB_HEADER + SB_EXEC_REQUEST];
  /* bytes of head filled */
  uint32_t head_bytes;
  /* payload bytes stored in data */
  uint32_t data_bytes;
  /* payload bytes still to drop (a request too long to hold) */
  uint32_t discard_bytes;
} request_state;

static request_state request;
/* The one data buffer: a command moves data one way only, so it holds
 * either the request's data-out or the reply's data-in (or a LOG
 * reply's text). Word aligned for the bus code. */
static uint8_t data[SB_MAX_DATA] __attribute__((aligned(4)));
/* a reply's header and EXEC's fixed part */
static uint8_t reply_head[SB_HEADER + SB_EXEC_REPLY];
/* set by the 1200-baud touch (inside tud_task) */
static volatile bool is_bootsel_requested = false;
/* counts DTR drops: each one ends a host's session */
static volatile uint32_t session = 0;
/* the last network poll (time_us_32) */
static uint32_t network_polled_us = 0;
/* the bus ops opened at setup */
static const sc_pico_scsi_bus_ops* bus_ops = NULL;
/* data is lent out (sc_pico_bridge_lend_buffer): no request is served */
static bool is_data_lent = false;
/* a request is being served: data may be in use */
static bool is_serving = false;

static uint32_t read_u32(const uint8_t* bytes) {
  /* little-endian: byte 0 is the lowest; shift each byte up into place */
  return (uint32_t)bytes[0] |
         ((uint32_t)bytes[1] << 8) |
         ((uint32_t)bytes[2] << 16) |
         ((uint32_t)bytes[3] << 24);
}

static void write_u32(uint8_t* bytes, uint32_t value) {
  bytes[0] = (uint8_t)value;
  bytes[1] = (uint8_t)(value >> 8);
  bytes[2] = (uint8_t)(value >> 16);
  bytes[3] = (uint8_t)(value >> 24);
}

static void write_u16(uint8_t* bytes, uint16_t value) {
  bytes[0] = (uint8_t)value;
  bytes[1] = (uint8_t)(value >> 8);
}

static void reset_request(void) {
  request.head_bytes = 0;
  request.data_bytes = 0;
  request.discard_bytes = 0;
}

/* ---- USB ------------------------------------------------------------ */

/* TinyUSB: the host set a line coding. 1200 baud means "reboot into the
 * bootloader" (the Arduino/Pico convention), so a new UF2 can go on
 * without anyone pressing BOOTSEL. */
void tud_cdc_line_coding_cb(uint8_t interface,
                            const cdc_line_coding_t* coding) {
  (void)interface;
  if(coding->bit_rate == 1200) is_bootsel_requested = true;
}

/* TinyUSB: DTR/RTS changed. Linux drops DTR when the last program
 * closes the port: whatever that program still had queued here is
 * nobody's now, so it must not reach the scanner. Runs inside
 * tud_task(), never while the parser runs, so its state may be reset
 * here; doing it now (not in the loop) keeps a quick reopen's first
 * requests. */
void tud_cdc_line_state_cb(uint8_t interface, bool dtr, bool rts) {
  (void)interface;
  (void)rts;
  if(dtr) return;
  session++;
  tud_cdc_read_flush();
  tud_cdc_write_clear();
  reset_request();
}

void sc_pico_bridge_serve_background(void) {
  watchdog_update();
  tud_task();
  uint32_t now_us = time_us_32();
  if(now_us - network_polled_us >= NETWORK_POLL_INTERVAL_US) {
    network_polled_us = now_us;
    sc_pico_wifi_poll_network();
  }
}

static void reboot_to_bootsel(void) {
  sc_pico_log("bridge: rebooting into the USB bootloader");
  absolute_time_t until = make_timeout_time_ms(BOOTSEL_FLUSH_MS);
  /* let the last reply and USB's status stage out */
  while(time_reached(until) == false) {
    watchdog_update();
    tud_task();
  }
  reset_usb_boot(0, 0);
}

/* All of bytes go out, however long the host takes to read them (a
 * stopped host is still this reply's reader). A host that is gone
 * (unplugged, or the port closed, even if reopened since) loses the
 * rest. */
static void send_all(const uint8_t* bytes, uint32_t length) {
  uint32_t started_session = session;
  while(length > 0 &&
        tud_mounted() &&
        tud_cdc_connected() &&
        started_session == session) {
    uint32_t room = tud_cdc_write_available();
    if(room > 0) {
      uint32_t written = tud_cdc_write(bytes, length < room ? length : room);
      bytes += written;
      length -= written;
    }
    tud_cdc_write_flush();
    sc_pico_bridge_serve_background();
  }
}

static void write_reply_header(uint8_t op, uint8_t tag, uint32_t length) {
  reply_head[0] = SB_MAGIC0;
  reply_head[1] = SB_REPLY;
  reply_head[2] = op;
  reply_head[3] = tag;
  write_u32(reply_head + 4, length);
}

/* a one-byte reply: SB_RESULT_* */
static void send_result(uint8_t op, uint8_t tag, uint8_t result) {
  write_reply_header(op, tag, 1);
  reply_head[SB_HEADER] = result;
  send_all(reply_head, SB_HEADER + 1);
}

/* ---- the ops -------------------------------------------------------- */

static void answer_hello(uint8_t tag) {
  uint8_t* fields = reply_head + SB_HEADER;
  write_reply_header(SB_OP_HELLO, tag, SB_HELLO_REPLY);
  memset(fields, 0, SB_HELLO_REPLY);
  write_u16(fields + SB_HELLO_VERSION, SB_VERSION);
  fields[SB_HELLO_OWN_ID] = OWN_ID;
  /* no RST, no ATN driver on this board */
  fields[SB_HELLO_CAPS] = 0;
  write_u32(fields + SB_HELLO_MAX_DATA, SB_MAX_DATA);
  /* the name, cut to the field with its NUL kept */
  const char* name = SANCHO_PICO_NAME;
  uint32_t length = (uint32_t)strlen(name);
  if(length > NAME_MAX_CHARACTERS) length = NAME_MAX_CHARACTERS;
  memcpy(fields + SB_HELLO_TEXT, name, length);
  send_all(reply_head, SB_HEADER + SB_HELLO_REPLY);
}

/* The request's fields, checked: true when the wire allows them. */
static bool is_exec_request_valid(const uint8_t* fixed, uint32_t length) {
  uint8_t target = fixed[SB_EXEC_TARGET];
  uint8_t direction = fixed[SB_EXEC_DIR];
  uint8_t cdb_length = fixed[SB_EXEC_CDB_LENGTH];
  uint32_t data_length = read_u32(fixed + SB_EXEC_DATA_LENGTH);
  if(target > 7 || target == OWN_ID) return false;
  if(cdb_length < 6 || cdb_length > 16) return false;
  if(direction > SB_DIR_OUT) return false;
  if(data_length > SB_MAX_DATA) return false;
  /* data-out comes with the request; nothing else may */
  uint32_t expected = SB_EXEC_REQUEST;
  if(direction == SB_DIR_OUT) expected += data_length;
  return length == expected;
}

static void answer_exec(uint8_t tag, uint32_t length) {
  const uint8_t* fixed = request.head + SB_HEADER;
  uint8_t* fields = reply_head + SB_HEADER;
  if(length < SB_EXEC_REQUEST) {
    send_result(SB_OP_EXEC, tag, SB_RESULT_BAD_REQUEST);
    return;
  }
  memset(fields, 0, SB_EXEC_REPLY);
  fields[SB_EXEC_STATUS] = 0xff;
  fields[SB_EXEC_LAST_MESSAGE] = 0xff;
  if(is_exec_request_valid(fixed, length) == false) {
    fields[SB_EXEC_RESULT] = SB_RESULT_BAD_REQUEST;
    write_reply_header(SB_OP_EXEC, tag, SB_EXEC_REPLY);
    send_all(reply_head, SB_HEADER + SB_EXEC_REPLY);
    return;
  }

  /* The wire's fields, as the initiator takes them. The direction and
   * outcome numbers are the wire's own (sc_pico_scsi.h). The one data
   * buffer holds the request's data-out, or receives the data-in. */
  uint8_t flags = fixed[SB_EXEC_FLAGS];
  sc_pico_scsi_command command;
  memset(&command, 0, sizeof command);
  command.target_id = fixed[SB_EXEC_TARGET];
  command.cdb_length = fixed[SB_EXEC_CDB_LENGTH];
  memcpy(command.cdb, fixed + SB_EXEC_CDB, command.cdb_length);
  /* safe: is_exec_request_valid kept the direction to 0..2 */
  command.direction = (sc_pico_scsi_direction)fixed[SB_EXEC_DIR];
  command.data_in = data;
  command.data_out = data;
  command.data_length = read_u32(fixed + SB_EXEC_DATA_LENGTH);
  command.check_parity = (flags & SB_FLAG_PARITY) != 0;
  command.autosense = (flags & SB_FLAG_AUTOSENSE) != 0;
  command.timeout_ms = read_u32(fixed + SB_EXEC_TIMEOUT_MS);
  sc_pico_scsi_result run = sc_pico_scsi_run(&command);

  /* data-in goes back unless parity failed (then it is not to be
   * trusted) */
  uint32_t data_back = 0;
  if(command.direction == SC_PICO_SCSI_DATA_IN &&
     run.outcome != SC_PICO_SCSI_PARITY)
    data_back = run.transferred;
  /* safe: the outcome numbers are SB_RESULT_*'s, all below 8 */
  fields[SB_EXEC_RESULT] = (uint8_t)run.outcome;
  fields[SB_EXEC_STATUS] = run.status;
  fields[SB_EXEC_SENSE_LENGTH] = run.sense_length;
  fields[SB_EXEC_LAST_MESSAGE] = run.last_message;
  write_u32(fields + SB_EXEC_TRANSFERRED, run.transferred);
  write_u32(fields + SB_EXEC_ELAPSED_US, run.elapsed_us);
  memcpy(fields + SB_EXEC_SENSE, run.sense, run.sense_length);
  write_reply_header(SB_OP_EXEC, tag, SB_EXEC_REPLY + data_back);
  send_all(reply_head, SB_HEADER + SB_EXEC_REPLY);
  send_all(data, data_back);
}

static void answer_log(uint8_t tag) {
  /* the data buffer is free between commands */
  uint32_t length = sc_pico_log_read(data, SB_LOG_MAX);
  write_reply_header(SB_OP_LOG, tag, length);
  send_all(reply_head, SB_HEADER);
  send_all(data, length);
}

static void dispatch(uint8_t op, uint8_t tag, uint32_t length) {
  switch(op) {
    case SB_OP_HELLO:
      answer_hello(tag);
      break;
    case SB_OP_EXEC:
      answer_exec(tag, length);
      break;
    case SB_OP_BUS_RESET:
      send_result(op, tag, SB_RESULT_UNSUPPORTED);
      break;
    case SB_OP_BOOTSEL:
      send_result(op, tag, SB_RESULT_OK);
      reboot_to_bootsel();
      break;
    case SB_OP_LOG:
      answer_log(tag);
      break;
    default:
      send_result(op, tag, SB_RESULT_BAD_REQUEST);
      break;
  }
}

/* ---- the request parser --------------------------------------------- */

/* Gathers one request from the CDC FIFO; dispatches it once complete.
 * Bytes that do not start a header are skipped one at a time, so a
 * host that starts mid-stream finds the next frame. */
static void receive(void) {
  for(;;) {
    uint32_t available = tud_cdc_available();
    if(available == 0) return;

    if(request.discard_bytes > 0) {
      uint8_t sink[64];
      uint32_t count = request.discard_bytes < sizeof sink
                         ? request.discard_bytes
                         : sizeof sink;
      request.discard_bytes -= tud_cdc_read(sink, count);
      continue;
    }

    if(request.head_bytes < SB_HEADER) {
      uint32_t wanted = SB_HEADER - request.head_bytes;
      if(wanted > available) wanted = available;
      request.head_bytes +=
        tud_cdc_read(request.head + request.head_bytes, wanted);
      /* not a frame's start: drop the first byte, look again */
      bool is_bad_magic =
        request.head_bytes >= 1 && request.head[0] != SB_MAGIC0;
      bool is_bad_kind =
        request.head_bytes >= 2 && request.head[1] != SB_REQUEST;
      if(is_bad_magic || is_bad_kind) {
        request.head_bytes--;
        memmove(request.head, request.head + 1, request.head_bytes);
        continue;
      }
      if(request.head_bytes < SB_HEADER) continue;
    }

    uint8_t op = request.head[2];
    uint8_t tag = request.head[3];
    uint32_t length = read_u32(request.head + 4);
    if(length > REQUEST_MAX) {
      /* too big to hold: drop its payload, refuse it by tag */
      reset_request();
      request.discard_bytes = length;
      send_result(op, tag, SB_RESULT_BAD_REQUEST);
      continue;
    }

    uint32_t payload_bytes =
      request.head_bytes - SB_HEADER + request.data_bytes;
    if(payload_bytes < length) {
      uint32_t wanted = length - payload_bytes;
      uint8_t* into = NULL;
      if(request.head_bytes < sizeof request.head) {
        /* EXEC's fixed part first */
        uint32_t room = sizeof request.head - request.head_bytes;
        if(wanted > room) wanted = room;
        into = request.head + request.head_bytes;
      } else {
        into = data + request.data_bytes;
      }
      available = tud_cdc_available();
      if(wanted > available) wanted = available;
      uint32_t got = tud_cdc_read(into, wanted);
      if(request.head_bytes < sizeof request.head) {
        request.head_bytes += got;
      } else {
        request.data_bytes += got;
      }
      payload_bytes += got;
      if(payload_bytes < length) continue;
    }

    reset_request();
    /* the network runs while a command waits; the microcode step must
     * not borrow data meanwhile, even if the host lets go of the port */
    is_serving = true;
    dispatch(op, tag, length);
    is_serving = false;
    /* one request per pass of the main loop */
    return;
  }
}

/* ---- the public functions ------------------------------------------- */

/* the initiator's idle hook: it waits for the target */
static void serve_while_bus_waits(void* context) {
  (void)context;
  sc_pico_bridge_serve_background();
}

void sc_pico_bridge_setup(void) {
  reset_request();
  bus_ops = sc_pico_scsi_bus_open(serve_while_bus_waits);
  sc_pico_scsi_init(bus_ops);
  sc_pico_log("bridge: %s, initiator ID %u, waiting for the host",
              SANCHO_PICO_NAME, (unsigned)OWN_ID);
}

void sc_pico_bridge_poll(void) {
  if(is_bootsel_requested) reboot_to_bootsel();
  /* the microcode step has data: requests wait in USB's buffers */
  if(is_data_lent) return;
  if(tud_mounted() && tud_cdc_connected()) {
    receive();
    return;
  }
  /* No host (unplugged, or the port closed): the next one starts with a
   * clean parser. */
  reset_request();
}

const sc_pico_scsi_bus_ops* sc_pico_bridge_get_bus(void) { return bus_ops; }

bool sc_pico_bridge_is_host_connected(void) {
  return tud_mounted() && tud_cdc_connected();
}

uint8_t* sc_pico_bridge_lend_buffer(void) {
  if(is_data_lent || is_serving) return NULL;
  if(sc_pico_bridge_is_host_connected()) return NULL;
  is_data_lent = true;
  return data;
}

void sc_pico_bridge_return_buffer(void) { is_data_lent = false; }
