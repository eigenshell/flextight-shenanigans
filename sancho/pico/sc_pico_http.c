/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <inttypes.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "lwip/ip_addr.h"
#include "lwip/sys.h"
#include "lwip/tcp.h"
#include "sc_pico_net.h"

#define HTTP_PORT 80
#define MAX_OPEN_CONNECTIONS 4
#define REQUEST_HEADER_MAX_BYTES 2048
#define REQUEST_MAX (REQUEST_HEADER_MAX_BYTES + SC_SETUP_BODY_MAX)
#define REPLY_HEADER_MAX_BYTES 512
#define CONNECTION_RESET_AFTER_MS 10000
#define POLL_INTERVAL_HALF_SECONDS 2
#define CONTENT_LENGTH_MAX_PARSED 0x7FFFFFFFu
#define CONTENT_LENGTH_TOO_LONG (CONTENT_LENGTH_MAX_PARSED + 1)
#define TCP_WRITE_WITHOUT_COPY 0

typedef enum connection_phase {
  PHASE_FREE,
  PHASE_WAITING_FOR_TURN,
  PHASE_READING_REQUEST,
  PHASE_AWAITING_SITE_ANSWER,
  PHASE_SENDING_REPLY
} connection_phase;

typedef struct connection {
  struct tcp_pcb* socket;
  connection_phase phase;
  uint32_t timeout_start_ms;
  const sc_pico_http_site_inside_lwip_callbacks* site;
} connection;

typedef struct one_exchange_kept_until_acknowledged {
  connection* owner;
  uint32_t number;
  char request[REQUEST_MAX + 1];
  uint32_t request_length;
  bool has_parsed_head;
  sc_pico_http_request parsed;
  uint32_t head_bytes;
  sc_pico_http_body placement;
  uint8_t* body;
  uint32_t body_received;
  bool is_drop_body_owed;
  sc_setup_reply refusal_after_body;
  char reply_header[REPLY_HEADER_MAX_BYTES];
  uint32_t reply_header_length;
  const uint8_t* reply_body_lasting_until_the_next_turns_answer;
  uint32_t reply_body_length;
  uint32_t bytes_queued;
  uint32_t bytes_acknowledged;
} one_exchange_kept_until_acknowledged;

typedef enum request_check {
  REQUEST_INCOMPLETE,
  REQUEST_BODY_PLACED,
  REQUEST_ANSWERED,
  REQUEST_DEFERRED,
  REQUEST_REFUSED_REPLY_BUILT
} request_check;

static struct tcp_pcb* listen_socket = NULL;
static connection connections[MAX_OPEN_CONNECTIONS];
static one_exchange_kept_until_acknowledged turn;
static bool is_portal_on = false;
static bool has_portal_address = false;
static ip_addr_t portal_address;
static sc_setup* setup_state = NULL;
static const sc_pico_http_site_inside_lwip_callbacks* station_site = NULL;

static const char* get_reason_phrase(uint16_t status) {
  switch(status) {
    case 200:
      return "OK";
    case 202:
      return "Accepted";
    case 302:
      return "Found";
    case 400:
      return "Bad Request";
    case 404:
      return "Not Found";
    case 405:
      return "Method Not Allowed";
    case 409:
      return "Conflict";
    case 422:
      return "Unprocessable Content";
    case 500:
      return "Internal Server Error";
    case 503:
      return "Service Unavailable";
    default:
      return "Unknown";
  }
}

static const char* text_of_bytes(const uint8_t* bytes) {
  return (const char*)bytes;
}

static const uint8_t* bytes_of_text(const char* text) {
  return (const uint8_t*)text;
}

static uint8_t* bytes_of_mutable_text(char* text) { return (uint8_t*)text; }

static char ascii_to_lower(char character) {
  if(character >= 'A' && character <= 'Z') {
    return (char)(character + ('a' - 'A'));
  }
  return character;
}

static bool would_pass_limit_with_digit(uint32_t value, uint32_t digit) {
  return value > (CONTENT_LENGTH_MAX_PARSED - digit) / 10;
}

static void answer_portal(void* context, const sc_pico_http_request* request,
                          const uint8_t* body, sc_setup_reply* reply) {
  (void)context;
  uint32_t body_length = body != NULL ? request->content_length_or_0 : 0;
  sc_setup_handle(setup_state, request->method, request->host_or_empty,
                  request->path, text_of_bytes(body), body_length, reply);
}

