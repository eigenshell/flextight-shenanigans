/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <sys/un.h>
#include <unistd.h>

#include "ft_endian.h"
#include "io_host.h"
#include "io_scsi.h"

#define EMULATOR_SOCKET_VARIABLE "FTIO_EMU_SOCKET"
#define OPERATION_COMMAND 1
#define OPERATION_NOW_MS 2
#define OPERATION_SLEEP_MS 3
#define OPERATION_BUS_RESET 4
#define LITTLE_ENDIAN32_BYTES 4
#define OPERATION_BYTES 1
#define CDB_LENGTH_BYTES 1
#define DIRECTION_BYTES 1
#define STATUS_BYTES 1
#define LONGEST_CDB_ONE_LENGTH_BYTE_CARRIES 255
#define COMMAND_REQUEST_HEADER_BYTES     \
  (OPERATION_BYTES +                     \
   CDB_LENGTH_BYTES +                    \
   LONGEST_CDB_ONE_LENGTH_BYTE_CARRIES + \
   DIRECTION_BYTES +                     \
   LITTLE_ENDIAN32_BYTES)
#define COMMAND_REPLY_STATUS_OFFSET LITTLE_ENDIAN32_BYTES
#define COMMAND_REPLY_DATA_BYTES_OFFSET \
  (COMMAND_REPLY_STATUS_OFFSET + STATUS_BYTES)
#define COMMAND_REPLY_HEADER_BYTES \
  (COMMAND_REPLY_DATA_BYTES_OFFSET + LITTLE_ENDIAN32_BYTES)
#define ANSWERED_BYTES 1
#define NO_STATUS_ARRIVED 0xff
#define THE_ONLY_CANDIDATE_INDEX 0
#define THE_EMULATED_SCANNER 0
#define FAILURE_LINE_BYTES (IO_PATH_MAX + 256)
#define SET_WINDOW_OPCODE 0x24
#define WRITE_BUFFER_OPCODE 0x3b
#define TEN_BYTE_CDB_LENGTH 10
#define DATA_OUT_COUNT_BE24_FIRST_BYTE 6
#define ZERO_PADDING_CHUNK_BYTES 4096

typedef enum {
  EMULATOR_NOT_CONNECTED_YET,
  EMULATOR_CONNECTED,
  EMULATOR_CONNECTION_LOST
} emulator_connection;

static const char* g_only_device_path_or_null;
static pthread_mutex_t g_one_exchange_at_a_time = PTHREAD_MUTEX_INITIALIZER;
static emulator_connection g_connection = EMULATOR_NOT_CONNECTED_YET;
static int g_emulator_socket = -1;
static int g_last_errno;
static uint8_t g_last_failed_status = NO_STATUS_ARRIVED;
static uint32_t g_virtual_now_ms_last_known;

static void tell(io_failure_lines_function* say, void* context,
                 const char* format, ...) {
  char text[FAILURE_LINE_BYTES];
  va_list arguments;
  if(say == NULL) return;
  va_start(arguments, format);
  vsnprintf(text, sizeof text, format, arguments);
  va_end(arguments);
  say(context, text);
}

static const char* socket_path_or_null(void) {
  if(g_only_device_path_or_null != NULL) return g_only_device_path_or_null;
  return getenv(EMULATOR_SOCKET_VARIABLE);
}

static void lose_the_connection(int reason_errno) {
  g_last_errno = reason_errno;
  if(g_emulator_socket >= 0) close(g_emulator_socket);
  g_emulator_socket = -1;
  g_connection = EMULATOR_CONNECTION_LOST;
}

static bool connect_with_the_lock_held(void) {
  if(g_connection != EMULATOR_NOT_CONNECTED_YET)
    return g_connection == EMULATOR_CONNECTED;
  const char* path = socket_path_or_null();
  struct sockaddr_un address;
  memset(&address, 0, sizeof address);
  address.sun_family = AF_UNIX;
  if(path == NULL || strlen(path) >= sizeof address.sun_path) {
    g_last_errno = ENAMETOOLONG;
    return false;
  }
  strcpy(address.sun_path, path);
  int connecting_socket = socket(AF_UNIX, SOCK_STREAM, 0);
  if(connecting_socket < 0) {
    g_last_errno = errno;
    return false;
  }
  if(connect(connecting_socket, (const struct sockaddr*)&address,
             sizeof address) != 0) {
    g_last_errno = errno;
    close(connecting_socket);
    return false;
  }
  g_emulator_socket = connecting_socket;
  g_connection = EMULATOR_CONNECTED;
  return true;
}

