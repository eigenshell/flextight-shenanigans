/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _POSIX_C_SOURCE 200809L
#include "qx_cli_setup.h"

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#include "ft_text.h"
#include "qx_json.h"

#define HTTP_OK 200
#define HTTP_ACCEPTED 202
#define STATUS_PATH "/setup/status"
#define SCAN_PATH "/setup/scan"
#define JOIN_PATH "/setup/join"
#define DONE_PATH "/setup/done"
#ifndef POLL_MS
#define POLL_MS 700
#endif
#define PAUSE_AFTER_A_REQUEST_LOST_IN_THE_JOINS_CHANNEL_SWITCH_MS (2 * POLL_MS)
#define JOIN_WAIT_AT_MOST_MS 90000
#define PASSWORD_BYTES 256
#define JOIN_BODY_BYTES 1024
#define REQUEST_WORDS_BYTES 64
#define NANOSECONDS_PER_MILLISECOND 1000000L
#define MILLISECONDS_PER_SECOND 1000

typedef enum setup_state {
  SETUP_IDLE,
  SETUP_JOINING,
  SETUP_CONNECTED,
  SETUP_FAILED,
  SETUP_DONE,
  SETUP_MANAGED,
  SETUP_UNKNOWN
} setup_state;

typedef enum secret_source {
  SECRET_NONE_FOR_AN_OPEN_NETWORK,
  SECRET_FROM_THE_FILE,
  SECRET_FROM_THE_TERMINAL,
  SECRET_NOWHERE_TO_ASK
} secret_source;

static void wipe_secret(char* secret, size_t length) {
  volatile char* byte = secret;
  for(size_t index = 0; index < length; index++) byte[index] = '\0';
}

static void pause_ms(uint32_t milliseconds) {
  struct timespec pause = {milliseconds / MILLISECONDS_PER_SECOND,
                           (long)(milliseconds % MILLISECONDS_PER_SECOND) *
                             NANOSECONDS_PER_MILLISECOND};
  while(nanosleep(&pause, &pause) != 0 && errno == EINTR) {
  }
}

static uint64_t now_ms(void) {
  struct timespec now;
  clock_gettime(CLOCK_MONOTONIC, &now);
  return (uint64_t)now.tv_sec * MILLISECONDS_PER_SECOND +
         (uint64_t)now.tv_nsec / NANOSECONDS_PER_MILLISECOND;
}

static setup_state classify_state(const qx_json* status) {
  const qx_json* state = qx_json_get(status, "state");
  if(qx_json_string_is(state, "idle")) return SETUP_IDLE;
  if(qx_json_string_is(state, "joining")) return SETUP_JOINING;
  if(qx_json_string_is(state, "connected")) return SETUP_CONNECTED;
  if(qx_json_string_is(state, "failed")) return SETUP_FAILED;
  if(qx_json_string_is(state, "done")) return SETUP_DONE;
  if(qx_json_string_is(state, "managed")) return SETUP_MANAGED;
  return SETUP_UNKNOWN;
}

static qx_cli_exit exchange_json(qx_cli_client* client, const char* method,
                                 const char* path, const char* body_or_null,
                                 int32_t* status_code, qx_json** answer) {
  ft_err error = {""};
  qx_cli_reply reply;
  qx_cli_exchange exchange =
    body_or_null != NULL
      ? qx_cli_client_send(client, method, path, "", body_or_null, &reply,
                           &error)
      : qx_cli_client_request(client, method, path, "", &reply, &error);
  *answer = NULL;
  if(exchange != QX_CLI_EXCHANGED)
    return qx_cli_exit_for_exchange(exchange, &error);
  *status_code = reply.status_code;
  *answer = qx_json_parse(reply.body, reply.body_length, NULL);
  qx_cli_exit result = QX_CLI_EXIT_OK;
  if(qx_json_is_object(*answer) == false) {
    char request[REQUEST_WORDS_BYTES];
    snprintf(request, sizeof request, "%s %s", method, path);
    result = qx_cli_say_unexpected_reply(request, &reply);
    qx_json_free(*answer);
    *answer = NULL;
  }
  qx_cli_reply_free(&reply);
  return result;
}