static const sc_pico_http_site_inside_lwip_callbacks portal_site = {
  NULL, answer_portal, NULL, NULL};

static void release_slot(connection* client) {
  if(turn.owner == client) {
    if(turn.is_drop_body_owed) {
      turn.is_drop_body_owed = false;
      const sc_pico_http_site_inside_lwip_callbacks* site = client->site;
      if(site != NULL && site->take_back_body_buffer_or_null != NULL)
        site->take_back_body_buffer_or_null(site->context);
    }
    turn.owner = NULL;
  }
  client->socket = NULL;
  client->phase = PHASE_FREE;
  client->site = NULL;
}

static void take_turn(connection* client) {
  turn.owner = client;
  turn.number++;
  turn.request_length = 0;
  turn.has_parsed_head = false;
  memset(&turn.parsed, 0, sizeof turn.parsed);
  turn.head_bytes = 0;
  turn.placement = SC_PICO_HTTP_BODY_IN_SERVER_BUFFER;
  turn.body = NULL;
  turn.body_received = 0;
  turn.is_drop_body_owed = false;
  memset(&turn.refusal_after_body, 0, sizeof turn.refusal_after_body);
  turn.reply_header_length = 0;
  turn.reply_body_lasting_until_the_next_turns_answer = NULL;
  turn.reply_body_length = 0;
  turn.bytes_queued = 0;
  turn.bytes_acknowledged = 0;
  client->phase = PHASE_READING_REQUEST;
  client->timeout_start_ms = sys_now();
}

static void detach_callbacks(struct tcp_pcb* socket) {
  tcp_arg(socket, NULL);
  tcp_recv(socket, NULL);
  tcp_sent(socket, NULL);
  tcp_err(socket, NULL);
  tcp_poll(socket, NULL, 0);
}

static void abort_connection(connection* client) {
  if(client->socket != NULL) {
    detach_callbacks(client->socket);
    tcp_abort(client->socket);
  }
  release_slot(client);
}

static err_t close_connection(connection* client) {
  struct tcp_pcb* socket = client->socket;
  detach_callbacks(socket);
  release_slot(client);
  if(tcp_close(socket) != ERR_OK) {
    tcp_abort(socket);
    return ERR_ABRT;
  }
  return ERR_OK;
}

static err_t send_more_of_reply(connection* client) {
  struct tcp_pcb* socket = client->socket;
  uint32_t total = turn.reply_header_length + turn.reply_body_length;
  while(turn.bytes_queued < total) {
    uint32_t room = tcp_sndbuf(socket);
    if(room == 0) break;
    const uint8_t* from = NULL;
    uint32_t left = 0;
    if(turn.bytes_queued < turn.reply_header_length) {
      from = bytes_of_text(turn.reply_header) + turn.bytes_queued;
      left = turn.reply_header_length - turn.bytes_queued;
    } else {
      from = turn.reply_body_lasting_until_the_next_turns_answer +
             (turn.bytes_queued - turn.reply_header_length);
      left = total - turn.bytes_queued;
    }
    uint32_t chunk_within_sndbuf = left < room ? left : room;
    uint8_t flags = TCP_WRITE_WITHOUT_COPY;
    if(turn.bytes_queued + chunk_within_sndbuf < total)
      flags |= TCP_WRITE_FLAG_MORE;
    err_t result = tcp_write(socket, from, (u16_t)chunk_within_sndbuf, flags);
    if(result == ERR_MEM) break;
    if(result != ERR_OK) {
      abort_connection(client);
      return ERR_ABRT;
    }
    turn.bytes_queued += chunk_within_sndbuf;
  }
  tcp_output(socket);
  return ERR_OK;
}