static bool write_all(const uint8_t* bytes, uint32_t length_bytes) {
  uint32_t written_bytes = 0;
  while(written_bytes < length_bytes) {
    ssize_t sent = send(g_emulator_socket, bytes + written_bytes,
                        length_bytes - written_bytes, MSG_NOSIGNAL);
    if(sent < 0 && errno == EINTR) continue;
    if(sent <= 0) {
      lose_the_connection(sent < 0 ? errno : EPIPE);
      return false;
    }
    written_bytes += (uint32_t)sent;
  }
  return true;
}

static bool read_all(uint8_t* bytes, uint32_t length_bytes) {
  uint32_t read_bytes = 0;
  while(read_bytes < length_bytes) {
    ssize_t received =
      recv(g_emulator_socket, bytes + read_bytes, length_bytes - read_bytes, 0);
    if(received < 0 && errno == EINTR) continue;
    if(received <= 0) {
      lose_the_connection(received < 0 ? errno : ECONNRESET);
      return false;
    }
    read_bytes += (uint32_t)received;
  }
  return true;
}

static bool exchange_operation_with_the_lock_held(const uint8_t* request,
                                                  uint32_t request_bytes,
                                                  uint8_t* reply,
                                                  uint32_t reply_bytes) {
  if(connect_with_the_lock_held() == false) return false;
  if(write_all(request, request_bytes) == false) return false;
  return read_all(reply, reply_bytes);
}

static int32_t int32_from_twos_complement(uint32_t bits) {
  if(bits <= INT32_MAX) return (int32_t)bits;
  return -(int32_t)(UINT32_MAX - bits) - 1;
}

static int32_t command_reply_with_the_lock_held(uint8_t direction,
                                                uint8_t* data,
                                                uint32_t data_length_bytes) {
  uint8_t reply[COMMAND_REPLY_HEADER_BYTES];
  if(read_all(reply, sizeof reply) == false) return IO_REJECTED_BY_OS;
  int32_t result = int32_from_twos_complement(ft_read_little_endian32(reply));
  uint32_t data_bytes =
    ft_read_little_endian32(reply + COMMAND_REPLY_DATA_BYTES_OFFSET);
  bool is_more_than_asked_for = data_bytes > data_length_bytes ||
                                (data_bytes > 0 && direction != IO_FROM_DEVICE);
  if(is_more_than_asked_for) {
    lose_the_connection(EPROTO);
    return IO_REJECTED_BY_OS;
  }
  if(read_all(data, data_bytes) == false) return IO_REJECTED_BY_OS;
  if(result < 0) g_last_failed_status = reply[COMMAND_REPLY_STATUS_OFFSET];
  return result;
}

static uint32_t get_data_out_bytes_the_microcode_counts(const uint8_t* cdb,
                                                        uint8_t cdb_length) {
  bool is_counted_in_bytes_6_to_8 =
    cdb_length == TEN_BYTE_CDB_LENGTH &&
    (cdb[0] == SET_WINDOW_OPCODE || cdb[0] == WRITE_BUFFER_OPCODE);
  if(is_counted_in_bytes_6_to_8 == false) return 0;
  const uint8_t* count = cdb + DATA_OUT_COUNT_BE24_FIRST_BYTE;
  return ((uint32_t)count[0] << 16) | ((uint32_t)count[1] << 8) | count[2];
}

static uint32_t get_data_out_bytes_padded_with_zeros_to_the_cdbs_count(
  const uint8_t* cdb, uint8_t cdb_length, uint8_t direction,
  uint32_t data_length_bytes) {
  if(direction != IO_TO_DEVICE) return data_length_bytes;
  uint32_t counted = get_data_out_bytes_the_microcode_counts(cdb, cdb_length);
  return counted > data_length_bytes ? counted : data_length_bytes;
}

static bool write_zeros(uint32_t length_bytes) {
  static const uint8_t zeros[ZERO_PADDING_CHUNK_BYTES];
  while(length_bytes > 0) {
    uint32_t chunk_bytes =
      length_bytes < sizeof zeros ? length_bytes : (uint32_t)sizeof zeros;
    if(write_all(zeros, chunk_bytes) == false) return false;
    length_bytes -= chunk_bytes;
  }
  return true;
}

