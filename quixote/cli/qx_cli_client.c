/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qx_cli_client.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CONNECT_TIMEOUT_MS 10000
#ifndef REPLY_IDLE_TIMEOUT_MS
#define REPLY_IDLE_TIMEOUT_MS 10000
#endif
#define SEND_TIMEOUT_MS 10000
#define READ_CHUNK_BYTES 16384
#define FIRST_BODY_CAPACITY 1024
#define REQUEST_HEAD_BYTES_MAX 2048
#define ATTEMPTS_A_STALE_KEPT_CONNECTION_MAY_COST 2
#define HTTP_OK 200
#define NOTICE_WORDS_BYTES 128
#define NOTICE_BYTES          \
  (QX_CLI_TRUST_PATH_BYTES +  \
   QX_CLI_HOST_BYTES +        \
   QX_CLI_FINGERPRINT_BYTES + \
   NOTICE_WORDS_BYTES)
#define REFUSAL_BODY_BYTES_SHOWN 200

typedef struct body_collector {
  char* bytes;
  size_t length;
  size_t capacity;
} body_collector;

typedef enum exchange_try {
  EXCHANGE_TRY_WHOLE,
  EXCHANGE_TRY_NOTHING_HEARD,
  EXCHANGE_TRY_UNANSWERED,
  EXCHANGE_TRY_BROKEN,
  EXCHANGE_TRY_STOPPED
} exchange_try;

static int32_t collect_body(void* context, const uint8_t* bytes, size_t length,
                            ft_err* error) {
  body_collector* body = context;
  if(length > QX_CLI_REPLY_BYTES_MAX - body->length) {
    return ft_fail(error, "a reply over %d bytes", QX_CLI_REPLY_BYTES_MAX);
  }
  size_t needed = body->length + length + 1;
  if(needed > body->capacity) {
    size_t capacity =
      body->capacity == 0 ? FIRST_BODY_CAPACITY : body->capacity;
    while(capacity < needed) capacity *= 2;
    char* grown = realloc(body->bytes, capacity);
    if(grown == NULL) return ft_fail(error, "out of memory for a reply");
    body->bytes = grown;
    body->capacity = capacity;
  }
  memcpy(body->bytes + body->length, bytes, length);
  body->length += length;
  body->bytes[body->length] = '\0';
  return 0;
}

static void say_notice(const qx_cli_client* client, const char* notice) {
  if(client->on_notice != NULL) {
    client->on_notice(client->notice_context, notice);
  }
}

static int32_t keep_fingerprint_and_say(qx_cli_client* client,
                                        const char* fingerprint,
                                        const char* how, ft_err* error) {
  if(qx_cli_trust_keep(client->trust_path, client->address.host, fingerprint,
                       error) != 0) {
    return -1;
  }
  char notice[NOTICE_BYTES];
  snprintf(notice, sizeof notice, "%s: %s, certificate SHA-256 %s, kept in %s",
           client->address.host, how, fingerprint, client->trust_path);
  say_notice(client, notice);
  return 0;
}

static int32_t judge_certificate(qx_cli_client* client, ft_err* error) {
  char kept[QX_CLI_FINGERPRINT_BYTES];
  const char* host = client->address.host;
  const char* seen = client->connection.certificate_fingerprint;
  if(qx_cli_trust_find(client->trust_path, host, kept, error) != 0) return -1;
  qx_cli_trust_verdict verdict =
    qx_cli_trust_judge(kept, client->pinned_or_empty, seen);
  switch(verdict) {
    case QX_CLI_TRUST_FIRST_USE:
      return keep_fingerprint_and_say(client, seen, "trusted on first use",
                                      error);
    case QX_CLI_TRUST_KNOWN:
      return 0;
    case QX_CLI_TRUST_PINNED:
      if(strcmp(kept, seen) == 0) return 0;
      return keep_fingerprint_and_say(client, seen, "pinned", error);
    case QX_CLI_TRUST_CHANGED:
      return ft_fail(error,
                     "%s's certificate changed: SHA-256 %s, trusted was %s "
                     "(%s); if it was remade on purpose, pass --fingerprint "
                     "with the new one",
                     host, seen, kept, client->trust_path);
    case QX_CLI_TRUST_NOT_THE_PINNED:
      return ft_fail(error,
                     "%s's certificate has SHA-256 %s, not the pinned %s", host,
                     seen, client->pinned_or_empty);
  }
  return -1;
}

static int32_t open_trusted_connection(qx_cli_client* client, ft_err* error) {
  if(client->connection.is_open) return 0;
  if(qx_cli_connection_open(&client->connection, &client->address,
                            CONNECT_TIMEOUT_MS, client->stop_or_null,
                            error) != 0) {
    return -1;
  }
  if(client->address.is_tls && judge_certificate(client, error) != 0) {
    qx_cli_connection_close(&client->connection);
    return -1;
  }
  return 0;
}

typedef struct request_body {
  const char* bytes_or_null;
  size_t length;
} request_body;

static const request_body NO_BODY = {NULL, 0};