static void build_reply(const sc_setup_reply* answer) {
  char* text = turn.reply_header;
  const char* content_type = answer->content_type;
  if(content_type == NULL) content_type = "text/plain";
  uint32_t body_length = answer->body_length;
  if(answer->body == NULL) body_length = 0;
  int written = snprintf(
    text, REPLY_HEADER_MAX_BYTES,
    "HTTP/1.1 %u %s\r\n"
    "Content-Type: %s\r\n"
    "Content-Length: %" PRIu32
    "\r\n"
    "%s%s%s"
    "%s%s%s"
    "Cache-Control: no-store\r\n"
    "Connection: close\r\n"
    "\r\n",
    (unsigned)answer->status, get_reason_phrase(answer->status), content_type,
    body_length, answer->content_encoding != NULL ? "Content-Encoding: " : "",
    answer->content_encoding != NULL ? answer->content_encoding : "",
    answer->content_encoding != NULL ? "\r\n" : "",
    answer->location != NULL ? "Location: " : "",
    answer->location != NULL ? answer->location : "",
    answer->location != NULL ? "\r\n" : "");
  if(written <= 0 || written >= REPLY_HEADER_MAX_BYTES) {
    static const char too_big[] =
      "HTTP/1.1 500 Internal Server Error\r\n"
      "Content-Length: 0\r\n"
      "Cache-Control: no-store\r\n"
      "Connection: close\r\n"
      "\r\n";
    memcpy(turn.reply_header, too_big, sizeof too_big - 1);
    turn.reply_header_length = sizeof too_big - 1;
    turn.reply_body_lasting_until_the_next_turns_answer = NULL;
    turn.reply_body_length = 0;
    return;
  }
  turn.reply_header_length = (uint32_t)written;
  turn.reply_body_lasting_until_the_next_turns_answer = answer->body;
  turn.reply_body_length = body_length;
}

static void build_bad_request(const char* literal_message) {
  sc_setup_reply answer;
  memset(&answer, 0, sizeof answer);
  answer.status = 400;
  answer.content_type = "text/plain";
  answer.body = bytes_of_text(literal_message);
  answer.body_length = (uint32_t)strlen(literal_message);
  build_reply(&answer);
}

static char* find_header_end(char* text, uint32_t length) {
  for(uint32_t i = 0; i + 4 <= length; i++) {
    if(memcmp(text + i, "\r\n\r\n", 4) == 0) return text + i;
  }
  return NULL;
}

static bool is_header_named(const char* line, const char* lowercase_name) {
  size_t name_length = strlen(lowercase_name);
  for(size_t i = 0; i < name_length; i++) {
    char a = line[i];
    a = ascii_to_lower(a);
    if(a != lowercase_name[i]) return false;
  }
  return line[name_length] == ':';
}

static char* get_header_value(char* line, const char* name) {
  char* value = line + strlen(name) + 1;
  while(*value == ' ' || *value == '\t') value++;
  return value;
}

typedef struct body_header {
  uint32_t content_length;
  bool has_transfer_encoding;
} body_header;

static body_header read_body_header(const char* request,
                                    const char* header_end) {
  body_header found = {0, false};
  const char* line = strstr(request, "\r\n");
  while(line != NULL && line < header_end) {
    line += 2;
    if(is_header_named(line, "content-length")) {
      const char* digits = line + strlen("content-length") + 1;
      while(*digits == ' ' || *digits == '\t') digits++;
      found.content_length = 0;
      while(*digits >= '0' && *digits <= '9') {
        uint32_t digit = (uint32_t)(*digits - '0');
        if(would_pass_limit_with_digit(found.content_length, digit)) {
          found.content_length = CONTENT_LENGTH_TOO_LONG;
          break;
        }
        found.content_length = found.content_length * 10 + digit;
        digits++;
      }
    }
    if(is_header_named(line, "transfer-encoding")) {
      found.has_transfer_encoding = true;
    }
    line = strstr(line, "\r\n");
  }
  return found;
}

