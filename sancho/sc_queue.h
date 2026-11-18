/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_QUEUE_H
#define SC_QUEUE_H

/* The task queue: Sancho owns the scanner and runs the tasks the page
 * posts, one window each, in order, on one executor thread. A static
 * FIFO of SC_QUEUE_SLOTS; no HTTP and no file paths in here: outputs,
 * the strip.resume text and the ledger's storage go through the
 * caller's functions, the clocks are injected, and the scanner itself
 * sits behind sc_queue_scanner (sc_window and sc_park by default) so the
 * tests can run without one.
 *
 * States: queued -> running -> done | failed | stopped; a focus sweep
 * goes running -> waiting (the page scores the crops) -> running (the
 * page answered) or failed ("no focus answer" after SC_FOCUS_ANSWER_MS).
 * A waiting task holds the head of the queue: nothing behind it runs
 * until it is answered, times out or is deleted. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ft_focus.h"
#include "ft_progress.h"
#include "sancho.h"
#include "sc_ledger.h"
#include "sc_run.h"
#include "sc_thread.h"
#include "sc_window.h"

/* tasks the queue holds, ended ones included */
#define SC_QUEUE_SLOTS 32
/* strips in one job (the tasks since the queue was last empty) */
#define SC_QUEUE_STRIPS 8
/* then = wait: hold the position this long for the next task */
#define SC_QUEUE_HOLD_MS 30000
/* a waiting task fails ("no focus answer") after this long */
#define SC_FOCUS_ANSWER_MS 30000
/* focus crops per task, every sweep together */
#define SC_FOCUS_CROPS_MAX 8
/* the hold before each scan of a task (ft's job crops and windows) */
#define SC_QUEUE_SCAN_HOLD_MS 3000
/* after a failed park, the next try comes no sooner than this */
#define SC_QUEUE_PARK_RETRY_MS 5000
/* the executor thread looks again at least this often */
#define SC_QUEUE_TICK_MS 250
/* a strip or task name, NUL included: [A-Za-z0-9._-], not starting '.' */
#define SC_TASK_NAME_MAX 64
/* the opaque frames text, NUL included */
#define SC_TASK_FRAMES_MAX 64
/* the opaque archive folder name, NUL included */
#define SC_TASK_DIR_MAX 128
/* the archive note (ImageDescription's tail), NUL included */
#define SC_TASK_NOTE_MAX 128
/* a connection id, NUL included: [a-z0-9-], 1..31, not starting '-' */
#define SC_CONNECTION_ID_MAX 32
/* the task as posted (one line of JSON), NUL included */
#define SC_TASK_BODY_MAX 2048
/* a failed or stopped task's reason, NUL included */
#define SC_REASON_MAX 256
/* "no task" (ids start at 1) */
#define SC_NO_TASK 0

/* What a task scans. */
typedef enum {
  /* the whole holder, the standard preview; no window, no focus */
  SC_TASK_PREVIEW,
  /* a window to share */
  SC_TASK_SHARE,
  /* a window for the archive (output under its dir) */
  SC_TASK_ARCHIVE,
  /* a focus sweep on its crop, nothing else (the archive's block
   * sweeps): the page's offset answer ends it done, no window scan */
  SC_TASK_FOCUS
} sc_task_kind;

/* Where an archive task's DNG goes. */
typedef enum {
  /* absent: no destination (refused); zero, so "unset" is no default */
  SC_OUTPUT_UNSET,
  /* the --archive folder: server and CLI only, never the page */
  SC_OUTPUT_LOCAL,
  /* the saved WebDAV connection named by connection */
  SC_OUTPUT_CONNECTION
} sc_task_output;

/* Where a task is. */
typedef enum {
  SC_TASK_QUEUED,
  SC_TASK_RUNNING,
  SC_TASK_WAITING,
  SC_TASK_DONE,
  SC_TASK_FAILED,
  SC_TASK_STOPPED
} sc_task_state;

/* After the task. */
typedef enum {
  /* hold the position up to SC_QUEUE_HOLD_MS for the next task */
  SC_THEN_WAIT,
  /* park at once */
  SC_THEN_HOME
} sc_task_then;

