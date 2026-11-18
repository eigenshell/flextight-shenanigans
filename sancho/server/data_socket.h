/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FTWEBD_DATA_SOCKET_H
#define FTWEBD_DATA_SOCKET_H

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
 * nothing heard for twice that, or the connection broken: the socket
 * ends. One data socket at a time (caps.h): a newer one's hello takes
 * over and the older is closed 4000. Received frames and sent records
 * keep the controller alive (at most once a second, as the ack
 * requests and the data stream's sends did); an idle socket does not
 * (the event stream does).
 *
 * Anybody may open one (the hello carries the token), so a socket not
 * yet greeted is bounded: at most two at a time (caps.h; a third is
 * refused 503 before the Upgrade), each closed 4401 when no valid hello
 * came within DATA_SOCKET_HELLO_MS. Every close frame sent is followed
 * by up to DATA_SOCKET_LINGER_MS of the page's frames read and dropped,
 * until its close or its end: a socket closed with unread bytes is
 * reset, and the reset can beat the close frame to the page. */

#include <stdbool.h>
#include <stdint.h>

#include "http.h"
#include "sc_queue.h"

/* Sancho pings this often (spec rule 6: 15 s, dead after 30 s) */
#define DATA_SOCKET_PING_MS 15000
/* a socket with no valid hello this long after its 101 is closed 4401 */
#define DATA_SOCKET_HELLO_MS 5000
/* after a close frame sent, the page's frames are dropped this long at
 * most, until its close frame or its end */
#define DATA_SOCKET_LINGER_MS 1000

/* the close codes (4000-4999: this application's; the page's stream.js
 * takes 4409 and 4410 as final, every other close as a break) */
/* a newer data socket took over */
#define DATA_CLOSE_REPLACED 4000
/* not hello, open or ack, a malformed one, or hello twice */
#define DATA_CLOSE_BAD 4400
/* no token: hello <token> first (within DATA_SOCKET_HELLO_MS), the
 * session claimed */
#define DATA_CLOSE_NO_TOKEN 4401
/* not the controller's token (now) */
#define DATA_CLOSE_NOT_CONTROLLER 4403
/* no such task */
#define DATA_CLOSE_NO_TASK 4404
/* an archive task: it has no records (Sancho writes its DNG) */
#define DATA_CLOSE_ARCHIVE 4409
/* the task ended and the ring holds none of its records from there */
#define DATA_CLOSE_GONE 4410
/* the older data socket did not let go in time */
#define DATA_CLOSE_BUSY 4503

/* task's kind and state; false: no such task */
typedef bool data_socket_find_function(uint32_t task, sc_task_kind* kind,
                                       sc_task_state* state);

/* The ping interval (DATA_SOCKET_PING_MS; tests shorten it) and how a
 * task is found. Once at start. */
void data_socket_init(uint32_t ping_ms, data_socket_find_function* find_task);

/* Serves one upgraded connection (request->is_websocket) until the
 * page closes it, it breaks or it is closed here; then returns (the
 * caller closes the connection). */
void data_socket_serve(http_conn* connection, const http_req* request);

#endif