static request_check parse_head_and_place_body(connection* client) {
  char* request = turn.request;
  uint32_t length = turn.request_length;
  request[length] = 0;
  char* header_end = find_header_end(request, length);
  if(header_end == NULL) {
    if(length >= REQUEST_HEADER_MAX_BYTES) {
      build_bad_request("headers too long");
      return REQUEST_REFUSED_REPLY_BUILT;
    }
    return REQUEST_INCOMPLETE;
  }
  body_header body_info = read_body_header(request, header_end);
  if(body_info.has_transfer_encoding) {
    build_bad_request("chunked bodies are not supported");
    return REQUEST_REFUSED_REPLY_BUILT;
  }
  ptrdiff_t head_bytes_from_request_start = header_end + 4 - request;
  turn.head_bytes = (uint32_t)head_bytes_from_request_start;

  header_end[0] = 0;
  char* method = request;
  char* path = strchr(method, ' ');
  if(path == NULL) {
    build_bad_request("bad request line");
    return REQUEST_REFUSED_REPLY_BUILT;
  }
  *path++ = 0;
  char* version = strchr(path, ' ');
  if(version == NULL) {
    build_bad_request("bad request line");
    return REQUEST_REFUSED_REPLY_BUILT;
  }
  *version++ = 0;
  char* line_end = strstr(version, "\r\n");
  if(line_end != NULL) *line_end = 0;
  if(strncmp(version, "HTTP/1.", 7) != 0) {
    build_bad_request("HTTP/1.x only");
    return REQUEST_REFUSED_REPLY_BUILT;
  }
  const char* host = "";
  char* line = line_end != NULL ? line_end + 2 : NULL;
  while(line != NULL && *line != 0) {
    char* next = strstr(line, "\r\n");
    if(next != NULL) {
      *next = 0;
      next += 2;
    }
    if(is_header_named(line, "host")) host = get_header_value(line, "host");
    line = next;
  }
  turn.parsed.method = method;
  turn.parsed.host_or_empty = host;
  turn.parsed.path = path;
  turn.parsed.content_length_or_0 = body_info.content_length;
  turn.parsed.turn_for_deferred_answer = turn.number;
  turn.has_parsed_head = true;

  const sc_pico_http_site_inside_lwip_callbacks* site = client->site;
  uint8_t* buffer = NULL;
  turn.placement = SC_PICO_HTTP_BODY_IN_SERVER_BUFFER;
  if(site->place_body_or_null != NULL) {
    turn.placement = site->place_body_or_null(
      site->context, &turn.parsed, &buffer, &turn.refusal_after_body);
  }
  uint32_t content_length = turn.parsed.content_length_or_0;
  uint32_t body_bytes_with_head = length - turn.head_bytes;
  if(body_bytes_with_head > content_length) {
    body_bytes_with_head = content_length;
  }
  switch(turn.placement) {
    case SC_PICO_HTTP_BODY_IN_SERVER_BUFFER:
      if(content_length > SC_SETUP_BODY_MAX) {
        build_bad_request("body: at most 1024 bytes");
        return REQUEST_REFUSED_REPLY_BUILT;
      }
      if(turn.head_bytes + content_length > REQUEST_MAX) {
        build_bad_request("request too long");
        return REQUEST_REFUSED_REPLY_BUILT;
      }
      turn.body = bytes_of_mutable_text(request) + turn.head_bytes;
      break;
    case SC_PICO_HTTP_BODY_IN_SITE_BUFFER:
      turn.body = buffer;
      turn.is_drop_body_owed = true;
      memcpy(turn.body, request + turn.head_bytes, body_bytes_with_head);
      break;
    case SC_PICO_HTTP_BODY_DRAINED_THEN_REFUSED:
      turn.body = NULL;
      break;
  }
  turn.body_received = body_bytes_with_head;
  return REQUEST_BODY_PLACED;
}

static void take_body(struct pbuf* p, uint32_t offset_within_tot_len) {
  uint32_t available = p->tot_len - offset_within_tot_len;
  uint32_t wanted = turn.parsed.content_length_or_0 - turn.body_received;
  uint32_t count_within_tot_len = available < wanted ? available : wanted;
  if(count_within_tot_len == 0) return;
  switch(turn.placement) {
    case SC_PICO_HTTP_BODY_IN_SERVER_BUFFER:
    case SC_PICO_HTTP_BODY_IN_SITE_BUFFER:
      pbuf_copy_partial(p, turn.body + turn.body_received,
                        (u16_t)count_within_tot_len,
                        (u16_t)offset_within_tot_len);
      break;
    case SC_PICO_HTTP_BODY_DRAINED_THEN_REFUSED:
      break;
  }
  turn.body_received += count_within_tot_len;
}

