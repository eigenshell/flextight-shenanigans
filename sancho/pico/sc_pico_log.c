/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "sc_pico_log.h"

#include <hardware/sync.h>
#include <pico/stdio.h>
#include <pico/stdio/driver.h>
#include <pico/time.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* The ring's bytes. A power of two, so a position's place in the ring
 * is position % LOG_RING_BYTES and the 32-bit counters may wrap. A boot
 * log is ~1 KiB; this keeps several minutes of Wi-Fi events. */
#define LOG_RING_BYTES 8192u
/* one sc_pico_log line at most, stamp and newline included */
#define LINE_MAX_BYTES 160
/* what a read starts with when text was lost */
#define LOST_MARKER "[log: older text lost]\n"

static char ring[LOG_RING_BYTES];
/* bytes ever written, and ever read: both only grow (and wrap) */
static uint32_t written_total = 0;
static uint32_t read_total = 0;
/* true once a read found text overwritten (the marker goes out next) */
static bool is_marker_due = false;

/* Adds length bytes of text to the ring, overwriting the oldest. With
 * interrupts off, so a line is never torn by another writer. */
static void append(const char* text, uint32_t length) {
  uint32_t saved = save_and_disable_interrupts();
  for(uint32_t i = 0; i < length; i++) {
    ring[written_total % LOG_RING_BYTES] = text[i];
    written_total++;
  }
  restore_interrupts(saved);
}

/* pico_stdio's output hook: printf text goes into the ring as it is */
static void write_stdio_chars(const char* text, int length) {
  if(length <= 0) return;
  /* safe: length is positive here */
  append(text, (uint32_t)length);
}

static stdio_driver_t log_driver = {
  .out_chars = write_stdio_chars,
#if PICO_STDIO_ENABLE_CRLF_SUPPORT
  /* "\n" stays "\n": the ring is read on Linux */
  .crlf_enabled = false,
#endif
};

void sc_pico_log_init(void) { stdio_set_driver_enabled(&log_driver, true); }

void sc_pico_log(const char* format, ...) {
  char line[LINE_MAX_BYTES];
  uint32_t now_ms = to_ms_since_boot(get_absolute_time());
  /* "[  12.345] ": seconds and milliseconds since boot */
  int stamp =
    snprintf(line, sizeof line, "[%4lu.%03lu] ",
             (unsigned long)(now_ms / 1000u), (unsigned long)(now_ms % 1000u));
  if(stamp < 0) return;
  va_list arguments;
  va_start(arguments, format);
  /* room for the text, keeping one byte for the newline */
  vsnprintf(line + stamp, sizeof line - 1 - (uint32_t)stamp, format, arguments);
  va_end(arguments);
  uint32_t length = (uint32_t)strlen(line);
  line[length] = '\n';
  append(line, length + 1);
}

uint32_t sc_pico_log_read(uint8_t* out, uint32_t capacity) {
  uint32_t saved = save_and_disable_interrupts();
  /* unsigned subtraction stays right when the counters wrap */
  uint32_t unread = written_total - read_total;
  if(unread > LOG_RING_BYTES) {
    /* the writer lapped the reader: skip to the oldest byte still kept */
    read_total = written_total - LOG_RING_BYTES;
    unread = LOG_RING_BYTES;
    is_marker_due = true;
  }
  uint32_t copied = 0;
  if(is_marker_due && capacity >= sizeof LOST_MARKER - 1) {
    memcpy(out, LOST_MARKER, sizeof LOST_MARKER - 1);
    copied = sizeof LOST_MARKER - 1;
    is_marker_due = false;
  }
  while(copied < capacity && unread > 0) {
    out[copied] = (uint8_t)ring[read_total % LOG_RING_BYTES];
    copied++;
    read_total++;
    unread--;
  }
  restore_interrupts(saved);
  return copied;
}