static qx_cli_exit refuse_with_the_answer(const char* request,
                                          int32_t status_code,
                                          const qx_json* answer) {
  fprintf(stderr, "qx: %s: %d %s\n", request, (int)status_code,
          qx_cli_text_member_or_empty(answer, "error"));
  return QX_CLI_EXIT_FAILED;
}

static qx_cli_exit ask_status(qx_cli_client* client, qx_json** status) {
  int32_t status_code = 0;
  qx_cli_exit result =
    exchange_json(client, "GET", STATUS_PATH, NULL, &status_code, status);
  if(result != QX_CLI_EXIT_OK) return result;
  if(status_code != HTTP_OK) {
    result = refuse_with_the_answer("GET " STATUS_PATH, status_code, *status);
    qx_json_free(*status);
    *status = NULL;
  }
  return result;
}

static qx_cli_exit scan_networks(qx_cli_client* client, qx_cli_stop_flag* stop,
                                 qx_json** scan) {
  int32_t status_code = 0;
  qx_json* started = NULL;
  qx_cli_exit result =
    exchange_json(client, "POST", SCAN_PATH, "", &status_code, &started);
  qx_json_free(started);
  if(result != QX_CLI_EXIT_OK) return result;
  fprintf(stderr, "qx: looking for networks\n");
  for(;;) {
    result = exchange_json(client, "GET", SCAN_PATH, NULL, &status_code, scan);
    if(result != QX_CLI_EXIT_OK) return result;
    if(status_code != HTTP_OK) {
      result = refuse_with_the_answer("GET " SCAN_PATH, status_code, *scan);
      qx_json_free(*scan);
      *scan = NULL;
      return result;
    }
    const qx_json* busy = qx_json_get(*scan, "busy");
    bool is_busy = busy != NULL && busy->type == QX_JSON_BOOL && busy->is_true;
    if(is_busy == false) return QX_CLI_EXIT_OK;
    qx_json_free(*scan);
    *scan = NULL;
    if(qx_cli_is_stop_asked(stop)) {
      fprintf(stderr, "qx: stopped\n");
      return QX_CLI_EXIT_FAILED;
    }
    pause_ms(POLL_MS);
  }
}

static const qx_json* networks_of(const qx_json* scan) {
  const qx_json* networks = qx_json_get(scan, "networks");
  if(networks == NULL || networks->type != QX_JSON_ARRAY) return NULL;
  return networks->first;
}

static void print_networks(const qx_json* scan, bool is_json) {
  bool has_any = false;
  for(const qx_json* network = networks_of(scan); network != NULL;
      network = network->next) {
    has_any = true;
    if(is_json) {
      qx_cli_json_field fields[] = {
        {"ssid", QX_CLI_FIELD_JSON, NULL, 0, qx_json_get(network, "ssid")},
        {"rssi", QX_CLI_FIELD_JSON, NULL, 0, qx_json_get(network, "rssi")},
        {"auth", QX_CLI_FIELD_JSON, NULL, 0, qx_json_get(network, "auth")}};
      qx_cli_print_json_line("network", fields,
                             sizeof fields / sizeof fields[0]);
    } else {
      printf("%-32s %4.0f dBm  %s\n",
             qx_cli_text_member_or_empty(network, "ssid"),
             qx_cli_number_member_or_zero(network, "rssi"),
             qx_cli_text_member_or_empty(network, "auth"));
    }
  }
  fflush(stdout);
  if(has_any == false) fprintf(stderr, "qx: no networks found\n");
}

static const qx_json* find_network(const qx_json* scan, const char* ssid) {
  for(const qx_json* network = networks_of(scan); network != NULL;
      network = network->next) {
    if(qx_json_string_is(qx_json_get(network, "ssid"), ssid)) return network;
  }
  return NULL;
}

static void drop_the_line_end(char* line) {
  line[strcspn(line, "\r\n")] = '\0';
}