static request_check finish_request(connection* client) {
  const uint8_t* body = NULL;
  switch(turn.placement) {
    case SC_PICO_HTTP_BODY_DRAINED_THEN_REFUSED:
      build_reply(&turn.refusal_after_body);
      return REQUEST_REFUSED_REPLY_BUILT;
    case SC_PICO_HTTP_BODY_IN_SERVER_BUFFER:
      turn.request[turn.head_bytes + turn.parsed.content_length_or_0] = 0;
      if(turn.parsed.content_length_or_0 > 0) body = turn.body;
      break;
    case SC_PICO_HTTP_BODY_IN_SITE_BUFFER:
      body = turn.body;
      turn.is_drop_body_owed = false;
      break;
  }
  const sc_pico_http_site_inside_lwip_callbacks* site = client->site;
  sc_setup_reply answer;
  memset(&answer, 0, sizeof answer);
  site->answer_now_or_defer(site->context, &turn.parsed, body, &answer);
  if(answer.status == SC_PICO_HTTP_STATUS_DEFERRED) return REQUEST_DEFERRED;
  build_reply(&answer);
  return REQUEST_ANSWERED;
}

static request_check take_bytes(connection* client, struct pbuf* p) {
  uint32_t offset = 0;
  if(turn.has_parsed_head == false) {
    uint32_t room = REQUEST_MAX - turn.request_length;
    uint32_t copied =
      pbuf_copy_partial(p, turn.request + turn.request_length, room, 0);
    turn.request_length += copied;
    offset = copied;
    request_check head = parse_head_and_place_body(client);
    if(head == REQUEST_INCOMPLETE && p->tot_len > copied) {
      build_bad_request("request too long");
      return REQUEST_REFUSED_REPLY_BUILT;
    }
    if(head != REQUEST_BODY_PLACED) return head;
  }
  take_body(p, offset);
  if(turn.body_received < turn.parsed.content_length_or_0)
    return REQUEST_INCOMPLETE;
  return finish_request(client);
}

static err_t on_sent(void* arg, struct tcp_pcb* socket, u16_t length) {
  (void)socket;
  connection* client = arg;
  if(client == NULL || turn.owner != client) return ERR_OK;
  turn.bytes_acknowledged += length;
  if(turn.bytes_acknowledged >=
     turn.reply_header_length + turn.reply_body_length) {
    return close_connection(client);
  }
  return send_more_of_reply(client);
}

static err_t on_receive(void* arg, struct tcp_pcb* socket, struct pbuf* p,
                        err_t error) {
  connection* client = arg;
  if(client == NULL) {
    if(p != NULL) pbuf_free(p);
    return ERR_OK;
  }
  if(p == NULL) {
    bool is_reply_going_or_owed = client->phase == PHASE_SENDING_REPLY ||
                                  client->phase == PHASE_AWAITING_SITE_ANSWER;
    if(is_reply_going_or_owed) return ERR_OK;
    return close_connection(client);
  }
  if(error != ERR_OK) {
    pbuf_free(p);
    return error;
  }
  if(client->phase == PHASE_WAITING_FOR_TURN) {
    if(turn.owner != NULL) return ERR_MEM;
    take_turn(client);
  }
  tcp_recved(socket, p->tot_len);
  if(client->phase != PHASE_READING_REQUEST) {
    pbuf_free(p);
    return ERR_OK;
  }
  request_check check = take_bytes(client, p);
  pbuf_free(p);
  switch(check) {
    case REQUEST_INCOMPLETE:
    case REQUEST_BODY_PLACED:
      return ERR_OK;
    case REQUEST_DEFERRED:
      client->phase = PHASE_AWAITING_SITE_ANSWER;
      return ERR_OK;
    case REQUEST_ANSWERED:
    case REQUEST_REFUSED_REPLY_BUILT:
      client->phase = PHASE_SENDING_REPLY;
      return send_more_of_reply(client);
  }
  return ERR_OK;
}

static void on_error(void* arg, err_t error) {
  (void)error;
  connection* client = arg;
  if(client != NULL) release_slot(client);
}

static err_t on_poll(void* arg, struct tcp_pcb* socket) {
  (void)socket;
  connection* client = arg;
  if(client == NULL) return ERR_OK;
  if(sys_now() - client->timeout_start_ms >= CONNECTION_RESET_AFTER_MS) {
    abort_connection(client);
    return ERR_ABRT;
  }
  if(client->phase == PHASE_SENDING_REPLY) return send_more_of_reply(client);
  return ERR_OK;
}