static int32_t count_only_the_callers_bytes(int32_t result,
                                            uint32_t data_length_bytes) {
  if(result > 0 && (uint32_t)result > data_length_bytes)
    return (int32_t)data_length_bytes;
  return result;
}

static int32_t send_command_with_the_lock_held(const uint8_t* cdb,
                                               uint8_t cdb_length,
                                               uint8_t direction, uint8_t* data,
                                               uint32_t data_length_bytes,
                                               uint32_t timeout_ms) {
  uint32_t wire_data_bytes =
    get_data_out_bytes_padded_with_zeros_to_the_cdbs_count(
      cdb, cdb_length, direction, data_length_bytes);
  uint8_t header[COMMAND_REQUEST_HEADER_BYTES];
  uint32_t header_bytes = 0;
  header[header_bytes++] = OPERATION_COMMAND;
  header[header_bytes++] = cdb_length;
  memcpy(header + header_bytes, cdb, cdb_length);
  header_bytes += cdb_length;
  header[header_bytes++] = direction;
  ft_write_little_endian32(header + header_bytes, wire_data_bytes);
  header_bytes += LITTLE_ENDIAN32_BYTES;
  uint8_t timeout_ms_bytes[LITTLE_ENDIAN32_BYTES];
  ft_write_little_endian32(timeout_ms_bytes, timeout_ms);
  if(connect_with_the_lock_held() == false) return IO_REJECTED_BY_OS;
  if(write_all(header, header_bytes) == false) return IO_REJECTED_BY_OS;
  if(direction == IO_TO_DEVICE) {
    if(write_all(data, data_length_bytes) == false) return IO_REJECTED_BY_OS;
    if(write_zeros(wire_data_bytes - data_length_bytes) == false)
      return IO_REJECTED_BY_OS;
  }
  if(write_all(timeout_ms_bytes, sizeof timeout_ms_bytes) == false)
    return IO_REJECTED_BY_OS;
  return count_only_the_callers_bytes(
    command_reply_with_the_lock_held(direction, data, data_length_bytes),
    data_length_bytes);
}

int32_t io_scsi_init(io_failure_lines_function* say, void* context) {
  if(socket_path_or_null() == NULL) {
    tell(say, context,
         "%s is not set: set it to the emulated scanner's socket\n",
         EMULATOR_SOCKET_VARIABLE);
    return -1;
  }
  return 0;
}

static void survive_a_closed_stdout_to_send_the_end_descriptor(void) {
  signal(SIGPIPE, SIG_IGN);
}

void io_host_init(void) {
  survive_a_closed_stdout_to_send_the_end_descriptor();
}

void io_set_device_path(const char* only_device_path_or_null) {
  g_only_device_path_or_null = only_device_path_or_null;
}

bool io_candidate_path(int32_t candidate_index, char* path,
                       size_t path_capacity_bytes) {
  const char* socket_path = socket_path_or_null();
  if(candidate_index != THE_ONLY_CANDIDATE_INDEX ||
     socket_path == NULL ||
     strlen(socket_path) >= path_capacity_bytes)
    return false;
  strcpy(path, socket_path);
  return true;
}

uint32_t io_candidate_count(void) {
  if(socket_path_or_null() == NULL) return 0;
  return 1;
}

io_scanner_handle io_open_candidate(uint32_t candidate_index,
                                    io_failure_lines_function* say_unusable,
                                    void* context) {
  char path[IO_PATH_MAX + 1];
  if(io_candidate_path((int32_t)candidate_index, path, sizeof path) == false)
    return IO_NO_SCANNER;
  pthread_mutex_lock(&g_one_exchange_at_a_time);
  bool is_connected = connect_with_the_lock_held();
  emulator_connection connection = g_connection;
  int reason_errno = g_last_errno;
  pthread_mutex_unlock(&g_one_exchange_at_a_time);
  if(is_connected) return THE_EMULATED_SCANNER;
  if(connection == EMULATOR_CONNECTION_LOST) {
    tell(say_unusable, context,
         "the emulated scanner at %s is gone (%s): restart both\n", path,
         strerror(reason_errno));
  } else {
    tell(say_unusable, context, "no emulated scanner at %s (%s)\n", path,
         strerror(reason_errno));
  }
  return IO_NO_SCANNER;
}

void io_close_scanner(io_scanner_handle device) { (void)device; }

