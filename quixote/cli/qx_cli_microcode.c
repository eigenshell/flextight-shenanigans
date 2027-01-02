/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _POSIX_C_SOURCE 200809L
#include "qx_cli_microcode.h"

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "ftweb.h"
#include "qx_cli_engine.h"
#include "qx_cli_session.h"
#include "qx_json.h"

#define HTTP_OK 200
#define MICROCODE_PATH "/setup/microcode"
#define FILE_BYTES_READ_AT_MOST ((size_t)4 * 1024 * 1024)
#ifndef PAUSE_BETWEEN_ASKS_DURING_AN_UPLOAD_MS
#define PAUSE_BETWEEN_ASKS_DURING_AN_UPLOAD_MS 500
#endif
#define NANOSECONDS_PER_MILLISECOND 1000000L
#define MILLISECONDS_PER_SECOND 1000

typedef struct picked_file {
  uint8_t* bytes;
  size_t length;
  const char* name;
} picked_file;

typedef struct status_words {
  qx_json* sancho_status;
  qx_json* words;
} status_words;

static void free_status_words(status_words* status) {
  qx_json_free(status->sancho_status);
  qx_json_free(status->words);
  memset(status, 0, sizeof *status);
}

static ftw* new_engine_or_say(void) {
  ftw* engine = ftw_new();
  if(engine == NULL) fprintf(stderr, "qx: out of memory for the engine\n");
  return engine;
}

static qx_cli_exit ask_status(qx_cli_client* client, const char* token_or_empty,
                              ftw* engine, status_words* status) {
  memset(status, 0, sizeof *status);
  ft_err error = {""};
  qx_cli_reply reply;
  qx_cli_exchange exchange = qx_cli_client_request(
    client, "GET", MICROCODE_PATH, token_or_empty, &reply, &error);
  if(exchange != QX_CLI_EXCHANGED)
    return qx_cli_exit_for_exchange(exchange, &error);
  qx_cli_exit result = QX_CLI_EXIT_OK;
  status->sancho_status = qx_json_parse(reply.body, reply.body_length, NULL);
  if(reply.status_code != HTTP_OK ||
     qx_json_is_object(status->sancho_status) == false) {
    result = qx_cli_say_unexpected_reply("GET " MICROCODE_PATH, &reply);
  } else {
    int asked = ftw_microcode_status(engine, reply.body, reply.body_length);
    status->words =
      qx_cli_engine_json_answer(engine, asked, "microcode status", &error);
    if(status->words == NULL) {
      fprintf(stderr, "qx: %s\n", error.message);
      result = QX_CLI_EXIT_FAILED;
    }
  }
  qx_cli_reply_free(&reply);
  if(result != QX_CLI_EXIT_OK) free_status_words(status);
  return result;
}

static bool is_member_true(const qx_json* object, const char* key) {
  const qx_json* member = qx_json_get(object, key);
  return member != NULL && member->type == QX_JSON_BOOL && member->is_true;
}

static void print_status_json(const status_words* status) {
  const qx_json* step = qx_json_get(status->words, "step");
  qx_cli_json_field fields[] = {
    {"scanner", QX_CLI_FIELD_JSON, NULL, 0,
     qx_json_get(status->sancho_status, "scanner")},
    {"state", QX_CLI_FIELD_JSON, NULL, 0,
     qx_json_get(status->sancho_status, "state")},
    {"stored", QX_CLI_FIELD_JSON, NULL, 0,
     qx_json_get(status->sancho_status, "stored")},
    {"needed", QX_CLI_FIELD_JSON, NULL, 0,
     qx_json_get(status->words, "needed")},
    {"outcome", QX_CLI_FIELD_JSON, NULL, 0,
     qx_json_get(status->words, "outcome")},
    {"version", QX_CLI_FIELD_JSON, NULL, 0,
     qx_json_get(status->words, "version")},
    {"step", QX_CLI_FIELD_TEXT, qx_cli_text_member_or_empty(step, "text"), 0,
     NULL}};
  qx_cli_print_json_line("microcode", fields, sizeof fields / sizeof fields[0]);
}

static void print_status_words(const status_words* status) {
  const qx_json* step = qx_json_get(status->words, "step");
  printf("scanner microcode: %s\n",
         qx_cli_text_member_or_empty(status->words, "version"));
  printf("the scanner answers as: %s\n",
         qx_cli_text_member_or_empty(status->sancho_status, "scanner"));
  if(qx_json_is_object(step)) {
    printf("%s\n", qx_cli_text_member_or_empty(step, "text"));
  }
  if(is_member_true(status->words, "needed") &&
     qx_json_string_is(qx_json_get(status->words, "outcome"), "wait") ==
       false) {
    printf(
      "the scanner waits for its microcode: qx microcode send "
      "MICROCOD.3XX (from your FlexColor install)\n");
  }
  fflush(stdout);
}

