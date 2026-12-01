/* SPDX-License-Identifier: GPL-2.0-or-later */
/* qx_queue: the review's queue (qx_queue.h). */
#include "qx_queue.h"

#include <math.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include "ft_text.h"
#include "qx_json.h"

/* FNV-1a's 32-bit start value and its prime (Sancho's) */
#define FNV_OFFSET_BASIS 2166136261u
#define FNV_PRIME 16777619u
/* a window task's rank in winFiles when it is of this run: above any id */
#define THIS_RUN_RANK 4294967296.0
/* bytes an undo entry counts beside its job text */
#define UNDO_ENTRY_BYTES 48

/* each member m of list (an array or object; NULL or another value: none) */
#define EACH(m, list)                                                      \
  for(const qx_json* m = (list) != NULL ? (list)->first : NULL; m != NULL; \
      m = m->next)

/* the page's facts every call reads (qx_queue.h) */
typedef struct facts {
  /* the frames' numbers in strip order */
  const qx_json* frames;
  /* the decisions: {"<n>": "confirmed" | "skipped" | "pending"} */
  const qx_json* dec;
  /* numbers: written, set for a rescan, scanning, to retry */
  const qx_json* landed;
  const qx_json* rescan;
  const qx_json* scanning;
  const qx_json* failed;
  /* the task map in its order: [{id, kind, state, closed, frames,
   * seenEnded}] */
  const qx_json* tasks;
} facts;

static const qx_json* get(const qx_json* object, const char* key) {
  return qx_json_get(object, key);
}

static bool is(const qx_json* value, const char* text) {
  return qx_json_string_is(value, text);
}

static bool is_number(const qx_json* value) {
  return value != NULL && value->type == QX_JSON_NUMBER;
}

/* JS's truthiness; NULL is undefined */
static bool truthy(const qx_json* value) {
  if(value == NULL) return false;
  switch(value->type) {
    case QX_JSON_NULL:
      return false;
    case QX_JSON_BOOL:
      return value->is_true;
    case QX_JSON_NUMBER:
      return value->number != 0 && !isnan(value->number);
    case QX_JSON_STRING:
      return value->string_length > 0;
    case QX_JSON_ARRAY:
    case QX_JSON_OBJECT:
      return true;
  }
  return true;
}

/* JS's === on two parsed values (NULL: undefined); two arrays or objects
 * are never the same one */
static bool same(const qx_json* a, const qx_json* b) {
  if(a == NULL || b == NULL) return a == b;
  if(a->type != b->type) return false;
  switch(a->type) {
    case QX_JSON_NULL:
      return true;
    case QX_JSON_BOOL:
      return a->is_true == b->is_true;
    case QX_JSON_NUMBER:
      return a->number == b->number;
    case QX_JSON_STRING:
      return a->string_length == b->string_length &&
             memcmp(a->string, b->string, a->string_length) == 0;
    case QX_JSON_ARRAY:
    case QX_JSON_OBJECT:
      return false;
  }
  return false;
}

/* JS's ToInt32 */
static int64_t to_int32(double value) {
  const double WRAP = 4294967296.0;
  if(!isfinite(value)) return 0;
  double wrapped = fmod(trunc(value), WRAP);
  if(wrapped < 0) wrapped += WRAP;
  if(wrapped >= WRAP / 2) wrapped -= WRAP;
  /* safe: wrapped is a whole number in the int32 range */
  return (int64_t)wrapped;
}

/* list.includes(number): SameValueZero */
static bool has(const qx_json* list, double number) {
  EACH(m, list) {
    if(is_number(m) &&
       (m->number == number || (isnan(m->number) && isnan(number)))) {
      return true;
    }
  }
  return false;
}

/* a number as JS's String(number) writes it */
static void write_number_text(double number, ft_text_buffer* out) {
  if(number == 0) {
    ft_append_text(out, "0");
  } else if(isfinite(number) && number == floor(number)) {
    qx_json_write_js_whole(number, out);
  } else {
    ft_append_format(out, "%.17g", number);
  }
}

/* a number as JSON */
static void write_number(double number, ft_text_buffer* out) {
  ft_append_format(out, "%.17g", number);
}

/* value as JS's String(value) writes it (NULL: undefined) */
static void write_js_text(const qx_json* value, ft_text_buffer* out) {
  if(value == NULL) {
    ft_append_text(out, "undefined");
    return;
  }
  switch(value->type) {
    case QX_JSON_NULL:
      ft_append_text(out, "null");
      break;
    case QX_JSON_BOOL:
      ft_append_text(out, value->is_true ? "true" : "false");
      break;
    case QX_JSON_NUMBER:
      write_number_text(value->number, out);
      break;
    case QX_JSON_STRING:
      ft_append_text(out, value->string);
      break;
    case QX_JSON_ARRAY:
      EACH(m, value) {
        if(m != value->first) ft_append_text(out, ",");
        if(m->type != QX_JSON_NULL) write_js_text(m, out);
      }
      break;
    case QX_JSON_OBJECT:
      ft_append_text(out, "[object Object]");
      break;
  }
}

/* dec[number] */
static const qx_json* decision(const facts* page, double number) {
  char key[40];
  ft_text_buffer buffer = {key, sizeof key, 0};
  write_number_text(number, &buffer);
  return get(page->dec, key);
}

static bool ended(const qx_json* state) {
  return is(state, "done") || is(state, "failed") || is(state, "stopped");
}

/* /word/.test(state) on a string state */
static bool says(const qx_json* state, const char* word) {
  return state != NULL &&
         state->type == QX_JSON_STRING &&
         strstr(state->string, word) != NULL;
}

/* jobOf: the first open window task with number among its frames */
static const qx_json* job_of(const facts* page, double number) {
  EACH(task, page->tasks) {
    if(!truthy(get(task, "closed")) &&
       !is(get(task, "kind"), "preview") &&
       has(get(task, "frames"), number)) {
      return task;
    }
  }
  return NULL;
}