int32_t io_send_command(io_scanner_handle scanner, const uint8_t* cdb,
                        int32_t cdb_length,
                        uint8_t direction_or_zero_for_no_data, uint8_t* data,
                        uint32_t data_length_bytes, uint32_t timeout_ms) {
  (void)scanner;
  pthread_mutex_lock(&g_one_exchange_at_a_time);
  int32_t result = IO_REJECTED_BY_OS;
  if(cdb_length <= 0 || cdb_length > LONGEST_CDB_ONE_LENGTH_BYTE_CARRIES) {
    g_last_errno = EINVAL;
  } else {
    result = send_command_with_the_lock_held(
      cdb, (uint8_t)cdb_length, direction_or_zero_for_no_data, data,
      data_length_bytes, timeout_ms);
  }
  pthread_mutex_unlock(&g_one_exchange_at_a_time);
  return result;
}

const char* io_describe_last_failure(int32_t negative_io_command_failure) {
  static char description[160];
  switch(negative_io_command_failure) {
    case IO_REJECTED_BY_OS:
      snprintf(description, sizeof description,
               "the emulated scanner's socket failed (errno %d: %.60s)",
               g_last_errno, strerror(g_last_errno));
      break;
    case IO_TIMED_OUT:
      snprintf(description, sizeof description,
               "timed out in the emulated scanner's time");
      break;
    case IO_SHORT_REPLY_FOUND_BY_CALLER:
      snprintf(description, sizeof description, "short reply (underrun)");
      break;
    case IO_COMPLETED_WITH_ERROR_STATUS:
      snprintf(description, sizeof description,
               "the emulated scanner completed with error status=%02x",
               g_last_failed_status);
      break;
    default:
      snprintf(description, sizeof description, "code %d",
               (int)negative_io_command_failure);
      break;
  }
  return description;
}

typedef struct read_slot {
  uint8_t* line;
  io_read_result outcome;
  uint32_t received_bytes;
  long sequence_number;
  bool is_in_flight;
} read_slot;

struct io_read_queue {
  io_scanner_handle scanner;
  read_slot* slots;
  int32_t depth;
  uint8_t read_cdb[10];
  uint16_t block_length_bytes;
  uint32_t timeout_ms;
  io_failure_lines_function* say_every_failure;
  void* context;
};

io_read_queue* io_read_queue_open(
  io_scanner_handle scanner, int32_t commands_in_flight,
  const uint8_t read_cdb[10], uint16_t block_length_bytes, uint32_t timeout_ms,
  io_failure_lines_function* say_every_failure, void* context) {
  if(commands_in_flight <= 0) return NULL;
  io_read_queue* queue = calloc(1, sizeof *queue);
  if(queue == NULL) return NULL;
  queue->slots = calloc((size_t)commands_in_flight, sizeof *queue->slots);
  if(queue->slots == NULL) {
    free(queue);
    return NULL;
  }
  queue->scanner = scanner;
  queue->depth = commands_in_flight;
  memcpy(queue->read_cdb, read_cdb, sizeof queue->read_cdb);
  queue->block_length_bytes = block_length_bytes;
  queue->timeout_ms = timeout_ms;
  queue->say_every_failure = say_every_failure;
  queue->context = context;
  for(int32_t slot = 0; slot < commands_in_flight; slot++) {
    queue->slots[slot].line = malloc(block_length_bytes);
    if(queue->slots[slot].line == NULL) {
      io_read_queue_close(queue, 0);
      return NULL;
    }
  }
  return queue;
}

uint8_t* io_read_queue_buffer(io_read_queue* queue,
                              int32_t sequence_modulo_depth) {
  return queue->slots[sequence_modulo_depth].line;
}

static io_read_result read_outcome_of(int32_t result,
                                      uint16_t block_length_bytes) {
  if(result == IO_TIMED_OUT) return IO_READ_TIMEOUT;
  if(result < 0) return IO_READ_ERROR;
  if(result == block_length_bytes) return IO_READ_FULL;
  return IO_READ_UNDERRUN;
}