static int32_t read_password_file(const char* path,
                                  char password[PASSWORD_BYTES],
                                  ft_err* error) {
  FILE* file = fopen(path, "r");
  if(file == NULL) return ft_fail(error, "%s: cannot be read", path);
  password[0] = '\0';
  bool is_read = fgets(password, PASSWORD_BYTES, file) != NULL;
  bool has_failed = ferror(file) != 0;
  fclose(file);
  if(has_failed) {
    wipe_secret(password, PASSWORD_BYTES);
    return ft_fail(error, "%s: cannot be read", path);
  }
  if(is_read) drop_the_line_end(password);
  return 0;
}

static int32_t ask_password_on_the_terminal(const char* ssid,
                                            char password[PASSWORD_BYTES],
                                            ft_err* error) {
  struct termios shown;
  if(tcgetattr(STDIN_FILENO, &shown) != 0) {
    return ft_fail(error, "the terminal cannot hide a password");
  }
  struct termios hidden = shown;
  hidden.c_lflag &= ~(tcflag_t)ECHO;
  fprintf(stderr,
          "Wi-Fi password for \"%s\" (empty for an open network): ", ssid);
  fflush(stderr);
  if(tcsetattr(STDIN_FILENO, TCSAFLUSH, &hidden) != 0) {
    return ft_fail(error, "the terminal cannot hide a password");
  }
  password[0] = '\0';
  bool is_read = fgets(password, PASSWORD_BYTES, stdin) != NULL;
  tcsetattr(STDIN_FILENO, TCSAFLUSH, &shown);
  fprintf(stderr, "\n");
  if(is_read == false) {
    wipe_secret(password, PASSWORD_BYTES);
    return ft_fail(error, "no password typed");
  }
  drop_the_line_end(password);
  return 0;
}

static secret_source choose_secret_source(const qx_json* network_or_null,
                                          const char* password_file_or_null) {
  bool is_open =
    network_or_null != NULL &&
    qx_json_string_is(qx_json_get(network_or_null, "auth"), "open");
  if(is_open) return SECRET_NONE_FOR_AN_OPEN_NETWORK;
  if(password_file_or_null != NULL) return SECRET_FROM_THE_FILE;
  if(isatty(STDIN_FILENO)) return SECRET_FROM_THE_TERMINAL;
  return SECRET_NOWHERE_TO_ASK;
}

static qx_cli_exit get_password(const qx_json* network_or_null,
                                const qx_cli_setup_options* chosen,
                                char password[PASSWORD_BYTES]) {
  ft_err error = {""};
  int32_t result = 0;
  password[0] = '\0';
  switch(choose_secret_source(network_or_null, chosen->password_file_or_null)) {
    case SECRET_NONE_FOR_AN_OPEN_NETWORK:
      break;
    case SECRET_FROM_THE_FILE:
      result =
        read_password_file(chosen->password_file_or_null, password, &error);
      break;
    case SECRET_FROM_THE_TERMINAL:
      result =
        ask_password_on_the_terminal(chosen->ssid_or_null, password, &error);
      break;
    case SECRET_NOWHERE_TO_ASK:
      fprintf(stderr,
              "qx: \"%s\" needs its Wi-Fi password: --password-file FILE, or "
              "run on a terminal to be asked\n",
              chosen->ssid_or_null);
      return QX_CLI_EXIT_BAD_COMMAND_LINE;
  }
  if(result != 0) {
    fprintf(stderr, "qx: %s\n", error.message);
    return QX_CLI_EXIT_FAILED;
  }
  return QX_CLI_EXIT_OK;
}

static int32_t write_join_body(const char* ssid, const char* password,
                               char body[JOIN_BODY_BYTES]) {
  ft_text_buffer buffer = {body, JOIN_BODY_BYTES, 0};
  ft_append_text(&buffer, "{\"ssid\":");
  qx_json_write_string(ssid, &buffer);
  ft_append_text(&buffer, ",\"psk\":");
  qx_json_write_string(password, &buffer);
  ft_append_text(&buffer, "}");
  return buffer.length + 1 <= JOIN_BODY_BYTES ? 0 : -1;
}