/* stateOf: a frame's state as the page shows it */
static const char* state_of(const facts* page, double number) {
  if(has(page->scanning, number)) return "scanning";
  if(has(page->landed, number) && !has(page->rescan, number)) return "done";
  if(job_of(page, number) != NULL) return "queued";
  const qx_json* said = decision(page, number);
  if(has(page->failed, number) && is(said, "confirmed")) return "retry";
  if(said != NULL && said->type == QX_JSON_STRING && said->string_length > 0)
    return said->string;
  return "pending";
}

/* started: a state queued, scanning or done */
static bool is_started(const char* state) {
  return strstr(state, "queued") != NULL ||
         strstr(state, "scanning") != NULL ||
         strstr(state, "done") != NULL;
}

/* startedN: a number scanning, written or in an open task */
static bool number_started(const facts* page, double number) {
  return has(page->scanning, number) ||
         has(page->landed, number) ||
         job_of(page, number) != NULL;
}

static void facts_read(const qx_json* in, facts* page) {
  page->frames = get(in, "frames");
  page->dec = get(in, "dec");
  page->landed = get(in, "landed");
  page->rescan = get(in, "rescan");
  page->scanning = get(in, "scanning");
  page->failed = get(in, "failed");
  page->tasks = get(in, "tasks");
}

/* numbers, each once, in the order added */
typedef struct numbers {
  double* at;
  size_t count;
} numbers;

/* number added unless there; false when memory ran out */
static bool numbers_add(numbers* set, double number, size_t room) {
  for(size_t i = 0; i < set->count; i++)
    if(set->at[i] == number) return true;
  if(set->at == NULL) set->at = malloc((room + 1) * sizeof *set->at);
  if(set->at == NULL) return false;
  set->at[set->count++] = number;
  return true;
}

static void write_numbers(const numbers* set, ft_text_buffer* out) {
  ft_append_text(out, "[");
  for(size_t i = 0; i < set->count; i++) {
    if(i > 0) ft_append_text(out, ",");
    write_number(set->at[i], out);
  }
  ft_append_text(out, "]");
}

static const qx_json* first_of(const qx_json* list) {
  return list != NULL ? list->first : NULL;
}

static size_t count_of(const qx_json* list) {
  return list != NULL && list->type == QX_JSON_ARRAY ? list->count : 0;
}

/* "frame <n>" */
static void write_frame(double number, ft_text_buffer* out) {
  ft_append_text(out, "frame ");
  write_number_text(number, out);
}

/* text (written by write into a counted text) as a JSON string */
static int write_said(ft_text_buffer* out,
                      void (*write)(ft_text_buffer*, const void*),
                      const void* what) {
  ft_text_buffer count = {NULL, 0, 0};
  write(&count, what);
  char* text = malloc(count.length + 1);
  if(text == NULL) return -1;
  ft_text_buffer fill = {text, count.length + 1, 0};
  write(&fill, what);
  qx_json_write_string(text, out);
  free(text);
  return 0;
}

/* decide's outcome for frame at (index in frames) and decision d:
 * "set", "unconfirm", or the refusal said */
static void write_decision(const facts* page, double number, const char* d,
                           ft_text_buffer* out) {
  const qx_json* job = job_of(page, number);
  const char* state = state_of(page, number);
  bool confirm = strcmp(d, "confirmed") == 0;
  if(job != NULL && !confirm && strcmp(state, "done") != 0) {
    if(is(get(job, "state"), "queued")) {
      ft_append_text(out, "\"unconfirm\"");
      return;
    }
    /* inRun's RUN */
    ft_append_text(out, "\"");
    write_frame(number, out);
    ft_append_text(out,
                   " is in the job scanning now: Stop ends that job "
                   "(its frames to retry)\"");
    return;
  }
  if(is_started(state) && strcmp(d, "pending") == 0) {
    char said[200];
    ft_text_buffer text = {said, sizeof said, 0};
    write_frame(number, &text);
    ft_append_format(&text, " is %s: its decision stays", state);
    qx_json_write_string(said, out);
    return;
  }
  ft_append_text(out, "\"set\"");
}

/* table: the facts -> {state: {n: state}, todo: [n], started: [n],
 * bat: the queue said, clear: Clear shown, decide: {n: {next: the next
 * pending frame after it (wrapping; null: none), confirmed, skipped,
 * pending: "set" | "unconfirm" | the refusal}}} */
