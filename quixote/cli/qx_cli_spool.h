/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_CLI_SPOOL_H
#define QX_CLI_SPOOL_H

#include <pthread.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "ft.h"
#include "qx_cli_record.h"

#define QX_CLI_SPOOL_PATH_BYTES 1024
#define QX_CLI_SPOOL_NAME_BYTES 128

typedef struct qx_cli_spool {
  char path[QX_CLI_SPOOL_PATH_BYTES];
  FILE* written;
  uint64_t written_bytes;
  pthread_mutex_t lock;
  pthread_cond_t grown;
  uint64_t committed_bytes;
  bool is_finished;
} qx_cli_spool;

typedef struct qx_cli_spool_reader {
  FILE* file;
  uint64_t read_bytes;
  uint8_t* body;
  size_t body_capacity;
} qx_cli_spool_reader;

typedef enum qx_cli_spool_wait {
  QX_CLI_SPOOL_GREW,
  QX_CLI_SPOOL_FINISHED,
  QX_CLI_SPOOL_STILL
} qx_cli_spool_wait;

int32_t qx_cli_spool_path(const char* strip, const char* name, uint32_t boot,
                          uint32_t task_id, char path[QX_CLI_SPOOL_PATH_BYTES],
                          ft_err* error);

typedef struct qx_cli_spool_named {
  char folder[QX_CLI_SPOOL_PATH_BYTES];
  char strip[QX_CLI_SPOOL_NAME_BYTES];
  char name[QX_CLI_SPOOL_NAME_BYTES];
  uint32_t boot;
  uint32_t task_id;
} qx_cli_spool_named;

int32_t qx_cli_spool_parse_path(const char* path, qx_cli_spool_named* named,
                                ft_err* error);

int32_t qx_cli_spool_create(qx_cli_spool* spool, const char* path,
                            ft_err* error);

int32_t qx_cli_spool_append(qx_cli_spool* spool, const uint8_t* bytes,
                            size_t length, ft_err* error);

int32_t qx_cli_spool_commit(qx_cli_spool* spool, ft_err* error);

void qx_cli_spool_finish(qx_cli_spool* spool);

qx_cli_spool_wait qx_cli_spool_wait_beyond(qx_cli_spool* spool,
                                           uint64_t seen_bytes,
                                           uint32_t timeout_ms,
                                           uint64_t* committed_bytes);

void qx_cli_spool_close(qx_cli_spool* spool);

int32_t qx_cli_spool_reader_open(qx_cli_spool_reader* reader, const char* path,
                                 ft_err* error);

int32_t qx_cli_spool_reader_next(qx_cli_spool_reader* reader,
                                 qx_cli_record* record, ft_err* error);

void qx_cli_spool_reader_close(qx_cli_spool_reader* reader);

#endif