static qx_cli_exit post_join(qx_cli_client* client, const char* ssid,
                             char password[PASSWORD_BYTES]) {
  char body[JOIN_BODY_BYTES];
  bool is_written = write_join_body(ssid, password, body) == 0;
  wipe_secret(password, PASSWORD_BYTES);
  if(is_written == false) {
    wipe_secret(body, sizeof body);
    fprintf(stderr, "qx: the network name and password are too long\n");
    return QX_CLI_EXIT_FAILED;
  }
  int32_t status_code = 0;
  qx_json* answer = NULL;
  qx_cli_exit result =
    exchange_json(client, "POST", JOIN_PATH, body, &status_code, &answer);
  wipe_secret(body, sizeof body);
  if(result == QX_CLI_EXIT_OK && status_code != HTTP_ACCEPTED) {
    result = refuse_with_the_answer("POST " JOIN_PATH, status_code, answer);
  }
  qx_json_free(answer);
  return result;
}

static qx_cli_exit say_join_failed(const qx_json* status, const char* ssid,
                                   bool is_json) {
  const char* reason = qx_cli_text_member_or_empty(status, "reason");
  if(is_json) {
    qx_cli_json_field fields[] = {
      {"ssid", QX_CLI_FIELD_TEXT, ssid, 0, NULL},
      {"reason", QX_CLI_FIELD_JSON, NULL, 0, qx_json_get(status, "reason")}};
    qx_cli_print_json_line("join_failed", fields,
                           sizeof fields / sizeof fields[0]);
  }
  fprintf(stderr, "qx: joining \"%s\" failed: %s\n", ssid,
          reason[0] != '\0' ? reason : "other");
  return QX_CLI_EXIT_FAILED;
}

static qx_cli_exit wait_for_the_join(qx_cli_client* client,
                                     const qx_cli_setup_options* chosen) {
  uint64_t started_ms = now_ms();
  fprintf(stderr, "qx: joining \"%s\"\n", chosen->ssid_or_null);
  for(;;) {
    if(qx_cli_is_stop_asked(chosen->stop)) {
      fprintf(stderr, "qx: stopped\n");
      return QX_CLI_EXIT_FAILED;
    }
    qx_json* status = NULL;
    qx_cli_exit asked = ask_status(client, &status);
    if(asked == QX_CLI_EXIT_UNREACHABLE &&
       now_ms() - started_ms < JOIN_WAIT_AT_MOST_MS) {
      fprintf(
        stderr,
        "qx: the scan server's radio is moving to that network's channel; "
        "this machine may drop off its Wi-Fi for a moment and rejoin\n");
      pause_ms(PAUSE_AFTER_A_REQUEST_LOST_IN_THE_JOINS_CHANNEL_SWITCH_MS);
      continue;
    }
    if(asked != QX_CLI_EXIT_OK) return asked;
    qx_cli_exit result = QX_CLI_EXIT_OK;
    bool is_settled = true;
    switch(classify_state(status)) {
      case SETUP_JOINING:
        is_settled = false;
        break;
      case SETUP_CONNECTED:
      case SETUP_DONE:
        fprintf(stderr, "qx: connected, IP %s\n",
                qx_cli_text_member_or_empty(status, "ip"));
        break;
      case SETUP_FAILED:
        result = say_join_failed(status, chosen->ssid_or_null, chosen->is_json);
        break;
      case SETUP_IDLE:
      case SETUP_MANAGED:
      case SETUP_UNKNOWN:
        fprintf(stderr, "qx: setup is %s, not joining\n",
                qx_cli_text_member_or_empty(status, "state"));
        result = QX_CLI_EXIT_FAILED;
        break;
    }
    qx_json_free(status);
    if(is_settled) return result;
    pause_ms(POLL_MS);
  }
}

