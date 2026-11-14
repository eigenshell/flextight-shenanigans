/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FTWEBD_OUTPUTS_H
#define FTWEBD_OUTPUTS_H

/* Where the queue's tasks land (sc_queue_outputs): one scan's files as
 * ft wrote them, <name>.raw with <name>.raw.cal, .raw.faul and .raw.txt
 * beside it, in strips/<strip>/ (an archive task: under the archive
 * folder); a focus crop k as <name>_f<k>.raw and its sidecars. Also
 * strip.resume, the ledger's file (ledger.txt), the progress and the
 * scanner's messages as line events. The scan callbacks run on the
 * executor only (one scan at a time); discard, write_resume and the
 * ledger's store run with the queue's lock held and take only the file
 * lock and the events' lock. */

#include <stddef.h>
#include <stdint.h>

#include "sancho.h"
#include "sc_ledger.h"
#include "sc_queue.h"

/* a file path at its longest, NUL included */
#define OUTPUTS_PATH_MAX 512

typedef struct outputs_config {
  /* the strip folders (--strips) */
  const char* strips;
  /* the archive folder (--archive); NULL: none */
  const char* archive;
  /* the ledger's file */
  const char* ledger;
} outputs_config;

/* Keeps config (its strings must outlive ftwebd's run). */
void outputs_init(const outputs_config* config);

/* The functions sc_queue_config.outputs takes. */
sc_queue_outputs outputs_for_queue(void);

/* The folder of task's files (made, with its parents under the archive
 * folder, for an archive task) into path. Only a scan's open makes it
 * (never a discard). 0, or -1 (too long, or no
 * archive folder). */
int32_t outputs_task_folder(const sc_task* task, char path[OUTPUTS_PATH_MAX]);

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