static int call_table(const qx_json* in, ft_text_buffer* out) {
  facts page;
  facts_read(in, &page);
  size_t frame_count = count_of(page.frames);
  ft_append_text(out, "{\"state\":{");
  EACH(f, page.frames) {
    if(f != page.frames->first) ft_append_text(out, ",");
    ft_append_text(out, "\"");
    write_number_text(f->number, out);
    ft_append_text(out, "\":");
    qx_json_write_string(state_of(&page, f->number), out);
  }
  ft_append_text(out, "},\"todo\":[");
  bool first = true;
  EACH(f, page.frames) {
    double n = f->number;
    if(is(decision(&page, n), "confirmed") &&
       job_of(&page, n) == NULL &&
       !has(page.failed, n) &&
       (!has(page.landed, n) || has(page.rescan, n))) {
      if(!first) ft_append_text(out, ",");
      write_number(n, out);
      first = false;
    }
  }
  /* startedNow: frames, landed, scanning, each once, started, sorted */
  numbers started = {NULL, 0};
  size_t room = frame_count + count_of(page.landed) + count_of(page.scanning);
  const qx_json* sources[] = {page.frames, page.landed, page.scanning};
  for(size_t s = 0; s < 3; s++) {
    EACH(m, sources[s]) {
      if(is_number(m) &&
         number_started(&page, m->number) &&
         !numbers_add(&started, m->number, room)) {
        return -1;
      }
    }
  }
  for(size_t i = 1; i < started.count; i++) {
    double held = started.at[i];
    size_t j = i;
    for(; j > 0 && started.at[j - 1] > held; j--)
      started.at[j] = started.at[j - 1];
    started.at[j] = held;
  }
  ft_append_text(out, "],\"started\":");
  write_numbers(&started, out);
  free(started.at);
  /* batInd: the open window tasks' frames not written (or to rescan) */
  numbers left = {NULL, 0};
  bool queued = false;
  room = 0;
  EACH(task, page.tasks) room += count_of(get(task, "frames"));
  EACH(task, page.tasks) {
    if(truthy(get(task, "closed")) || is(get(task, "kind"), "preview"))
      continue;
    if(is(get(task, "state"), "queued")) queued = true;
    EACH(m, get(task, "frames")) {
      if(is_number(m) &&
         (!has(page.landed, m->number) || has(page.rescan, m->number)) &&
         !numbers_add(&left, m->number, room)) {
        return -1;
      }
    }
  }
  ft_append_text(out, ",\"bat\":\"");
  if(left.count > 0) {
    ft_append_format(out, "Scanning \xc2\xb7 %lu frame%s left",
                     (unsigned long)left.count, left.count > 1 ? "s" : "");
  }
  free(left.at);
  ft_append_format(out, "\",\"clear\":%s,\"decide\":{",
                   queued ? "true" : "false");
  size_t index = 0;
  EACH(f, page.frames) {
    if(f != page.frames->first) ft_append_text(out, ",");
    ft_append_text(out, "\"");
    write_number_text(f->number, out);
    ft_append_text(out, "\":{\"next\":");
    /* the frames after it, then those before it */
    const qx_json* next = NULL;
    for(size_t pass = 0; pass < 2 && next == NULL; pass++) {
      size_t at = 0;
      EACH(g, page.frames) {
        bool in = pass == 0 ? at > index : at < index;
        at++;
        if(in && strcmp(state_of(&page, g->number), "pending") == 0) {
          next = g;
          break;
        }
      }
    }
    if(next != NULL) {
      write_number(next->number, out);
    } else {
      ft_append_text(out, "null");
    }
    static const char* const DECISIONS[] = {"confirmed", "skipped", "pending"};
    for(size_t d = 0; d < 3; d++) {
      ft_append_format(out, ",\"%s\":", DECISIONS[d]);
      write_decision(&page, f->number, DECISIONS[d], out);
    }
    ft_append_text(out, "}");
    index++;
  }
  ft_append_text(out, "}}");
  return 0;
}

/* one task of the page's map as step sees it */
typedef struct task {
  double id;
  const qx_json* kind;
  const qx_json* state;
  bool closed;
  bool ending;
  /* j.wait truthy, and its first value (NULL: undefined) */
  bool waits;
  const qx_json* wait_crops;
  bool body;
} task;

static task* find_task(task* tasks, size_t count, double id) {
  for(size_t i = 0; i < count; i++)
    if(tasks[i].id == id) return &tasks[i];
  return NULL;
}

/* key's place in an object: a comma before all but the first */
static void put_key(const char* key, bool* first, ft_text_buffer* out) {
  if(!*first) ft_append_text(out, ",");
  *first = false;
  qx_json_write_string(key, out);
  ft_append_text(out, ":");
}

/* key: value as a member, or key into undefined (an absent value) */
static void write_member(const char* key, const qx_json* value, bool* first,
                         ft_text_buffer* out, ft_text_buffer* undefined) {
  if(value == NULL) {
    ft_append_format(undefined, ",[\"%s\"]", key);
    return;
  }
  put_key(key, first, out);
  qx_json_write(value, out);
}

/* value, or [] when it is falsy (kept's value || []) */
static void write_or_none(const qx_json* value, ft_text_buffer* out) {
  if(truthy(value)) {
    qx_json_write(value, out);
  } else {
    ft_append_text(out, "[]");
  }
}

/* undefined's paths (each written with a comma before it) as a list */
static void write_paths(const char* undefined, ft_text_buffer* out) {
  ft_append_format(out, "[%s]", undefined[0] == ',' ? undefined + 1 : "");
}

/* an action on a task: ["what",id] */
static void write_act(const char* what, double id, ft_text_buffer* out) {
  ft_append_format(out, ",[\"%s\",", what);
  write_number(id, out);
  ft_append_text(out, "]");
}

/* x is not of the snapshot when no task in it has its id */
static bool in_snapshot(const qx_json* snapshot, double id) {
  EACH(x, snapshot) {
    const qx_json* x_id = get(x, "id");
    if(is_number(x_id) && x_id->number == id) return true;
  }
  return false;
}

/* the task built from what this tab kept for it (kept(), or null):
 * ["new", task, undefined keys] */
static int write_new(const qx_json* x, const qx_json* kept, bool unseen_end,
                     ft_text_buffer* out) {
  char undefined_text[160];
  ft_text_buffer undefined = {undefined_text, sizeof undefined_text, 0};
  undefined_text[0] = 0;
  const qx_json* k = kept != NULL && kept->type == QX_JSON_OBJECT ? kept : NULL;
  bool first = true;
  ft_append_text(out, ",[\"new\",{");
  write_member("id", get(x, "id"), &first, out, &undefined);
  write_member("kind", get(x, "kind"), &first, out, &undefined);
  put_key("op", &first, out);
  ft_append_text(out,
                 is(get(x, "kind"), "preview") ? "\"preview\"" : "\"scan\"");
  write_member("name", get(x, "name"), &first, out, &undefined);
  write_member("state", get(x, "state"), &first, out, &undefined);
  write_member("srv", get(x, "state"), &first, out, &undefined);
  write_member("frames", get(x, "frames"), &first, out, &undefined);
  write_member("body", get(k, "body"), &first, out, &undefined);
  write_member("keys", get(k, "keys"), &first, out, &undefined);
  put_key("sharp", &first, out);
  write_or_none(get(k, "sharp"), out);
  put_key("more", &first, out);
  write_or_none(get(k, "more"), out);
  write_member("wait", get(k, "wait"), &first, out, &undefined);
  const qx_json* fm = get(k, "fm");
  if(fm != NULL && fm->type == QX_JSON_OBJECT) {
    EACH(m, fm) {
      put_key(m->key, &first, out);
      qx_json_write(m, out);
    }
  }
  if(unseen_end) {
    put_key("closed", &first, out);
    ft_append_text(out, "1,\"seenEnded\":1");
  }
  ft_append_text(out, "},");
  write_paths(undefined_text, out);
  ft_append_text(out, "]");
  return undefined.length < sizeof undefined_text ? 0 : -1;
}