qx_cli_exit qx_cli_microcode_status(qx_cli_client* client, bool is_json) {
  ftw* engine = new_engine_or_say();
  if(engine == NULL) return QX_CLI_EXIT_FAILED;
  status_words status;
  qx_cli_exit result = ask_status(client, "", engine, &status);
  if(result == QX_CLI_EXIT_OK && is_json) print_status_json(&status);
  if(result == QX_CLI_EXIT_OK && is_json == false) print_status_words(&status);
  free_status_words(&status);
  ftw_free(engine);
  return result;
}

static const char* name_of_the_file(const char* path) {
  const char* last_slash = strrchr(path, '/');
  return last_slash != NULL ? last_slash + 1 : path;
}

static int32_t read_the_file(const char* path, picked_file* file,
                             ft_err* error) {
  memset(file, 0, sizeof *file);
  file->name = name_of_the_file(path);
  FILE* stream = fopen(path, "rb");
  if(stream == NULL) return ft_fail(error, "%s: cannot be read", path);
  file->bytes = malloc(FILE_BYTES_READ_AT_MOST + 1);
  if(file->bytes != NULL) {
    file->length = fread(file->bytes, 1, FILE_BYTES_READ_AT_MOST + 1, stream);
  }
  bool is_read_whole = file->bytes != NULL && ferror(stream) == 0;
  fclose(stream);
  if(is_read_whole == false || file->length > FILE_BYTES_READ_AT_MOST) {
    free(file->bytes);
    file->bytes = NULL;
    return ft_fail(error,
                   "%s: not read, or larger than %lu bytes (not the "
                   "scanner's microcode)",
                   path, (unsigned long)FILE_BYTES_READ_AT_MOST);
  }
  return 0;
}

static qx_cli_exit check_the_file_as_the_page_does(ftw* engine,
                                                   const picked_file* file,
                                                   bool is_json) {
  ft_err error = {""};
  int asked =
    ftw_microcode_picked(engine, file->bytes, file->length, file->name);
  qx_json* check =
    qx_cli_engine_json_answer(engine, asked, "microcode check", &error);
  if(check == NULL) {
    fprintf(stderr, "qx: %s\n", error.message);
    return QX_CLI_EXIT_FAILED;
  }
  qx_cli_exit result = QX_CLI_EXIT_OK;
  if(qx_json_string_is(qx_json_get(check, "result"), "ok") == false) {
    if(is_json) {
      qx_cli_json_field fields[] = {
        {"result", QX_CLI_FIELD_JSON, NULL, 0, qx_json_get(check, "result")},
        {"refusal", QX_CLI_FIELD_JSON, NULL, 0, qx_json_get(check, "refusal")}};
      qx_cli_print_json_line("refused", fields,
                             sizeof fields / sizeof fields[0]);
    }
    fprintf(stderr, "qx: %s\n", qx_cli_text_member_or_empty(check, "refusal"));
    result = QX_CLI_EXIT_FAILED;
  }
  qx_json_free(check);
  return result;
}

static qx_json* post_the_file(qx_cli_client* client, const char* token,
                              ftw* engine, const picked_file* file,
                              qx_cli_exit* result) {
  ft_err error = {""};
  qx_cli_reply reply;
  qx_cli_exchange exchange =
    qx_cli_client_send_bytes(client, "POST", MICROCODE_PATH, token, file->bytes,
                             file->length, &reply, &error);
  if(exchange != QX_CLI_EXCHANGED) {
    *result = qx_cli_exit_for_exchange(exchange, &error);
    return NULL;
  }
  int asked = ftw_microcode_sent(engine, reply.status_code, reply.body,
                                 reply.body_length);
  qx_cli_reply_free(&reply);
  qx_json* sent =
    qx_cli_engine_json_answer(engine, asked, "microcode sent", &error);
  *result = QX_CLI_EXIT_OK;
  if(sent == NULL) {
    fprintf(stderr, "qx: %s\n", error.message);
    *result = QX_CLI_EXIT_FAILED;
  }
  return sent;
}

static void pause_between_asks(void) {
  struct timespec pause = {
    PAUSE_BETWEEN_ASKS_DURING_AN_UPLOAD_MS / MILLISECONDS_PER_SECOND,
    (PAUSE_BETWEEN_ASKS_DURING_AN_UPLOAD_MS % MILLISECONDS_PER_SECOND) *
      NANOSECONDS_PER_MILLISECOND};
  while(nanosleep(&pause, &pause) != 0 && errno == EINTR) {
  }
}