static int32_t send_request(qx_cli_client* client, const char* method,
                            const char* path, const char* token_or_empty,
                            const request_body* body, ft_err* error) {
  if(body->length > QX_CLI_REQUEST_BODY_BYTES_MAX) {
    return ft_fail(error, "%s %s: a body over %d bytes", method, path,
                   QX_CLI_REQUEST_BODY_BYTES_MAX);
  }
  size_t capacity = REQUEST_HEAD_BYTES_MAX + body->length;
  char* request_text = malloc(capacity);
  if(request_text == NULL) {
    return ft_fail(error, "%s %s: out of memory for the request", method, path);
  }
  qx_cli_http_request request = {method,
                                 path,
                                 client->address.authority,
                                 token_or_empty,
                                 body->bytes_or_null,
                                 body->length};
  int32_t length = qx_cli_http_format_request(&request, request_text, capacity);
  int32_t result = -1;
  if(length < 0) {
    ft_fail(error, "%s %s: request too long", method, path);
  } else {
    result = qx_cli_connection_write_all(
      &client->connection, (const uint8_t*)request_text, (size_t)length,
      SEND_TIMEOUT_MS, error);
  }
  free(request_text);
  return result;
}

static exchange_try read_reply(qx_cli_client* client,
                               qx_cli_http_reply_reader* reader,
                               uint32_t idle_timeout_ms, ft_err* error) {
  uint8_t chunk[READ_CHUNK_BYTES];
  bool has_heard_anything = false;
  for(;;) {
    size_t got = 0;
    qx_cli_http_progress progress = QX_CLI_HTTP_WANTS_MORE;
    switch(qx_cli_connection_read(&client->connection, chunk, sizeof chunk,
                                  idle_timeout_ms, client->stop_or_null, &got,
                                  error)) {
      case QX_CLI_READ_BYTES: {
        size_t used = 0;
        has_heard_anything = true;
        progress =
          qx_cli_http_reply_reader_feed(reader, chunk, got, &used, error);
        break;
      }
      case QX_CLI_READ_PEER_CLOSED:
        if(has_heard_anything == false) {
          ft_fail(error, "the connection closed before a reply");
          return EXCHANGE_TRY_NOTHING_HEARD;
        }
        progress = qx_cli_http_reply_reader_peer_closed(reader, error);
        qx_cli_connection_close(&client->connection);
        break;
      case QX_CLI_READ_STOPPED:
        return EXCHANGE_TRY_STOPPED;
      case QX_CLI_READ_TIMED_OUT:
        return has_heard_anything ? EXCHANGE_TRY_BROKEN
                                  : EXCHANGE_TRY_UNANSWERED;
      case QX_CLI_READ_FAILED:
        return has_heard_anything ? EXCHANGE_TRY_BROKEN
                                  : EXCHANGE_TRY_NOTHING_HEARD;
    }
    switch(progress) {
      case QX_CLI_HTTP_WANTS_MORE:
        break;
      case QX_CLI_HTTP_REPLY_WHOLE:
        return EXCHANGE_TRY_WHOLE;
      case QX_CLI_HTTP_REPLY_BROKEN:
        return EXCHANGE_TRY_BROKEN;
    }
  }
}

static exchange_try exchange_once(qx_cli_client* client, const char* method,
                                  const char* path, const char* token_or_empty,
                                  const request_body* sent, qx_cli_reply* reply,
                                  ft_err* error) {
  if(send_request(client, method, path, token_or_empty, sent, error) != 0) {
    return EXCHANGE_TRY_NOTHING_HEARD;
  }
  body_collector body = {NULL, 0, 0};
  qx_cli_http_reply_reader* reader = malloc(sizeof *reader);
  if(reader == NULL) {
    ft_fail(error, "out of memory for a reply");
    return EXCHANGE_TRY_BROKEN;
  }
  qx_cli_http_reply_reader_begin(reader, collect_body, &body);
  exchange_try result =
    read_reply(client, reader, REPLY_IDLE_TIMEOUT_MS, error);
  if(result == EXCHANGE_TRY_WHOLE &&
     collect_body(&body, (const uint8_t*)"", 0, error) != 0) {
    result = EXCHANGE_TRY_BROKEN;
  }
  if(result == EXCHANGE_TRY_WHOLE) {
    reply->status_code = reader->status_code;
    reply->body = body.bytes;
    reply->body_length = body.length;
    if(reader->does_the_server_close) {
      qx_cli_connection_close(&client->connection);
    }
  } else {
    free(body.bytes);
  }
  free(reader);
  return result;
}

