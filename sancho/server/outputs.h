/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FTWEBD_OUTPUTS_H
#define FTWEBD_OUTPUTS_H

/* Where the queue's tasks land (sc_queue_outputs). A preview, share or
 * focus scan writes no file: its records go into the data ring
 * (sc_data.h: the wire; the data socket, data_socket.h, sends them and
 * frees them on the page's acks), and a scan that fails or a task that
 * is stopped leaves no data (an ERROR record). Sancho writes no scan
 * file: the page writes each frame's files (one-scan-path spec). Also
 * strip.resume, the ledger's file (ledger.txt), the progress and the
 * scanner's messages as line events. The scan callbacks run on the
 * executor only (one scan at a time); discard, write_resume and the
 * ledger's store run with the queue's lock held and take only the
 * ring's lock, the file lock and the events' lock. */

#include <stddef.h>
#include <stdint.h>

#include "sancho.h"
#include "sc_data.h"
#include "sc_ledger.h"
#include "sc_queue.h"

/* a file path at its longest, NUL included */
#define OUTPUTS_PATH_MAX 512

typedef struct outputs_config {
  /* the strip folders (--strips) */
  const char* strips;
  /* the ledger's file */
  const char* ledger;
  /* the running scan's abort flag (sc_queue's): a push into the data
   * ring gives up at once when it is set */
  volatile int* abort;
} outputs_config;

/* Keeps config (its strings must outlive ftwebd's run). */
void outputs_init(const outputs_config* config);

/* The data ring every streamed scan pushes into (made by
 * outputs_init). */
sc_data* outputs_data(void);

/* The functions sc_queue_config.outputs takes. */
sc_queue_outputs outputs_for_queue(void);

/* sc_ledger_store: the whole text as the ledger's file (written whole,
 * task_write_file). 0, or -1 (said on stderr). */
int32_t outputs_store_ledger(void* context, const char* text, size_t length);

/* Loads the ledger's file into ledger, *kept its lines (no file:
 * empty). 0, or -1 when the file is there but could not be read (said
 * on stderr): ftwebd must not start, as its next store would write the
 * ledger without the file's history. */
int32_t outputs_load_ledger(sc_ledger* ledger, uint32_t* kept);

/* sc_message_function: the scanner's and the queue's words, on stdout
 * (SC_MESSAGE_OUT) or stderr, and each line as a line event of the task
 * that is scanning (0: none). */
void outputs_message(sc_message_stream stream, const char* text);

#endif
