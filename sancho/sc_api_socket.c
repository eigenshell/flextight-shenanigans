/* SPDX-License-Identifier: GPL-2.0-or-later */
/* sc_api.h: the data socket. No thread of its own: the transport hands
 * the page's bytes in and pulls what to send; the timers run in the
 * pull. A record goes out a part at a time, read from the ring straight
 * into the transport's buffer (no copy of its own). */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "sc_api.h"
#include "sc_caps.h"
#include "sc_data.h"
#include "sc_queue.h"
#include "sc_ws.h"

/* the task's state is looked up at most this often */
#define TASK_LOOK_MS 250
/* the controller kept alive (and its token checked) at most this
 * often */
#define TOUCH_MS 1000

/* A text frame's first word. */
typedef enum { WORD_HELLO, WORD_OPEN, WORD_ACK, WORD_UNKNOWN } text_word;

static uint32_t now_ms(const sc_api* api) {
  return api->config.platform->now_ms(api->config.platform->context);
}

/* task id's state; false: no such task */
static bool find_task(sc_api* api, uint32_t id, sc_task_state* state) {
  sc_task_status task;
  if(id == 0 ||
     !sc_queue_status_after(api->config.queue, id - 1, &task, NULL) ||
     task.id != id) {
    return false;
  }
  *state = task.state;
  return true;
}

/* a close is due or went: the page's frames are dropped */
static bool is_closing(const sc_api_socket* s) {
  return s->is_close_due || s->is_close_sent;
}

/* A close frame due with code and reason (it goes once a record's frame
 * under way is whole); the socket's slots let go now, for a newer one. */
static void close_with(sc_api_socket* s, uint16_t code, const char* reason) {
  if(is_closing(s) || s->is_done) return;
  s->is_close_due = true;
  s->close_code = code;
  snprintf(s->close_reason, sizeof s->close_reason, "%s", reason);
  sc_caps_give(&s->api->caps, &s->slot);
  sc_caps_give(&s->api->caps, &s->pending);
  s->task = 0;
}

/* The page was heard from or sent to: the controller kept alive, at
 * most every TOUCH_MS. Another controller by now: closed 4403. */
static void touch(sc_api_socket* s) {
  if(s->has_hello == false || is_closing(s) || s->is_done) return;
  uint32_t now = now_ms(s->api);
  if(now - s->touched_ms < TOUCH_MS) return;
  s->touched_ms = now;
  if(sc_api_touch(s->api, s->token) != SC_API_CONTROLLER) {
    close_with(s, SC_API_CLOSE_NOT_CONTROLLER, "not the controller");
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
    char name[8];
    text_word word;
  } WORDS[] = {{"hello", WORD_HELLO}, {"open", WORD_OPEN}, {"ack", WORD_ACK}};
  for(size_t i = 0; i < sizeof WORDS / sizeof WORDS[0]; i++) {
    size_t length = strlen(WORDS[i].name);
    if(strncmp(text, WORDS[i].name, length) != 0) continue;
    /* a bare "hello": an empty token */
    if(text[length] == 0) {
      *rest = text + length;
      return WORDS[i].word;
    }
    if(text[length] == ' ') {
      *rest = text + length + 1;
      return WORDS[i].word;
    }
  }
  *rest = text;
  return WORD_UNKNOWN;
}

static void handle_hello(sc_api_socket* s, const char* token) {
  sc_api* api = s->api;
  if(s->has_hello) {
    close_with(s, SC_API_CLOSE_BAD, "hello twice");
    return;
  }
  if(strlen(token) >= sizeof s->token) {
    close_with(s, SC_API_CLOSE_NOT_CONTROLLER, "not the controller");
    return;
  }
  snprintf(s->token, sizeof s->token, "%s", token);
  switch(sc_api_touch(api, s->token)) {
    case SC_API_CONTROLLER:
      break;
    case SC_API_NO_TOKEN:
      close_with(s, SC_API_CLOSE_NO_TOKEN, "no token: claim the session first");
      return;
    case SC_API_WRONG_TOKEN:
      close_with(s, SC_API_CLOSE_NOT_CONTROLLER, "not the controller");
      return;
  }
  /* the newest wins: an older greeted socket is closed 4000 now, its
   * slot let go at once */
  if(sc_caps_take(&api->caps, SC_CAPS_DATA_SOCKET, true, &s->slot) == false) {
    for(uint32_t index = 0; index < SC_API_DATA_SOCKETS; index++) {
      sc_api_socket* older = &api->sockets[index];
      if(older == s || older->is_used == false || older->has_hello == false)
        continue;
      close_with(older, SC_API_CLOSE_REPLACED, "a newer data socket took over");
    }
    if(sc_caps_take(&api->caps, SC_CAPS_DATA_SOCKET, false, &s->slot) ==
       false) {
      close_with(s, SC_API_CLOSE_BUSY, "the older data socket did not let go");
      return;
    }
  }
  s->has_hello = true;
  s->touched_ms = now_ms(api);
  /* greeted: room for another socket's hello */
  sc_caps_give(&api->caps, &s->pending);
}