static qx_cli_exchange exchange_with_body(qx_cli_client* client,
                                          const char* method, const char* path,
                                          const char* token_or_empty,
                                          const request_body* sent,
                                          qx_cli_reply* reply, ft_err* error) {
  memset(reply, 0, sizeof *reply);
  for(int32_t attempt = 0; attempt < ATTEMPTS_A_STALE_KEPT_CONNECTION_MAY_COST;
      attempt++) {
    bool is_kept_connection = client->connection.is_open;
    if(open_trusted_connection(client, error) != 0) {
      return qx_cli_is_stop_asked(client->stop_or_null) ? QX_CLI_STOPPED
                                                        : QX_CLI_UNREACHABLE;
    }
    exchange_try result =
      exchange_once(client, method, path, token_or_empty, sent, reply, error);
    if(result == EXCHANGE_TRY_WHOLE) return QX_CLI_EXCHANGED;
    qx_cli_connection_close(&client->connection);
    if(result == EXCHANGE_TRY_STOPPED) return QX_CLI_STOPPED;
    bool may_the_server_have_it =
      result == EXCHANGE_TRY_UNANSWERED || result == EXCHANGE_TRY_BROKEN;
    if(may_the_server_have_it || is_kept_connection == false) break;
  }
  return QX_CLI_UNREACHABLE;
}

qx_cli_exchange qx_cli_client_request(qx_cli_client* client, const char* method,
                                      const char* path,
                                      const char* token_or_empty,
                                      qx_cli_reply* reply, ft_err* error) {
  return exchange_with_body(client, method, path, token_or_empty, &NO_BODY,
                            reply, error);
}

qx_cli_exchange qx_cli_client_send(qx_cli_client* client, const char* method,
                                   const char* path, const char* token_or_empty,
                                   const char* json_body, qx_cli_reply* reply,
                                   ft_err* error) {
  request_body sent = {json_body, strlen(json_body)};
  return exchange_with_body(client, method, path, token_or_empty, &sent, reply,
                            error);
}

qx_cli_exchange qx_cli_client_send_bytes(qx_cli_client* client,
                                         const char* method, const char* path,
                                         const char* token_or_empty,
                                         const uint8_t* body_bytes,
                                         size_t body_length,
                                         qx_cli_reply* reply, ft_err* error) {
  request_body sent = {(const char*)body_bytes, body_length};
  return exchange_with_body(client, method, path, token_or_empty, &sent, reply,
                            error);
}

qx_cli_exchange qx_cli_client_open(qx_cli_client* client, ft_err* error) {
  qx_cli_connection_close(&client->connection);
  if(open_trusted_connection(client, error) == 0) return QX_CLI_EXCHANGED;
  return qx_cli_is_stop_asked(client->stop_or_null) ? QX_CLI_STOPPED
                                                    : QX_CLI_UNREACHABLE;
}

typedef struct stream_relay {
  const qx_cli_http_reply_reader* reader;
  qx_cli_http_body_function* on_body;
  void* body_context;
  body_collector refusal;
} stream_relay;

static int32_t relay_stream_body(void* context, const uint8_t* bytes,
                                 size_t length, ft_err* error) {
  stream_relay* relay = context;
  if(relay->reader->status_code == HTTP_OK) {
    return relay->on_body(relay->body_context, bytes, length, error);
  }
  return collect_body(&relay->refusal, bytes, length, error);
}

static void say_refusal(const stream_relay* relay, const char* path,
                        ft_err* error) {
  const char* body = relay->refusal.bytes != NULL ? relay->refusal.bytes : "";
  ft_fail(error, "GET %s: %d %.*s", path, relay->reader->status_code,
          REFUSAL_BODY_BYTES_SHOWN, body);
}

qx_cli_exchange qx_cli_client_stream(qx_cli_client* client, const char* path,
                                     uint32_t idle_timeout_ms,
                                     qx_cli_http_body_function* on_body,
                                     void* body_context, ft_err* error) {
  qx_cli_connection_close(&client->connection);
  if(open_trusted_connection(client, error) != 0) return QX_CLI_UNREACHABLE;
  if(send_request(client, "GET", path, "", &NO_BODY, error) != 0) {
    qx_cli_connection_close(&client->connection);
    return QX_CLI_UNREACHABLE;
  }
  qx_cli_http_reply_reader* reader = malloc(sizeof *reader);
  if(reader == NULL) {
    qx_cli_connection_close(&client->connection);
    ft_fail(error, "out of memory for a stream");
    return QX_CLI_UNREACHABLE;
  }
  stream_relay relay = {reader, on_body, body_context, {NULL, 0, 0}};
  qx_cli_http_reply_reader_begin(reader, relay_stream_body, &relay);
  exchange_try result = read_reply(client, reader, idle_timeout_ms, error);
  qx_cli_exchange exchange = QX_CLI_UNREACHABLE;
  if(result == EXCHANGE_TRY_STOPPED) {
    exchange = QX_CLI_STOPPED;
  } else if(qx_cli_http_is_head_read(reader) &&
            reader->status_code != HTTP_OK &&
            result == EXCHANGE_TRY_WHOLE) {
    say_refusal(&relay, path, error);
    exchange = QX_CLI_REFUSED;
  } else if(result == EXCHANGE_TRY_WHOLE) {
    ft_fail(error, "the event stream ended");
  }
  free(relay.refusal.bytes);
  free(reader);
  qx_cli_connection_close(&client->connection);
  return exchange;
}

void qx_cli_reply_free(qx_cli_reply* reply) {
  free(reply->body);
  memset(reply, 0, sizeof *reply);
}

void qx_cli_client_close(qx_cli_client* client) {
  qx_cli_connection_close(&client->connection);
}
