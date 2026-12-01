/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "sc_pico_log.h"

#include <hardware/sync.h>
#include <hardware/sync/spin_lock.h>
#include <pico/stdio.h>
#include <pico/stdio/driver.h>
#include <pico/time.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define LOG_RING_BYTES 8192u
#define LOG_LINE_MAX_BYTES 160
#define LOST_TEXT_MARKER "[log: older text lost]\n"
#define IS_POWER_OF_TWO(value) (((value) & ((value) - 1)) == 0)

_Static_assert(IS_POWER_OF_TWO(LOG_RING_BYTES),
               "a ring index stays right when the 32-bit counters wrap");

static char ring[LOG_RING_BYTES];
static uint32_t bytes_ever_written = 0;
static uint32_t bytes_ever_read = 0;
static bool is_lost_text_marker_due = false;
static spin_lock_t* ring_lock = NULL;

static uint32_t ring_index_of(uint32_t position) {
  return position % LOG_RING_BYTES;
}

static uint32_t take_ring(void) {
  if(ring_lock == NULL) return save_and_disable_interrupts();
  return spin_lock_blocking(ring_lock);
}

static void give_ring(uint32_t saved) {
  if(ring_lock == NULL) {
    restore_interrupts(saved);
    return;
  }
  spin_unlock(ring_lock, saved);
}

static void append(const char* text, uint32_t length) {
  uint32_t saved = take_ring();
  for(uint32_t i = 0; i < length; i++) {
    ring[ring_index_of(bytes_ever_written)] = text[i];
    bytes_ever_written++;
  }
  give_ring(saved);
}

static void write_stdio_chars(const char* text, int length) {
  if(length <= 0) return;
  append(text, (uint32_t)length);
}

static stdio_driver_t log_driver = {
  .out_chars = write_stdio_chars,
#if PICO_STDIO_ENABLE_CRLF_SUPPORT
  .crlf_enabled = false,
#endif
};

void sc_pico_log_init(void) {
  ring_lock = spin_lock_instance((uint)spin_lock_claim_unused(true));
  stdio_set_driver_enabled(&log_driver, true);
}

void sc_pico_log(const char* format, ...) {
  char line[LOG_LINE_MAX_BYTES];
  uint32_t now_ms = to_ms_since_boot(get_absolute_time());
  int stamp =
    snprintf(line, sizeof line, "[%4lu.%03lu] ",
             (unsigned long)(now_ms / 1000u), (unsigned long)(now_ms % 1000u));
  if(stamp < 0) return;
  va_list arguments;
  va_start(arguments, format);
  size_t room_before_newline_bytes = sizeof line - 1 - (uint32_t)stamp;
  vsnprintf(line + stamp, room_before_newline_bytes, format, arguments);
  va_end(arguments);
  uint32_t length = (uint32_t)strlen(line);
  line[length] = '\n';
  append(line, length + 1);
}

uint32_t sc_pico_log_read(uint8_t* out, uint32_t capacity) {
  uint32_t saved = take_ring();
  uint32_t unread = bytes_ever_written - bytes_ever_read;
  bool has_writer_lapped_reader = unread > LOG_RING_BYTES;
  if(has_writer_lapped_reader) {
    bytes_ever_read = bytes_ever_written - LOG_RING_BYTES;
    unread = LOG_RING_BYTES;
    is_lost_text_marker_due = true;
  }
  uint32_t copied = 0;
  if(is_lost_text_marker_due && capacity >= sizeof LOST_TEXT_MARKER - 1) {
    memcpy(out, LOST_TEXT_MARKER, sizeof LOST_TEXT_MARKER - 1);
    copied = sizeof LOST_TEXT_MARKER - 1;
    is_lost_text_marker_due = false;
  }
  while(copied < capacity && unread > 0) {
    out[copied] = (uint8_t)ring[ring_index_of(bytes_ever_read)];
    copied++;
    bytes_ever_read++;
    unread--;
  }
  give_ring(saved);
  return copied;
}
