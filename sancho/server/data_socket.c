/* SPDX-License-Identifier: GPL-2.0-or-later */
/* data_socket.h. One thread per socket, one loop: the page's frames
 * read as they come (no wait while a record is ready), then one record
 * out; idle, it waits IDLE_WAIT_MS on the page, so an ack is heard at
 * once and a new record goes within that wait. */
#include "data_socket.h"

#include <stdio.h>
#include <string.h>

#include "caps.h"
#include "control.h"
#include "outputs.h"
#include "sc_data.h"
#include "tls.h"
#include "ws.h"

/* an idle socket waits this long on the page before it looks at the
 * ring again */
#define IDLE_WAIT_MS 10
/* the task's state is looked up at most this often (the queue's
 * snapshot) */
#define TASK_LOOK_MS 250
/* the controller kept alive (and its token checked) at most this
 * often */
#define TOUCH_MS 1000

/* the ping interval and how a task is found (data_socket_init) */
static uint32_t g_ping_ms = DATA_SOCKET_PING_MS;
static data_socket_find_function* g_find_task;

/* The one data socket's record, room for its frame head in front.
 * Static, no heap: only the slot's holder (CAPS_DATA_SOCKET) uses it,
 * and a newer socket gets the slot only once the older let go. */
/* a record goes out a part at a time: this much of it per write (the
 * Pico has no room for a whole 47 KB line twice; the Pico port, Part
 * A) */
#define RECORD_PART_BYTES 8192
static uint8_t g_frame[WS_HEAD_MAX + RECORD_PART_BYTES];

/* One socket's state, on its thread's stack. */
typedef struct session {
  /* the page's connection */
  http_conn* connection;
  /* the page's bytes not yet whole frames, and the last whole frame */
  ws_reader reader;
  ws_frame frame;
  /* hello's token; has_hello: it was the controller's, and the slot
   * is held */
  char token[HTTP_TOKEN_MAX];
  bool has_hello;
  /* the data socket's slot (taken at hello); the slot of a socket not
   * yet greeted (from before the Upgrade to the hello) */
  caps_slot slot;
  caps_slot pending;
  /* the task opened (0: none), its reader (sc_data_attach) and the
   * next record to send */
  uint32_t task;
  uint32_t reader_number;
  uint32_t cursor;
  /* the task has ended (looked up at task_looked_ms) */
  bool is_task_ended;
  uint32_t task_looked_ms;
  /* the last ping sent, the last frame heard, the last touch */
  uint32_t pinged_ms;
  uint32_t heard_ms;
  uint32_t touched_ms;
  /* when the 101 went (the hello is due DATA_SOCKET_HELLO_MS later) */
  uint32_t upgraded_ms;
  /* closed here, by the page, or broken: the loop ends */
  bool is_done;
  /* a close frame went (the page's frames are then read and dropped
   * awhile); the page's close frame came */
  bool is_close_sent;
  bool is_close_heard;
} session;

/* A text frame's first word. */
typedef enum { WORD_HELLO, WORD_OPEN, WORD_ACK, WORD_UNKNOWN } text_word;

void data_socket_init(uint32_t ping_ms, data_socket_find_function* find_task) {
  g_ping_ms = ping_ms;
  g_find_task = find_task;
}

/* a close frame with code and reason, and the end of the socket */
static void send_close(session* s, uint16_t code, const char* reason) {
  uint8_t frame[WS_CLOSE_FRAME_MAX];
  size_t length = ws_close_frame(code, reason, frame);
  if(http_send_all(s->connection, (const char*)frame, length) == 0) {
    s->is_close_sent = true;
  }
  s->is_done = true;
}

/* a whole frame: its head, then payload (a ping's or pong's) */
static void send_frame(session* s, ws_opcode opcode, const uint8_t* payload,
                       size_t length) {
  uint8_t head[WS_HEAD_MAX];
  size_t head_length = ws_frame_head(opcode, length, head);
  if(http_send_all(s->connection, (const char*)head, head_length) != 0 ||
     (length > 0 &&
      http_send_all(s->connection, (const char*)payload, length) != 0)) {
    s->is_done = true;
  }
}

/* Record index (length bytes, its first part at g_frame +
 * WS_HEAD_MAX) as one binary frame: its head written just in front of
 * the first part, one write (one TLS record for a short line), then the
 * rest a part at a time from the ring. A record gone meanwhile (dropped:
 * the controller left) ends the socket, the frame cut short. */
