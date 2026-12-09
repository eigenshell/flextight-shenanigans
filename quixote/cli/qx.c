/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _POSIX_C_SOURCE 200809L
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "qx_cli_address.h"
#include "qx_cli_client.h"
#include "qx_cli_session.h"
#include "qx_cli_sse.h"
#include "qx_cli_trust.h"
#include "qx_json.h"
#include "qx_text.h"

#define ADDRESS_OPTION "--sancho"
#define ADDRESS_VARIABLE "SANCHO_URL"
#define HTTP_OK 200
#define HTTP_NOT_FOUND 404
#define EVENT_STREAM_SILENT_AT_MOST_MS 60000
#define RELEASE_WAITS_FOR_A_STOPPING_TASK_MS 10000
#define TASK_ID_DIGITS_MAX 9
#define PATH_BYTES 64
#define TASKS_A_QUEUE_HOLDS 32
#define UNKNOWN_ARGUMENT_TEXT_BYTES 256

typedef enum qx_cli_exit {
  QX_CLI_EXIT_OK = 0,
  QX_CLI_EXIT_FAILED = 1,
  QX_CLI_EXIT_BAD_COMMAND_LINE = 2,
  QX_CLI_EXIT_SESSION_REFUSED = 3,
  QX_CLI_EXIT_UNREACHABLE = 4
} qx_cli_exit;

typedef enum command {
  COMMAND_NONE,
  COMMAND_STATUS,
  COMMAND_WATCH,
  COMMAND_STOP,
  COMMAND_HELP
} command;

typedef struct options {
  command chosen;
  const char* url_or_null;
  const char* fingerprint_or_null;
  const char* task_id_or_null;
  bool is_plain_http_allowed;
  bool is_json;
  bool is_take_over;
  bool is_queued_only;
} options;

typedef enum field_kind { FIELD_TEXT, FIELD_NUMBER, FIELD_JSON } field_kind;

typedef struct json_field {
  const char* key;
  field_kind kind;
  const char* text;
  double number;
  const qx_json* value;
} json_field;

typedef struct json_line {
  const char* event;
  const json_field* fields;
  size_t field_count;
} json_line;

typedef struct watch_state {
  bool is_json;
} watch_state;

static volatile sig_atomic_t g_stop_requested;

static void note_stop_request(int signal_number) {
  (void)signal_number;
  g_stop_requested = 1;
}

static void catch_stop_signals(void) {
  struct sigaction on_stop;
  memset(&on_stop, 0, sizeof on_stop);
  on_stop.sa_handler = note_stop_request;
  sigemptyset(&on_stop.sa_mask);
  sigaction(SIGINT, &on_stop, NULL);
  sigaction(SIGTERM, &on_stop, NULL);
  struct sigaction ignore;
  memset(&ignore, 0, sizeof ignore);
  ignore.sa_handler = SIG_IGN;
  sigemptyset(&ignore.sa_mask);
  sigaction(SIGPIPE, &ignore, NULL);
}

static void print_usage(FILE* out) {
  fprintf(out,
          "usage: qx [options] status\n"
          "       qx [options] watch\n"
          "       qx [options] [--take-over] stop [ID | --queued]\n"
          "\n"
          "  %s URL         the scanner, https://host[:port] (or %s)\n"
          "  --fingerprint SHA  trust only the certificate with this SHA-256\n"
          "  --no-tls           allow a plain http:// address\n"
          "  --json             one JSON event per line on stdout\n"
          "  --take-over        take control from the page in control "
          "(its job ends)\n"
          "\n"
          "status   the scanner software's version\n"
          "watch    the queue, the session and the tasks' lines, as they "
          "come\n"
          "stop     stop task ID, the running task, or (--queued) drop the "
          "queued ones\n"
          "\n"
          "exit: 0 done, 1 failed, 2 bad command line, 3 another is in "
          "control,\n"
          "      4 scanner unreachable or its certificate refused\n",
          ADDRESS_OPTION, ADDRESS_VARIABLE);
}

static qx_cli_exit refuse_command_line(const char* reason) {
  fprintf(stderr, "qx: %s\n", reason);
  print_usage(stderr);
  return QX_CLI_EXIT_BAD_COMMAND_LINE;
}

