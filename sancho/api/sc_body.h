/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_BODY_H
#define SC_BODY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "sc_ledger.h"
#include "sc_queue.h"

#define SC_BODY_REASON_MAX 160
#define SC_BODY_FRAME_MAX 9999
#define SC_BODY_ESCAPED_BYTES_PER_CHARACTER_MAX 6
#define SC_BODY_TASK_KEYS_AND_SNAPSHOT_FRAME_MAX 256
#define SC_BODY_TASK_JSON_MAX                                             \
  (SC_BODY_ESCAPED_BYTES_PER_CHARACTER_MAX * (2 * SC_TASK_NAME_MAX +      \
                                              SC_TASK_FRAMES_TEXT_BYTES + \
                                              SC_REASON_TEXT_BYTES) +     \
   SC_BODY_TASK_KEYS_AND_SNAPSHOT_FRAME_MAX)
#define SC_BODY_LEDGER_RECORD_MAX 192
#define SC_BODY_LEDGER_BRACKETS_ROOM 8
#define SC_BODY_LEDGER_MAX \
  (SC_LEDGER_TASKS * SC_BODY_LEDGER_RECORD_MAX + SC_BODY_LEDGER_BRACKETS_ROOM)

int32_t sc_body_parse_task(const char* body_text, size_t body_length,
                           sc_task* task, char reason[SC_BODY_REASON_MAX]);

int32_t sc_body_parse_focus(const char* text, size_t length, sc_focus* answer,
                            char reason[SC_BODY_REASON_MAX]);

#define SC_BODY_CHANNEL_MAX 16

int32_t sc_body_parse_channel(const char* text, size_t length,
                              char channel[SC_BODY_CHANNEL_MAX],
                              char reason[SC_BODY_REASON_MAX]);

#define SC_BODY_SNAPSHOT_PIECE_MAX SC_BODY_TASK_JSON_MAX

int32_t sc_body_write_snapshot_head(uint64_t revision, uint32_t boot,
                                    bool is_park_failed,
                                    char out[SC_BODY_SNAPSHOT_PIECE_MAX]);

int32_t sc_body_write_snapshot_task(const sc_task_status* task,
                                    bool is_first_without_comma,
                                    char out[SC_BODY_SNAPSHOT_PIECE_MAX]);

int32_t sc_body_write_snapshot_tail(char out[SC_BODY_SNAPSHOT_PIECE_MAX]);

int32_t sc_body_write_session(uint64_t revision, uint32_t boot,
                              bool has_controller, uint32_t epoch, char* out,
                              size_t capacity);

int32_t sc_body_write_ledger(const sc_ledger_record* records, uint32_t count,
                             char* out, size_t capacity);

int32_t sc_body_write_string(const char* text, char* out, size_t capacity);

#endif