static void send_record(session* s, uint32_t index, size_t length) {
  uint8_t head[WS_HEAD_MAX];
  size_t head_length = ws_frame_head(WS_BINARY, length, head);
  uint8_t* start = g_frame + WS_HEAD_MAX - head_length;
  size_t part = length < RECORD_PART_BYTES ? length : RECORD_PART_BYTES;
  memcpy(start, head, head_length);
  if(http_send_all(s->connection, (const char*)start, head_length + part) !=
     0) {
    s->is_done = true;
    return;
  }
  for(size_t at = part; at < length; at += part) {
    part = length - at < RECORD_PART_BYTES ? length - at : RECORD_PART_BYTES;
    if(sc_data_read_part(outputs_data(), s->task, s->reader_number, index, at,
                         g_frame + WS_HEAD_MAX, part) == false ||
       http_send_all(s->connection, (const char*)g_frame + WS_HEAD_MAX, part) !=
         0) {
      s->is_done = true;
      return;
    }
  }
}

/* The page was heard from or sent to: the controller kept alive, at
 * most every TOUCH_MS. Another controller by now: closed 4403. */
static void touch(session* s) {
  if(s->has_hello == false || s->is_done) return;
  uint32_t now = control_now_ms();
  if(now - s->touched_ms < TOUCH_MS) return;
  s->touched_ms = now;
  if(control_touch(s->token) != CONTROL_OK) {
    send_close(s, DATA_CLOSE_NOT_CONTROLLER, "not the controller");
  }
}

/* A decimal u32 at *text, then one space or the text's end; *text
 * moves past both. false: no digit, or over 4294967295. */
static bool read_number(const char** text, uint32_t* value) {
  const char* at = *text;
  uint64_t number = 0;
  if(*at < '0' || *at > '9') return false;
  while(*at >= '0' && *at <= '9') {
    /* one more decimal digit at the bottom */
    number = number * 10 + (uint64_t)(*at - '0');
    if(number > UINT32_MAX) return false;
    at++;
  }
  if(*at == ' ') {
    at++;
  } else if(*at != 0) {
    return false;
  }
  *text = at;
  /* safe: number <= UINT32_MAX */
  *value = (uint32_t)number;
  return true;
}

/* text's first word; *rest: what follows it and its space */
static text_word classify_text(const char* text, const char** rest) {
  static const struct {
    const char* name;
    text_word word;
  } words[] = {{"hello", WORD_HELLO}, {"open", WORD_OPEN}, {"ack", WORD_ACK}};
  for(size_t i = 0; i < sizeof words / sizeof words[0]; i++) {
    size_t length = strlen(words[i].name);
    if(strncmp(text, words[i].name, length) != 0) continue;
    /* a bare "hello": an empty token */
    if(text[length] == 0) {
      *rest = text + length;
      return words[i].word;
    }
    if(text[length] == ' ') {
      *rest = text + length + 1;
      return words[i].word;
    }
  }
  *rest = text;
  return WORD_UNKNOWN;
}

static void handle_hello(session* s, const char* token) {
  if(s->has_hello) {
    send_close(s, DATA_CLOSE_BAD, "hello twice");
    return;
  }
  if(strlen(token) >= sizeof s->token) {
    send_close(s, DATA_CLOSE_NOT_CONTROLLER, "not the controller");
    return;
  }
  snprintf(s->token, sizeof s->token, "%s", token);
  switch(control_touch(s->token)) {
    case CONTROL_OK:
      break;
    case CONTROL_NO_TOKEN:
      send_close(s, DATA_CLOSE_NO_TOKEN, "no token: claim the session first");
      return;
    case CONTROL_WRONG_TOKEN:
      send_close(s, DATA_CLOSE_NOT_CONTROLLER, "not the controller");
      return;
  }
  if(caps_take(CAPS_DATA_SOCKET, CAPS_TAKE_WAIT_MS, &s->slot) == false) {
    send_close(s, DATA_CLOSE_BUSY, "the older data socket did not let go");
    return;
  }
  s->has_hello = true;
  s->touched_ms = control_now_ms();
  /* greeted: room for another socket's hello */
  caps_give(&s->pending);
}