/* task opened from index from (it was found): its reader attached; an
 * ended task whose records are not in the ring, or not from `from` on
 * (acked by an earlier reader: the read moved past them): gone. A
 * record found goes at the next pull. */
static void open_task(sc_api_socket* s, uint32_t task, uint32_t from,
                      bool is_ended) {
  sc_data* data = s->api->config.data;
  uint8_t none = 0;
  size_t length = 0;
  s->task = task;
  s->reader_number = sc_data_attach(data, task, from);
  s->cursor = from;
  s->is_task_ended = is_ended;
  s->task_looked_ms = now_ms(s->api);
  sc_data_read_result got = sc_data_read(data, task, s->reader_number,
                                         &s->cursor, &none, 0, &length, 0);
  bool is_moved = got == SC_DATA_NOTHING && s->cursor != from;
  if((got == SC_DATA_ELSEWHERE || is_moved) && s->is_task_ended) {
    close_with(s, SC_API_CLOSE_GONE, "the task's records are gone");
    return;
  }
  if(got == SC_DATA_GOT) {
    s->is_in_record = true;
    s->is_record_head_sent = false;
    s->record_index = s->cursor - 1;
    s->record_length = length;
    s->record_at = 0;
    s->record_task = task;
    s->record_reader = s->reader_number;
  }
}

static void handle_open(sc_api_socket* s, const char* rest) {
  uint32_t task, from;
  if(read_number(&rest, &task) == false ||
     read_number(&rest, &from) == false ||
     *rest != 0 ||
     task == 0) {
    close_with(s, SC_API_CLOSE_BAD, "open <task> <from>");
    return;
  }
  sc_task_state state;
  if(find_task(s->api, task, &state) == false) {
    close_with(s, SC_API_CLOSE_NO_TASK, "no such task");
    return;
  }
  /* a record's frame under way: the open waits for it (its reader
   * replaced now would cut the frame short) */
  if(s->is_in_record) {
    s->is_open_due = true;
    s->open_task = task;
    s->open_from = from;
    return;
  }
  open_task(s, task, from, sc_task_is_ended(state));
}

static void handle_ack(sc_api_socket* s, const char* rest) {
  uint32_t task, record;
  if(read_number(&rest, &task) == false ||
     read_number(&rest, &record) == false ||
     *rest != 0) {
    close_with(s, SC_API_CLOSE_BAD, "ack <task> <n>");
    return;
  }
  /* false (the ring is another task's by now): nothing to free */
  (void)sc_data_ack(s->api->config.data, task, record);
}

static void handle_text(sc_api_socket* s, const char* text) {
  const char* rest;
  text_word word = classify_text(text, &rest);
  if(word != WORD_HELLO && s->has_hello == false) {
    close_with(s, SC_API_CLOSE_NO_TOKEN, "hello <token> first");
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
      close_with(s, SC_API_CLOSE_BAD, "hello, open or ack");
      break;
  }
}

static void handle_frame(sc_api_socket* s, const sc_ws_frame* frame) {
  switch(frame->opcode) {
    case SC_WS_TEXT:
      handle_text(s, (const char*)frame->payload);
      break;
    case SC_WS_BINARY:
      close_with(s, SC_WS_CLOSE_UNSUPPORTED, "text frames only");
      break;
    case SC_WS_PING: {
      /* a control frame's payload is 125 bytes at most (sc_ws_parse) */
      size_t n = frame->length < SC_API_CONTROL_PAYLOAD_MAX
                   ? frame->length
                   : SC_API_CONTROL_PAYLOAD_MAX;
      memcpy(s->pong, frame->payload, n);
      s->pong_length = n;
      s->is_pong_due = true;
      break;
    }
    case SC_WS_PONG:
      /* heard: heard_ms moved when its bytes came */
      break;
    case SC_WS_CLOSE:
      s->is_close_heard = true;
      close_with(s, SC_WS_CLOSE_NORMAL, "");
      break;
  }
}

