/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include "io_scsi.h"
#include "io_scsi_pico.h"
#include "sc_pico_bus_diary.h"
#include "sc_pico_scsi.h"

#define EMULATOR_SOCKET_VARIABLE "FTIO_EMU_SOCKET"
#define OPERATION_LINES 5
#define OPERATION_DRIVE 6
#define DATA_RELEASED 0xffffffffu
#define FIRST_READ_STEP_NS 500u
#define LONGEST_READ_STEP_NS 64000u
#define REPLY_BYTES 8
#define BOOT_CHECK_TEXT_BYTES 256

static pthread_mutex_t g_one_exchange_at_a_time = PTHREAD_MUTEX_INITIALIZER;
static int g_socket = -1;
static uint32_t g_now_us;
static uint32_t g_data = DATA_RELEASED;
static uint32_t g_control;
static uint32_t g_last_lines;
static uint32_t g_read_step_ns = FIRST_READ_STEP_NS;
static sc_pico_scsi_bus_ops g_ops;

static void put_le32(uint8_t* at, uint32_t value) {
  for(uint32_t index = 0; index < 4; index++)
    at[index] = (uint8_t)(value >> (8 * index));
}

static uint32_t get_le32(const uint8_t* at) {
  return (uint32_t)at[0] |
         ((uint32_t)at[1] << 8) |
         ((uint32_t)at[2] << 16) |
         ((uint32_t)at[3] << 24);
}

static bool exchange(const uint8_t* request, size_t length) {
  uint8_t reply[REPLY_BYTES];
  size_t got = 0;
  if(g_socket < 0 ||
     send(g_socket, request, length, MSG_NOSIGNAL) != (ssize_t)length)
    return false;
  while(got < sizeof reply) {
    ssize_t received = recv(g_socket, reply + got, sizeof reply - got, 0);
    if(received < 0 && errno == EINTR) continue;
    if(received <= 0) return false;
    got += (size_t)received;
  }
  g_last_lines = get_le32(reply);
  g_now_us = get_le32(reply + 4);
  return true;
}

static uint32_t advance_and_look(uint32_t advance_ns) {
  uint8_t request[5] = {OPERATION_LINES};
  put_le32(request + 1, advance_ns);
  pthread_mutex_lock(&g_one_exchange_at_a_time);
  if(exchange(request, sizeof request) == false) g_now_us += advance_ns / 1000u;
  uint32_t lines = g_last_lines;
  pthread_mutex_unlock(&g_one_exchange_at_a_time);
  return lines;
}

static void send_drive(void) {
  uint8_t request[9] = {OPERATION_DRIVE};
  put_le32(request + 1, g_data);
  put_le32(request + 5, g_control);
  pthread_mutex_lock(&g_one_exchange_at_a_time);
  exchange(request, sizeof request);
  pthread_mutex_unlock(&g_one_exchange_at_a_time);
  g_read_step_ns = FIRST_READ_STEP_NS;
}

static uint32_t read_asserted_lines(void* context) {
  (void)context;
  uint32_t before = g_last_lines;
  uint32_t lines = advance_and_look(g_read_step_ns);
  if(lines != before) {
    g_read_step_ns = FIRST_READ_STEP_NS;
  } else if(g_read_step_ns < LONGEST_READ_STEP_NS) {
    g_read_step_ns *= 2;
  }
  return lines;
}

static void drive_data(void* context, uint32_t lines) {
  (void)context;
  g_data = lines & (SC_PICO_SCSI_LINE_DATA | SC_PICO_SCSI_LINE_PARITY);
  send_drive();
}

static void release_data(void* context) {
  (void)context;
  g_data = DATA_RELEASED;
  send_drive();
}

static void drive_control(void* context, uint32_t lines) {
  (void)context;
  g_control = lines & (SC_PICO_SCSI_LINE_SEL | SC_PICO_SCSI_LINE_ACK);
  send_drive();
}

static uint32_t now_us(void* context) {
  (void)context;
  return g_now_us;
}

static void delay_ns(void* context, uint32_t delay) {
  (void)context;
  advance_and_look(delay);
}

static bool connect_to_the_emulator(const char* path) {
  struct sockaddr_un address;
  memset(&address, 0, sizeof address);
  address.sun_family = AF_UNIX;
  if(strlen(path) >= sizeof address.sun_path) return false;
  strcpy(address.sun_path, path);
  g_socket = socket(AF_UNIX, SOCK_STREAM, 0);
  if(g_socket < 0) return false;
  if(connect(g_socket, (const struct sockaddr*)&address, sizeof address) == 0)
    return true;
  close(g_socket);
  g_socket = -1;
  return false;
}

int32_t io_scsi_init(io_failure_lines_function* say, void* context) {
  const char* path = getenv(EMULATOR_SOCKET_VARIABLE);
  char line[BOOT_CHECK_TEXT_BYTES + 64];
  if(path == NULL || connect_to_the_emulator(path) == false) {
    snprintf(line, sizeof line, "no emulated scanner bus at %s=%s\n",
             EMULATOR_SOCKET_VARIABLE, path == NULL ? "(unset)" : path);
    if(say != NULL) say(context, line);
    return -1;
  }
  g_ops.read_asserted_lines = read_asserted_lines;
  g_ops.drive_data = drive_data;
  g_ops.release_data = release_data;
  g_ops.drive_control = drive_control;
  g_ops.now_us = now_us;
  g_ops.delay_ns = delay_ns;
  advance_and_look(0);
  sc_pico_scsi_init(&g_ops);
  io_scsi_pico_start(&g_ops);
  sc_pico_scsi_drain at_boot = sc_pico_scsi_drain_an_orphaned_transfer();
  char text[BOOT_CHECK_TEXT_BYTES];
  sc_pico_diary_write_drain_text(&at_boot, text, sizeof text);
  snprintf(line, sizeof line, "scsi: boot check: %s\n", text);
  if(say != NULL) say(context, line);
  return 0;
}

int32_t io_reset_bus_if_scanner_alone(io_scanner_handle scanner,
                                      io_failure_lines_function* say,
                                      void* context) {
  (void)scanner;
  if(say != NULL)
    say(context, "no bus reset: the Pico's bus has no RST line\n");
  return -1;
}