static void handle_open(session* s, const char* rest) {
  uint32_t task, from;
  if(read_number(&rest, &task) == false ||
     read_number(&rest, &from) == false ||
     *rest != 0 ||
     task == 0) {
    send_close(s, DATA_CLOSE_BAD, "open <task> <from>");
    return;
  }
  sc_task_state state;
  if(g_find_task(task, &state) == false) {
    send_close(s, DATA_CLOSE_NO_TASK, "no such task");
    return;
  }
  sc_data* data = outputs_data();
  s->task = task;
  s->reader_number = sc_data_attach(data, task, from);
  s->cursor = from;
  s->is_task_ended = sc_task_is_ended(state);
  s->task_looked_ms = control_now_ms();
  /* An ended task whose records are not in the ring, or not from
   * `from` on (acked by an earlier reader: the read moved past them):
   * gone. A record found goes out at once. */
  size_t length;
  sc_data_read_result got =
    sc_data_read(data, task, s->reader_number, &s->cursor,
                 g_frame + WS_HEAD_MAX, RECORD_PART_BYTES, &length, 0);
  bool is_moved = got == SC_DATA_NOTHING && s->cursor != from;
  if((got == SC_DATA_ELSEWHERE || is_moved) && s->is_task_ended) {
    send_close(s, DATA_CLOSE_GONE, "the task's records are gone");
    return;
  }
  if(got == SC_DATA_GOT) send_record(s, s->cursor - 1, length);
}

static void handle_ack(session* s, const char* rest) {
  uint32_t task, record;
  if(read_number(&rest, &task) == false ||
     read_number(&rest, &record) == false ||
     *rest != 0) {
    send_close(s, DATA_CLOSE_BAD, "ack <task> <n>");
    return;
  }
  /* false (the ring is another task's by now): nothing to free */
  (void)sc_data_ack(outputs_data(), task, record);
}

static void handle_text(session* s, const char* text) {
  const char* rest;
  text_word word = classify_text(text, &rest);
  if(word != WORD_HELLO && s->has_hello == false) {
    send_close(s, DATA_CLOSE_NO_TOKEN, "hello <token> first");
    return;
  }
  switch(word) {
    case WORD_HELLO:
      handle_hello(s, rest);
      break;
    case WORD_OPEN:
      handle_open(s, rest);
      break;
    case WORD_ACK:
      handle_ack(s, rest);
      break;
    case WORD_UNKNOWN:
      send_close(s, DATA_CLOSE_BAD, "hello, open or ack");
      break;
  }
}

static void handle_frame(session* s) {
  switch(s->frame.opcode) {
    case WS_TEXT:
      handle_text(s, (const char*)s->frame.payload);
      break;
    case WS_BINARY:
      send_close(s, WS_CLOSE_UNSUPPORTED, "text frames only");
      break;
    case WS_PING:
      send_frame(s, WS_PONG, s->frame.payload, s->frame.length);
      break;
    case WS_PONG:
      /* heard: heard_ms moved when its bytes came */
      break;
    case WS_CLOSE:
      s->is_close_heard = true;
      send_close(s, WS_CLOSE_NORMAL, "");
      break;
  }
}

/* What came from the page within wait_ms, every whole frame handled. */
static void receive_frames(session* s, uint32_t wait_ms) {
  size_t room;
  uint8_t* space = ws_reader_space(&s->reader, &room);
  int got = s->connection->io->receive_within(s->connection, (char*)space, room,
                                              wait_ms);
  if(got == HTTP_NOTHING_YET) return;
  /* the page closed the connection, or it broke */
  if(got <= 0) {
    s->is_done = true;
    return;
  }
  /* safe: got > 0 */
  ws_reader_add(&s->reader, (size_t)got);
  s->heard_ms = control_now_ms();
  for(;;) {
    switch(ws_parse(&s->reader, &s->frame)) {
      case WS_PARSE_MORE:
        touch(s);
        return;
      case WS_PARSE_TOO_BIG:
        send_close(s, WS_CLOSE_TOO_BIG, "a frame over 256 bytes");
        return;
      case WS_PARSE_BAD:
        send_close(s, WS_CLOSE_PROTOCOL, "not a frame this server takes");
        return;
      case WS_PARSE_FRAME:
        handle_frame(s);
        if(s->is_done) return;
        break;
    }
  }
}

/* The ping, the dead page, the newer socket. */
static void keep_alive(session* s) {
  uint32_t now = control_now_ms();
  /* no frame, not even a pong, for two pings: the page is gone */
  if(now - s->heard_ms >= 2 * g_ping_ms) {
    s->is_done = true;
    return;
  }
  if(s->has_hello == false && now - s->upgraded_ms >= DATA_SOCKET_HELLO_MS) {
    send_close(s, DATA_CLOSE_NO_TOKEN, "no hello in time");
    return;
  }
  if(now - s->pinged_ms >= g_ping_ms) {
    send_frame(s, WS_PING, NULL, 0);
    s->pinged_ms = now;
  }
  if(s->has_hello &&
     s->is_done == false &&
     caps_is_current(&s->slot) == false) {
    send_close(s, DATA_CLOSE_REPLACED, "a newer data socket took over");
  }
}