sc_api_socket* sc_api_socket_open(sc_api* api) {
  sc_api_socket* s = NULL;
  for(uint32_t index = 0; index < SC_API_DATA_SOCKETS; index++) {
    if(api->sockets[index].is_used == false) s = &api->sockets[index];
  }
  sc_caps_slot pending;
  if(s == NULL ||
     sc_caps_take(&api->caps, SC_CAPS_DATA_PENDING, true, &pending) == false) {
    return NULL;
  }
  memset(s, 0, sizeof *s);
  s->is_used = true;
  s->api = api;
  s->pending = pending;
  sc_ws_reader_init(&s->reader);
  uint32_t now = now_ms(api);
  s->upgraded_ms = now;
  s->pinged_ms = now;
  s->heard_ms = now;
  s->touched_ms = now;
  return s;
}

void sc_api_socket_received(sc_api_socket* s, const uint8_t* bytes, size_t n) {
  sc_ws_frame* frame = &s->api->frame;
  if(s->is_done) return;
  s->heard_ms = now_ms(s->api);
  while(n > 0) {
    size_t room;
    uint8_t* space = sc_ws_reader_space(&s->reader, &room);
    /* no room: a frame too big for the reader (closed for it) */
    if(room == 0) {
      sc_ws_reader_init(&s->reader);
      continue;
    }
    size_t taken = n < room ? n : room;
    memcpy(space, bytes, taken);
    sc_ws_reader_add(&s->reader, taken);
    bytes += taken;
    n -= taken;
    for(;;) {
      sc_ws_parse_result parsed = sc_ws_parse(&s->reader, frame);
      if(parsed == SC_WS_PARSE_MORE) break;
      if(parsed == SC_WS_PARSE_TOO_BIG) {
        close_with(s, SC_WS_CLOSE_TOO_BIG, "a frame over 256 bytes");
        sc_ws_reader_init(&s->reader);
        break;
      }
      if(parsed == SC_WS_PARSE_BAD) {
        close_with(s, SC_WS_CLOSE_PROTOCOL, "not a frame this server takes");
        sc_ws_reader_init(&s->reader);
        break;
      }
      /* closing: the page's frames dropped until its close */
      if(is_closing(s)) {
        if(frame->opcode == SC_WS_CLOSE) s->is_close_heard = true;
        continue;
      }
      handle_frame(s, frame);
    }
  }
  touch(s);
}

/* the record's frame under way: its head and first part, or its next
 * part; -1 when the record went from the ring meanwhile (the frame cut
 * short: the socket ends) */
static int32_t pull_record(sc_api_socket* s, uint8_t* out, size_t capacity) {
  sc_data* data = s->api->config.data;
  size_t head_length = 0;
  if(s->is_record_head_sent == false) {
    head_length = sc_ws_frame_head(SC_WS_BINARY, s->record_length, out);
    s->is_record_head_sent = true;
  }
  size_t left = s->record_length - s->record_at;
  size_t room = capacity - head_length;
  size_t part = left < room ? left : room;
  if(part > 0 &&
     sc_data_read_part(data, s->record_task, s->record_reader, s->record_index,
                       s->record_at, out + head_length, part) == false) {
    s->is_done = true;
    return -1;
  }
  s->record_at += part;
  if(s->record_at == s->record_length) {
    s->is_in_record = false;
    touch(s);
  }
  /* safe: under capacity, which a pull keeps far below 2 GB */
  return (int32_t)(head_length + part);
}

/* the next record of the open task, when one is ready: its frame
 * begun; 0 none */
