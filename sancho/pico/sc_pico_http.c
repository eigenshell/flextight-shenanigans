/* SPDX-License-Identifier: GPL-2.0-or-later */
/* A minimal HTTP/1.1 server on lwIP's raw TCP API, port 80 of every
 * interface, for two sites (sc_pico_net.h): the setup portal on the
 * setup AP's address, the station's site on any other. One request per
 * connection (every reply says Connection: close): the request line,
 * Host and Content-Length are read; then the site says where the body
 * goes (the server's own buffer, at most SC_SETUP_BODY_MAX bytes; a
 * buffer of the site's, for the 64 KiB microcode; or nowhere, with a
 * refusal sent once it has been read); then the site answers, at once or
 * later from the main loop. One request is served at a time; other
 * connections wait their turn, lwIP holding what they sent. The reply's
 * body goes out from where it lies. No chunked bodies, no keep-alive, no
 * pipelining. */
#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "lwip/ip_addr.h"
#include "lwip/sys.h"
#include "lwip/tcp.h"
#include "sc_pico_net.h"

#define HTTP_PORT 80
/* connections open at once (a browser opens a few); a fifth is reset */
#define CONNECTIONS 4
/* a request's line and headers at most (a phone sends ~600 bytes) */
#define HEADER_MAX 2048
#define REQUEST_MAX (HEADER_MAX + SC_SETUP_BODY_MAX)
/* the status line and headers we send at most */
#define REPLY_HEADER_MAX 512
/* a connection still waiting, or not finished, this long after it came
 * in or got its turn is reset */
#define CONNECTION_TIMEOUT_MS 10000
/* lwIP calls poll every 500 ms times this */
#define POLL_INTERVAL 2
/* a Content-Length above this is only "too long" for every site */
#define CONTENT_LENGTH_LIMIT 0x7FFFFFFFu

/* Where one connection is. */
typedef enum connection_phase {
  /* the slot is unused */
  PHASE_FREE,
  /* open, waiting for its turn */
  PHASE_WAITING,
  /* its turn: gathering the request */
  PHASE_READING,
  /* its turn: the site answers later (sc_pico_http_answer) */
  PHASE_ANSWERING,
  /* its turn: the reply is going out */
  PHASE_SENDING
} connection_phase;

/* One client connection. */
typedef struct connection {
  /* lwIP's connection; NULL once lwIP freed it */
  struct tcp_pcb* socket;
  connection_phase phase;
  /* sys_now() when the connection came in, or got its turn */
  uint32_t started_ms;
  /* the site serving it, chosen by the address it came in on */
  const sc_pico_http_site* site;
} connection;

/* The request being served and its reply. tcp_write is given pointers
 * into the header and the reply's body (no copy), so both stay put
 * until every byte is acknowledged: the body is a page in flash, a
 * literal, or a site's answer, which lasts until its next answer, and
 * only the next turn asks for that. */
typedef struct exchange {
  /* the connection whose turn it is, or NULL */
  connection* owner;
  /* the turn's number (one more every turn) */
  uint32_t number;
  /* the request's line and headers (and a body the server keeps), with
   * room for a closing NUL */
  char request[REQUEST_MAX + 1];
  uint32_t request_length;
  /* true once the headers were read: parsed and placement hold */
  bool has_head;
  /* the request as the site sees it (pointers into request) */
  sc_pico_http_request parsed;
  /* bytes of request up to the body (the blank line included) */
  uint32_t head_bytes;
  /* where the body goes, and how much of it came */
  sc_pico_http_body placement;
  uint8_t* body;
  uint32_t body_received;
  /* the body is in the site's buffer and the site has not answered:
   * drop_body is owed if the turn ends early */
  bool is_site_body_held;
  /* placement REFUSED: what is sent once the body has been read */
  sc_setup_reply refusal;
  /* the status line and headers */
  char header[REPLY_HEADER_MAX];
  uint32_t header_length;
  /* the reply's body, where it lies */
  const uint8_t* reply_body;
  uint32_t reply_body_length;
  /* bytes of header and body handed to tcp_write, and acknowledged */
  uint32_t queued;
  uint32_t acknowledged;
} exchange;