static command command_named(const char* name) {
  if(strcmp(name, "status") == 0) return COMMAND_STATUS;
  if(strcmp(name, "watch") == 0) return COMMAND_WATCH;
  if(strcmp(name, "stop") == 0) return COMMAND_STOP;
  if(strcmp(name, "help") == 0) return COMMAND_HELP;
  return COMMAND_NONE;
}

static bool takes_option_value(int argc, char** argv, int* at, const char* name,
                               const char** value) {
  size_t name_length = strlen(name);
  const char* argument = argv[*at];
  if(strncmp(argument, name, name_length) != 0) return false;
  if(argument[name_length] == '=') {
    *value = argument + name_length + 1;
    return true;
  }
  if(argument[name_length] != '\0' || *at + 1 >= argc) return false;
  *at += 1;
  *value = argv[*at];
  return true;
}

static bool takes_flag(const char* argument, const char* name, bool* flag) {
  if(strcmp(argument, name) != 0) return false;
  *flag = true;
  return true;
}

static bool takes_positional(const char* argument, options* chosen) {
  if(argument[0] == '-') return false;
  if(chosen->chosen == COMMAND_NONE) {
    chosen->chosen = command_named(argument);
    return chosen->chosen != COMMAND_NONE;
  }
  if(chosen->chosen == COMMAND_STOP && chosen->task_id_or_null == NULL) {
    chosen->task_id_or_null = argument;
    return true;
  }
  return false;
}

static bool is_task_id(const char* text) {
  size_t digits = strlen(text);
  if(digits == 0 || digits > TASK_ID_DIGITS_MAX) return false;
  for(size_t index = 0; index < digits; index++) {
    if(text[index] < '0' || text[index] > '9') return false;
  }
  return strtoul(text, NULL, 10) > 0;
}

static const char* command_line_mistake_or_null(const options* chosen) {
  if(chosen->chosen == COMMAND_NONE) return "no command";
  if(chosen->chosen == COMMAND_HELP) return NULL;
  if(chosen->is_take_over && chosen->chosen != COMMAND_STOP) {
    return "--take-over is for commands that take control (stop)";
  }
  if(chosen->is_queued_only && chosen->chosen != COMMAND_STOP) {
    return "--queued is for stop";
  }
  if(chosen->is_queued_only && chosen->task_id_or_null != NULL) {
    return "stop takes an ID or --queued, not both";
  }
  if(chosen->task_id_or_null != NULL &&
     is_task_id(chosen->task_id_or_null) == false) {
    return "a task ID is a whole number from 1";
  }
  if(chosen->url_or_null == NULL || chosen->url_or_null[0] == '\0') {
    return "no scanner address: give " ADDRESS_OPTION
           " URL or set " ADDRESS_VARIABLE;
  }
  return NULL;
}

static bool read_command_line(int argc, char** argv, options* chosen,
                              const char** mistake) {
  memset(chosen, 0, sizeof *chosen);
  for(int at = 1; at < argc; at++) {
    const char* argument = argv[at];
    bool is_known =
      takes_option_value(argc, argv, &at, ADDRESS_OPTION,
                         &chosen->url_or_null) ||
      takes_option_value(argc, argv, &at, "--fingerprint",
                         &chosen->fingerprint_or_null) ||
      takes_flag(argument, "--no-tls", &chosen->is_plain_http_allowed) ||
      takes_flag(argument, "--json", &chosen->is_json) ||
      takes_flag(argument, "--take-over", &chosen->is_take_over) ||
      takes_flag(argument, "--queued", &chosen->is_queued_only) ||
      takes_positional(argument, chosen);
    if(strcmp(argument, "--help") == 0 || strcmp(argument, "-h") == 0) {
      chosen->chosen = COMMAND_HELP;
      return true;
    }
    if(is_known == false) {
      static char unknown[UNKNOWN_ARGUMENT_TEXT_BYTES];
      snprintf(unknown, sizeof unknown, "%s: unknown argument", argument);
      *mistake = unknown;
      return false;
    }
  }
  if(chosen->url_or_null == NULL) {
    chosen->url_or_null = getenv(ADDRESS_VARIABLE);
  }
  *mistake = command_line_mistake_or_null(chosen);
  return *mistake == NULL;
}

