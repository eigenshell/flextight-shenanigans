/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _POSIX_C_SOURCE 200809L
#include "qx_cli_session.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

#include "qx_json.h"

#define HTTP_OK 200
#define HTTP_FORBIDDEN 403
#define HTTP_CONFLICT 409
#define RELEASE_RETRY_EVERY_MS 100
#define NS_PER_MS 1000000

static const char* text_of_member_or_empty(const qx_json* object,
                                           const char* key) {
  const qx_json* member = qx_json_get(object, key);
  if(member == NULL || member->type != QX_JSON_STRING) return "";
  return member->string;
}

static qx_cli_claim_result read_refusal(const qx_cli_reply* reply,
                                        ft_err* error) {
  qx_json* answer = qx_json_parse(reply->body, reply->body_length, NULL);
  const char* reason = text_of_member_or_empty(answer, "error");
  qx_cli_claim_result result = QX_CLI_CLAIM_FAILED;
  if(reply->status_code == HTTP_CONFLICT && strcmp(reason, "held") == 0) {
    result = QX_CLI_CLAIM_HELD;
    ft_fail(error, "another page or client is in control");
  } else if(reply->status_code == HTTP_CONFLICT &&
            strcmp(reason, "busy") == 0) {
    result = QX_CLI_CLAIM_BUSY;
    ft_fail(error, "another page or client is in control and scanning");
  } else {
    ft_fail(error, "POST /api/session: %d %s", reply->status_code, reply->body);
  }
  qx_json_free(answer);
  return result;
}

static qx_cli_claim_result read_grant(const qx_cli_reply* reply,
                                      qx_cli_session* session, ft_err* error) {
  qx_json* answer = qx_json_parse(reply->body, reply->body_length, NULL);
  const char* token = text_of_member_or_empty(answer, "token");
  const qx_json* epoch = qx_json_get(answer, "epoch");
  qx_cli_claim_result result = QX_CLI_CLAIM_FAILED;
  if(token[0] == '\0' ||
     strlen(token) >= sizeof session->token ||
     epoch == NULL ||
     epoch->type != QX_JSON_NUMBER) {
    ft_fail(error, "POST /api/session: no token in %s", reply->body);
  } else {
    memcpy(session->token, token, strlen(token) + 1);
    session->epoch = (uint32_t)epoch->number;
    session->is_held = true;
    result = QX_CLI_CLAIM_GRANTED;
  }
  qx_json_free(answer);
  return result;
}

qx_cli_claim_result qx_cli_session_claim(qx_cli_client* client,
                                         bool is_take_over,
                                         qx_cli_session* session,
                                         ft_err* error) {
  memset(session, 0, sizeof *session);
  qx_cli_reply reply;
  const char* path = is_take_over ? "/api/session?force=1" : "/api/session";
  qx_cli_stop_flag* stop_or_null = client->stop_or_null;
  client->stop_or_null = NULL;
  qx_cli_exchange exchange =
    qx_cli_client_request(client, "POST", path, "", &reply, error);
  client->stop_or_null = stop_or_null;
  if(exchange != QX_CLI_EXCHANGED) return QX_CLI_CLAIM_UNREACHABLE;
  qx_cli_claim_result result = reply.status_code == HTTP_OK
                                 ? read_grant(&reply, session, error)
                                 : read_refusal(&reply, error);
  qx_cli_reply_free(&reply);
  return result;
}

static void wait_ms(uint32_t milliseconds) {
  struct timespec pause = {0, (long)milliseconds * NS_PER_MS};
  nanosleep(&pause, NULL);
}

int32_t qx_cli_session_release(qx_cli_client* client, qx_cli_session* session,
                               uint32_t wait_for_the_job_to_end_ms,
                               ft_err* error) {
  if(session->is_held == false) return 0;
  qx_cli_stop_flag* stop_or_null = client->stop_or_null;
  client->stop_or_null = NULL;
  int32_t result = -1;
  for(uint32_t waited_ms = 0;; waited_ms += RELEASE_RETRY_EVERY_MS) {
    qx_cli_reply reply;
    if(qx_cli_client_request(client, "DELETE", "/api/session", session->token,
                             &reply, error) != QX_CLI_EXCHANGED) {
      break;
    }
    int32_t status_code = reply.status_code;
    qx_cli_reply_free(&reply);
    if(status_code == HTTP_OK || status_code == HTTP_FORBIDDEN) {
      session->is_held = false;
      result = 0;
      break;
    }
    if(status_code != HTTP_CONFLICT ||
       waited_ms >= wait_for_the_job_to_end_ms) {
      ft_fail(error, "DELETE /api/session: %d", status_code);
      break;
    }
    wait_ms(RELEASE_RETRY_EVERY_MS);
  }
  client->stop_or_null = stop_or_null;
  return result;
}
