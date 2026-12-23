/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qx_cli_faulty.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "qx_cli_session.h"

#define HTTP_OK 200
#define HTTP_NOT_FOUND 404
#define FAULTY_PATH "/api/faulty.txt"

int32_t qx_cli_faulty_read_file(const char* path, ft_defects* defects_out,
                                ft_err* error) {
  char* text = qx_cli_read_text_file_or_null(path, error);
  if(text == NULL) return -1;
  int32_t parsed = ft_parse_defects(text, strlen(text), defects_out, error);
  free(text);
  return parsed;
}

static qx_cli_exit show_the_list(qx_cli_client* client, const char* token,
                                 bool is_json) {
  ft_err error = {""};
  qx_cli_reply reply;
  qx_cli_exchange exchange =
    qx_cli_client_request(client, "GET", FAULTY_PATH, token, &reply, &error);
  if(exchange != QX_CLI_EXCHANGED) {
    return qx_cli_exit_for_exchange(exchange, &error);
  }
  bool is_stored = reply.status_code == HTTP_OK && reply.body_length > 0;
  qx_cli_exit result = QX_CLI_EXIT_OK;
  if(reply.status_code != HTTP_OK && reply.status_code != HTTP_NOT_FOUND) {
    result = qx_cli_say_unexpected_reply("GET " FAULTY_PATH, &reply);
  } else {
    const char* text = is_stored ? reply.body : "";
    if(is_stored == false) fprintf(stderr, "qx: no faulty pixels stored\n");
    if(is_json) {
      qx_cli_json_field field = {"text", QX_CLI_FIELD_TEXT, text, 0, NULL};
      qx_cli_print_json_line("faulty", &field, 1);
    } else {
      fputs(text, stdout);
      fflush(stdout);
    }
  }
  qx_cli_reply_free(&reply);
  return result;
}

static qx_cli_exit store_the_file(qx_cli_client* client, const char* token,
                                  const char* path) {
  ft_err error = {""};
  char* text = qx_cli_read_text_file_or_null(path, &error);
  if(text == NULL) {
    fprintf(stderr, "qx: %s\n", error.message);
    return QX_CLI_EXIT_FAILED;
  }
  qx_cli_reply reply;
  qx_cli_exchange exchange =
    qx_cli_client_send(client, "PUT", FAULTY_PATH, token, text, &reply, &error);
  free(text);
  if(exchange != QX_CLI_EXCHANGED) {
    return qx_cli_exit_for_exchange(exchange, &error);
  }
  qx_cli_exit result = QX_CLI_EXIT_OK;
  if(reply.status_code != HTTP_OK) {
    result = qx_cli_say_unexpected_reply("PUT " FAULTY_PATH, &reply);
  } else {
    fprintf(stderr, "qx: faulty pixels stored, from the next task on\n");
  }
  qx_cli_reply_free(&reply);
  return result;
}

qx_cli_exit qx_cli_faulty(qx_cli_client* client,
                          const qx_cli_faulty_options* options) {
  qx_cli_session session;
  qx_cli_exit result =
    qx_cli_claim_control(client, options->is_take_over, &session);
  if(result != QX_CLI_EXIT_OK) return result;
  switch(options->action) {
    case QX_CLI_FAULTY_GET:
      result = show_the_list(client, session.token, options->is_json);
      break;
    case QX_CLI_FAULTY_PUT:
      result = store_the_file(client, session.token, options->file_or_null);
      break;
  }
  qx_cli_release_control(client, &session);
  return result;
}
