/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _POSIX_C_SOURCE 200809L
#include "qx_cli_data.h"

#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "qx_cli_record.h"
#include "qx_cli_websocket.h"

#define DATA_SOCKET_PATH "/api/data"
#define READ_CHUNK_BYTES 65536
#define SANCHO_PINGS_EVERY_MS 15000
#define SILENT_AT_MOST_MS (3 * SANCHO_PINGS_EVERY_MS)
#define SEND_TIMEOUT_MS 10000
#define WORDS_BYTES_MAX 256
#define FRAME_BYTES_MAX                   \
  (QX_CLI_WEBSOCKET_HEAD_BYTES_MAX +      \
   QX_CLI_WEBSOCKET_CONTROL_PAYLOAD_MAX + \
   WORDS_BYTES_MAX)
#define RANDOM_SOURCE "/dev/urandom"
#define STALL_LOOKS_FOR_A_STOP_EVERY_MS 10
#define NS_PER_MS 1000000

typedef struct socket_reading {
  const qx_cli_data_task* task;
  qx_cli_connection* connection;
  int random_descriptor;
  uint32_t next_index;
  bool has_unacked_records;
  bool has_image;
  bool has_stalled;
  bool has_ended;
  bool has_gap;
  bool has_spool_failed;
  ft_err spool_error;
} socket_reading;

static int32_t read_random(int descriptor, uint8_t* bytes, size_t length,
                           ft_err* error) {
  size_t got = 0;
  while(got < length) {
    ssize_t read_now = read(descriptor, bytes + got, length - got);
    if(read_now < 0 && errno == EINTR) continue;
    if(read_now <= 0)
      return ft_fail(error, "%s: no random bytes", RANDOM_SOURCE);
    got += (size_t)read_now;
  }
  return 0;
}

static int32_t send_frame(socket_reading* reading,
                          qx_cli_websocket_opcode opcode,
                          const uint8_t* payload, size_t length,
                          ft_err* error) {
  uint8_t mask[QX_CLI_WEBSOCKET_MASK_BYTES];
  if(read_random(reading->random_descriptor, mask, sizeof mask, error) != 0) {
    return -1;
  }
  uint8_t frame[FRAME_BYTES_MAX];
  int32_t frame_length =
    qx_cli_websocket_frame(opcode, payload, length, mask, frame, sizeof frame);
  if(frame_length < 0) return ft_fail(error, "data socket: a frame too long");
  return qx_cli_connection_write_all(
    reading->connection, frame, (size_t)frame_length, SEND_TIMEOUT_MS, error);
}

static int32_t send_words(socket_reading* reading, const char* words,
                          ft_err* error) {
  return send_frame(reading, QX_CLI_WEBSOCKET_TEXT, (const uint8_t*)words,
                    strlen(words), error);
}

static void send_close(socket_reading* reading, uint16_t code) {
  uint8_t mask[QX_CLI_WEBSOCKET_MASK_BYTES] = {0, 0, 0, 0};
  ft_err ignored = {""};
  if(read_random(reading->random_descriptor, mask, sizeof mask, &ignored) !=
     0) {
    return;
  }
  uint8_t frame[FRAME_BYTES_MAX];
  int32_t frame_length =
    qx_cli_websocket_close_frame(code, mask, frame, sizeof frame);
  if(frame_length < 0) return;
  qx_cli_connection_write_all(reading->connection, frame, (size_t)frame_length,
                              SEND_TIMEOUT_MS, &ignored);
}

static int32_t keep_record(socket_reading* reading, const uint8_t* message,
                           size_t length) {
  qx_cli_record record;
  bool is_whole_record = qx_cli_record_read_whole(message, length, &record);
  if(is_whole_record == false ||
     reading->has_ended ||
     reading->has_gap ||
     record.index < reading->next_index) {
    return 0;
  }
  bool is_the_servers_reason_after_the_records_it_dropped =
    record.type == QX_CLI_RECORD_ERROR;
  if(record.index > reading->next_index &&
     is_the_servers_reason_after_the_records_it_dropped == false) {
    reading->has_gap = true;
    return 0;
  }
  if(qx_cli_spool_append(reading->task->spool, message, length,
                         &reading->spool_error) != 0) {
    reading->has_spool_failed = true;
    return -1;
  }
  reading->next_index = record.index + 1;
  reading->has_unacked_records = true;
  if(record.type == QX_CLI_RECORD_IMAGE) reading->has_image = true;
  if(qx_cli_record_ends_task_data(&record)) reading->has_ended = true;
  return 0;
}