/* step: {q: the snapshot, last: {boot, rev} (lastQ's), live: [ids],
 * strip (cur), review (the review screen up), control (ctl()), reviewed,
 * full, preview_live (sv.live), took_over: [ids], landed, dec, tasks:
 * [{id, kind, state, closed, ending, wait: null (none) | [] (its first
 * undefined) | [first], body: bool}], kept: [per q.tasks: kept() or
 * null], now} -> {do: [[what, ...]]}, done in order:
 * ["newRun"], ["seen", live ids], ["warn"], ["viewer"],
 * ["new", task, undefined paths], ["fail", n],
 * ["set", id, fields, undefined paths], ["keep" | "pull" | "follow" |
 * "answer" | "done" | "drop", id], ["show"], ["start"] */
static int call_step(const qx_json* in, ft_text_buffer* out) {
  const qx_json* q = get(in, "q");
  const qx_json* last = get(in, "last");
  const qx_json* snapshot = get(q, "tasks");
  const qx_json* rev = get(q, "rev");
  const qx_json* last_rev = get(last, "rev");
  ft_append_text(out, "{\"do\":[");
  /* a snapshot older than the one handled: its states gone by */
  if(same(get(q, "boot"), get(last, "boot")) &&
     is_number(rev) &&
     is_number(last_rev) &&
     rev->number < last_rev->number) {
    ft_append_text(out, "]}");
    return 0;
  }
  facts page;
  facts_read(in, &page);
  size_t room = count_of(page.tasks) + count_of(snapshot);
  task* tasks = calloc(room + 1, sizeof *tasks);
  if(tasks == NULL) return -1;
  size_t count = 0;
  const qx_json* live = get(in, "live");
  bool new_run =
    get(last, "boot") != NULL && !same(get(q, "boot"), get(last, "boot"));
  if(new_run) {
    ft_append_text(out, "[\"newRun\"],");
    live = NULL;
  } else {
    EACH(j, page.tasks) {
      const qx_json* wait = get(j, "wait");
      tasks[count++] = (task){
        .id = is_number(get(j, "id")) ? get(j, "id")->number : NAN,
        .kind = get(j, "kind"),
        .state = get(j, "state"),
        .closed = truthy(get(j, "closed")),
        .ending = truthy(get(j, "ending")),
        .waits = wait != NULL && wait->type == QX_JSON_ARRAY,
        .wait_crops = wait != NULL ? wait->first : NULL,
        .body = truthy(get(j, "body")),
      };
    }
  }
  double top = 0;
  bool freed = false;
  ft_append_text(out, "[\"seen\",[");
  bool first = true;
  EACH(x, snapshot) {
    const qx_json* id = get(x, "id");
    if(is_number(id) && id->number > top) top = id->number;
    if(!ended(get(x, "state")) && id != NULL) {
      if(!first) ft_append_text(out, ",");
      qx_json_write(id, out);
      first = false;
    }
  }
  ft_append_text(out, "]],[\"warn\"]");
  EACH(id, live) {
    bool open = false;
    EACH(x, snapshot) {
      open = open || (!ended(get(x, "state")) && same(get(x, "id"), id));
    }
    freed = freed || !open;
  }
  const qx_json* strip = get(in, "strip");
  int rc = 0;
  if(!truthy(strip) || !truthy(get(in, "review"))) goto end;
  if(!truthy(get(in, "control"))) {
    ft_append_text(out, ",[\"viewer\"]");
    goto end;
  }
  if(!same(get(in, "reviewed"), strip)) goto end;
  const qx_json* kept = first_of(get(in, "kept"));
  const qx_json* took_over = get(in, "took_over");
  bool preview_live = truthy(get(in, "preview_live"));
  const qx_json* now = get(in, "now");
  for(const qx_json* x = snapshot ? snapshot->first : NULL; x != NULL;
      x = x->next, kept = kept ? kept->next : NULL) {
    if(!same(get(x, "strip"), strip)) continue;
    const qx_json* state = get(x, "state");
    const qx_json* crops = get(x, "crops");
    double id = is_number(get(x, "id")) ? get(x, "id")->number : NAN;
    task* j = find_task(tasks, count, id);
    if(j == NULL) {
      const qx_json* k =
        kept != NULL && kept->type == QX_JSON_OBJECT ? kept : NULL;
      const qx_json* wait = get(k, "wait");
      bool unseen_end =
        ended(state) && !(is(get(x, "kind"), "preview") && preview_live);
      j = &tasks[count++];
      *j = (task){
        .id = id,
        .kind = get(x, "kind"),
        .state = state,
        .closed = unseen_end,
        .waits = truthy(wait),
        .wait_crops =
          wait != NULL && wait->type == QX_JSON_ARRAY ? wait->first : NULL,
        .body = truthy(get(k, "body")),
      };
      if(write_new(x, kept, unseen_end, out) != 0) {
        rc = -1;
        goto end;
      }
      if(unseen_end) {
        /* ended before this page saw it: its frames not landed to retry */
        if(!is(state, "done")) {
          EACH(n, get(x, "frames")) {
            if(is_number(n) &&
               !has(page.landed, n->number) &&
               is(decision(&page, n->number), "confirmed")) {
              ft_append_text(out, ",[\"fail\",");
              write_number(n->number, out);
              ft_append_text(out, "]");
            }
          }
        }
        continue;
      }
    }
    char undefined_text[80];
    ft_text_buffer undefined = {undefined_text, sizeof undefined_text, 0};
    undefined_text[0] = 0;
    bool none = true;
    ft_append_text(out, ",[\"set\",");
    write_number(id, out);
    ft_append_text(out, ",{");
    write_member("srv", state, &none, out, &undefined);
    write_member("reason", get(x, "reason"), &none, out, &undefined);
    write_member("crops", crops, &none, out, &undefined);
    /* the wait stamped when first seen waiting for these crops */
    bool stamp =
      is(state, "waiting") && (!j->waits || !same(j->wait_crops, crops));
    if(stamp) {
      put_key("wait", &none, out);
      ft_append_text(out, "[");
      if(crops != NULL) {
        qx_json_write(crops, out);
      } else {
        ft_append_text(out, "null");
        ft_append_text(&undefined, ",[\"wait\",0]");
      }
      ft_append_text(out, ",");
      qx_json_write(now, out);
      ft_append_text(out, "]");
      j->waits = true;
      j->wait_crops = crops;
    }
    /* the preview stays running here until its last line is fed */
    if(!is(j->kind, "preview") || !ended(state)) {
      write_member("state", state, &none, out, &undefined);
      j->state = state;
    }
    ft_append_text(out, "},");
    write_paths(undefined_text, out);
    ft_append_text(out, "]");
    if(stamp && j->body) write_act("keep", id, out);
    bool taken = has(took_over, id);
    if(!is(state, "queued") && !taken) write_act("pull", id, out);
    if((says(state, "running") || says(state, "waiting")) && !j->closed)
      write_act("follow", id, out);
    if(is(state, "waiting") && !taken) write_act("answer", id, out);
    if(ended(state) && !j->closed && !j->ending) {
      j->ending = true;
      ft_append_text(out, ",[\"set\",");
      write_number(id, out);
      ft_append_text(out, ",{\"ending\":1},[]]");
      write_act("done", id, out);
    }
  }
  /* queued tasks gone from the box (dropped elsewhere); a snapshot older
   * than a task just posted does not list it yet */
  for(size_t i = 0; i < count; i++) {
    if(is(tasks[i].state, "queued") &&
       tasks[i].id < top &&
       !in_snapshot(snapshot, tasks[i].id)) {
      write_act("drop", tasks[i].id, out);
    }
  }
  ft_append_text(out, ",[\"show\"]");
  if(truthy(get(in, "full")) && freed) ft_append_text(out, ",[\"start\"]");
end:
  free(tasks);
  ft_append_text(out, "]}");
  return rc;
}