static void print_notice(void* context, const char* notice) {
  (void)context;
  fprintf(stderr, "qx: %s\n", notice);
}

static const char* address_mistake_or_null(const qx_cli_address* address,
                                           const options* chosen) {
  if(address->is_tls && chosen->is_plain_http_allowed) {
    return "--no-tls is for an http:// address only";
  }
  if(address->is_tls == false && chosen->is_plain_http_allowed == false) {
    return "an http:// address is plain text: pass --no-tls to allow it";
  }
  if(address->is_tls == false && chosen->fingerprint_or_null != NULL) {
    return "--fingerprint is for an https:// address";
  }
  return NULL;
}

static qx_cli_exit set_up_client(const options* chosen, qx_cli_client* client) {
  memset(client, 0, sizeof *client);
  ft_err error = {""};
  if(qx_cli_address_parse(chosen->url_or_null, &client->address, &error) != 0) {
    return refuse_command_line(error.message);
  }
  const char* mistake = address_mistake_or_null(&client->address, chosen);
  if(mistake != NULL) return refuse_command_line(mistake);
  if(chosen->fingerprint_or_null != NULL &&
     qx_cli_trust_read_fingerprint(chosen->fingerprint_or_null,
                                   client->pinned_or_empty, &error) != 0) {
    return refuse_command_line(error.message);
  }
  if(client->address.is_tls &&
     qx_cli_trust_file_path(client->trust_path, &error) != 0) {
    fprintf(stderr, "qx: %s\n", error.message);
    return QX_CLI_EXIT_FAILED;
  }
  client->stop_or_null = &g_stop_requested;
  client->on_notice = print_notice;
  return QX_CLI_EXIT_OK;
}