static void print_handoff(const qx_json* done, const char* ssid_or_null,
                          const char* address_option, bool is_json) {
  const char* url = qx_cli_text_member_or_empty(done, "url");
  const char* fingerprint = qx_cli_text_member_or_empty(done, "fingerprint");
  const char* pairing = qx_cli_text_member_or_empty(done, "pairing");
  size_t page_bytes = strlen(url) + strlen(pairing) + sizeof "#pair=";
  char* page = malloc(page_bytes);
  if(page != NULL) snprintf(page, page_bytes, "%s#pair=%s", url, pairing);
  const char* page_or_url = page != NULL ? page : url;
  if(is_json) {
    qx_cli_json_field fields[] = {
      {"ssid", QX_CLI_FIELD_TEXT, ssid_or_null != NULL ? ssid_or_null : "", 0,
       NULL},
      {"url", QX_CLI_FIELD_JSON, NULL, 0, qx_json_get(done, "url")},
      {"fingerprint", QX_CLI_FIELD_JSON, NULL, 0,
       qx_json_get(done, "fingerprint")},
      {"pairing", QX_CLI_FIELD_JSON, NULL, 0, qx_json_get(done, "pairing")},
      {"page", QX_CLI_FIELD_TEXT, page_or_url, 0, NULL}};
    qx_cli_print_json_line("joined", fields, sizeof fields / sizeof fields[0]);
  } else {
    printf("url %s\n", url);
    if(fingerprint[0] != '\0') {
      printf("fingerprint %s\n", fingerprint);
    } else {
      printf("fingerprint none (a certificate browsers trust)\n");
    }
    printf("page %s\n", page_or_url);
    fflush(stdout);
  }
  if(fingerprint[0] != '\0') {
    fprintf(stderr,
            "qx: the scan server is on the network; from here: qx %s %s "
            "--fingerprint %s status\n",
            address_option, url, fingerprint);
  } else {
    fprintf(stderr,
            "qx: the scan server is on the network; from here: qx %s %s "
            "status\n",
            address_option, url);
  }
  free(page);
}

static qx_cli_exit finish(qx_cli_client* client, const char* ssid_or_null,
                          const qx_cli_setup_options* chosen) {
  int32_t status_code = 0;
  qx_json* done = NULL;
  qx_cli_exit result =
    exchange_json(client, "POST", DONE_PATH, "", &status_code, &done);
  if(result != QX_CLI_EXIT_OK) return result;
  if(status_code != HTTP_OK) {
    result = refuse_with_the_answer("POST " DONE_PATH, status_code, done);
  } else {
    print_handoff(done, ssid_or_null, chosen->address_option, chosen->is_json);
  }
  qx_json_free(done);
  return result;
}

static qx_cli_exit join_and_finish(qx_cli_client* client,
                                   const qx_json* scan_or_null,
                                   const qx_cli_setup_options* chosen) {
  const qx_json* network = find_network(scan_or_null, chosen->ssid_or_null);
  if(network == NULL && scan_or_null != NULL) {
    fprintf(stderr,
            "qx: \"%s\" was not in the scan: joined as a hidden network\n",
            chosen->ssid_or_null);
  }
  char password[PASSWORD_BYTES];
  qx_cli_exit result = get_password(network, chosen, password);
  if(result != QX_CLI_EXIT_OK) return result;
  result = post_join(client, chosen->ssid_or_null, password);
  if(result == QX_CLI_EXIT_OK) result = wait_for_the_join(client, chosen);
  if(result == QX_CLI_EXIT_OK) {
    result = finish(client, chosen->ssid_or_null, chosen);
  }
  return result;
}

qx_cli_exit qx_cli_setup_wifi(qx_cli_client* client,
                              const qx_cli_setup_options* chosen) {
  qx_json* status = NULL;
  qx_cli_exit result = ask_status(client, &status);
  if(result != QX_CLI_EXIT_OK) return result;
  setup_state state = classify_state(status);
  qx_json_free(status);
  if(state == SETUP_MANAGED) {
    fprintf(stderr,
            "qx: the system the scan server runs on manages its "
            "network: nothing to set up\n");
    return QX_CLI_EXIT_FAILED;
  }
  if(state == SETUP_DONE) {
    fprintf(stderr, "qx: setup was done already; its handoff again:\n");
    return finish(client, NULL, chosen);
  }
  if(chosen->ssid_or_null != NULL && chosen->password_file_or_null != NULL) {
    return join_and_finish(client, NULL, chosen);
  }
  qx_json* scan = NULL;
  result = scan_networks(client, chosen->stop, &scan);
  if(result != QX_CLI_EXIT_OK) return result;
  if(chosen->ssid_or_null == NULL) {
    print_networks(scan, chosen->is_json);
    fprintf(stderr, "qx: join one with qx setup wifi --ssid NAME\n");
  } else {
    result = join_and_finish(client, scan, chosen);
  }
  qx_json_free(scan);
  return result;
}
