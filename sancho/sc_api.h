/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Sancho's API on any platform (the Pico port, Part B): a request routed
 * to its handler, which fills a reply (sc_api_reply.h) the transport
 * pulls; the session lock (sc_session) and its watchdog; the queue's
 * snapshot rendered live. The routes: sancho/server/README.md (API).
 * What the platform gives it: sc_platform.h. One caller at a time (the
 * Pico's loop; ftwebd's lock, control.c, until its own loop): no lock of
 * its own. Pure C99: no I/O, no heap. */
#ifndef SC_API_H
#define SC_API_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "sc_api_reply.h"
#include "sc_caps.h"
#include "sc_data.h"
#include "sc_events.h"
#include "sc_focusmap.h"
#include "sc_ledger.h"
#include "sc_platform.h"
#include "sc_queue.h"
#include "sc_session.h"
#include "sc_task.h"
#include "sc_ws.h"

/* a check's reason at its longest, NUL included */
#define SC_API_REASON_MAX 200

/* Is text (n bytes) what the scanner's file name (focus.txt: the lens
 * model; dmax.txt: the page's measured Dmax table) may hold? 0, or -1
 * with reason (SC_API_REASON_MAX). */
typedef int32_t sc_api_check_function(void* context, const char* name,
                                      const char* text, size_t n, char* reason);

typedef struct sc_api_config {
  sc_queue* queue;
  sc_ledger* ledger;
  sc_focusmap* focusmap;
  sc_events* events;
  const sc_platform* platform;
  /* how long a controller with no event stream and no request stays
   * alive */
  uint32_t alive_ms;
  /* Sancho's version (GET /api/status) */
  const char* version;
  /* focus.txt's and dmax.txt's check before a PUT is kept (libft's
   * parsers, not in libsancho's tier) */
  sc_api_check_function* check_file;
  void* check_context;
  /* the data ring the data socket sends from */
  sc_data* data;
  /* the data socket's ping interval (SC_API_SOCKET_PING_MS; tests
   * shorten it) */
  uint32_t ping_ms;
  /* no page alive (sc_api_tick): the data ring's unsaved data goes;
   * NULL: nothing */
  void (*gone)(void* context);
  void* gone_context;
} sc_api_config;

/* The queue's snapshot rendered live, a task a piece (sc_queue_status_after:
 * never copied whole). A change while it is sent shows in the pieces
 * after it; the "queue" event that change makes carries the whole new
 * snapshot. */
typedef struct sc_api_snapshot {
  sc_queue* queue;
  uint64_t revision;
  uint32_t boot;
  /* the last task written (0: none yet) */
  uint32_t after_id;
  /* 0 the head next, 1 the tasks, 2 done */
  uint32_t stage;
} sc_api_snapshot;

/* the event streams at once: the controller's and two viewers'
 * (sc_caps) */
#define SC_API_EVENT_STREAMS 3
/* the event stream's keep-alive comes this often per alive_ms (a dead
 * peer is noticed within about two of them, plus the transport's send
 * limit) */
#define SC_API_HEARTBEATS_PER_ALIVE 3

struct sc_api;

/* The data socket (the data-socket spec): one WebSocket per controller
 * tab, wss://<sancho>/api/data. Down, a task's records, one binary
 * frame each (sc_data.h's wire). Up, the page's words, small text
 * frames:
 *
 *   hello <token>       first: the controller's token (kept out of the
 *                       URL, so out of logs); none 4401, another's 4403
 *   open <task> <from>  the task's records from index from on (those
 *                       below are freed: the page has them); a later
 *                       open moves the socket to that task
 *   ack <task> <n>      the records below n are written: freed. An ack
 *                       of a task the ring no longer holds is ignored
 *                       (the next task took the ring: nothing to free)
 *
 * Flow control is the ring: only records it holds go out, at most
 * SC_DATA_RING_BYTES unacked. After the task's last record the socket
 * stays open and idle: the page closes it. Sancho pings every ping_ms;
 * nothing heard for twice that: the socket ends. One data socket at a
 * time: a newer one's hello takes over, the older closed 4000 at once.
 * Received frames and sent records keep the controller alive (at most
 * once a second); an idle socket does not (the event stream does).
 *
 * Anybody may open one (the hello carries the token), so a socket not
 * yet greeted is bounded: at most two at a time (sc_caps; a third is
 * refused 503 before the Upgrade), each closed 4401 when no valid hello
 * came within SC_API_SOCKET_HELLO_MS. Every close frame sent is followed
 * by up to SC_API_SOCKET_LINGER_MS of the page's frames read and
 * dropped, until its close or its end: a socket closed with unread
 * bytes is reset, and the reset can beat the close frame to the page.
 *
 * The transport does the Upgrade's 101 (sc_ws_handshake_reply), then
 * hands the page's bytes in (sc_api_socket_received) and pulls what to
 * send (sc_api_socket_pull), at least every few ms while idle: the
 * timers (ping, hello, the dead page, the linger) run in the pull. */