static int32_t take_message(void* context, qx_cli_websocket_opcode opcode,
                            const uint8_t* payload, size_t length,
                            ft_err* error) {
  socket_reading* reading = context;
  switch(opcode) {
    case QX_CLI_WEBSOCKET_PING:
      return send_frame(reading, QX_CLI_WEBSOCKET_PONG, payload, length, error);
    case QX_CLI_WEBSOCKET_BINARY:
      if(keep_record(reading, payload, length) != 0) {
        return ft_fail(error, "%s", reading->spool_error.message);
      }
      return 0;
    case QX_CLI_WEBSOCKET_CONTINUATION:
    case QX_CLI_WEBSOCKET_TEXT:
    case QX_CLI_WEBSOCKET_CLOSE:
    case QX_CLI_WEBSOCKET_PONG:
      break;
  }
  return 0;
}

static void wait_ms_unless_stopped(uint32_t milliseconds,
                                   const qx_cli_stop_flag* stop) {
  for(uint32_t waited = 0; waited < milliseconds;
      waited += STALL_LOOKS_FOR_A_STOP_EVERY_MS) {
    if(qx_cli_is_stop_asked(stop)) return;
    struct timespec pause = {0, STALL_LOOKS_FOR_A_STOP_EVERY_MS * NS_PER_MS};
    while(nanosleep(&pause, &pause) != 0 && errno == EINTR) {
    }
  }
}

static int32_t ack_what_is_written(socket_reading* reading, ft_err* error) {
  if(reading->has_unacked_records == false) return 0;
  uint32_t stall_ms = reading->task->test_stall_before_the_first_image_ack_ms;
  if(reading->has_image && reading->has_stalled == false && stall_ms > 0) {
    reading->has_stalled = true;
    wait_ms_unless_stopped(stall_ms, reading->task->client->stop_or_null);
  }
  if(qx_cli_spool_commit(reading->task->spool, &reading->spool_error) != 0) {
    reading->has_spool_failed = true;
    return ft_fail(error, "%s", reading->spool_error.message);
  }
  reading->has_unacked_records = false;
  char words[WORDS_BYTES_MAX];
  snprintf(words, sizeof words, "ack %u %u", (unsigned)reading->task->task_id,
           (unsigned)reading->next_index);
  return send_words(reading, words, error);
}

static int32_t upgrade(socket_reading* reading, ft_err* error) {
  uint8_t random[QX_CLI_WEBSOCKET_KEY_RANDOM_BYTES];
  char key[QX_CLI_WEBSOCKET_KEY_TEXT_BYTES];
  char accept[QX_CLI_WEBSOCKET_ACCEPT_TEXT_BYTES];
  if(read_random(reading->random_descriptor, random, sizeof random, error) !=
       0 ||
     qx_cli_websocket_key_text(random, key) != 0 ||
     qx_cli_websocket_accept_text(key, accept) != 0) {
    return ft_fail(error, "data socket: no key");
  }
  char request[WORDS_BYTES_MAX + QX_CLI_AUTHORITY_BYTES];
  int32_t request_length = qx_cli_websocket_format_upgrade(
    DATA_SOCKET_PATH, reading->task->client->address.authority, key, request,
    sizeof request);
  if(request_length < 0 ||
     qx_cli_connection_write_all(reading->connection, (const uint8_t*)request,
                                 (size_t)request_length, SEND_TIMEOUT_MS,
                                 error) != 0) {
    return ft_fail(error, "data socket: the upgrade was not sent");
  }
  char head[QX_CLI_WEBSOCKET_REPLY_HEAD_BYTES_MAX];
  size_t head_length = 0;
  while(qx_cli_websocket_is_reply_head_whole(head, head_length) == false) {
    if(head_length + 1 >= sizeof head) {
      return ft_fail(error, "data socket: a reply head too long");
    }
    size_t got = 0;
    qx_cli_read_result read = qx_cli_connection_read(
      reading->connection, (uint8_t*)head + head_length, 1, SEND_TIMEOUT_MS,
      reading->task->client->stop_or_null, &got, error);
    if(read != QX_CLI_READ_BYTES) {
      return ft_fail(error, "data socket: no reply to the upgrade");
    }
    head_length += got;
  }
  head[head_length] = '\0';
  return qx_cli_websocket_check_reply_head(head, accept, error);
}

static qx_cli_data_outcome outcome_of_close(
  const qx_cli_websocket_reader* frames, ft_err* error) {
  if(frames->close_code == QX_CLI_DATA_CLOSE_RECORDS_GONE) {
    ft_fail(
      error,
      "the task ended and the scan server holds none of its records any more "
      "(data socket closed %u %s)",
      (unsigned)frames->close_code, frames->close_reason);
    return QX_CLI_DATA_RECORDS_GONE;
  }
  ft_fail(error, "the data socket closed: %u %s", (unsigned)frames->close_code,
          frames->close_reason);
  return QX_CLI_DATA_CLOSED;
}

