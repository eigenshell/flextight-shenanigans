/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FTWEBD_OUTPUTS_H
#define FTWEBD_OUTPUTS_H

/* Where the queue's tasks land (sc_queue_outputs). A preview or share
 * scan writes no file: its records go into the data ring (sc_data.h:
 * the wire; the data socket, data_socket.h, sends them and frees them
 * on the page's acks), and a scan that fails or a task that is stopped
 * leaves no data (an ERROR record). Sancho writes no scan file: the
 * page writes each frame's files into its library. A whole preview's
 * END record carries what the holder's barcode read (holder_code=, the
 * page decides the holder). Also the progress and the scanner's
 * messages as line events. The scan callbacks run on the executor only
 * (one scan at a time); discard runs with the queue's lock held and
 * takes only the ring's lock and the events' lock. */

#include <stddef.h>
#include <stdint.h>

#include "sancho.h"
#include "sc_data.h"
#include "sc_events.h"
#include "sc_queue.h"

typedef struct outputs_config {
  /* the running scan's abort flag (sc_queue's): a push into the data
   * ring gives up at once when it is set */
  volatile int* abort;
  /* where its progress lines go */
  sc_events* events;
} outputs_config;

/* Keeps config. */
void outputs_init(const outputs_config* config);

/* The data ring every streamed scan pushes into (made by
 * outputs_init). */
sc_data* outputs_data(void);

/* The functions sc_queue_config.outputs takes. */
sc_queue_outputs outputs_for_queue(void);

/* sc_message_function: the scanner's and the queue's words, on stdout
 * (SC_MESSAGE_OUT) or stderr, and each line as a line event of the task
 * that is scanning (0: none). */
void outputs_message(sc_message_stream stream, const char* text);

#endif