/* Sancho pings this often (spec rule 6: 15 s, dead after 30 s) */
#define SC_API_SOCKET_PING_MS 15000
/* a socket with no valid hello this long after its 101 is closed 4401 */
#define SC_API_SOCKET_HELLO_MS 5000
/* after a close frame sent, the page's frames are dropped this long at
 * most, until its close frame or its end */
#define SC_API_SOCKET_LINGER_MS 1000
/* the data sockets at once: one greeted, two not yet, one closing (a
 * takeover's older, while it lingers) */
#define SC_API_DATA_SOCKETS 4
/* a socket's pull buffer at its least: a control frame whole */
#define SC_API_SOCKET_PULL_MIN 512

/* the close codes (4000-4999: this application's; the page's stream.js
 * takes 4410 as final, every other close as a break) */
/* a newer data socket took over */
#define SC_API_CLOSE_REPLACED 4000
/* not hello, open or ack, a malformed one, or hello twice */
#define SC_API_CLOSE_BAD 4400
/* no token: hello <token> first (within SC_API_SOCKET_HELLO_MS), the
 * session claimed */
#define SC_API_CLOSE_NO_TOKEN 4401
/* not the controller's token (now) */
#define SC_API_CLOSE_NOT_CONTROLLER 4403
/* no such task */
#define SC_API_CLOSE_NO_TASK 4404
/* the task ended and the ring holds none of its records from there */
#define SC_API_CLOSE_GONE 4410
/* the older data socket did not let go */
#define SC_API_CLOSE_BUSY 4503

/* a close frame's reason at its longest, NUL included */
#define SC_API_CLOSE_REASON_MAX 64
/* a control frame's payload at its longest (a ping's, echoed) */
#define SC_API_CONTROL_PAYLOAD_MAX 125

/* One data socket. */
typedef struct sc_api_socket {
  bool is_used;
  struct sc_api* api;
  /* the page's bytes not yet whole frames */
  sc_ws_reader reader;
  /* hello's token; has_hello: it was the controller's, the slot held */
  char token[SC_TOKEN_TEXT];
  bool has_hello;
  /* the data socket's slot (from the hello); the slot of a socket not
   * yet greeted (from before the 101 to the hello) */
  sc_caps_slot slot;
  sc_caps_slot pending;
  /* the task opened (0: none), its reader (sc_data_attach), the next
   * record */
  uint32_t task;
  uint32_t reader_number;
  uint32_t cursor;
  /* the task has ended (looked up at task_looked_ms) */
  bool is_task_ended;
  uint32_t task_looked_ms;
  /* a record's frame under way: its index, its length, how much went
   * (its head first) */
  bool is_in_record;
  bool is_record_head_sent;
  uint32_t record_index;
  size_t record_length;
  size_t record_at;
  /* its task and reader (a close or an open meanwhile changes the
   * socket's own) */
  uint32_t record_task;
  uint32_t record_reader;
  /* an open that came while a record's frame went: done after it */
  bool is_open_due;
  uint32_t open_task;
  uint32_t open_from;
  /* control frames due: a pong (the ping's payload), a ping, a close */
  bool is_pong_due;
  uint8_t pong[SC_API_CONTROL_PAYLOAD_MAX];
  size_t pong_length;
  bool is_ping_due;
  bool is_close_due;
  uint16_t close_code;
  char close_reason[SC_API_CLOSE_REASON_MAX];
  /* the last ping sent, the last bytes heard, the last touch, the 101,
   * the close frame sent */
  uint32_t pinged_ms;
  uint32_t heard_ms;
  uint32_t touched_ms;
  uint32_t upgraded_ms;
  uint32_t close_sent_ms;
  /* the close frame went; the page's came; done (close the connection) */
  bool is_close_sent;
  bool is_close_heard;
  bool is_done;
} sc_api_socket;

/* One event stream (GET /api/tasks/events), its reply's state. */
typedef struct sc_api_events {
  bool is_used;
  struct sc_api* api;
  sc_caps_slot slot;
  /* the controller's (its token kept for its close) */
  bool is_controller;
  char token[SC_TOKEN_TEXT];
  sc_events_cursor cursor;
  /* a queue event under way: its snapshot's pieces, then its end */
  bool is_in_queue_event;
  sc_api_snapshot snapshot;
  /* the last bytes sent (the keep-alive comment is due a heartbeat
   * after) */
  uint32_t sent_ms;
} sc_api_events;