/* How a task finds its focus. */
typedef enum {
  /* a preview: none */
  SC_FOCUS_NONE,
  /* scan the window at offset */
  SC_FOCUS_OFFSET,
  /* scan the crop once per sweep offset, then wait for the page */
  SC_FOCUS_SWEEP
} sc_focus_form;

/* A task's focus, or the page's answer to a waiting task. */
typedef struct sc_focus {
  /* which of the fields below count */
  sc_focus_form form;
  /* SC_FOCUS_OFFSET: optics steps on the focus curve's CCD and lens */
  int64_t offset;
  /* SC_FOCUS_SWEEP: the offsets, scanned in this order */
  int64_t sweep[SC_FOCUS_CROPS_MAX];
  /* how many of sweep count (1..SC_FOCUS_CROPS_MAX) */
  uint32_t sweep_count;
  /* SC_FOCUS_SWEEP in a task: the crop band, um (the window's ppi and
   * bin); an answer's sweep reuses the task's crop */
  int32_t crop_x_um, crop_y_um, crop_w_um, crop_h_um;
} sc_focus;

/* A task as the page posts it (ftwebd parses the JSON into this). */
typedef struct sc_task {
  /* the strip it belongs to */
  char strip[SC_TASK_NAME_MAX];
  /* preview, share, archive or focus */
  sc_task_kind kind;
  /* unique per strip; outputs are named after it */
  char name[SC_TASK_NAME_MAX];
  /* share and archive: the window (its focus_offset is not used: the
   * offset comes from focus) */
  sc_window window;
  /* share and archive: offset or sweep; preview: none */
  sc_focus focus;
  /* opaque to Sancho, echoed in the snapshot: digits, ',' and ' ' only
   * ("3, 4"; the page's [3,4] without its brackets); "" for none */
  char frames[SC_TASK_FRAMES_MAX];
  /* archive: folder for the output functions, under the archive folder;
   * Sancho never opens it. "" for none, else names (as strip and name)
   * joined by '/': no leading or trailing '/', no empty segment, none
   * starting with '.' ("arc/roll-12") */
  char dir[SC_TASK_DIR_MAX];
  /* archive: where the DNG goes */
  sc_task_output output;
  /* archive: opaque text for the DNG's ImageDescription ("frame=3
   * tilt=0.140"); [A-Za-z0-9 .,=_+-] only; "" for none */
  char note[SC_TASK_NOTE_MAX];
  /* archive: the saved connection the DNG goes to ("" for out=local) */
  char connection[SC_CONNECTION_ID_MAX];
  /* after the task */
  sc_task_then then;
  /* the request as posted, one line (printable ASCII), for strip.resume */
  char body[SC_TASK_BODY_MAX];
} sc_task;

/* One line of the snapshot. */
typedef struct sc_task_status {
  /* the task's id (1..) */
  uint32_t id;
  /* as posted */
  char strip[SC_TASK_NAME_MAX];
  char name[SC_TASK_NAME_MAX];
  /* archive: the saved connection its DNG goes to; "" for out=local */
  char connection[SC_CONNECTION_ID_MAX];
  char frames[SC_TASK_FRAMES_MAX];
  sc_task_kind kind;
  /* where it is */
  sc_task_state state;
  /* failed or stopped: why; else "" */
  char reason[SC_REASON_MAX];
  /* focus crops scanned so far */
  uint32_t crops_done;
} sc_task_status;

/* The queue as a whole, with the snapshot. */
typedef struct sc_queue_status {
  /* the revision the snapshot belongs to (sc_queue_wait_for_change) */
  uint64_t revision;
  /* the last park failed: the scanner may not be parked. The executor
   * tries again every SC_QUEUE_PARK_RETRY_MS, and no queued task starts
   * (none fails either) until a park succeeds, which clears it. Every
   * change of it moves the revision */
  bool is_park_failed;
  /* the ledger's last store failed (sc_ledger_is_store_failed): its file
   * lacks the newest lines; false without a ledger */
  bool is_ledger_failed;
  /* the job runs without the page (sc_queue_detach); cleared when the
   * job empties or ends. Every change of it moves the revision */
  bool is_detached;
} sc_queue_status;