static qx_cli_exit wait_for_the_upload(qx_cli_client* client, const char* token,
                                       ftw* engine, qx_cli_stop_flag* stop,
                                       status_words* settled) {
  for(;;) {
    qx_cli_exit asked = ask_status(client, token, engine, settled);
    if(asked != QX_CLI_EXIT_OK) return asked;
    if(qx_json_string_is(qx_json_get(settled->words, "outcome"), "wait") ==
       false) {
      return QX_CLI_EXIT_OK;
    }
    free_status_words(settled);
    if(qx_cli_is_stop_asked(stop)) {
      fprintf(stderr, "qx: stopped while the scanner takes its microcode\n");
      return QX_CLI_EXIT_FAILED;
    }
    pause_between_asks();
  }
}

static void say_done(const char* words, const char* outcome, bool is_json) {
  if(is_json) {
    qx_cli_json_field fields[] = {
      {"outcome", QX_CLI_FIELD_TEXT, outcome, 0, NULL},
      {"text", QX_CLI_FIELD_TEXT, words, 0, NULL}};
    qx_cli_print_json_line("microcode", fields,
                           sizeof fields / sizeof fields[0]);
  }
  fprintf(stderr, "qx: %s\n", words);
}

static qx_cli_exit see_the_upload_through(
  qx_cli_client* client, const char* token, ftw* engine, const qx_json* sent,
  const qx_cli_microcode_options* chosen) {
  status_words settled;
  if(is_member_true(sent, "uploading") == false) {
    if(ask_status(client, token, engine, &settled) == QX_CLI_EXIT_OK) {
      free_status_words(&settled);
    }
    say_done(qx_cli_text_member_or_empty(sent, "stored"), "stored",
             chosen->is_json);
    return QX_CLI_EXIT_OK;
  }
  fprintf(stderr,
          "qx: uploading the microcode to the scanner (up to a "
          "minute)\n");
  qx_cli_exit result =
    wait_for_the_upload(client, token, engine, chosen->stop, &settled);
  if(result != QX_CLI_EXIT_OK) return result;
  if(qx_json_string_is(qx_json_get(settled.words, "outcome"), "runs")) {
    say_done(qx_cli_text_member_or_empty(sent, "runs"), "runs",
             chosen->is_json);
  } else {
    say_done(qx_cli_text_member_or_empty(settled.words, "failed_pick"),
             "failed", chosen->is_json);
    result = QX_CLI_EXIT_FAILED;
  }
  free_status_words(&settled);
  return result;
}

static qx_cli_exit send_in_control(qx_cli_client* client, const char* token,
                                   ftw* engine, const picked_file* file,
                                   const qx_cli_microcode_options* chosen) {
  fprintf(stderr, "qx: sending it to the scanner\n");
  qx_cli_exit result = QX_CLI_EXIT_OK;
  qx_json* sent = post_the_file(client, token, engine, file, &result);
  if(sent == NULL) return result;
  if(is_member_true(sent, "accepted") == false) {
    if(chosen->is_json) {
      qx_cli_json_field refusal = {"refusal", QX_CLI_FIELD_JSON, NULL, 0,
                                   qx_json_get(sent, "refusal")};
      qx_cli_print_json_line("refused", &refusal, 1);
    }
    fprintf(stderr, "qx: %s\n", qx_cli_text_member_or_empty(sent, "refusal"));
    result = QX_CLI_EXIT_FAILED;
  } else {
    result = see_the_upload_through(client, token, engine, sent, chosen);
  }
  qx_json_free(sent);
  return result;
}

qx_cli_exit qx_cli_microcode_send(qx_cli_client* client,
                                  const qx_cli_microcode_options* chosen) {
  ft_err error = {""};
  picked_file file;
  if(read_the_file(chosen->file_path, &file, &error) != 0) {
    fprintf(stderr, "qx: %s\n", error.message);
    return QX_CLI_EXIT_FAILED;
  }
  ftw* engine = new_engine_or_say();
  qx_cli_exit result = engine != NULL ? QX_CLI_EXIT_OK : QX_CLI_EXIT_FAILED;
  if(result == QX_CLI_EXIT_OK) {
    result = check_the_file_as_the_page_does(engine, &file, chosen->is_json);
  }
  qx_cli_session session;
  if(result == QX_CLI_EXIT_OK) {
    result = qx_cli_claim_control(client, chosen->is_take_over, &session);
    if(result == QX_CLI_EXIT_OK) {
      result = send_in_control(client, session.token, engine, &file, chosen);
      qx_cli_release_control(client, &session);
    }
  }
  ftw_free(engine);
  free(file.bytes);
  return result;
}