typedef struct sc_api {
  sc_api_config config;
  sc_session session;
  /* counts the tokens handed out */
  uint32_t epoch;
  /* a task's body parsed (POST /api/tasks): here, not on the stack */
  sc_task task;
  /* the long-lived connections' pool; the event streams */
  sc_caps caps;
  sc_api_events streams[SC_API_EVENT_STREAMS];
  sc_api_socket sockets[SC_API_DATA_SOCKETS];
  /* a page's frame, parsed (one at a time: here, not in each socket) */
  sc_ws_frame frame;
} sc_api;

/* A request as the transport read it; the strings NUL-terminated ("":
 * none), the body body_length bytes (NUL-terminated when it has any). */
typedef struct sc_api_request {
  const char* method;
  /* decoded, without the query */
  const char* path;
  /* raw */
  const char* query;
  /* X-Sancho-Token, else the query's token= (an EventSource) */
  const char* token;
  const char* if_none_match;
  /* the event stream's resume point (Last-Event-ID) */
  const char* last_event_id;
  bool is_websocket;
  const char* body;
  size_t body_length;
} sc_api_request;

/* What a route did. */
typedef enum sc_api_route_result {
  /* the reply is filled: pull it */
  SC_API_REPLIED,
  /* GET /api/tasks/events: the event stream, the transport's to run */
  SC_API_EVENTS,
  /* GET /api/data with an Upgrade: the data socket, the transport's */
  SC_API_DATA
} sc_api_route_result;

/* What a request's token is. */
typedef enum sc_api_check {
  /* the controller's (the request kept it alive) */
  SC_API_CONTROLLER,
  /* none sent (401) */
  SC_API_NO_TOKEN,
  /* not the controller's (403) */
  SC_API_WRONG_TOKEN
} sc_api_check;

/* Keeps config; no controller; the session published as an event. */
void sc_api_init(sc_api* api, const sc_api_config* config);

/* The request's reply (the page's files, /api/...; another path: 404). */
sc_api_route_result sc_api_route(sc_api* api, const sc_api_request* request,
                                 sc_api_reply* reply);

/* Is token the controller's (a request with it keeps it alive)? */
sc_api_check sc_api_touch(sc_api* api, const char* token);

/* The controller's event stream opened (true: token is the
 * controller's), or closed. */
bool sc_api_stream_opened(sc_api* api, const char* token);
void sc_api_stream_closed(sc_api* api, const char* token);

/* The watchdog, every second or so: a controller gone during a job ends
 * it; with no page alive, config.gone. */
void sc_api_tick(sc_api* api);

uint32_t sc_api_alive_ms(const sc_api* api);

/* A data socket for an upgraded GET /api/data, before its 101 goes:
 * NULL, too many not yet greeted (503). */
sc_api_socket* sc_api_socket_open(sc_api* api);

/* n of the page's bytes: each whole frame handled (a close due, a pong
 * due, a task opened, records acked). */
void sc_api_socket_received(sc_api_socket* socket, const uint8_t* bytes,
                            size_t n);

/* What to send next into out (capacity >= SC_API_SOCKET_PULL_MIN): a
 * record's frame under way first (a part a pull), then a pong, the
 * close, a ping, then the next record. Returns its length; 0, nothing
 * now; -1, the socket is done (the page closed after our close, the
 * linger ran out, the page went silent, a record went from the ring
 * mid-frame): close the connection. */
int32_t sc_api_socket_pull(sc_api_socket* socket, uint8_t* out,
                           size_t capacity);

/* The connection is gone (closed, broken, or the pull said -1): the
 * socket's slots and place freed. */
void sc_api_socket_end(sc_api_socket* socket);

/* GET /api/tasks/events (sc_api_route said SC_API_EVENTS), waited_ms
 * after the transport first asked: true, the reply is filled (the
 * stream: the latest queue and session events, or those after since=
 * or Last-Event-ID, then each as it comes, a
 * keep-alive comment when nothing was sent for a heartbeat; or a 503:
 * no slot freed by SC_CAPS_TAKE_WAIT_MS); false, no slot yet: ask
 * again soon. The stream ends (a pull fails) when a newer controller
 * stream took its slot or the events stopped; the transport ends it
 * when its peer is gone (sc_api_reply_end: its slot freed). A
 * controller's stream keeps it alive meanwhile. */
bool sc_api_open_events(sc_api* api, const sc_api_request* request,
                        uint32_t waited_ms, sc_api_reply* reply);

void sc_api_begin_snapshot(sc_api_snapshot* snapshot, sc_queue* queue,
                           uint64_t revision, uint32_t boot);

/* The next piece (a pieces function: state an sc_api_snapshot). */
int32_t sc_api_next_snapshot(void* state, char* out, size_t capacity);

/* GET /api/tasks: the snapshot, chunked, in the reply's state. */
void sc_api_reply_snapshot(sc_api_reply* reply, sc_queue* queue,
                           uint64_t revision, uint32_t boot);

#endif