/* What sc_queue_add did. */
typedef enum {
  /* queued; *id is its id */
  SC_ADD_QUEUED,
  /* a field is malformed (422; reason says which) */
  SC_ADD_BAD,
  /* sc_plan_window refused the window or a sweep crop (422; reason is
   * its message) */
  SC_ADD_UNSAFE,
  /* the strip has a queued, running, waiting or done task of that name
   * (409) */
  SC_ADD_NAME_EXISTS,
  /* every slot holds a task that has not ended, or the job has
   * SC_QUEUE_STRIPS strips and this is another one (507; reason says
   * which: "queue full" or "too many strips") */
  SC_ADD_FULL,
  /* the job is detached (no page to answer): only an archive task with
   * an offset is taken (409) */
  SC_ADD_DETACHED
} sc_add_result;

/* What sc_queue_answer_focus did. */
typedef enum {
  /* accepted: the executor scans the window or the new crops */
  SC_ANSWER_ACCEPTED,
  /* no such task (404) */
  SC_ANSWER_UNKNOWN,
  /* the task is not waiting (409) */
  SC_ANSWER_NOT_WAITING,
  /* the answer is not an offset or a 1..8 offset sweep (422) */
  SC_ANSWER_BAD,
  /* more than SC_FOCUS_CROPS_MAX crops in all (422) */
  SC_ANSWER_TOO_MANY_CROPS,
  /* sc_plan_window refused the offset (422; reason is its message) */
  SC_ANSWER_UNSAFE
} sc_answer_result;

/* What sc_queue_delete did. */
typedef enum {
  /* it was queued or had ended: gone from the queue */
  SC_DELETE_DROPPED,
  /* it was running or waiting: abort asked. It is being stopped, then
   * the scanner parks; but a scan that had already finished is not
   * undone: the final state is the snapshot's (see sc_queue_delete) */
  SC_DELETE_STOPPING,
  /* no such task (404) */
  SC_DELETE_UNKNOWN
} sc_delete_result;

/* What one sc_queue_step did. */
typedef enum {
  /* nothing to do (parked, or nothing ever ran) */
  SC_STEP_IDLE,
  /* a task ran: scans, and maybe it ended */
  SC_STEP_RAN,
  /* the head task waits for its focus answer */
  SC_STEP_WAITING,
  /* then = wait: holding the position for the next task */
  SC_STEP_HOLDING,
  /* parked the scanner */
  SC_STEP_PARKED,
  /* ended the job (sc_queue_end_job): aborted, cleared, parked */
  SC_STEP_ENDED_JOB,
  /* a park failed (sc_queue_status.is_park_failed), or failed again: no
   * task starts until a park succeeds; the next try comes
   * SC_QUEUE_PARK_RETRY_MS after the last one */
  SC_STEP_PARK_FAILED
} sc_step_result;

/* ms from a monotonic clock (io_now_ms); differences wrap safely */
typedef uint32_t sc_clock_function(void* context);
/* seconds since 1970, for the ledger */
typedef int64_t sc_wall_clock_function(void* context);

/* The scanner behind the queue; NULL members: sc_scan_window,
 * sc_scan_preview and sc_park. Called without the queue's lock (park
 * also from sc_queue_stop); park: 0, or nonzero when it failed. */
typedef sc_window_outcome sc_window_scanner(
  void* context, const sc_window* window, int64_t keep_lines, uint32_t hold_ms,
  const sc_task_context* task, sc_scan_result* result);
typedef sc_window_outcome sc_preview_scanner(void* context, int64_t keep_lines,
                                             uint32_t hold_ms,
                                             const sc_task_context* task,
                                             sc_scan_result* result);
typedef int32_t sc_parker(void* context, sc_message_function* message);
typedef struct sc_queue_scanner {
  /* handed to each function */
  void* context;
  sc_window_scanner* scan_window;
  sc_preview_scanner* scan_preview;
  sc_parker* park;
} sc_queue_scanner;

/* The caller's outputs. crop 0 is the task's window (or preview); crop
 * k = 1..SC_FOCUS_CROPS_MAX is its k-th focus crop (<name>_f<k>). open,
 * close and progress run on the executor without the queue's lock.
 * open: fills sinks for that scan (report, report_context and probe may
 * stay empty); 0, or -1: the task fails ("output: cannot open").
 * close: after the scan; keep false: the scan did not finish, delete
 * what it wrote. */
typedef int32_t sc_output_open(void* context, uint32_t id, const sc_task* task,
                               uint32_t crop, sc_scan_sinks* sinks);