static qx_cli_data_outcome read_records(socket_reading* reading,
                                        qx_cli_websocket_reader* frames,
                                        ft_err* error) {
  uint8_t* chunk = malloc(READ_CHUNK_BYTES);
  if(chunk == NULL) {
    ft_fail(error, "out of memory for the data socket");
    return QX_CLI_DATA_LOST;
  }
  qx_cli_data_outcome outcome = QX_CLI_DATA_LOST;
  bool is_reading = true;
  while(is_reading) {
    size_t got = 0;
    qx_cli_read_result read = qx_cli_connection_read(
      reading->connection, chunk, READ_CHUNK_BYTES, SILENT_AT_MOST_MS,
      reading->task->client->stop_or_null, &got, error);
    if(read == QX_CLI_READ_STOPPED) {
      send_close(reading, QX_CLI_WEBSOCKET_CLOSE_NORMAL);
      outcome = QX_CLI_DATA_STOPPED;
      break;
    }
    if(read == QX_CLI_READ_PEER_CLOSED) {
      ft_fail(error, "the data socket closed without a word");
      break;
    }
    if(read == QX_CLI_READ_FAILED) break;
    qx_cli_websocket_progress progress =
      qx_cli_websocket_reader_feed(frames, chunk, got, error);
    if(progress == QX_CLI_WEBSOCKET_BROKEN) {
      send_close(reading, frames->close_code_to_send);
      outcome =
        reading->has_spool_failed ? QX_CLI_DATA_SPOOL_FAILED : QX_CLI_DATA_LOST;
      break;
    }
    if(ack_what_is_written(reading, error) != 0) {
      outcome =
        reading->has_spool_failed ? QX_CLI_DATA_SPOOL_FAILED : QX_CLI_DATA_LOST;
      break;
    }
    if(reading->has_ended) {
      send_close(reading, QX_CLI_WEBSOCKET_CLOSE_NORMAL);
      outcome = QX_CLI_DATA_ENDED;
      is_reading = false;
    } else if(reading->has_gap) {
      send_close(reading, QX_CLI_WEBSOCKET_CLOSE_NORMAL);
      ft_fail(error, "records lost before %u: rescan",
              (unsigned)reading->next_index);
      outcome = QX_CLI_DATA_GAP;
      is_reading = false;
    } else if(progress == QX_CLI_WEBSOCKET_CLOSED_BY_PEER) {
      outcome = outcome_of_close(frames, error);
      is_reading = false;
    }
  }
  free(chunk);
  return outcome;
}

qx_cli_data_outcome qx_cli_data_read_task(const qx_cli_data_task* task,
                                          ft_err* error) {
  socket_reading reading;
  memset(&reading, 0, sizeof reading);
  reading.task = task;
  reading.connection = &task->client->connection;
  reading.random_descriptor = open(RANDOM_SOURCE, O_RDONLY);
  if(reading.random_descriptor < 0) {
    ft_fail(error, "%s: %s", RANDOM_SOURCE, strerror(errno));
    return QX_CLI_DATA_LOST;
  }
  qx_cli_data_outcome outcome = QX_CLI_DATA_LOST;
  switch(qx_cli_client_open(task->client, error)) {
    case QX_CLI_EXCHANGED:
      break;
    case QX_CLI_STOPPED:
      close(reading.random_descriptor);
      return QX_CLI_DATA_STOPPED;
    case QX_CLI_REFUSED:
    case QX_CLI_UNREACHABLE:
      close(reading.random_descriptor);
      return QX_CLI_DATA_LOST;
  }
  char words[WORDS_BYTES_MAX];
  qx_cli_websocket_reader frames;
  qx_cli_websocket_reader_begin(&frames, QX_CLI_WEBSOCKET_MESSAGE_BYTES_MAX,
                                take_message, &reading);
  snprintf(words, sizeof words, "hello %s", task->token);
  int32_t opened = upgrade(&reading, error);
  if(opened == 0) opened = send_words(&reading, words, error);
  snprintf(words, sizeof words, "open %u 0", (unsigned)task->task_id);
  if(opened == 0) opened = send_words(&reading, words, error);
  if(opened == 0) {
    outcome = read_records(&reading, &frames, error);
  } else if(qx_cli_is_stop_asked(task->client->stop_or_null)) {
    outcome = QX_CLI_DATA_STOPPED;
  }
  qx_cli_websocket_reader_end(&frames);
  qx_cli_client_close(task->client);
  close(reading.random_descriptor);
  return outcome;
}