int32_t io_read_queue_issue(io_read_queue* queue, int32_t sequence_modulo_depth,
                            long sequence_number) {
  read_slot* slot = &queue->slots[sequence_modulo_depth];
  int32_t result = io_send_command(
    queue->scanner, queue->read_cdb, sizeof queue->read_cdb, IO_FROM_DEVICE,
    slot->line, queue->block_length_bytes, queue->timeout_ms);
  if(result == IO_REJECTED_BY_OS) {
    tell(queue->say_every_failure, queue->context, "\nflood issue %ld: %s\n",
         sequence_number, io_describe_last_failure(result));
    return -1;
  }
  slot->outcome = read_outcome_of(result, queue->block_length_bytes);
  slot->received_bytes = result < 0 ? 0 : (uint32_t)result;
  slot->sequence_number = sequence_number;
  slot->is_in_flight = true;
  if(result < 0) {
    tell(queue->say_every_failure, queue->context, "\nflood read %ld: %s\n",
         sequence_number, io_describe_last_failure(result));
  }
  return 0;
}

io_read_result io_read_queue_wait(
  io_read_queue* queue, int32_t sequence_modulo_depth, long sequence_number,
  uint32_t timeout_ms, uint32_t* received_bytes_no_line_on_underrun) {
  read_slot* slot = &queue->slots[sequence_modulo_depth];
  (void)timeout_ms;
  *received_bytes_no_line_on_underrun = 0;
  if(slot->is_in_flight == false || slot->sequence_number != sequence_number) {
    tell(queue->say_every_failure, queue->context,
         "\nflood read %ld: not in flight\n", sequence_number);
    return IO_READ_ERROR;
  }
  slot->is_in_flight = false;
  *received_bytes_no_line_on_underrun = slot->received_bytes;
  return slot->outcome;
}

void io_read_queue_close(io_read_queue* queue, int32_t drain_in_flight_first) {
  (void)drain_in_flight_first;
  if(queue == NULL) return;
  for(int32_t slot = 0; slot < queue->depth; slot++)
    free(queue->slots[slot].line);
  free(queue->slots);
  free(queue);
}

int32_t io_reset_bus_if_scanner_alone(io_scanner_handle scanner,
                                      io_failure_lines_function* say,
                                      void* context) {
  static const uint8_t request[OPERATION_BYTES] = {OPERATION_BUS_RESET};
  uint8_t reply[ANSWERED_BYTES];
  (void)scanner;
  pthread_mutex_lock(&g_one_exchange_at_a_time);
  bool is_answered = exchange_operation_with_the_lock_held(
    request, sizeof request, reply, sizeof reply);
  int reason_errno = g_last_errno;
  pthread_mutex_unlock(&g_one_exchange_at_a_time);
  if(is_answered == false) {
    tell(say, context, "bus reset failed: the emulated scanner's socket (%s)\n",
         strerror(reason_errno));
    return -1;
  }
  tell(say, context, "bus reset issued on the emulated scanner's bus\n");
  return 0;
}

int32_t io_catch_ctrl_c(io_stop_function* stop) {
  (void)stop;
  return 0;
}

uint32_t io_monotonic_ms(void) {
  static const uint8_t request[OPERATION_BYTES] = {OPERATION_NOW_MS};
  uint8_t reply[LITTLE_ENDIAN32_BYTES];
  pthread_mutex_lock(&g_one_exchange_at_a_time);
  if(exchange_operation_with_the_lock_held(request, sizeof request, reply,
                                           sizeof reply)) {
    g_virtual_now_ms_last_known = ft_read_little_endian32(reply);
  }
  uint32_t now_ms = g_virtual_now_ms_last_known;
  pthread_mutex_unlock(&g_one_exchange_at_a_time);
  return now_ms;
}

void io_sleep_ms(uint32_t duration_ms) {
  uint8_t request[OPERATION_BYTES + LITTLE_ENDIAN32_BYTES];
  uint8_t reply[ANSWERED_BYTES];
  request[0] = OPERATION_SLEEP_MS;
  ft_write_little_endian32(request + OPERATION_BYTES, duration_ms);
  pthread_mutex_lock(&g_one_exchange_at_a_time);
  if(exchange_operation_with_the_lock_held(request, sizeof request, reply,
                                           sizeof reply) == false) {
    g_virtual_now_ms_last_known += duration_ms;
  }
  pthread_mutex_unlock(&g_one_exchange_at_a_time);
}

void io_own_exe_path(char exe_path_or_empty[IO_PATH_MAX + 1]) {
  ssize_t length = readlink("/proc/self/exe", exe_path_or_empty, IO_PATH_MAX);
  exe_path_or_empty[length > 0 && length < IO_PATH_MAX ? length : 0] = 0;
}