static const sc_pico_http_site_inside_lwip_callbacks*
choose_site_by_local_address(const struct tcp_pcb* socket) {
  if(has_portal_address && ip_addr_eq(&socket->local_ip, &portal_address)) {
    if(is_portal_on) return &portal_site;
    return NULL;
  }
  return station_site;
}

static err_t on_accept(void* arg, struct tcp_pcb* socket, err_t error) {
  (void)arg;
  if(error != ERR_OK || socket == NULL) return ERR_VAL;
  const sc_pico_http_site_inside_lwip_callbacks* site =
    choose_site_by_local_address(socket);
  connection* client = NULL;
  for(uint32_t i = 0; i < MAX_OPEN_CONNECTIONS && client == NULL; i++) {
    if(connections[i].phase == PHASE_FREE) client = &connections[i];
  }
  if(client == NULL || site == NULL) {
    tcp_abort(socket);
    return ERR_ABRT;
  }
  client->socket = socket;
  client->phase = PHASE_WAITING_FOR_TURN;
  client->timeout_start_ms = sys_now();
  client->site = site;
  tcp_arg(socket, client);
  tcp_recv(socket, on_receive);
  tcp_sent(socket, on_sent);
  tcp_err(socket, on_error);
  tcp_poll(socket, on_poll, POLL_INTERVAL_HALF_SECONDS);
  return ERR_OK;
}

static int32_t open_listener(void) {
  if(listen_socket != NULL) return 0;
  struct tcp_pcb* socket = tcp_new_ip_type(IPADDR_TYPE_V4);
  if(socket == NULL) return -1;
  if(tcp_bind(socket, IP4_ADDR_ANY, HTTP_PORT) != ERR_OK) {
    tcp_close(socket);
    return -1;
  }
  struct tcp_pcb* listening =
    tcp_listen_with_backlog(socket, MAX_OPEN_CONNECTIONS);
  if(listening == NULL) {
    tcp_close(socket);
    return -1;
  }
  for(uint32_t i = 0; i < MAX_OPEN_CONNECTIONS; i++) {
    release_slot(&connections[i]);
  }
  turn.owner = NULL;
  listen_socket = listening;
  tcp_accept(listening, on_accept);
  return 0;
}

static void close_listener(void) {
  if(listen_socket == NULL) return;
  for(uint32_t i = 0; i < MAX_OPEN_CONNECTIONS; i++) {
    if(connections[i].phase != PHASE_FREE) abort_connection(&connections[i]);
  }
  tcp_close(listen_socket);
  listen_socket = NULL;
}

int32_t sc_pico_http_start_portal(struct netif* ap, sc_setup* setup) {
  if(is_portal_on) return 0;
  ip_addr_copy(portal_address, ap->ip_addr);
  has_portal_address = true;
  setup_state = setup;
  if(open_listener() != 0) return -1;
  is_portal_on = true;
  return 0;
}

void sc_pico_http_stop_portal(void) {
  if(is_portal_on == false) return;
  is_portal_on = false;
  for(uint32_t i = 0; i < MAX_OPEN_CONNECTIONS; i++) {
    connection* client = &connections[i];
    if(client->phase != PHASE_FREE && client->site == &portal_site)
      abort_connection(client);
  }
  if(station_site == NULL) close_listener();
}

int32_t sc_pico_http_serve_station(
  const sc_pico_http_site_inside_lwip_callbacks* site_outliving_server) {
  station_site = site_outliving_server;
  return open_listener();
}

bool sc_pico_http_is_deferred_answer_awaited(uint32_t number) {
  return turn.owner != NULL &&
         turn.number == number &&
         turn.owner->phase == PHASE_AWAITING_SITE_ANSWER;
}

void sc_pico_http_send_deferred_answer_from_the_loop_if_awaited(
  uint32_t number, const sc_setup_reply* reply_with_body_kept_until_sent) {
  if(sc_pico_http_is_deferred_answer_awaited(number) == false) return;
  connection* client = turn.owner;
  build_reply(reply_with_body_kept_until_sent);
  client->phase = PHASE_SENDING_REPLY;
  send_more_of_reply(client);
}
