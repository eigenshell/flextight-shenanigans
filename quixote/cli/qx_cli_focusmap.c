/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qx_cli_focusmap.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "qx_cli_session.h"
#include "qx_json.h"

#define HTTP_OK 200
#define FOCUSMAP_PATH "/api/focusmap"
#define FOCUSMAP_STATUS_PATH "/api/focusmap/status"
#define FOCUSMAP_FILE_BYTES_MAX ((size_t)1024 * 1024)

static char* get_text_or_null(qx_cli_client* client, const char* path,
                              const char* token, ft_err* error) {
  qx_cli_reply reply;
  if(qx_cli_client_request(client, "GET", path, token, &reply, error) !=
     QX_CLI_EXCHANGED) {
    return NULL;
  }
  char* text = NULL;
  if(reply.status_code == HTTP_OK) {
    text = malloc(reply.body_length + 1);
    if(text != NULL) {
      memcpy(text, reply.body, reply.body_length);
      text[reply.body_length] = '\0';
    }
  }
  qx_cli_reply_free(&reply);
  return text;
}

int32_t qx_cli_focusmap_boot(qx_cli_client* client, const char* token,
                             ftw* engine, ft_err* error) {
  char* map = get_text_or_null(client, FOCUSMAP_PATH, token, error);
  char* status = get_text_or_null(client, FOCUSMAP_STATUS_PATH, token, error);
  const char* map_or_empty = map != NULL ? map : "";
  const char* status_or_null = status != NULL ? status : "null";
  int result = ftw_focusmap_boot(engine, map_or_empty, strlen(map_or_empty),
                                 status_or_null, strlen(status_or_null));
  free(map);
  free(status);
  if(result < 0) return ft_fail(error, "focus map: %s", ftw_error(engine));
  if(ftw_out_len(engine) > 0) {
    fprintf(stderr, "qx: %.*s\n", (int)ftw_out_len(engine),
            (const char*)ftw_out(engine));
  }
  return 0;
}

static qx_cli_exit put_text(qx_cli_client* client, const char* token,
                            const char* text, double* changed) {
  ft_err error = {""};
  qx_cli_reply reply;
  qx_cli_exchange exchange = qx_cli_client_send(client, "PUT", FOCUSMAP_PATH,
                                                token, text, &reply, &error);
  if(exchange != QX_CLI_EXCHANGED) {
    return qx_cli_exit_for_exchange(exchange, &error);
  }
  qx_cli_exit result = QX_CLI_EXIT_OK;
  qx_json* answer = qx_json_parse(reply.body, reply.body_length, NULL);
  if(reply.status_code != HTTP_OK) {
    result = qx_cli_say_unexpected_reply("PUT " FOCUSMAP_PATH, &reply);
  } else {
    *changed = qx_cli_number_member_or_zero(answer, "changed");
  }
  qx_json_free(answer);
  qx_cli_reply_free(&reply);
  return result;
}

void qx_cli_focusmap_put_line(qx_cli_client* client, const char* token,
                              const char* line) {
  double changed = 0;
  if(put_text(client, token, line, &changed) != QX_CLI_EXIT_OK) {
    fprintf(stderr, "qx: focus map: not updated\n");
  }
}

static char* read_file_or_null(const char* path, ft_err* error) {
  FILE* file = fopen(path, "rb");
  if(file == NULL) {
    ft_fail(error, "%s: cannot be read", path);
    return NULL;
  }
  char* text = malloc(FOCUSMAP_FILE_BYTES_MAX + 1);
  size_t length =
    text != NULL ? fread(text, 1, FOCUSMAP_FILE_BYTES_MAX + 1, file) : 0;
  bool is_read_whole = text != NULL && ferror(file) == 0;
  fclose(file);
  if(is_read_whole == false || length > FOCUSMAP_FILE_BYTES_MAX) {
    free(text);
    ft_fail(error, "%s: not read, or larger than %lu bytes", path,
            (unsigned long)FOCUSMAP_FILE_BYTES_MAX);
    return NULL;
  }
  text[length] = '\0';
  return text;
}

static qx_cli_exit show_the_map(qx_cli_client* client, const char* token,
                                bool is_json) {
  ft_err error = {""};
  qx_cli_reply reply;
  qx_cli_exchange exchange =
    qx_cli_client_request(client, "GET", FOCUSMAP_PATH, token, &reply, &error);
  if(exchange != QX_CLI_EXCHANGED) {
    return qx_cli_exit_for_exchange(exchange, &error);
  }
  qx_cli_exit result = QX_CLI_EXIT_OK;
  if(reply.status_code != HTTP_OK) {
    result = qx_cli_say_unexpected_reply("GET " FOCUSMAP_PATH, &reply);
  } else if(is_json) {
    char* text = malloc(reply.body_length + 1);
    if(text == NULL) {
      fprintf(stderr, "qx: out of memory\n");
      result = QX_CLI_EXIT_FAILED;
    } else {
      memcpy(text, reply.body, reply.body_length);
      text[reply.body_length] = '\0';
      qx_cli_json_field field = {"text", QX_CLI_FIELD_TEXT, text, 0, NULL};
      qx_cli_print_json_line("focusmap", &field, 1);
      free(text);
    }
  } else {
    fwrite(reply.body, 1, reply.body_length, stdout);
    fflush(stdout);
  }
  qx_cli_reply_free(&reply);
  return result;
}

static qx_cli_exit merge_the_file(qx_cli_client* client, const char* token,
                                  const char* path, bool is_json) {
  ft_err error = {""};
  char* text = read_file_or_null(path, &error);
  if(text == NULL) {
    fprintf(stderr, "qx: %s\n", error.message);
    return QX_CLI_EXIT_FAILED;
  }
  double changed = 0;
  qx_cli_exit result = put_text(client, token, text, &changed);
  free(text);
  if(result != QX_CLI_EXIT_OK) return result;
  if(is_json) {
    qx_cli_json_field field = {"changed", QX_CLI_FIELD_NUMBER, NULL, changed,
                               NULL};
    qx_cli_print_json_line("focusmap", &field, 1);
  }
  fprintf(stderr, "qx: focus map: %.0f record%s changed\n", changed,
          changed == 1 ? "" : "s");
  return QX_CLI_EXIT_OK;
}

qx_cli_exit qx_cli_focusmap(qx_cli_client* client,
                            const qx_cli_focusmap_options* options) {
  qx_cli_session session;
  qx_cli_exit result =
    qx_cli_claim_control(client, options->is_take_over, &session);
  if(result != QX_CLI_EXIT_OK) return result;
  switch(options->action) {
    case QX_CLI_FOCUSMAP_GET:
      result = show_the_map(client, session.token, options->is_json);
      break;
    case QX_CLI_FOCUSMAP_PUT:
      result = merge_the_file(client, session.token, options->file_or_null,
                              options->is_json);
      break;
  }
  qx_cli_release_control(client, &session);
  return result;
}