static void write_field_value(const json_field* field, ft_text_buffer* buffer) {
  switch(field->kind) {
    case FIELD_TEXT:
      qx_json_write_string(field->text, buffer);
      break;
    case FIELD_NUMBER:
      qx_json_write_js_number(field->number, buffer);
      break;
    case FIELD_JSON:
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

static void print_json_line(const char* event, const json_field* fields,
                            size_t field_count) {
  json_line line = {event, fields, field_count};
  char* text = qx_write_into_new_text(write_json_line, &line, NULL);
  if(text == NULL) return;
  printf("%s\n", text);
  fflush(stdout);
  free(text);
}

static const char* text_member_or_empty(const qx_json* object,
                                        const char* key) {
  const qx_json* member = qx_json_get(object, key);
  if(member == NULL || member->type != QX_JSON_STRING) return "";
  return member->string;
}

static double number_member_or_zero(const qx_json* object, const char* key) {
  const qx_json* member = qx_json_get(object, key);
  if(member == NULL || member->type != QX_JSON_NUMBER) return 0;
  return member->number;
}

static qx_cli_exit exit_for_exchange(qx_cli_exchange exchange,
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

static qx_cli_exit say_unexpected_reply(const char* request,
                                        const qx_cli_reply* reply) {
  fprintf(stderr, "qx: %s: %d %s\n", request, reply->status_code, reply->body);
  return QX_CLI_EXIT_FAILED;
}

static qx_cli_exit show_status(qx_cli_client* client, bool is_json) {
  ft_err error = {""};
  qx_cli_reply reply;
  qx_cli_exchange exchange =
    qx_cli_client_request(client, "GET", "/api/status", "", &reply, &error);
  if(exchange != QX_CLI_EXCHANGED) return exit_for_exchange(exchange, &error);
  qx_cli_exit result = QX_CLI_EXIT_OK;
  qx_json* status = qx_json_parse(reply.body, reply.body_length, NULL);
  if(reply.status_code != HTTP_OK || qx_json_is_object(status) == false) {
    result = say_unexpected_reply("GET /api/status", &reply);
  } else if(is_json) {
    json_field version = {"version", FIELD_JSON, NULL, 0,
                          qx_json_get(status, "version")};
    print_json_line("status", &version, version.value != NULL ? 1 : 0);
  } else {
    printf("version %s\n", text_member_or_empty(status, "version"));
    fflush(stdout);
  }
  qx_json_free(status);
  qx_cli_reply_free(&reply);
  return result;
}

static void print_task_words(const qx_json* task, bool is_first) {
  const char* reason = text_member_or_empty(task, "reason");
  printf("%s#%.0f %s %s %s%s%s%s", is_first ? " " : ", ",
         number_member_or_zero(task, "id"), text_member_or_empty(task, "kind"),
         text_member_or_empty(task, "name"),
         text_member_or_empty(task, "state"), reason[0] != '\0' ? " (" : "",
         reason, reason[0] != '\0' ? ")" : "");
}

static void print_queue_words(const qx_json* queue) {
  const qx_json* tasks = qx_json_get(queue, "tasks");
  printf("queue:");
  bool is_first = true;
  if(tasks != NULL && tasks->type == QX_JSON_ARRAY) {
    for(const qx_json* task = tasks->first; task != NULL; task = task->next) {
      print_task_words(task, is_first);
      is_first = false;
    }
  }
  if(is_first) printf(" empty");
  const qx_json* is_park_failed = qx_json_get(queue, "is_park_failed");
  if(is_park_failed != NULL &&
     is_park_failed->type == QX_JSON_BOOL &&
     is_park_failed->is_true) {
    printf("; the scanner did not park");
  }
  printf("\n");
}

static void print_session_words(const qx_json* session) {
  const qx_json* has_controller = qx_json_get(session, "has_controller");
  bool is_controlled = has_controller != NULL &&
                       has_controller->type == QX_JSON_BOOL &&
                       has_controller->is_true;
  printf("session: %s, epoch %.0f\n",
         is_controlled ? "in control" : "no one in control",
         number_member_or_zero(session, "epoch"));
}

static void print_event_words(const qx_cli_sse_event* event,
                              const qx_json* data_or_null) {
  if(strcmp(event->name, "queue") == 0 && data_or_null != NULL) {
    print_queue_words(data_or_null);
  } else if(strcmp(event->name, "session") == 0 && data_or_null != NULL) {
    print_session_words(data_or_null);
  } else if(strcmp(event->name, "line") == 0 && data_or_null != NULL) {
    printf("#%.0f %s\n", number_member_or_zero(data_or_null, "id"),
           text_member_or_empty(data_or_null, "text"));
  } else {
    printf("%s: %s\n", event->name, event->data);
  }
  fflush(stdout);
}

static void print_event_json(const qx_cli_sse_event* event,
                             const qx_json* data_or_null) {
  char* end = NULL;
  double id = strtod(event->id, &end);
  bool is_numbered = event->id[0] != '\0' && end != NULL && *end == '\0';
  json_field fields[2];
  size_t count = 0;
  if(is_numbered) {
    fields[count++] = (json_field){"id", FIELD_NUMBER, NULL, id, NULL};
  }
  if(data_or_null != NULL) {
    fields[count++] = (json_field){"data", FIELD_JSON, NULL, 0, data_or_null};
  } else {
    fields[count++] = (json_field){"data", FIELD_TEXT, event->data, 0, NULL};
  }
  print_json_line(event->name, fields, count);
}

static int32_t show_event(void* context, const qx_cli_sse_event* event,
                          ft_err* error) {
  (void)error;
  const watch_state* state = context;
  qx_json* data = qx_json_parse(event->data, event->data_length, NULL);
  if(state->is_json) {
    print_event_json(event, data);
  } else {
    print_event_words(event, data);
  }
  qx_json_free(data);
  return 0;
}

static int32_t feed_event_reader(void* context, const uint8_t* bytes,
                                 size_t length, ft_err* error) {
  return qx_cli_sse_reader_feed(context, bytes, length, error);
}

static qx_cli_exit watch_tasks(qx_cli_client* client, bool is_json) {
  ft_err error = {""};
  watch_state state = {is_json};
  qx_cli_sse_reader events;
  qx_cli_sse_reader_begin(&events, show_event, &state);
  qx_cli_exchange exchange = qx_cli_client_stream(
    client, "/api/tasks/events", EVENT_STREAM_SILENT_AT_MOST_MS,
    feed_event_reader, &events, &error);
  qx_cli_sse_reader_end(&events);
  if(exchange == QX_CLI_STOPPED) return QX_CLI_EXIT_OK;
  if(exchange == QX_CLI_EXCHANGED) exchange = QX_CLI_UNREACHABLE;
  return exit_for_exchange(exchange, &error);
}

static bool is_task_live(const qx_json* task) {
  const char* state = text_member_or_empty(task, "state");
  return strcmp(state, "running") == 0 || strcmp(state, "waiting") == 0;
}

static qx_cli_exit find_live_tasks(qx_cli_client* client,
                                   uint32_t ids[TASKS_A_QUEUE_HOLDS],
                                   uint32_t* count) {
  *count = 0;
  ft_err error = {""};
  qx_cli_reply reply;
  qx_cli_exchange exchange =
    qx_cli_client_request(client, "GET", "/api/tasks", "", &reply, &error);
  if(exchange != QX_CLI_EXCHANGED) return exit_for_exchange(exchange, &error);
  qx_json* queue = qx_json_parse(reply.body, reply.body_length, NULL);
  const qx_json* tasks = qx_json_get(queue, "tasks");
  qx_cli_exit result = QX_CLI_EXIT_OK;
  if(reply.status_code != HTTP_OK ||
     tasks == NULL ||
     tasks->type != QX_JSON_ARRAY) {
    result = say_unexpected_reply("GET /api/tasks", &reply);
  } else {
    for(const qx_json* task = tasks->first;
        task != NULL && *count < TASKS_A_QUEUE_HOLDS; task = task->next) {
      if(is_task_live(task)) {
        ids[(*count)++] = (uint32_t)number_member_or_zero(task, "id");
      }
    }
  }
  qx_json_free(queue);
  qx_cli_reply_free(&reply);
  return result;
}

static qx_cli_exit claim_control(qx_cli_client* client, bool is_take_over,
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

static void release_control(qx_cli_client* client, qx_cli_session* session) {
  ft_err error = {""};
  if(qx_cli_session_release(
       client, session, RELEASE_WAITS_FOR_A_STOPPING_TASK_MS, &error) != 0) {
    fprintf(stderr, "qx: control not released: %s\n", error.message);
    return;
  }
  fprintf(stderr, "qx: control released\n");
}

static qx_cli_exit stop_one_task(qx_cli_client* client,
                                 const qx_cli_session* session, uint32_t id,
                                 bool is_json) {
  char path[PATH_BYTES];
  snprintf(path, sizeof path, "/api/tasks/%u", (unsigned)id);
  ft_err error = {""};
  qx_cli_reply reply;
  qx_cli_exchange exchange = qx_cli_client_request(
    client, "DELETE", path, session->token, &reply, &error);
  if(exchange != QX_CLI_EXCHANGED) return exit_for_exchange(exchange, &error);
  qx_cli_exit result = QX_CLI_EXIT_OK;
  qx_json* answer = qx_json_parse(reply.body, reply.body_length, NULL);
  const char* was = text_member_or_empty(answer, "was");
  if(reply.status_code == HTTP_NOT_FOUND) {
    fprintf(stderr, "qx: no task %u\n", (unsigned)id);
    result = QX_CLI_EXIT_FAILED;
  } else if(reply.status_code != HTTP_OK) {
    result = say_unexpected_reply("DELETE /api/tasks", &reply);
  } else if(is_json) {
    json_field fields[] = {{"id", FIELD_NUMBER, NULL, id, NULL},
                           {"was", FIELD_TEXT, was, 0, NULL}};
    print_json_line("stop", fields, sizeof fields / sizeof fields[0]);
  } else {
    printf("task %u: %s\n", (unsigned)id, was);
    fflush(stdout);
  }
  qx_json_free(answer);
  qx_cli_reply_free(&reply);
  return result;
}

static qx_cli_exit drop_queued_tasks(qx_cli_client* client,
                                     const qx_cli_session* session,
                                     bool is_json) {
  ft_err error = {""};
  qx_cli_reply reply;
  qx_cli_exchange exchange =
    qx_cli_client_request(client, "DELETE", "/api/tasks?state=queued",
                          session->token, &reply, &error);
  if(exchange != QX_CLI_EXCHANGED) return exit_for_exchange(exchange, &error);
  qx_cli_exit result = QX_CLI_EXIT_OK;
  qx_json* answer = qx_json_parse(reply.body, reply.body_length, NULL);
  double dropped = number_member_or_zero(answer, "dropped");
  if(reply.status_code != HTTP_OK) {
    result = say_unexpected_reply("DELETE /api/tasks?state=queued", &reply);
  } else if(is_json) {
    json_field count = {"count", FIELD_NUMBER, NULL, dropped, NULL};
    print_json_line("dropped", &count, 1);
  } else {
    printf("dropped %.0f queued task%s\n", dropped, dropped == 1 ? "" : "s");
    fflush(stdout);
  }
  qx_json_free(answer);
  qx_cli_reply_free(&reply);
  return result;
}

static qx_cli_exit stop_tasks_in_control(qx_cli_client* client,
                                         const qx_cli_session* session,
                                         const options* chosen,
                                         const uint32_t* live_ids,
                                         uint32_t live_count) {
  if(chosen->is_queued_only) {
    return drop_queued_tasks(client, session, chosen->is_json);
  }
  if(chosen->task_id_or_null != NULL) {
    uint32_t id = (uint32_t)strtoul(chosen->task_id_or_null, NULL, 10);
    return stop_one_task(client, session, id, chosen->is_json);
  }
  if(live_count == 0) fprintf(stderr, "qx: no task running\n");
  qx_cli_exit result = QX_CLI_EXIT_OK;
  for(uint32_t index = 0; index < live_count && result == QX_CLI_EXIT_OK;
      index++) {
    result = stop_one_task(client, session, live_ids[index], chosen->is_json);
  }
  return result;
}

static qx_cli_exit stop_tasks(qx_cli_client* client, const options* chosen) {
  uint32_t live_ids[TASKS_A_QUEUE_HOLDS];
  uint32_t live_count = 0;
  bool is_running_ones =
    chosen->is_queued_only == false && chosen->task_id_or_null == NULL;
  if(is_running_ones) {
    qx_cli_exit found = find_live_tasks(client, live_ids, &live_count);
    if(found != QX_CLI_EXIT_OK) return found;
  }
  qx_cli_session session;
  qx_cli_exit claimed = claim_control(client, chosen->is_take_over, &session);
  if(claimed != QX_CLI_EXIT_OK) return claimed;
  qx_cli_exit result = QX_CLI_EXIT_FAILED;
  if(g_stop_requested == 0) {
    result =
      stop_tasks_in_control(client, &session, chosen, live_ids, live_count);
  } else {
    fprintf(stderr, "qx: stopped\n");
  }
  release_control(client, &session);
  return result;
}

static qx_cli_exit run_command(qx_cli_client* client, const options* chosen) {
  switch(chosen->chosen) {
    case COMMAND_STATUS:
      return show_status(client, chosen->is_json);
    case COMMAND_WATCH:
      return watch_tasks(client, chosen->is_json);
    case COMMAND_STOP:
      return stop_tasks(client, chosen);
    case COMMAND_NONE:
    case COMMAND_HELP:
      break;
  }
  return QX_CLI_EXIT_BAD_COMMAND_LINE;
}

int main(int argc, char** argv) {
  options chosen;
  const char* mistake = NULL;
  if(read_command_line(argc, argv, &chosen, &mistake) == false) {
    return refuse_command_line(mistake);
  }
  if(chosen.chosen == COMMAND_HELP) {
    print_usage(stdout);
    return QX_CLI_EXIT_OK;
  }
  catch_stop_signals();
  qx_cli_client client;
  qx_cli_exit set_up = set_up_client(&chosen, &client);
  if(set_up != QX_CLI_EXIT_OK) return set_up;
  qx_cli_exit result = run_command(&client, &chosen);
  qx_cli_client_close(&client);
  return result;
}