/* Outcome of taking a request's bytes so far. */
typedef enum request_check {
  /* more bytes are needed */
  REQUEST_INCOMPLETE,
  /* the headers are in and the body is placed */
  REQUEST_PLACED,
  /* the whole request is there: it was answered */
  REQUEST_ANSWERED,
  /* the whole request is there: the site answers later */
  REQUEST_DEFERRED,
  /* it is refused (not HTTP we can read, or by its site): a reply was
   * built */
  REQUEST_REFUSED
} request_check;

static struct tcp_pcb* listen_socket = NULL;
static connection connections[CONNECTIONS];
static exchange turn;
/* the portal: served or not, the AP's address, its setup state */
static bool is_portal_on = false;
static bool has_portal_address = false;
static ip_addr_t portal_address;
static sc_setup* setup_state = NULL;
/* the station's site, or NULL */
static const sc_pico_http_site* station_site = NULL;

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

/* ---- the portal as a site ----------------------------------------------- */

static void answer_portal(void* context, const sc_pico_http_request* request,
                          const uint8_t* body, sc_setup_reply* reply) {
  (void)context;
  uint32_t body_length = body != NULL ? request->content_length : 0;
  /* safe: uint8_t to char keeps the bytes as they are */
  sc_setup_handle(setup_state, request->method, request->host, request->path,
                  (const char*)body, body_length, reply);
}

/* every body in the server's own buffer, every answer at once */
static const sc_pico_http_site portal_site = {NULL, answer_portal, NULL, NULL};

/* ---- connections -------------------------------------------------------- */

static void release_slot(connection* client) {
  if(turn.owner == client) {
    /* the turn ends with the site's buffer still lent to it: give it
     * back */
    if(turn.is_site_body_held) {
      turn.is_site_body_held = false;
      const sc_pico_http_site* site = client->site;
      if(site != NULL && site->drop_body != NULL)
        site->drop_body(site->context);
    }
    turn.owner = NULL;
  }
  client->socket = NULL;
  client->phase = PHASE_FREE;
  client->site = NULL;
}

/* client's turn starts: the exchange is free */
static void take_turn(connection* client) {
  turn.owner = client;
  turn.number++;
  turn.request_length = 0;
  turn.has_head = false;
  memset(&turn.parsed, 0, sizeof turn.parsed);
  turn.head_bytes = 0;
  turn.placement = SC_PICO_HTTP_BODY_OWN;
  turn.body = NULL;
  turn.body_received = 0;
  turn.is_site_body_held = false;
  memset(&turn.refusal, 0, sizeof turn.refusal);
  turn.header_length = 0;
  turn.reply_body = NULL;
  turn.reply_body_length = 0;
  turn.queued = 0;
  turn.acknowledged = 0;
  client->phase = PHASE_READING;
  client->started_ms = sys_now();
}

static void detach_callbacks(struct tcp_pcb* socket) {
  tcp_arg(socket, NULL);
  tcp_recv(socket, NULL);
  tcp_sent(socket, NULL);
  tcp_err(socket, NULL);
  tcp_poll(socket, NULL, 0);
}

/* Resets the connection: lwIP drops whatever is still queued, so the
 * exchange is free at once. Inside a callback, return ERR_ABRT. */
static void abort_connection(connection* client) {
  if(client->socket != NULL) {
    detach_callbacks(client->socket);
    tcp_abort(client->socket);
  }
  release_slot(client);
}

/* Closes the connection politely; only once every queued byte was
 * acknowledged (nothing in lwIP still points at the reply). */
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

/* ---- replies ------------------------------------------------------------ */

/* Hands lwIP as much of the reply (header, then body) as its send
 * buffer takes. */
static err_t send_more(connection* client) {
  struct tcp_pcb* socket = client->socket;
  uint32_t total = turn.header_length + turn.reply_body_length;
  while(turn.queued < total) {
    uint32_t room = tcp_sndbuf(socket);
    if(room == 0) break;
    const uint8_t* from = NULL;
    uint32_t left = 0;
    if(turn.queued < turn.header_length) {
      /* safe: char to uint8_t keeps the bytes as they are */
      from = (const uint8_t*)turn.header + turn.queued;
      left = turn.header_length - turn.queued;
    } else {
      from = turn.reply_body + (turn.queued - turn.header_length);
      left = total - turn.queued;
    }
    uint32_t chunk = left < room ? left : room;
    uint8_t flags = turn.queued + chunk < total ? TCP_WRITE_FLAG_MORE : 0;
    /* safe: chunk is at most tcp_sndbuf, a 16-bit value */
    err_t result = tcp_write(socket, from, (u16_t)chunk, flags);
    /* out of segments for now: the next sent or poll call goes on */
    if(result == ERR_MEM) break;
    if(result != ERR_OK) {
      abort_connection(client);
      return ERR_ABRT;
    }
    turn.queued += chunk;
  }
  tcp_output(socket);
  return ERR_OK;
}

