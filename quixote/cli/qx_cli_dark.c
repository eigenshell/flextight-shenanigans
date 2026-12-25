/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _POSIX_C_SOURCE 200809L
#include "qx_cli_dark.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "ft_faulty_list.h"
#include "qx_cli_command.h"
#include "qx_json.h"

#define HTTP_OK 200
#define HTTP_NOT_FOUND 404
#define HTTP_CONFLICT 409
#define DARK_LEVELS_PATH "/api/darklevels"
#define TRY_AGAIN_EVERY_MS 250
#define WAIT_FOR_THE_LAST_TASK_TO_END_MS 10000
#define NS_PER_MS 1000000

typedef enum storing {
  STORING_DONE,
  STORING_A_TASK_RUNS,
  STORING_FAILED
} storing;

static int32_t get_stored(qx_cli_client* client, const char* token,
                          const char* path, qx_cli_reply* reply,
                          ft_err* error) {
  if(qx_cli_client_request(client, "GET", path, token, reply, error) !=
     QX_CLI_EXCHANGED) {
    return -1;
  }
  if(reply->status_code == HTTP_OK) return 0;
  int32_t status_code = reply->status_code;
  qx_cli_reply_free(reply);
  memset(reply, 0, sizeof *reply);
  if(status_code == HTTP_NOT_FOUND) return 0;
  return ft_fail(error, "GET %s: %d", path, status_code);
}

static int32_t read_scanner_id(qx_cli_client* client, const char* token,
                               char id_out[FT_SCANNER_ID_BYTES + 1],
                               ft_err* error) {
  qx_cli_reply reply;
  memset(&reply, 0, sizeof reply);
  if(get_stored(client, token, "/api/status", &reply, error) != 0) return -1;
  qx_json* status = qx_json_parse(reply.body, reply.body_length, NULL);
  snprintf(id_out, FT_SCANNER_ID_BYTES + 1, "%s",
           qx_cli_text_member_or_empty(status, "scanner_id"));
  qx_json_free(status);
  qx_cli_reply_free(&reply);
  return 0;
}

static storing put_the_history(qx_cli_client* client, const char* token,
                               ftw* engine, ft_err* error) {
  if(ftw_out_len(engine) == 0) return STORING_DONE;
  qx_cli_reply reply;
  if(qx_cli_client_send_bytes(client, "PUT", DARK_LEVELS_PATH, token,
                              ftw_out(engine), ftw_out_len(engine), &reply,
                              error) != QX_CLI_EXCHANGED) {
    return STORING_FAILED;
  }
  int32_t status_code = reply.status_code;
  qx_cli_reply_free(&reply);
  if(status_code == HTTP_OK) return STORING_DONE;
  ft_fail(error, "PUT " DARK_LEVELS_PATH ": %d", status_code);
  return status_code == HTTP_CONFLICT ? STORING_A_TASK_RUNS : STORING_FAILED;
}

static storing store_once(qx_cli_client* client, const char* token, ftw* engine,
                          ft_err* error) {
  char scanner_id[FT_SCANNER_ID_BYTES + 1];
  qx_cli_reply history;
  qx_cli_reply list;
  memset(&history, 0, sizeof history);
  memset(&list, 0, sizeof list);
  storing result = STORING_FAILED;
  if(read_scanner_id(client, token, scanner_id, error) == 0 &&
     get_stored(client, token, DARK_LEVELS_PATH, &history, error) == 0 &&
     get_stored(client, token, "/api/faulty.txt", &list, error) == 0) {
    int folded = ftw_dark_fold(
      engine, (const unsigned char*)history.body, history.body_length,
      list.body != NULL ? list.body : "", list.body_length, scanner_id);
    if(folded < 0) {
      ft_fail(error, "%s", ftw_error(engine));
    } else {
      result = put_the_history(client, token, engine, error);
    }
  }
  qx_cli_reply_free(&history);
  qx_cli_reply_free(&list);
  return result;
}

void qx_cli_dark_store_what_the_scans_showed(qx_cli_client* client,
                                             const char* token, ftw* engine) {
  qx_cli_stop_flag* stop_or_null = client->stop_or_null;
  client->stop_or_null = NULL;
  ft_err error = {""};
  storing result = store_once(client, token, engine, &error);
  for(uint32_t waited_ms = 0; result == STORING_A_TASK_RUNS &&
                              waited_ms < WAIT_FOR_THE_LAST_TASK_TO_END_MS;
      waited_ms += TRY_AGAIN_EVERY_MS) {
    struct timespec pause = {0, (long)TRY_AGAIN_EVERY_MS * NS_PER_MS};
    nanosleep(&pause, NULL);
    result = store_once(client, token, engine, &error);
  }
  client->stop_or_null = stop_or_null;
  if(result != STORING_DONE) {
    fprintf(stderr, "qx: dark levels not kept: %s\n", error.message);
  }
}