/* the ledger records awaySay says, NULL after the last */
static void write_away(ft_text_buffer* out, const void* what) {
  const qx_json* const* said = what;
  ft_append_text(out, "while away: ");
  for(size_t i = 0; said[i] != NULL; i++) {
    const qx_json* r = said[i];
    if(i > 0) ft_append_text(out, ", ");
    ft_append_text(out, "frame ");
    write_js_text(get(r, "frame"), out);
    ft_append_text(out, " ");
    write_js_text(get(r, "result"), out);
    if(truthy(get(r, "reason"))) {
      ft_append_text(out, " (");
      write_js_text(get(r, "reason"), out);
      ft_append_text(out, ")");
    }
  }
}

/* the open task of lastQ's run whose id's low 16 bits are r's id */
static const qx_json* task_of_record(const facts* page, const qx_json* r) {
  const qx_json* r_id = get(r, "id");
  EACH(t, page->tasks) {
    const qx_json* id = get(t, "id");
    if(is_number(id) &&
       is_number(r_id) &&
       (double)(to_int32(id->number) & 0xffff) == r_id->number) {
      return t;
    }
  }
  return NULL;
}

/* recover: the facts and {strip, q: the box's snapshot (its tasks), ring:
 * this scan's ledger records, keys: their taskKeys, said: [taskKeys said
 * before], boot (lastQ's), writing: [[n being written]], led_failed: [n]}
 * -> {said: [ring index said now], text: what awaySay says ("": nothing),
 * left: [n] (recoverQueue's)} */
static int call_recover(const qx_json* in, ft_text_buffer* out) {
  facts page;
  facts_read(in, &page);
  const qx_json* ring = get(in, "ring");
  size_t ring_count = count_of(ring);
  const qx_json** said = calloc(ring_count + 1, sizeof *said);
  const qx_json** said_keys = calloc(ring_count + 1, sizeof *said_keys);
  if(said == NULL || said_keys == NULL) {
    free(said);
    free(said_keys);
    return -1;
  }
  /* awaySay: share windows whose frame is not written, of tasks this page
   * did not follow to their end, once per task */
  ft_append_text(out, "{\"said\":[");
  size_t said_count = 0;
  const qx_json* key = first_of(get(in, "keys"));
  size_t index = 0;
  EACH(r, ring) {
    const qx_json* j =
      same(get(r, "boot"), get(in, "boot")) ? task_of_record(&page, r) : NULL;
    const qx_json* frame = get(r, "frame");
    bool skip = !is(get(r, "kind"), "share") ||
                (is_number(frame) && has(page.landed, frame->number)) ||
                (j != NULL && !truthy(get(j, "seenEnded")));
    EACH(k, get(in, "said")) skip = skip || same(k, key);
    for(size_t i = 0; i < said_count; i++)
      skip = skip || same(said_keys[i], key);
    if(!skip) {
      if(said_count > 0) ft_append_text(out, ",");
      ft_append_format(out, "%lu", (unsigned long)index);
      said_keys[said_count] = key;
      said[said_count++] = r;
    }
    index++;
    key = key != NULL ? key->next : NULL;
  }
  free(said_keys);
  ft_append_text(out, "],\"text\":");
  int rc = 0;
  if(said_count > 0) {
    rc = write_said(out, write_away, said);
  } else {
    ft_append_text(out, "\"\"");
  }
  free(said);
  /* the tasks the box still works on, of this strip and not ended in the
   * ledger, and the frames being written: busy */
  const qx_json* q = get(in, "q");
  ft_append_text(out, ",\"left\":[");
  bool first = true;
  EACH(f, page.frames) {
    double n = f->number;
    bool busy = false;
    EACH(x, get(q, "tasks")) {
      if(!same(get(x, "strip"), get(in, "strip")) ||
         ended(get(x, "state")) ||
         !has(get(x, "frames"), n)) {
        continue;
      }
      const qx_json* x_id = get(x, "id");
      bool over = false;
      EACH(r, ring) {
        over = over || (same(get(r, "boot"), get(q, "boot")) &&
                        is_number(x_id) &&
                        is_number(get(r, "id")) &&
                        get(r, "id")->number ==
                          (double)(to_int32(x_id->number) & 0xffff));
      }
      busy = busy || !over;
    }
    EACH(w, get(in, "writing")) busy = busy || has(w, n);
    if(is(decision(&page, n), "confirmed") &&
       !has(page.landed, n) &&
       job_of(&page, n) == NULL &&
       !busy &&
       !has(get(in, "led_failed"), n)) {
      if(!first) ft_append_text(out, ",");
      write_number(n, out);
      first = false;
    }
  }
  ft_append_text(out, "]}");
  return rc;
}