typedef void sc_output_close(void* context, uint32_t id, const sc_task* task,
                             uint32_t crop, const sc_scan_result* result,
                             bool keep);
/* An aborted task (deleted while running or waiting, a job ended, or
 * the queue stopped): delete every output it wrote. Called with the
 * queue's lock held: it must not call any sc_queue_* function (the lock
 * does not nest: that deadlocks), and must not block for long (every
 * HTTP request waits for the lock meanwhile). */
typedef void sc_output_discard(void* context, uint32_t id, const sc_task* task);
/* A job ended: strip's unfinished task bodies, one per line, for
 * strips/<strip>/strip.resume. Called with the queue's lock held: it
 * must not call any sc_queue_* function (that deadlocks), and must not
 * block for long. */
typedef void sc_resume_write(void* context, const char* strip, const char* text,
                             size_t length);
/* A running task's progress: FT_PROGRESS_CALIBRATION and
 * FT_PROGRESS_LINES (sc_window) and FT_PROGRESS_FOCUS (crop k = step,
 * before each focus crop). */
typedef void sc_task_progress(void* context, uint32_t id,
                              const ft_progress* event);
/* What a window scan's outputs say about it. */
typedef enum {
  /* nothing to add: the queue's own outcome and reason */
  SC_VERDICT_NONE,
  /* the task fails, reason is its own (a scan that finished too: its
   * writer failed at the end) */
  SC_VERDICT_TASK,
  /* reason is this task's, and every queued archive task to the target
   * stops with it too (a 401, 403 or 507: archive spec, Errors) */
  SC_VERDICT_JOB
} sc_verdict;
/* After a window scan (or its open) of task id ended, not interrupted,
 * and after a focus crop's that failed: on the executor, no lock held,
 * after close. reason (SC_REASON_MAX, "" on entry) is filled for TASK
 * and JOB; with NONE after a done window scan it may hold a note that
 * becomes the done task's reason (an archive DNG saved under another
 * name: "saved as <dir>/03_2.dng"). */
typedef sc_verdict sc_output_verdict(void* context, uint32_t id,
                                     const sc_task* task,
                                     char reason[SC_REASON_MAX]);
typedef struct sc_queue_outputs {
  /* handed to each function */
  void* context;
  sc_output_open* open;
  sc_output_close* close;
  sc_output_discard* discard;
  /* NULL: no resume text */
  sc_resume_write* write_resume;
  /* NULL: no progress */
  sc_task_progress* progress;
  /* NULL: never a verdict (SC_VERDICT_NONE) */
  sc_output_verdict* verdict;
} sc_queue_outputs;

/* What the queue is given once. */
typedef struct sc_queue_config {
  /* the focus curve (focus.txt, read by the caller) */
  const ft_lens* lens;
  /* lamp level for every scan (ft's jobs: 255) */
  int32_t lamp;
  /* the least hold of the process's first scan (a cold lamp) */
  uint32_t first_hold_ms;
  /* the outputs (open and close needed) */
  sc_queue_outputs outputs;
  /* the scanner; members NULL: the real one */
  sc_queue_scanner scanner;
  /* where ended tasks and jobs are written; NULL: no ledger. Load it
   * (sc_ledger_load) before sc_queue_init: task ids start above its
   * newest. Its store function (sc_ledger_store) is called with the
   * queue's lock held, as discard and write_resume are */
  sc_ledger* ledger;
  /* the monotonic clock; NULL: io_now_ms */
  sc_clock_function* now_ms;
  /* the wall clock; NULL: 0 */
  sc_wall_clock_function* wall_seconds;
  /* handed to now_ms and wall_seconds */
  void* clock_context;
  /* what the scans say; NULL: silent */
  sc_message_function* message;
  /* > 0: an archive task's window scan reads at most this many image
   * lines (ftwebd_fake's tests); 0: the whole window. Previews, shares
   * and focus crops are never capped */
  int64_t keep_lines_max;
} sc_queue_config;

/* What the executor still has to do for a task. */
typedef enum {
  /* nothing: it waits, or has ended */
  SC_PHASE_NONE,
  /* scan the pending sweep crops */
  SC_PHASE_SWEEP,
  /* scan the window (or the preview) */
  SC_PHASE_WINDOW
} sc_task_phase;