/* One record of the open task out, if one is ready. true when one
 * went (the loop then does not wait). */
static bool send_next_record(session* s) {
  if(s->task == 0 || s->is_done) return false;
  uint32_t now = control_now_ms();
  if(now - s->task_looked_ms >= TASK_LOOK_MS) {
    sc_task_state state;
    s->is_task_ended =
      g_find_task(s->task, &state) == false || sc_task_is_ended(state);
    s->task_looked_ms = now;
  }
  size_t length;
  sc_data_read_result got =
    sc_data_read(outputs_data(), s->task, s->reader_number, &s->cursor,
                 g_frame + WS_HEAD_MAX, RECORD_PART_BYTES, &length, 0);
  switch(got) {
    case SC_DATA_GOT:
      send_record(s, s->cursor - 1, length);
      touch(s);
      return true;
    case SC_DATA_NOTHING:
      return false;
    case SC_DATA_ELSEWHERE:
      /* the ring holds another task's records: once this one ended,
       * its are gone; before, they are still to come (it is queued) */
      if(s->is_task_ended) {
        send_close(s, DATA_CLOSE_GONE, "the task's records are gone");
      }
      return false;
    case SC_DATA_REPLACED:
      /* another reader of the ring (a newer socket's open) */
      s->task = 0;
      return false;
  }
  return false;
}

/* After a close frame sent: the page's frames read and dropped until
 * its close frame, its end, or DATA_SOCKET_LINGER_MS. Closed with its
 * bytes unread, the connection would be reset, and the reset can reach
 * the page before the close frame does (the code lost). */
static void linger(session* s) {
  if(s->is_close_sent == false || s->is_close_heard) return;
  uint32_t start_ms = control_now_ms();
  for(;;) {
    uint32_t waited_ms = control_now_ms() - start_ms;
    if(waited_ms >= DATA_SOCKET_LINGER_MS) return;
    size_t room;
    uint8_t* space = ws_reader_space(&s->reader, &room);
    /* no room: a frame too big for the reader (it was closed for it) */
    if(room == 0) {
      ws_reader_init(&s->reader);
      space = ws_reader_space(&s->reader, &room);
    }
    int got = s->connection->io->receive_within(
      s->connection, (char*)space, room, DATA_SOCKET_LINGER_MS - waited_ms);
    if(got == HTTP_NOTHING_YET) continue;
    /* the page's end, or the connection broke */
    if(got <= 0) return;
    /* safe: got > 0 */
    ws_reader_add(&s->reader, (size_t)got);
    for(;;) {
      ws_parse_result parsed = ws_parse(&s->reader, &s->frame);
      if(parsed == WS_PARSE_MORE) break;
      /* not a frame: its bytes dropped, the reading goes on */
      if(parsed != WS_PARSE_FRAME) {
        ws_reader_init(&s->reader);
        break;
      }
      if(s->frame.opcode == WS_CLOSE) return;
    }
  }
}

void data_socket_serve(http_conn* connection, const http_req* request) {
  session s;
  char reply[WS_REPLY_MAX];
  memset(&s, 0, sizeof s);
  s.connection = connection;
  ws_reader_init(&s.reader);
  /* PSA is mbedTLS: one call at a time (tls.h) */
  tls_lock();
  int32_t reply_length =
    ws_handshake_reply(request->websocket_key, reply, sizeof reply);
  tls_unlock();
  if(reply_length < 0) {
    http_error(connection, 400, "a bad Sec-WebSocket-Key");
    return;
  }
  if(caps_take(CAPS_DATA_PENDING, 0, &s.pending) == false) {
    http_error(connection, 503, "too many data sockets without a hello");
    return;
  }
  /* a send blocked this long fails, and data unacknowledged this long
   * breaks the connection: a dead page's socket ends */
  http_sse_limits(connection, control_alive_ms());
  /* safe: reply_length >= 0 */
  if(http_send_all(connection, reply, (size_t)reply_length) != 0) {
    caps_give(&s.pending);
    return;
  }
  uint32_t now = control_now_ms();
  s.upgraded_ms = now;
  s.pinged_ms = now;
  s.heard_ms = now;
  s.touched_ms = now;
  bool has_sent = false;
  while(s.is_done == false) {
    receive_frames(&s, has_sent ? 0 : IDLE_WAIT_MS);
    if(s.is_done) break;
    keep_alive(&s);
    if(s.is_done) break;
    has_sent = send_next_record(&s);
  }
  caps_give(&s.slot);
  caps_give(&s.pending);
  linger(&s);
}