/* Writes the status line and headers for answer and points the reply's
 * body at answer's. Headers that do not fit become a bare 500. */
static void build_reply(const sc_setup_reply* answer) {
  char* text = turn.header;
  const char* content_type = answer->content_type;
  if(content_type == NULL) content_type = "text/plain";
  uint32_t body_length = answer->body_length;
  if(answer->body == NULL) body_length = 0;
  int written = snprintf(
    text, REPLY_HEADER_MAX,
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
  if(written <= 0 || written >= REPLY_HEADER_MAX) {
    static const char too_big[] =
      "HTTP/1.1 500 Internal Server Error\r\n"
      "Content-Length: 0\r\n"
      "Cache-Control: no-store\r\n"
      "Connection: close\r\n"
      "\r\n";
    memcpy(turn.header, too_big, sizeof too_big - 1);
    turn.header_length = sizeof too_big - 1;
    turn.reply_body = NULL;
    turn.reply_body_length = 0;
    return;
  }
  /* safe: written is positive and below REPLY_HEADER_MAX */
  turn.header_length = (uint32_t)written;
  turn.reply_body = answer->body;
  turn.reply_body_length = body_length;
}

/* A reply of our own, before a site sees the request (it is not HTTP we
 * can read). message is a literal: the body points at it. */
static void build_refusal(const char* message) {
  sc_setup_reply answer;
  memset(&answer, 0, sizeof answer);
  answer.status = 400;
  answer.content_type = "text/plain";
  /* safe: char to uint8_t keeps the bytes as they are */
  answer.body = (const uint8_t*)message;
  answer.body_length = (uint32_t)strlen(message);
  build_reply(&answer);
}

/* ---- requests ----------------------------------------------------------- */

/* the first "\r\n\r\n" in text, or NULL */
static char* find_header_end(char* text, uint32_t length) {
  for(uint32_t i = 0; i + 4 <= length; i++) {
    if(memcmp(text + i, "\r\n\r\n", 4) == 0) return text + i;
  }
  return NULL;
}

/* true when line starts with name (any case) followed by ':' */
static bool is_header(const char* line, const char* name) {
  size_t name_length = strlen(name);
  for(size_t i = 0; i < name_length; i++) {
    char a = line[i];
    /* ASCII upper case to lower case: 'A'..'Z' are 32 below 'a'..'z' */
    if(a >= 'A' && a <= 'Z') a = (char)(a + 32);
    if(a != name[i]) return false;
  }
  return line[name_length] == ':';
}

/* the header's value: past the ':' and any spaces */
static char* get_header_value(char* line, const char* name) {
  char* value = line + strlen(name) + 1;
  while(*value == ' ' || *value == '\t') value++;
  return value;
}

/* What the headers say about the body. */
typedef struct body_header {
  /* Content-Length, or 0; CONTENT_LENGTH_LIMIT + 1 when larger */
  uint32_t content_length;
  /* true when the client sent Transfer-Encoding (chunked) */
  bool is_chunked;
} body_header;

static body_header read_body_header(const char* request,
                                    const char* header_end) {
  body_header found = {0, false};
  const char* line = strstr(request, "\r\n");
  while(line != NULL && line < header_end) {
    line += 2;
    if(is_header(line, "content-length")) {
      const char* digits = line + strlen("content-length") + 1;
      while(*digits == ' ' || *digits == '\t') digits++;
      found.content_length = 0;
      while(*digits >= '0' && *digits <= '9') {
        uint32_t digit = (uint32_t)(*digits - '0');
        /* one more digit would pass the limit: only "too long" */
        if(found.content_length > (CONTENT_LENGTH_LIMIT - digit) / 10) {
          found.content_length = CONTENT_LENGTH_LIMIT + 1;
          break;
        }
        found.content_length = found.content_length * 10 + digit;
        digits++;
      }
    }
    if(is_header(line, "transfer-encoding")) found.is_chunked = true;
    line = strstr(line, "\r\n");
  }
  return found;
}

/* Once the headers are all in: parses them in place (NULs end the
 * method, path and Host), lets the site place the body, and moves the
 * body bytes that came with the headers there. PLACED, INCOMPLETE (no
 * blank line yet) or REFUSED (a 400 was built). */
static request_check read_head(connection* client) {
  char* request = turn.request;
  uint32_t length = turn.request_length;
  request[length] = 0;
  char* header_end = find_header_end(request, length);
  if(header_end == NULL) {
    if(length >= HEADER_MAX) {
      build_refusal("headers too long");
      return REQUEST_REFUSED;
    }
    return REQUEST_INCOMPLETE;
  }
  body_header body_info = read_body_header(request, header_end);
  if(body_info.is_chunked) {
    build_refusal("chunked bodies are not supported");
    return REQUEST_REFUSED;
  }
  /* safe: the body never starts before the request */
  turn.head_bytes = (uint32_t)(header_end + 4 - request);

  /* End the header block: every line now ends at a "\r". */
  header_end[0] = 0;
  /* "METHOD SP PATH SP HTTP/1.x" */
  char* method = request;
  char* path = strchr(method, ' ');
  if(path == NULL) {
    build_refusal("bad request line");
    return REQUEST_REFUSED;
  }
  *path++ = 0;
  char* version = strchr(path, ' ');
  if(version == NULL) {
    build_refusal("bad request line");
    return REQUEST_REFUSED;
  }
  *version++ = 0;
  char* line_end = strstr(version, "\r\n");
  if(line_end != NULL) *line_end = 0;
  if(strncmp(version, "HTTP/1.", 7) != 0) {
    build_refusal("HTTP/1.x only");
    return REQUEST_REFUSED;
  }
  const char* host = "";
  char* line = line_end != NULL ? line_end + 2 : NULL;
  while(line != NULL && *line != 0) {
    char* next = strstr(line, "\r\n");
    if(next != NULL) {
      *next = 0;
      next += 2;
    }
    if(is_header(line, "host")) host = get_header_value(line, "host");
    line = next;
  }
  turn.parsed.method = method;
  turn.parsed.host = host;
  turn.parsed.path = path;
  turn.parsed.content_length = body_info.content_length;
  turn.parsed.turn = turn.number;
  turn.has_head = true;

  /* where the body goes */
  const sc_pico_http_site* site = client->site;
  uint8_t* buffer = NULL;
  turn.placement = SC_PICO_HTTP_BODY_OWN;
  if(site->place_body != NULL) {
    turn.placement =
      site->place_body(site->context, &turn.parsed, &buffer, &turn.refusal);
  }
  uint32_t content_length = turn.parsed.content_length;
  /* body bytes that came with the headers (any after the body are
   * pipelining: dropped) */
  uint32_t early = length - turn.head_bytes;
  if(early > content_length) early = content_length;
  switch(turn.placement) {
    case SC_PICO_HTTP_BODY_OWN:
      if(content_length > SC_SETUP_BODY_MAX) {
        build_refusal("body: at most 1024 bytes");
        return REQUEST_REFUSED;
      }
      if(turn.head_bytes + content_length > REQUEST_MAX) {
        build_refusal("request too long");
        return REQUEST_REFUSED;
      }
      /* safe: char to uint8_t keeps the bytes as they are; the body
       * stays where it came, after the headers */
      turn.body = (uint8_t*)request + turn.head_bytes;
      break;
    case SC_PICO_HTTP_BODY_SITE:
      turn.body = buffer;
      turn.is_site_body_held = true;
      memcpy(turn.body, request + turn.head_bytes, early);
      break;
    case SC_PICO_HTTP_BODY_REFUSED:
      turn.body = NULL;
      break;
  }
  turn.body_received = early;
  return REQUEST_PLACED;
}

/* Body bytes of p from offset on, where the body goes. */
static void take_body(struct pbuf* p, uint32_t offset) {
  uint32_t available = p->tot_len - offset;
  uint32_t wanted = turn.parsed.content_length - turn.body_received;
  uint32_t count = available < wanted ? available : wanted;
  if(count == 0) return;
  switch(turn.placement) {
    case SC_PICO_HTTP_BODY_OWN:
    case SC_PICO_HTTP_BODY_SITE:
      /* safe: count and offset are at most p->tot_len, a 16-bit value */
      pbuf_copy_partial(p, turn.body + turn.body_received, (u16_t)count,
                        (u16_t)offset);
      break;
    case SC_PICO_HTTP_BODY_REFUSED:
      break;
  }
  turn.body_received += count;
}

/* The whole request is in: the site's refusal, or its answer. */
static request_check finish_request(connection* client) {
  const uint8_t* body = NULL;
  switch(turn.placement) {
    case SC_PICO_HTTP_BODY_REFUSED:
      build_reply(&turn.refusal);
      return REQUEST_REFUSED;
    case SC_PICO_HTTP_BODY_OWN:
      /* the room was checked in read_head */
      turn.request[turn.head_bytes + turn.parsed.content_length] = 0;
      if(turn.parsed.content_length > 0) body = turn.body;
      break;
    case SC_PICO_HTTP_BODY_SITE:
      /* from here on the buffer is the site's answer's to give back */
      body = turn.body;
      turn.is_site_body_held = false;
      break;
  }
  const sc_pico_http_site* site = client->site;
  sc_setup_reply answer;
  memset(&answer, 0, sizeof answer);
  site->answer(site->context, &turn.parsed, body, &answer);
  if(answer.status == 0) return REQUEST_DEFERRED;
  build_reply(&answer);
  return REQUEST_ANSWERED;
}

/* Takes p's bytes into the request: the headers into the exchange, the
 * body where the site placed it. */
static request_check take_bytes(connection* client, struct pbuf* p) {
  uint32_t offset = 0;
  if(turn.has_head == false) {
    uint32_t room = REQUEST_MAX - turn.request_length;
    uint32_t copied =
      pbuf_copy_partial(p, turn.request + turn.request_length, room, 0);
    turn.request_length += copied;
    offset = copied;
    request_check head = read_head(client);
    if(head == REQUEST_INCOMPLETE && p->tot_len > copied) {
      build_refusal("request too long");
      return REQUEST_REFUSED;
    }
    if(head != REQUEST_PLACED) return head;
  }
  take_body(p, offset);
  if(turn.body_received < turn.parsed.content_length) return REQUEST_INCOMPLETE;
  return finish_request(client);
}

/* ---- lwIP's callbacks --------------------------------------------------- */

static err_t on_sent(void* arg, struct tcp_pcb* socket, u16_t length) {
  (void)socket;
  connection* client = arg;
  if(client == NULL || turn.owner != client) return ERR_OK;
  turn.acknowledged += length;
  if(turn.acknowledged >= turn.header_length + turn.reply_body_length)
    return close_connection(client);
  return send_more(client);
}

static err_t on_receive(void* arg, struct tcp_pcb* socket, struct pbuf* p,
                        err_t error) {
  connection* client = arg;
  if(client == NULL) {
    if(p != NULL) pbuf_free(p);
    return ERR_OK;
  }
  /* the client closed its side: if it never sent a whole request there
   * is nothing to answer; a reply on its way (or owed) still goes */
  if(p == NULL) {
    if(client->phase == PHASE_SENDING || client->phase == PHASE_ANSWERING)
      return ERR_OK;
    return close_connection(client);
  }
  if(error != ERR_OK) {
    pbuf_free(p);
    return error;
  }
  if(client->phase == PHASE_WAITING) {
    /* another connection's turn: lwIP keeps p and offers it again on
     * its next timer tick (refused data) */
    if(turn.owner != NULL) return ERR_MEM;
    take_turn(client);
  }
  tcp_recved(socket, p->tot_len);
  /* bytes after the request (pipelining) are dropped: one per
   * connection */
  if(client->phase != PHASE_READING) {
    pbuf_free(p);
    return ERR_OK;
  }
  request_check check = take_bytes(client, p);
  pbuf_free(p);
  switch(check) {
    case REQUEST_INCOMPLETE:
    case REQUEST_PLACED:
      return ERR_OK;
    case REQUEST_DEFERRED:
      client->phase = PHASE_ANSWERING;
      return ERR_OK;
    case REQUEST_ANSWERED:
    case REQUEST_REFUSED:
      client->phase = PHASE_SENDING;
      return send_more(client);
  }
  return ERR_OK;
}

static void on_error(void* arg, err_t error) {
  (void)error;
  connection* client = arg;
  /* lwIP has freed the connection already */
  if(client != NULL) release_slot(client);
}

static err_t on_poll(void* arg, struct tcp_pcb* socket) {
  (void)socket;
  connection* client = arg;
  if(client == NULL) return ERR_OK;
  if(sys_now() - client->started_ms >= CONNECTION_TIMEOUT_MS) {
    abort_connection(client);
    return ERR_ABRT;
  }
  if(client->phase == PHASE_SENDING) return send_more(client);
  return ERR_OK;
}

/* The site for a new connection, by the address it came in on: the
 * portal for the setup AP's (none while the portal is off), the
 * station's for any other. NULL: none. */
static const sc_pico_http_site* choose_site(const struct tcp_pcb* socket) {
  if(has_portal_address && ip_addr_eq(&socket->local_ip, &portal_address)) {
    if(is_portal_on) return &portal_site;
    return NULL;
  }
  return station_site;
}

static err_t on_accept(void* arg, struct tcp_pcb* socket, err_t error) {
  (void)arg;
  if(error != ERR_OK || socket == NULL) return ERR_VAL;
  const sc_pico_http_site* site = choose_site(socket);
  connection* client = NULL;
  for(uint32_t i = 0; i < CONNECTIONS && client == NULL; i++) {
    if(connections[i].phase == PHASE_FREE) client = &connections[i];
  }
  if(client == NULL || site == NULL) {
    tcp_abort(socket);
    return ERR_ABRT;
  }
  client->socket = socket;
  client->phase = PHASE_WAITING;
  client->started_ms = sys_now();
  client->site = site;
  tcp_arg(socket, client);
  tcp_recv(socket, on_receive);
  tcp_sent(socket, on_sent);
  tcp_err(socket, on_error);
  tcp_poll(socket, on_poll, POLL_INTERVAL);
  return ERR_OK;
}

/* ---- the listener ------------------------------------------------------- */

/* Port 80 on every interface, once. 0, or -1 (no socket). */
static int32_t open_listener(void) {
  if(listen_socket != NULL) return 0;
  struct tcp_pcb* socket = tcp_new_ip_type(IPADDR_TYPE_V4);
  if(socket == NULL) return -1;
  if(tcp_bind(socket, IP4_ADDR_ANY, HTTP_PORT) != ERR_OK) {
    tcp_close(socket);
    return -1;
  }
  struct tcp_pcb* listening = tcp_listen_with_backlog(socket, CONNECTIONS);
  if(listening == NULL) {
    tcp_close(socket);
    return -1;
  }
  for(uint32_t i = 0; i < CONNECTIONS; i++) release_slot(&connections[i]);
  turn.owner = NULL;
  listen_socket = listening;
  tcp_accept(listening, on_accept);
  return 0;
}

static void close_listener(void) {
  if(listen_socket == NULL) return;
  for(uint32_t i = 0; i < CONNECTIONS; i++) {
    if(connections[i].phase != PHASE_FREE) abort_connection(&connections[i]);
  }
  tcp_close(listen_socket);
  listen_socket = NULL;
}

/* ---- public ------------------------------------------------------------- */

int32_t sc_pico_http_start(struct netif* ap, sc_setup* setup) {
  if(is_portal_on) return 0;
  ip_addr_copy(portal_address, ap->ip_addr);
  has_portal_address = true;
  setup_state = setup;
  if(open_listener() != 0) return -1;
  is_portal_on = true;
  return 0;
}

void sc_pico_http_stop(void) {
  if(is_portal_on == false) return;
  is_portal_on = false;
  for(uint32_t i = 0; i < CONNECTIONS; i++) {
    connection* client = &connections[i];
    if(client->phase != PHASE_FREE && client->site == &portal_site)
      abort_connection(client);
  }
  if(station_site == NULL) close_listener();
}

int32_t sc_pico_http_serve_station(const sc_pico_http_site* site) {
  station_site = site;
  return open_listener();
}

bool sc_pico_http_is_answer_awaited(uint32_t number) {
  return turn.owner != NULL &&
         turn.number == number &&
         turn.owner->phase == PHASE_ANSWERING;
}

void sc_pico_http_answer(uint32_t number, const sc_setup_reply* reply) {
  if(sc_pico_http_is_answer_awaited(number) == false) return;
  connection* client = turn.owner;
  build_reply(reply);
  client->phase = PHASE_SENDING;
  /* an abort inside has freed the connection: nothing more to do */
  send_more(client);
}