uint32_t qx_queue_hash_label(const char* label, size_t length) {
  uint32_t hash = FNV_OFFSET_BASIS;
  for(size_t i = 0; i < length; i++) {
    /* safe: the byte's value, 0..255 */
    hash ^= (uint32_t)(unsigned char)label[i];
    /* unsigned: the product wraps at 2^32, as FNV wants */
    hash *= FNV_PRIME;
  }
  return hash;
}

/* ledger: {label, ledger: Sancho's ledger (an array, else none)} -> [the
 * indexes of this scan's records, oldest first] */
static int call_ledger(const qx_json* in, ft_text_buffer* out, ft_err* error) {
  const qx_json* label = get(in, "label");
  const qx_json* ledger = get(in, "ledger");
  ft_append_text(out, "[");
  if(ledger == NULL ||
     ledger->type != QX_JSON_ARRAY ||
     label == NULL ||
     label->type != QX_JSON_STRING) {
    ft_append_text(out, "]");
    return 0;
  }
  uint32_t hash = qx_queue_hash_label(label->string, label->string_length);
  size_t index = 0;
  bool first = true;
  EACH(r, ledger) {
    if(r->type == QX_JSON_NULL)
      return ft_fail(error, "Cannot read properties of null (reading 'scan')");
    const qx_json* scan = get(r, "scan");
    if(is_number(scan) && scan->number == (double)hash) {
      if(!first) ft_append_text(out, ",");
      ft_append_format(out, "%lu", (unsigned long)index);
      first = false;
    }
    index++;
  }
  ft_append_text(out, "]");
  return 0;
}

static bool is_digit(char c) { return c >= '0' && c <= '9'; }

/* a window task's name (review.js WIN): w<nn>(.<nn>)*_h<8 hex>(_g<k>)?;
 * its frames' digits end at *frames_end */
static bool is_window_name(const qx_json* name, size_t* frames_end) {
  if(name == NULL || name->type != QX_JSON_STRING) return false;
  const char* at = name->string;
  const char* end = at + name->string_length;
  if(at == end || *at++ != 'w') return false;
  for(;;) {
    if(end - at < 2 || !is_digit(at[0]) || !is_digit(at[1])) return false;
    at += 2;
    if(at == end || *at != '.') break;
    at++;
  }
  *frames_end = (size_t)(at - name->string);
  if(end - at < 10 || at[0] != '_' || at[1] != 'h') return false;
  at += 2;
  for(int i = 0; i < 8; i++, at++) {
    if(!is_digit(*at) && !(*at >= 'a' && *at <= 'f')) return false;
  }
  if(at == end) return true;
  if(end - at < 3 || at[0] != '_' || at[1] != 'g') return false;
  for(at += 2; at < end; at++)
    if(!is_digit(*at)) return false;
  return true;
}

/* a whole's rank in winFiles: of this run above any of an earlier one */
static double rank_of(const qx_json* whole, const qx_json* boot) {
  const qx_json* task_id = whole->first->next;
  return (same(task_id->next, boot) ? THIS_RUN_RANK : 0) + task_id->number;
}

/* winFiles: {wholes: [[name, task id, boot]], boot: lastQ's} -> [the
 * wholes' indexes kept: a name's last task, by rank] */
static int call_win_files(const qx_json* in, ft_text_buffer* out) {
  const qx_json* wholes = get(in, "wholes");
  const qx_json* boot = get(in, "boot");
  size_t count = count_of(wholes);
  const qx_json** kept = calloc(count + 1, sizeof *kept);
  size_t* index = calloc(count + 1, sizeof *index);
  if(kept == NULL || index == NULL) {
    free(kept);
    free(index);
    return -1;
  }
  size_t kept_count = 0;
  size_t at = 0;
  EACH(w, wholes) {
    size_t frames_end = 0;
    if(count_of(w) == 3 && is_window_name(w->first, &frames_end)) {
      size_t slot = 0;
      while(slot < kept_count && !same(kept[slot]->first, w->first)) slot++;
      if(slot == kept_count) kept_count++;
      if(!(kept[slot] != NULL &&
           rank_of(kept[slot], boot) > rank_of(w, boot))) {
        kept[slot] = w;
        index[slot] = at;
      }
    }
    at++;
  }
  /* by rank, stably */
  for(size_t i = 1; i < kept_count; i++) {
    const qx_json* held = kept[i];
    size_t held_index = index[i];
    size_t j = i;
    for(; j > 0 && rank_of(kept[j - 1], boot) > rank_of(held, boot); j--) {
      kept[j] = kept[j - 1];
      index[j] = index[j - 1];
    }
    kept[j] = held;
    index[j] = held_index;
  }
  ft_append_text(out, "[");
  for(size_t i = 0; i < kept_count; i++)
    ft_append_format(out, "%s%lu", i > 0 ? "," : "", (unsigned long)index[i]);
  ft_append_text(out, "]");
  free(kept);
  free(index);
  return 0;
}