/* One slot (the queue's own; read through sc_queue_snapshot). */
typedef struct sc_queue_slot {
  /* holds a task */
  bool is_used;
  /* the task's id */
  uint32_t id;
  /* the task as posted */
  sc_task task;
  /* where it is */
  sc_task_state state;
  /* failed or stopped: why */
  char reason[SC_REASON_MAX];
  /* what the executor does next */
  sc_task_phase phase;
  /* the sweep to scan: offsets and how many */
  int64_t pending[SC_FOCUS_CROPS_MAX];
  uint32_t pending_count;
  /* the crops scanned, in order (the ledger's sweep) */
  int64_t crop_offsets[SC_FOCUS_CROPS_MAX];
  uint32_t crops_done;
  /* the window's offset (from the task, or the answer) */
  int64_t window_offset;
  /* the window scan began (the ledger's offset) */
  bool is_window_started;
  /* the window's kept lines */
  int64_t kept_lines;
  /* when it started running, and when it began to wait */
  uint32_t started_ms, waiting_since_ms;
  /* delete asked while running or waiting */
  bool is_delete_asked;
  /* it ran at least once (gets a ledger line when it ends) */
  bool has_run;
  /* order of ending (the oldest ended slot is reused first) */
  uint64_t ended_order;
} sc_queue_slot;

/* One strip of the job: its tasks since the queue was last empty (the
 * job line's done= and of=). */
typedef struct sc_queue_strip {
  /* holds a strip */
  bool is_used;
  /* the strip's name */
  char name[SC_TASK_NAME_MAX];
  /* its tasks that ended done */
  uint32_t done;
  /* its tasks added (a queued one dropped is taken off again; an ended
   * one deleted still counts) */
  uint32_t total;
} sc_queue_strip;

/* The queue. The caller owns the struct (static storage is fine). */
typedef struct sc_queue {
  /* as given to sc_queue_init */
  sc_queue_config config;
  /* the FIFO, in id order (not slot order) */
  sc_queue_slot slots[SC_QUEUE_SLOTS];
  /* the next task's id */
  uint32_t next_id;
  /* counts every change (sc_queue_wait_for_change) */
  uint64_t revision;
  /* counts endings (ended_order) */
  uint64_t ended_count;
  /* the running scan's abort flag (sc_task_context.abort). One writer
   * at a time, under the lock: set to 1 while a task runs (delete, end of
   * job, stop), cleared only by the executor before a task starts. The
   * scan reads it through *abort without the lock, by design: the same
   * volatile-int contract as ft's signal-set g_abort (C99, no stdatomic,
   * cl builds it) */
  volatile int abort;
  /* sc_queue_end_job asked */
  bool is_end_job_asked;
  /* the job being ended holds the tasks with ids below this (the
   * next_id when sc_queue_end_job was asked); later ones are the next
   * job's */
  uint32_t end_before_id;
  /* the job's strips, in the order they first came; cleared when the
   * queue goes empty */
  sc_queue_strip strips[SC_QUEUE_STRIPS];
  /* then = wait: holding since hold_since_ms */
  bool is_holding;
  uint32_t hold_since_ms;
  /* the scanner moved since it last parked (stays set when a park
   * fails) */
  bool needs_park;
  /* the last park failed (sc_queue_status.is_park_failed) */
  bool is_park_failed;
  /* the job is detached (sc_queue_status.is_detached) */
  bool is_detached;
  /* when the last park was tried (the retry's clock) */
  uint32_t park_tried_ms;
  /* the executor thread: running, asked to stop */
  bool is_thread_running, is_stop_asked;
  /* the executor thread */
  sc_thread thread;
  /* the strip.resume text being built: every slot's body at its
   * longest with its '\n', and the NUL */
  char resume_text[SC_QUEUE_SLOTS * SC_TASK_BODY_MAX + 1];
  /* guards everything above */
  sc_lock lock;
} sc_queue;

/* An empty queue with config (copied). Starts no thread. Task ids start
 * above the ledger's newest task id (sc_ledger_last_task_id), 1 without
 * a ledger. */
void sc_queue_init(sc_queue* queue, const sc_queue_config* config);

/* Frees what sc_queue_init took (sc_queue_stop first). */
void sc_queue_destroy(sc_queue* queue);