static int32_t pull_next_record(sc_api_socket* s, uint8_t* out,
                                size_t capacity) {
  sc_api* api = s->api;
  uint8_t none = 0;
  size_t length = 0;
  if(s->task == 0) return 0;
  uint32_t now = now_ms(api);
  if(now - s->task_looked_ms >= TASK_LOOK_MS) {
    sc_task_state state;
    s->is_task_ended =
      find_task(api, s->task, &state) == false || sc_task_is_ended(state);
    s->task_looked_ms = now;
  }
  switch(sc_data_read(api->config.data, s->task, s->reader_number, &s->cursor,
                      &none, 0, &length, 0)) {
    case SC_DATA_GOT:
      s->is_in_record = true;
      s->is_record_head_sent = false;
      s->record_index = s->cursor - 1;
      s->record_length = length;
      s->record_at = 0;
      s->record_task = s->task;
      s->record_reader = s->reader_number;
      return pull_record(s, out, capacity);
    case SC_DATA_NOTHING:
      return 0;
    case SC_DATA_ELSEWHERE:
      /* the ring holds another task's records: once this one ended,
       * its are gone; before, they are still to come (it is queued) */
      if(s->is_task_ended) {
        close_with(s, SC_API_CLOSE_GONE, "the task's records are gone");
      }
      return 0;
    case SC_DATA_REPLACED:
      /* another reader of the ring (a newer socket's open) */
      s->task = 0;
      return 0;
  }
  return 0;
}

/* the ping, the dead page, the hello's time, the newer socket */
static void look(sc_api_socket* s) {
  sc_api* api = s->api;
  uint32_t now = now_ms(api);
  uint32_t ping_ms = api->config.ping_ms;
  if(is_closing(s)) return;
  /* no frame, not even a pong, for two pings: the page is gone */
  if(now - s->heard_ms >= 2 * ping_ms) {
    s->is_done = true;
    return;
  }
  if(s->has_hello == false && now - s->upgraded_ms >= SC_API_SOCKET_HELLO_MS) {
    close_with(s, SC_API_CLOSE_NO_TOKEN, "no hello in time");
    return;
  }
  if(now - s->pinged_ms >= ping_ms) {
    s->is_ping_due = true;
    s->pinged_ms = now;
  }
  if(s->has_hello &&
     s->slot.is_held &&
     sc_caps_is_current(&api->caps, &s->slot) == false) {
    close_with(s, SC_API_CLOSE_REPLACED, "a newer data socket took over");
  }
}

int32_t sc_api_socket_pull(sc_api_socket* s, uint8_t* out, size_t capacity) {
  if(capacity < SC_API_SOCKET_PULL_MIN) return -1;
  look(s);
  if(s->is_done) return -1;
  /* a record's frame is whole before anything else goes */
  if(s->is_in_record) return pull_record(s, out, capacity);
  if(s->is_open_due) {
    sc_task_state state;
    s->is_open_due = false;
    if(is_closing(s) == false &&
       find_task(s->api, s->open_task, &state) == true) {
      open_task(s, s->open_task, s->open_from, sc_task_is_ended(state));
    }
  }
  if(s->is_pong_due) {
    size_t head_length = sc_ws_frame_head(SC_WS_PONG, s->pong_length, out);
    memcpy(out + head_length, s->pong, s->pong_length);
    s->is_pong_due = false;
    return (int32_t)(head_length + s->pong_length);
  }
  if(s->is_close_due) {
    size_t length = sc_ws_close_frame(s->close_code, s->close_reason, out);
    s->is_close_due = false;
    s->is_close_sent = true;
    s->close_sent_ms = now_ms(s->api);
    return (int32_t)length;
  }
  if(s->is_ping_due) {
    s->is_ping_due = false;
    return (int32_t)sc_ws_frame_head(SC_WS_PING, 0, out);
  }
  if(s->is_close_sent) {
    /* the page's close, its end (the transport's), or the linger out */
    if(s->is_close_heard ||
       now_ms(s->api) - s->close_sent_ms >= SC_API_SOCKET_LINGER_MS) {
      s->is_done = true;
      return -1;
    }
    return 0;
  }
  if(s->is_in_record) return pull_record(s, out, capacity);
  int32_t n = pull_next_record(s, out, capacity);
  /* a close found on the way (the records gone) goes now */
  if(n == 0 && s->is_close_due) return sc_api_socket_pull(s, out, capacity);
  return n;
}

void sc_api_socket_end(sc_api_socket* s) {
  if(s->is_used == false) return;
  sc_caps_give(&s->api->caps, &s->slot);
  sc_caps_give(&s->api->caps, &s->pending);
  s->is_used = false;
}