/* digits from at to end as a number */
static double digits_value(const char* at, const char* end) {
  double value = 0;
  for(; at < end; at++) value = value * 10 + (*at - '0');
  return value;
}

/* a spool's name (stream.js SPOOL_NAME): <name>@<boot>.<id>.rec, the name
 * without line ends -> its length, boot and id; false when it is not */
static bool spool_name(const qx_json* file, size_t* name_length, double* boot,
                       double* id) {
  if(file == NULL || file->type != QX_JSON_STRING) return false;
  const char* text = file->string;
  const char* end = text + file->string_length;
  const char* at_sign = NULL;
  for(const char* c = text; c < end; c++)
    if(*c == '@') at_sign = c;
  if(at_sign == NULL) return false;
  for(const char* c = text; c < at_sign; c++) {
    if(*c == '\n' ||
       *c == '\r' ||
       (at_sign - c >= 3 &&
        (unsigned char)c[0] == 0xe2 &&
        (unsigned char)c[1] == 0x80 &&
        ((unsigned char)c[2] == 0xa8 || (unsigned char)c[2] == 0xa9))) {
      return false;
    }
  }
  const char* c = at_sign + 1;
  const char* boot_start = c;
  while(c < end && is_digit(*c)) c++;
  if(c == boot_start || c == end || *c != '.') return false;
  *boot = digits_value(boot_start, c);
  const char* id_start = ++c;
  while(c < end && is_digit(*c)) c++;
  if(c == id_start || end - c != 4 || memcmp(c, ".rec", 4) != 0) return false;
  *id = digits_value(id_start, c);
  *name_length = (size_t)(at_sign - text);
  return true;
}

/* a string value is these bytes */
static bool is_bytes(const qx_json* value, const char* text, size_t length) {
  return value != NULL &&
         value->type == QX_JSON_STRING &&
         value->string_length == length &&
         memcmp(value->string, text, length) == 0;
}

/* name (length bytes) into list (an output of names, each once) */
static void add_name(const char* name, size_t length, const char** names,
                     size_t* lengths, size_t* count) {
  for(size_t i = 0; i < *count; i++)
    if(lengths[i] == length && memcmp(names[i], name, length) == 0) return;
  names[*count] = name;
  lengths[(*count)++] = length;
}

static void write_names(const char* key, const char** names,
                        const size_t* lengths, size_t count,
                        ft_text_buffer* out) {
  ft_append_format(out, "\"%s\":[", key);
  for(size_t i = 0; i < count; i++) {
    char* name = malloc(lengths[i] + 1);
    if(name == NULL) return;
    memcpy(name, names[i], lengths[i]);
    name[lengths[i]] = 0;
    if(i > 0) ft_append_text(out, ",");
    qx_json_write_string(name, out);
    free(name);
  }
  ft_append_text(out, "]");
}

/* spoolSweep: {names: the strip's spool files (decoded), boot: lastQ's,
 * tasks: lastQ's [[id, state]], wholes: winFiles', landed} -> {have:
 * [names kept], gone: [names to remove]}: kept, a task the box still
 * works on, or a scanned window with a frame not written */
static int call_spool_sweep(const qx_json* in, ft_text_buffer* out) {
  const qx_json* files = get(in, "names");
  const qx_json* landed = get(in, "landed");
  size_t count = count_of(files);
  const char** have = calloc(2 * count + 1, sizeof *have);
  size_t* have_lengths = calloc(2 * count + 1, sizeof *have_lengths);
  if(have == NULL || have_lengths == NULL) {
    free(have);
    free(have_lengths);
    return -1;
  }
  const char** gone = have + count;
  size_t* gone_lengths = have_lengths + count;
  size_t have_count = 0;
  size_t gone_count = 0;
  EACH(file, files) {
    size_t length = 0;
    double boot = 0;
    double id = 0;
    if(!spool_name(file, &length, &boot, &id)) continue;
    const char* name = file->string;
    /* the preview's spool stays */
    if(length == 5 && memcmp(name, "strip", 5) == 0) continue;
    bool keep = false;
    const qx_json* last_boot = get(in, "boot");
    if(is_number(last_boot) && last_boot->number == boot) {
      EACH(t, get(in, "tasks")) {
        if(count_of(t) == 2 && is_number(t->first) && t->first->number == id) {
          keep = !ended(t->first->next);
          break;
        }
      }
    }
    EACH(w, get(in, "wholes")) {
      if(keep ||
         count_of(w) != 3 ||
         !is_bytes(w->first, name, length) ||
         !is_number(w->first->next) ||
         w->first->next->number != id ||
         !is_number(w->last) ||
         w->last->number != boot) {
        continue;
      }
      size_t frames_end = 0;
      if(!is_window_name(w->first, &frames_end)) break;
      for(size_t at = 1; at + 2 <= frames_end && !keep; at += 3)
        keep = !has(landed, digits_value(name + at, name + at + 2));
      break;
    }
    if(keep) {
      add_name(name, length, have, have_lengths, &have_count);
    } else {
      add_name(name, length, gone, gone_lengths, &gone_count);
    }
  }
  ft_append_text(out, "{");
  write_names("have", have, have_lengths, have_count, out);
  ft_append_text(out, ",");
  write_names("gone", gone, gone_lengths, gone_count, out);
  ft_append_text(out, "}");
  free(have);
  free(have_lengths);
  return 0;
}

