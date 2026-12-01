/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef IO_SCSI_H
#define IO_SCSI_H

#include <stddef.h>
#include <stdint.h>

typedef int io_scanner_handle;
#define IO_NO_SCANNER (-1)

#define IO_TO_DEVICE 0x80
#define IO_FROM_DEVICE 0x40

typedef enum io_command_failure {
  IO_REJECTED_BY_OS = -1,
  IO_TIMED_OUT = -2,
  IO_COMPLETED_WITH_ERROR_STATUS = -3,
  IO_SHORT_REPLY_FOUND_BY_CALLER = -4
} io_command_failure;

typedef void io_failure_lines_function(void* caller_context,
                                       const char* newline_ended_lines);

extern io_scanner_handle g_io_open_scanner_or_none;

int32_t io_scsi_init(io_failure_lines_function* say, void* context);

uint32_t io_candidate_count(void);

io_scanner_handle io_open_candidate(
  uint32_t candidate_index, io_failure_lines_function* say_busy_or_unusable,
  void* context);
void io_close_scanner(io_scanner_handle device);

typedef int32_t io_bytes_transferred_or_command_failure;

io_bytes_transferred_or_command_failure io_send_command(
  const uint8_t* cdb, int32_t cdb_length, uint8_t direction_or_zero_for_no_data,
  uint8_t* data, uint32_t data_length_bytes, uint32_t timeout_ms);
io_bytes_transferred_or_command_failure io_send_command_to_candidate(
  io_scanner_handle candidate_device, const uint8_t* cdb, int32_t cdb_length,
  uint8_t direction_or_zero_for_no_data, uint8_t* data,
  uint32_t data_length_bytes, uint32_t timeout_ms);
const char* io_describe_last_failure(int32_t negative_io_command_failure);

typedef struct io_read_queue io_read_queue;
typedef enum io_read_result {
  IO_READ_FULL = 0,
  IO_READ_UNDERRUN = 1,
  IO_READ_TIMEOUT = -2,
  IO_READ_ERROR = -3
} io_read_result;
io_read_queue* io_read_queue_open(int32_t commands_in_flight,
                                  const uint8_t read_cdb[10],
                                  uint16_t block_length_bytes,
                                  uint32_t timeout_ms,
                                  io_failure_lines_function* say_every_failure,
                                  void* context);
uint8_t* io_read_queue_buffer(io_read_queue* queue,
                              int32_t sequence_modulo_depth);
int32_t io_read_queue_issue(io_read_queue* queue, int32_t sequence_modulo_depth,
                            long sequence_number);
io_read_result io_read_queue_wait(io_read_queue* queue,
                                  int32_t sequence_modulo_depth,
                                  long sequence_number, uint32_t timeout_ms,
                                  uint32_t* received_bytes_no_line_on_underrun);
void io_read_queue_close(io_read_queue* queue, int32_t drain_in_flight_first);

int32_t io_reset_bus_if_scanner_alone(io_failure_lines_function* say,
                                      void* context);

uint32_t io_monotonic_ms(void);
void io_sleep_ms(uint32_t ms);

#endif
