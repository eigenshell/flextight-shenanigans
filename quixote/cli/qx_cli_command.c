/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qx_cli_command.h"

#include <stdio.h>
#include <stdlib.h>

#include "qx_text.h"

#define RELEASE_WAITS_FOR_A_STOPPING_TASK_MS 10000
#define TEXT_FILE_BYTES_MAX ((size_t)1024 * 1024)

typedef struct json_line {
  const char* event;
  const qx_cli_json_field* fields;
  size_t field_count;
} json_line;

static void write_field_value(const qx_cli_json_field* field,
                              ft_text_buffer* buffer) {
  switch(field->kind) {
    case QX_CLI_FIELD_TEXT:
      qx_json_write_string(field->text, buffer);
      break;
    case QX_CLI_FIELD_NUMBER:
      qx_json_write_js_number(field->number, buffer);
      break;
    case QX_CLI_FIELD_JSON:
      qx_json_write(field->value, buffer);
      break;
  }
}

static int32_t write_json_line(const void* context, ft_text_buffer* buffer,
                               ft_err* error) {
  (void)error;
  const json_line* line = context;
  ft_append_text(buffer, "{\"event\":");
  qx_json_write_string(line->event, buffer);
  for(size_t index = 0; index < line->field_count; index++) {
    ft_append_text(buffer, ",");
    qx_json_write_string(line->fields[index].key, buffer);
    ft_append_text(buffer, ":");
    write_field_value(&line->fields[index], buffer);
  }
  ft_append_text(buffer, "}");
  return 0;
}

void qx_cli_print_json_line(const char* event, const qx_cli_json_field* fields,
                            size_t field_count) {
  json_line line = {event, fields, field_count};
  char* text = qx_write_into_new_text(write_json_line, &line, NULL);
  if(text == NULL) return;
  printf("%s\n", text);
  fflush(stdout);
  free(text);
}

const char* qx_cli_text_member_or_empty(const qx_json* object,
                                        const char* key) {
  const qx_json* member = qx_json_get(object, key);
  if(member == NULL || member->type != QX_JSON_STRING) return "";
  return member->string;
}

double qx_cli_number_member_or_zero(const qx_json* object, const char* key) {
  const qx_json* member = qx_json_get(object, key);
  if(member == NULL || member->type != QX_JSON_NUMBER) return 0;
  return member->number;
}

qx_cli_exit qx_cli_exit_for_exchange(qx_cli_exchange exchange,
                                     const ft_err* error) {
  switch(exchange) {
    case QX_CLI_EXCHANGED:
      return QX_CLI_EXIT_OK;
    case QX_CLI_REFUSED:
      fprintf(stderr, "qx: %s\n", error->message);
      return QX_CLI_EXIT_FAILED;
    case QX_CLI_UNREACHABLE:
      fprintf(stderr, "qx: %s\n", error->message);
      return QX_CLI_EXIT_UNREACHABLE;
    case QX_CLI_STOPPED:
      fprintf(stderr, "qx: stopped\n");
      return QX_CLI_EXIT_FAILED;
  }
  return QX_CLI_EXIT_FAILED;
}

qx_cli_exit qx_cli_say_unexpected_reply(const char* request,
                                        const qx_cli_reply* reply) {
  fprintf(stderr, "qx: %s: %d %s\n", request, reply->status_code, reply->body);
  return QX_CLI_EXIT_FAILED;
}

char* qx_cli_read_text_file_or_null(const char* path, ft_err* error) {
  FILE* file = fopen(path, "rb");
  if(file == NULL) {
    ft_fail(error, "%s: cannot be read", path);
    return NULL;
  }
  char* text = malloc(TEXT_FILE_BYTES_MAX + 1);
  size_t length =
    text != NULL ? fread(text, 1, TEXT_FILE_BYTES_MAX + 1, file) : 0;
  bool is_read_whole = text != NULL && ferror(file) == 0;
  fclose(file);
  if(is_read_whole == false || length > TEXT_FILE_BYTES_MAX) {
    free(text);
    ft_fail(error, "%s: not read, or larger than %lu bytes", path,
            (unsigned long)TEXT_FILE_BYTES_MAX);
    return NULL;
  }
  text[length] = '\0';
  return text;
}

qx_cli_exit qx_cli_claim_control(qx_cli_client* client, bool is_take_over,
                                 qx_cli_session* session) {
  ft_err error = {""};
  switch(qx_cli_session_claim(client, is_take_over, session, &error)) {
    case QX_CLI_CLAIM_GRANTED:
      fprintf(stderr, "qx: in control (epoch %u)\n", (unsigned)session->epoch);
      return QX_CLI_EXIT_OK;
    case QX_CLI_CLAIM_HELD:
    case QX_CLI_CLAIM_BUSY:
      fprintf(stderr,
              "qx: %s; --take-over takes control from it (its job ends)\n",
              error.message);
      return QX_CLI_EXIT_SESSION_REFUSED;
    case QX_CLI_CLAIM_FAILED:
      fprintf(stderr, "qx: %s\n", error.message);
      return QX_CLI_EXIT_FAILED;
    case QX_CLI_CLAIM_UNREACHABLE:
      fprintf(stderr, "qx: %s\n", error.message);
      return QX_CLI_EXIT_UNREACHABLE;
  }
  return QX_CLI_EXIT_FAILED;
}

void qx_cli_release_control(qx_cli_client* client, qx_cli_session* session) {
  ft_err error = {""};
  if(qx_cli_session_release(
       client, session, RELEASE_WAITS_FOR_A_STOPPING_TASK_MS, &error) != 0) {
    fprintf(stderr, "qx: control not released: %s\n", error.message);
    return;
  }
  fprintf(stderr, "qx: control released\n");
}