/* Adds a task at the end: checks its fields, then sc_plan_window on the
 * window (offset: at that offset; sweep: at the curve) and on the crop at
 * every sweep offset, before anything moves. A full queue reuses its
 * oldest ended slot. id receives the new id; reason (SC_REASON_MAX)
 * says why it was refused. */
sc_add_result sc_queue_add(sc_queue* queue, const sc_task* task, uint32_t* id,
                           char reason[SC_REASON_MAX]);

/* The page's answer to a waiting task: an offset (the window scan
 * follows) or a sweep of more crops on the same band. Every offset is
 * checked with sc_plan_window first. */
sc_answer_result sc_queue_answer_focus(sc_queue* queue, uint32_t id,
                                       const sc_focus* answer,
                                       char reason[SC_REASON_MAX]);

/* Drops a queued (or ended) task; stops a running or waiting one (abort,
 * its outputs discarded, park), the queue then goes on. STOPPING means
 * only that the abort was asked: the final state is whatever the
 * snapshot then shows. A delete that comes after the task's window scan
 * had finished leaves it done, its outputs kept (nothing discarded, no
 * park); one during a scan or a wait ends it stopped ("deleted"). */
sc_delete_result sc_queue_delete(sc_queue* queue, uint32_t id);

/* Drops every queued task. Returns how many. */
uint32_t sc_queue_clear_queued(sc_queue* queue);

/* Ends the job (the controller gone, or a forced claim): the executor
 * aborts the running or waiting task and discards its outputs, stops
 * every queued one, writes per strip the unfinished bodies
 * (write_resume) and the ledger's job line (done= and of= count the
 * strip's tasks since the queue was last empty), then parks. Finished
 * outputs stay. The job is the tasks added before this call: one added
 * after it, before the executor got to it, starts the next job and
 * stays queued. discard, write_resume and the ledger run with the
 * queue's lock held: they must not call sc_queue_* themselves. */
void sc_queue_end_job(sc_queue* queue);

/* true while any task is queued, running or waiting. */
bool sc_queue_has_job(sc_queue* queue);

/* Marks the job detached (archive spec: a job that outlives the page):
 * it must have tasks, and every task not ended must be an archive task
 * with an offset (nothing waits for the page). It stays detached until
 * the job empties or ends. 0, or -1 with reason ("no job", "task <name>
 * is <kind>: it needs the page"). */
int32_t sc_queue_detach(sc_queue* queue, char reason[SC_REASON_MAX]);

/* true while the job is detached. */
bool sc_queue_is_detached(sc_queue* queue);

/* Copies every task the queue holds, in id order, into tasks
 * (SC_QUEUE_SLOTS). status (NULL: not wanted) receives the queue's own
 * state at the same moment: the revision the copy belongs to, and
 * whether the last park failed. Returns how many. */
uint32_t sc_queue_snapshot(sc_queue* queue,
                           sc_task_status tasks[SC_QUEUE_SLOTS],
                           sc_queue_status* status);

/* Waits until the revision is past since, or timeout_ms (the queue's
 * clock) went by. Returns the revision then. With an injected clock that
 * does not move, pass 0. */
uint64_t sc_queue_wait_for_change(sc_queue* queue, uint64_t since,
                                  uint32_t timeout_ms);

/* The executor's one step: ends the job when asked; else stops a task
 * whose delete was asked; else times out or waits on a waiting task;
 * else runs the head task (its sweep crops, or its window); else holds
 * or parks. Runs the scans in the calling thread. The tests call it
 * directly; sc_queue_start runs it on a thread. */
sc_step_result sc_queue_step(sc_queue* queue);

/* Starts the executor thread (sc_queue_step until sc_queue_stop). 0, or
 * -1 when the thread did not start or already runs. */
int32_t sc_queue_start(sc_queue* queue);

/* Stops the executor thread: aborts a running scan, waits for the
 * thread, then ends the running or waiting task as stopped (reason
 * "queue stopped"; its outputs discarded, its ledger line written) and
 * parks if the scanner moved. Queued tasks stay queued. 0, or -1 when
 * that park failed (sc_queue_status.is_park_failed). 0 at once when no
 * thread runs. */
int32_t sc_queue_stop(sc_queue* queue);

#endif