/* undoTrim: {up: [the undo entries' job text lengths], re: [the redo
 * entries']} -> {up, re: how many go from each stack's bottom} */
static int call_undo_trim(const qx_json* in, ft_text_buffer* out) {
  const qx_json* up = first_of(get(in, "up"));
  const qx_json* re = first_of(get(in, "re"));
  size_t count = count_of(get(in, "up")) + count_of(get(in, "re"));
  double bytes = 0;
  EACH(m, get(in, "up")) bytes += m->number + UNDO_ENTRY_BYTES;
  EACH(m, get(in, "re")) bytes += m->number + UNDO_ENTRY_BYTES;
  size_t up_gone = 0;
  size_t re_gone = 0;
  while(count > QX_QUEUE_UNDO_MAX ||
        (bytes > QX_QUEUE_UNDO_BYTES && count > 1)) {
    const qx_json** stack = up != NULL ? &up : &re;
    bytes -= (*stack)->number + UNDO_ENTRY_BYTES;
    *stack = (*stack)->next;
    if(stack == &up) {
      up_gone++;
    } else {
      re_gone++;
    }
    count--;
  }
  ft_append_format(out, "{\"up\":%lu,\"re\":%lu}", (unsigned long)up_gone,
                   (unsigned long)re_gone);
  return 0;
}

/* undoRefusal: the facts and {changed: [n the step changes], before: [n
 * started when the entry was pushed], dir: -1 undo, 1 redo} -> {text:
 * the refusal, "" when the step may go} */
static int call_undo_refusal(const qx_json* in, ft_text_buffer* out) {
  facts page;
  facts_read(in, &page);
  const qx_json* dir = get(in, "dir");
  ft_append_text(out, "{\"text\":\"");
  EACH(m, get(in, "changed")) {
    double n = m->number;
    if(number_started(&page, n) &&
       !has(get(in, "before"), n) &&
       !has(page.rescan, n)) {
      write_frame(n, out);
      ft_append_format(out, " is %s since: %s would change it",
                       has(page.landed, n) ? "done" : "queued",
                       is_number(dir) && dir->number < 0 ? "undo" : "redo");
      break;
    }
  }
  ft_append_text(out, "\"}");
  return 0;
}

/* nearest: {frames: [[x, w]], f: [x, w]} -> the index of the frame whose
 * middle along is nearest f's (the first of equals) */
static int call_nearest(const qx_json* in, ft_text_buffer* out, ft_err* error) {
  const qx_json* f = get(in, "f");
  const qx_json* frames = get(in, "frames");
  if(count_of(frames) == 0 || count_of(f) != 2)
    return ft_fail(error, "Reduce of empty array with no initial value");
  double f_x = f->first->number;
  double f_w = f->last->number;
  const qx_json* best = frames->first;
  size_t best_index = 0;
  size_t index = 0;
  EACH(o, frames) {
    double o_x = o->first->number;
    double o_w = o->last->number;
    double b_x = best->first->number;
    double b_w = best->last->number;
    if(index > 0 && fabs(o_x + o_w / 2 - f_x - f_w / 2) <
                      fabs(b_x + b_w / 2 - f_x - f_w / 2)) {
      best = o;
      best_index = index;
    }
    index++;
  }
  ft_append_format(out, "%lu", (unsigned long)best_index);
  return 0;
}

/* the calls by name */
typedef enum call_kind {
  CALL_TABLE,
  CALL_STEP,
  CALL_RECOVER,
  CALL_LEDGER,
  CALL_WIN_FILES,
  CALL_SPOOL_SWEEP,
  CALL_UNDO_TRIM,
  CALL_UNDO_REFUSAL,
  CALL_NEAREST,
  CALL_COUNT
} call_kind;

static const char* const CALL_NAMES[CALL_COUNT] = {
  "table",      "step",     "recover",     "ledger",  "winFiles",
  "spoolSweep", "undoTrim", "undoRefusal", "nearest",
};

static int call_run(call_kind kind, const qx_json* in, ft_text_buffer* out,
                    ft_err* error) {
  switch(kind) {
    case CALL_TABLE:
      return call_table(in, out);
    case CALL_STEP:
      return call_step(in, out);
    case CALL_RECOVER:
      return call_recover(in, out);
    case CALL_LEDGER:
      return call_ledger(in, out, error);
    case CALL_WIN_FILES:
      return call_win_files(in, out);
    case CALL_SPOOL_SWEEP:
      return call_spool_sweep(in, out);
    case CALL_UNDO_TRIM:
      return call_undo_trim(in, out);
    case CALL_UNDO_REFUSAL:
      return call_undo_refusal(in, out);
    case CALL_NEAREST:
      return call_nearest(in, out, error);
    case CALL_COUNT:
      break;
  }
  return -1;
}

char* qx_queue(const char* call, const char* text, size_t length,
               ft_err* error) {
  if(error != NULL) error->message[0] = 0;
  size_t kind = 0;
  while(kind < CALL_COUNT && strcmp(CALL_NAMES[kind], call) != 0) kind++;
  if(kind == CALL_COUNT) {
    ft_fail(error, "no queue call %s", call);
    return NULL;
  }
  qx_json* in = qx_json_parse(text, length, error);
  if(in == NULL) return NULL;
  /* written twice: counted, then into the text */
  ft_text_buffer count = {NULL, 0, 0};
  char* said = NULL;
  int rc = call_run((call_kind)kind, in, &count, error);
  if(rc == 0) said = malloc(count.length + 1);
  if(said != NULL) {
    ft_text_buffer fill = {said, count.length + 1, 0};
    rc = call_run((call_kind)kind, in, &fill, error);
    if(rc != 0 || fill.length != count.length) {
      free(said);
      said = NULL;
    }
  }
  if(said == NULL && error != NULL && error->message[0] == 0)
    ft_fail(error, "out of memory");
  qx_json_free(in);
  return said;
}
