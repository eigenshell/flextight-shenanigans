/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qx_queue.h"

#include <math.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include "ft_label.h"
#include "ft_text.h"
#include "qx_frame_label.h"
#include "qx_json.h"
#include "qx_text.h"
#include "qx_window.h"

#define THIS_RUN_RANK_ABOVE_ANY_TASK_ID 4294967296.0
#define UNDO_ENTRY_BYTES_BESIDE_JOB_TEXT 48

#define FOR_EACH_MEMBER(m, list)                                           \
  for(const qx_json* m = (list) != NULL ? (list)->first : NULL; m != NULL; \
      m = m->next)

typedef struct page_facts {
  const qx_json* frame_numbers_in_strip_order;
  const qx_json* decision_by_frame;
  const qx_json* written_frames;
  const qx_json* rescan_frames;
  const qx_json* scanning_frames;
  const qx_json* retry_frames;
  const qx_json* record_frames;
  const qx_json* task_map;
  const qx_json* labels_by_n;
} page_facts;

static const qx_json* get(const qx_json* object, const char* key) {
  return qx_json_get(object, key);
}

static bool is(const qx_json* value, const char* text) {
  return qx_json_string_is(value, text);
}

static bool is_number(const qx_json* value) {
  return value != NULL && value->type == QX_JSON_NUMBER;
}

static double number_or_nan(const qx_json* value) {
  return is_number(value) ? value->number : NAN;
}

static bool is_js_strictly_equal(const qx_json* a, const qx_json* b) {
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

static bool js_includes_number(const qx_json* list, double number) {
  FOR_EACH_MEMBER(m, list) {
    if(is_number(m) &&
       (m->number == number || (isnan(m->number) && isnan(number)))) {
      return true;
    }
  }
  return false;
}

static void write_js_string_of(const qx_json* value_or_undefined,
                               ft_text_buffer* out) {
  const qx_json* value = value_or_undefined;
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
      qx_json_write_js_number(value->number, out);
      break;
    case QX_JSON_STRING:
      ft_append_text(out, value->string);
      break;
    case QX_JSON_ARRAY:
      FOR_EACH_MEMBER(m, value) {
        if(m != value->first) ft_append_text(out, ",");
        if(m->type != QX_JSON_NULL) write_js_string_of(m, out);
      }
      break;
    case QX_JSON_OBJECT:
      ft_append_text(out, "[object Object]");
      break;
  }
}

static const qx_json* decision_of_frame(const page_facts* page, double number) {
  char key[40];
  ft_text_buffer buffer = {key, sizeof key, 0};
  qx_json_write_js_number(number, &buffer);
  return get(page->decision_by_frame, key);
}

static bool ended(const qx_json* state) {
  return is(state, "done") || is(state, "failed") || is(state, "stopped");
}

static bool state_contains_word(const qx_json* state, const char* word) {
  return state != NULL &&
         state->type == QX_JSON_STRING &&
         strstr(state->string, word) != NULL;
}

static const qx_json* first_open_window_task_of_frame(const page_facts* page,
                                                      double number) {
  FOR_EACH_MEMBER(task, page->task_map) {
    if(!qx_json_is_js_truthy(get(task, "closed")) &&
       !is(get(task, "kind"), "preview") &&
       js_includes_number(get(task, "frames"), number)) {
      return task;
    }
  }
  return NULL;
}

static const char* shown_state_of_frame(const page_facts* page, double number) {
  if(js_includes_number(page->scanning_frames, number)) return "scanning";
  if(js_includes_number(page->written_frames, number) &&
     !js_includes_number(page->rescan_frames, number))
    return "done";
  if(first_open_window_task_of_frame(page, number) != NULL) return "queued";
  const qx_json* said = decision_of_frame(page, number);
  if(js_includes_number(page->retry_frames, number) && is(said, "confirmed"))
    return "retry";
  if(said != NULL && said->type == QX_JSON_STRING && said->string_length > 0)
    return said->string;
  return "pending";
}

static bool is_started_state(const char* state) {
  return strstr(state, "queued") != NULL ||
         strstr(state, "scanning") != NULL ||
         strstr(state, "done") != NULL;
}

static bool is_frame_started(const page_facts* page, double number) {
  return js_includes_number(page->scanning_frames, number) ||
         js_includes_number(page->written_frames, number) ||
         first_open_window_task_of_frame(page, number) != NULL;
}

static void facts_read(const qx_json* in, page_facts* page) {
  page->frame_numbers_in_strip_order = get(in, "frames");
  page->decision_by_frame = get(in, "dec");
  page->written_frames = get(in, "landed");
  page->rescan_frames = get(in, "rescan");
  page->scanning_frames = get(in, "scanning");
  page->retry_frames = get(in, "failed");
  page->record_frames = get(in, "record");
  page->task_map = get(in, "tasks");
  page->labels_by_n = get(in, "labels");
}

typedef struct unique_numbers {
  double* at;
  size_t count;
  size_t capacity;
} unique_numbers;

static bool numbers_add(unique_numbers* set, double number) {
  for(size_t i = 0; i < set->count; i++)
    if(set->at[i] == number) return true;
  if(set->count == set->capacity) return false;
  if(set->at == NULL) set->at = malloc(set->capacity * sizeof *set->at);
  if(set->at == NULL) return false;
  set->at[set->count++] = number;
  return true;
}

static void write_numbers(const unique_numbers* set, ft_text_buffer* out) {
  ft_append_text(out, "[");
  for(size_t i = 0; i < set->count; i++) {
    if(i > 0) ft_append_text(out, ",");
    qx_json_write_number(set->at[i], out);
  }
  ft_append_text(out, "]");
}

static const qx_json* first_of(const qx_json* list) {
  return list != NULL ? list->first : NULL;
}

static size_t count_of(const qx_json* list) {
  return list != NULL && list->type == QX_JSON_ARRAY ? list->count : 0;
}

static size_t count_of_members_walked(const qx_json* list) {
  size_t count = 0;
  FOR_EACH_MEMBER(m, list) count++;
  return count;
}

static void write_comma_unless_first(bool* first, ft_text_buffer* out) {
  if(*first == false) ft_append_text(out, ",");
  *first = false;
}

static void write_frame(const page_facts* page, const qx_json* n,
                        ft_text_buffer* out) {
  ft_append_text(out, "frame ");
  qx_frame_label_write(page->labels_by_n, n, out);
}

static int write_as_json_string(ft_text_buffer* out, qx_write_function* write,
                                const void* what) {
  char* text = qx_write_into_new_text(write, what, NULL);
  if(text == NULL) return -1;
  qx_json_write_string(text, out);
  free(text);
  return 0;
}

static void write_decision(const page_facts* page, const qx_json* n,
                           const char* decision_word, ft_text_buffer* out) {
  double number = n->number;
  const qx_json* job = first_open_window_task_of_frame(page, number);
  const char* state = shown_state_of_frame(page, number);
  bool confirm = strcmp(decision_word, "confirmed") == 0;
  if(job != NULL && !confirm && strcmp(state, "done") != 0) {
    if(is(get(job, "state"), "queued")) {
      ft_append_text(out, "\"unconfirm\"");
      return;
    }
    ft_append_text(out, "\"");
    write_frame(page, n, out);
    ft_append_text(out,
                   " is in the job scanning now: Stop ends that job "
                   "(its frames to retry)\"");
    return;
  }
  if(is_started_state(state) && strcmp(decision_word, "pending") == 0) {
    char said[200];
    ft_text_buffer text = {said, sizeof said, 0};
    write_frame(page, n, &text);
    ft_append_format(&text, " is %s: its decision stays", state);
    qx_json_write_string(said, out);
    return;
  }
  ft_append_text(out, "\"set\"");
}

static void sort_ascending(unique_numbers* set) {
  for(size_t i = 1; i < set->count; i++) {
    double held = set->at[i];
    size_t j = i;
    for(; j > 0 && set->at[j - 1] > held; j--) set->at[j] = set->at[j - 1];
    set->at[j] = held;
  }
}

static const qx_json* next_pending_frame_wrapping(const page_facts* page,
                                                  size_t index) {
  const qx_json* next = NULL;
  for(size_t pass = 0; pass < 2 && next == NULL; pass++) {
    size_t at = 0;
    FOR_EACH_MEMBER(g, page->frame_numbers_in_strip_order) {
      bool in = pass == 0 ? at > index : at < index;
      at++;
      if(in && strcmp(shown_state_of_frame(page, g->number), "pending") == 0) {
        next = g;
        break;
      }
    }
  }
  return next;
}

static const char* button_of_state(const char* shown_state) {
  if(strcmp(shown_state, "retry") == 0) return "retry";
  if(strcmp(shown_state, "done") == 0) return "rescan";
  return "";
}

static bool was_a_frame_ever_confirmed(const page_facts* page) {
  FOR_EACH_MEMBER(f, page->frame_numbers_in_strip_order) {
    if(is(decision_of_frame(page, f->number), "confirmed")) return true;
  }
  FOR_EACH_MEMBER(recorded, page->record_frames) {
    if(qx_json_is_js_truthy(get(recorded, "raw")) ||
       qx_json_is_js_truthy(get(recorded, "failed")))
      return true;
    const qx_json* decided_since =
      decision_of_frame(page, number_or_nan(get(recorded, "n")));
    if(decided_since == NULL && is(get(recorded, "decision"), "confirmed"))
      return true;
  }
  return false;
}

static void write_buttons(const page_facts* page, ft_text_buffer* out) {
  ft_append_text(out, ",\"button\":{");
  bool is_first = true;
  FOR_EACH_MEMBER(f, page->frame_numbers_in_strip_order) {
    write_comma_unless_first(&is_first, out);
    ft_append_text(out, "\"");
    qx_json_write_js_number(f->number, out);
    ft_append_format(out, "\":\"%s\"",
                     button_of_state(shown_state_of_frame(page, f->number)));
  }
  ft_append_text(out, "},\"retry\":[");
  is_first = true;
  FOR_EACH_MEMBER(f, page->frame_numbers_in_strip_order) {
    if(strcmp(shown_state_of_frame(page, f->number), "retry") != 0) continue;
    write_comma_unless_first(&is_first, out);
    qx_json_write_number(f->number, out);
  }
  ft_append_format(out, "],\"may_preview_again\":%s",
                   was_a_frame_ever_confirmed(page) ? "false" : "true");
}

static int call_table(const qx_json* in, ft_text_buffer* out, ft_err* error) {
  page_facts page;
  facts_read(in, &page);
  ft_append_text(out, "{\"state\":{");
  FOR_EACH_MEMBER(f, page.frame_numbers_in_strip_order) {
    if(f != page.frame_numbers_in_strip_order->first) ft_append_text(out, ",");
    ft_append_text(out, "\"");
    qx_json_write_js_number(f->number, out);
    ft_append_text(out, "\":");
    qx_json_write_string(shown_state_of_frame(&page, f->number), out);
  }
  ft_append_text(out, "},\"todo\":[");
  bool first = true;
  FOR_EACH_MEMBER(f, page.frame_numbers_in_strip_order) {
    double n = f->number;
    if(is(decision_of_frame(&page, n), "confirmed") &&
       first_open_window_task_of_frame(&page, n) == NULL &&
       !js_includes_number(page.retry_frames, n) &&
       (!js_includes_number(page.written_frames, n) ||
        js_includes_number(page.rescan_frames, n))) {
      write_comma_unless_first(&first, out);
      qx_json_write_number(n, out);
    }
  }
  const qx_json* sources[] = {page.frame_numbers_in_strip_order,
                              page.written_frames, page.scanning_frames};
  size_t room = 0;
  for(size_t s = 0; s < 3; s++) room += count_of_members_walked(sources[s]);
  unique_numbers started = {NULL, 0, room};
  for(size_t s = 0; s < 3; s++) {
    FOR_EACH_MEMBER(m, sources[s]) {
      if(is_number(m) &&
         is_frame_started(&page, m->number) &&
         !numbers_add(&started, m->number)) {
        return ft_fail(error, "out of memory");
      }
    }
  }
  sort_ascending(&started);
  ft_append_text(out, "],\"started\":");
  write_numbers(&started, out);
  free(started.at);
  bool queued = false;
  room = 0;
  FOR_EACH_MEMBER(task, page.task_map) {
    room += count_of_members_walked(get(task, "frames"));
  }
  unique_numbers left = {NULL, 0, room};
  FOR_EACH_MEMBER(task, page.task_map) {
    if(qx_json_is_js_truthy(get(task, "closed")) ||
       is(get(task, "kind"), "preview"))
      continue;
    if(is(get(task, "state"), "queued")) queued = true;
    FOR_EACH_MEMBER(m, get(task, "frames")) {
      if(is_number(m) &&
         (!js_includes_number(page.written_frames, m->number) ||
          js_includes_number(page.rescan_frames, m->number)) &&
         !numbers_add(&left, m->number)) {
        return ft_fail(error, "out of memory");
      }
    }
  }
  ft_append_text(out, ",\"job_left\":\"");
  if(left.count > 0) {
    ft_append_format(out, "Scanning \xc2\xb7 %lu frame%s left",
                     (unsigned long)left.count, left.count > 1 ? "s" : "");
  }
  free(left.at);
  ft_append_format(out, "\",\"clear\":%s,\"decide\":{",
                   queued ? "true" : "false");
  size_t index = 0;
  FOR_EACH_MEMBER(f, page.frame_numbers_in_strip_order) {
    if(f != page.frame_numbers_in_strip_order->first) ft_append_text(out, ",");
    ft_append_text(out, "\"");
    qx_json_write_js_number(f->number, out);
    ft_append_text(out, "\":{\"next\":");
    const qx_json* next = next_pending_frame_wrapping(&page, index);
    if(next != NULL) {
      qx_json_write_number(next->number, out);
    } else {
      ft_append_text(out, "null");
    }
    static const char* const DECISIONS[] = {"confirmed", "skipped", "pending"};
    for(size_t d = 0; d < 3; d++) {
      ft_append_format(out, ",\"%s\":", DECISIONS[d]);
      write_decision(&page, f, DECISIONS[d], out);
    }
    const char* held = shown_state_of_frame(&page, f->number);
    bool state_stays_whatever_is_decided = strcmp(held, "scanning") == 0 ||
                                           strcmp(held, "done") == 0 ||
                                           strcmp(held, "queued") == 0;
    for(size_t d = 0; d < 3; d++) {
      ft_append_format(out, "%s\"%s\":\"%s\"", d == 0 ? ",\"after\":{" : ",",
                       DECISIONS[d],
                       state_stays_whatever_is_decided ? held : DECISIONS[d]);
    }
    ft_append_text(out, "}}");
    index++;
  }
  ft_append_text(out, "}");
  write_buttons(&page, out);
  ft_append_text(out, "}");
  return 0;
}

typedef struct task {
  double id;
  const qx_json* kind;
  const qx_json* state;
  bool closed;
  bool ending;
  bool has_wait;
  const qx_json* wait_crops_or_undefined;
  bool has_body;
} task;

static task* find_task(task* tasks, size_t count, double id) {
  for(size_t i = 0; i < count; i++)
    if(tasks[i].id == id) return &tasks[i];
  return NULL;
}

static void write_key_with_comma_unless_first(const char* key, bool* first,
                                              ft_text_buffer* out) {
  write_comma_unless_first(first, out);
  qx_json_write_string(key, out);
  ft_append_text(out, ":");
}

static void write_member(const char* key, const qx_json* value_or_undefined,
                         bool* first, ft_text_buffer* out,
                         ft_text_buffer* undefined_paths) {
  if(value_or_undefined == NULL) {
    ft_append_format(undefined_paths, ",[\"%s\"]", key);
    return;
  }
  write_key_with_comma_unless_first(key, first, out);
  qx_json_write(value_or_undefined, out);
}

static void write_or_empty_list_when_falsy(const qx_json* value,
                                           ft_text_buffer* out) {
  if(qx_json_is_js_truthy(value)) {
    qx_json_write(value, out);
  } else {
    ft_append_text(out, "[]");
  }
}

static void write_comma_led_paths_as_list(const char* comma_led_paths,
                                          ft_text_buffer* out) {
  ft_append_format(out, "[%s]",
                   comma_led_paths[0] == ',' ? comma_led_paths + 1 : "");
}

static void write_task_action(const char* what, double id,
                              ft_text_buffer* out) {
  ft_append_format(out, ",[\"%s\",", what);
  qx_json_write_number(id, out);
  ft_append_text(out, "]");
}

static bool in_snapshot(const qx_json* snapshot, double id) {
  FOR_EACH_MEMBER(x, snapshot) {
    if(number_or_nan(get(x, "id")) == id) return true;
  }
  return false;
}

static int32_t frames_of_window_name(const qx_json* name,
                                     uint32_t frames[QX_WINDOW_FRAMES_MAX]) {
  if(name == NULL || name->type != QX_JSON_STRING)
    return QX_WINDOW_NOT_A_WINDOW_NAME;
  return qx_window_frames_of_name(name->string, name->string_length, frames);
}

static int write_new(const qx_json* x, const qx_json* kept, bool unseen_end,
                     ft_text_buffer* out) {
  char undefined_text[160];
  ft_text_buffer undefined = {undefined_text, sizeof undefined_text, 0};
  undefined_text[0] = 0;
  bool first = true;
  ft_append_text(out, ",[\"new\",{");
  write_member("id", get(x, "id"), &first, out, &undefined);
  write_member("kind", get(x, "kind"), &first, out, &undefined);
  write_key_with_comma_unless_first("op", &first, out);
  ft_append_text(out,
                 is(get(x, "kind"), "preview") ? "\"preview\"" : "\"scan\"");
  write_member("name", get(x, "name"), &first, out, &undefined);
  uint32_t frames[QX_WINDOW_FRAMES_MAX];
  write_key_with_comma_unless_first("window", &first, out);
  ft_append_text(out, frames_of_window_name(get(x, "name"), frames) ==
                          QX_WINDOW_NOT_A_WINDOW_NAME
                        ? "false"
                        : "true");
  write_member("state", get(x, "state"), &first, out, &undefined);
  write_member("srv", get(x, "state"), &first, out, &undefined);
  write_member("frames", get(x, "frames"), &first, out, &undefined);
  write_member("body", get(kept, "body"), &first, out, &undefined);
  write_member("keys", get(kept, "keys"), &first, out, &undefined);
  write_key_with_comma_unless_first("sharp", &first, out);
  write_or_empty_list_when_falsy(get(kept, "sharp"), out);
  write_key_with_comma_unless_first("more", &first, out);
  write_or_empty_list_when_falsy(get(kept, "more"), out);
  write_member("wait", get(kept, "wait"), &first, out, &undefined);
  const qx_json* fm = get(kept, "fm");
  if(fm != NULL && fm->type == QX_JSON_OBJECT) {
    FOR_EACH_MEMBER(m, fm) {
      write_key_with_comma_unless_first(m->key, &first, out);
      qx_json_write(m, out);
    }
  }
  if(unseen_end) {
    write_key_with_comma_unless_first("closed", &first, out);
    ft_append_text(out, "1,\"seenEnded\":1");
  }
  ft_append_text(out, "},");
  write_comma_led_paths_as_list(undefined_text, out);
  ft_append_text(out, "]");
  return undefined.length < sizeof undefined_text ? 0 : -1;
}

static int call_step(const qx_json* in, ft_text_buffer* out, ft_err* error) {
  const qx_json* q = get(in, "q");
  const qx_json* last = get(in, "last");
  const qx_json* snapshot = get(q, "tasks");
  const qx_json* rev = get(q, "rev");
  const qx_json* last_rev = get(last, "rev");
  bool is_same_boot = is_js_strictly_equal(get(q, "boot"), get(last, "boot"));
  ft_append_text(out, "{\"do\":[");
  if(is_same_boot &&
     is_number(rev) &&
     is_number(last_rev) &&
     rev->number < last_rev->number) {
    ft_append_text(out, "]}");
    return 0;
  }
  page_facts page;
  facts_read(in, &page);
  size_t room =
    count_of_members_walked(page.task_map) + count_of_members_walked(snapshot);
  task* tasks = calloc(room + 1, sizeof *tasks);
  if(tasks == NULL) return -1;
  size_t count = 0;
  const qx_json* live = get(in, "live");
  bool new_run = get(last, "boot") != NULL && !is_same_boot;
  if(new_run) {
    ft_append_text(out, "[\"newRun\"],");
    live = NULL;
  } else {
    FOR_EACH_MEMBER(j, page.task_map) {
      if(count == room) break;
      const qx_json* wait = get(j, "wait");
      tasks[count++] = (task){
        .id = number_or_nan(get(j, "id")),
        .kind = get(j, "kind"),
        .state = get(j, "state"),
        .closed = qx_json_is_js_truthy(get(j, "closed")),
        .ending = qx_json_is_js_truthy(get(j, "ending")),
        .has_wait = wait != NULL && wait->type == QX_JSON_ARRAY,
        .wait_crops_or_undefined = wait != NULL ? wait->first : NULL,
        .has_body = qx_json_is_js_truthy(get(j, "body")),
      };
    }
  }
  double top = 0;
  bool freed = false;
  ft_append_text(out, "[\"seen\",[");
  bool first = true;
  FOR_EACH_MEMBER(x, snapshot) {
    const qx_json* id = get(x, "id");
    if(is_number(id) && id->number > top) top = id->number;
    if(!ended(get(x, "state")) && id != NULL) {
      write_comma_unless_first(&first, out);
      qx_json_write(id, out);
    }
  }
  ft_append_text(out, "]],[\"warn\"]");
  FOR_EACH_MEMBER(id, live) {
    bool open = false;
    FOR_EACH_MEMBER(x, snapshot) {
      open = open || (!ended(get(x, "state")) &&
                      is_js_strictly_equal(get(x, "id"), id));
    }
    freed = freed || !open;
  }
  const qx_json* strip = get(in, "strip");
  int rc = 0;
  if(!qx_json_is_js_truthy(strip) || !qx_json_is_js_truthy(get(in, "review")))
    goto end;
  if(!qx_json_is_js_truthy(get(in, "control"))) {
    ft_append_text(out, ",[\"viewer\"]");
    goto end;
  }
  if(!is_js_strictly_equal(get(in, "reviewed"), strip)) goto end;
  const qx_json* kept = first_of(get(in, "kept"));
  const qx_json* took_over = get(in, "took_over");
  bool preview_live = qx_json_is_js_truthy(get(in, "preview_live"));
  const qx_json* now = get(in, "now");
  for(const qx_json* x = snapshot ? snapshot->first : NULL; x != NULL;
      x = x->next, kept = kept ? kept->next : NULL) {
    if(!is_js_strictly_equal(get(x, "strip"), strip)) continue;
    const qx_json* state = get(x, "state");
    const qx_json* crops = get(x, "crops");
    double id = number_or_nan(get(x, "id"));
    task* j = find_task(tasks, count, id);
    if(j == NULL) {
      const qx_json* wait = get(kept, "wait");
      bool unseen_end =
        ended(state) && !(is(get(x, "kind"), "preview") && preview_live);
      j = &tasks[count++];
      *j = (task){
        .id = id,
        .kind = get(x, "kind"),
        .state = state,
        .closed = unseen_end,
        .has_wait = qx_json_is_js_truthy(wait),
        .wait_crops_or_undefined =
          wait != NULL && wait->type == QX_JSON_ARRAY ? wait->first : NULL,
        .has_body = qx_json_is_js_truthy(get(kept, "body")),
      };
      if(write_new(x, kept, unseen_end, out) != 0) {
        rc = -1;
        goto end;
      }
      if(unseen_end) {
        if(!is(state, "done")) {
          FOR_EACH_MEMBER(n, get(x, "frames")) {
            if(is_number(n) &&
               !js_includes_number(page.written_frames, n->number) &&
               is(decision_of_frame(&page, n->number), "confirmed")) {
              write_task_action("fail", n->number, out);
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
    qx_json_write_number(id, out);
    ft_append_text(out, ",{");
    write_member("srv", state, &none, out, &undefined);
    write_member("reason", get(x, "reason"), &none, out, &undefined);
    write_member("crops", crops, &none, out, &undefined);
    bool stamps_wait_first_seen_waiting_for_these_crops =
      is(state, "waiting") &&
      (!j->has_wait ||
       !is_js_strictly_equal(j->wait_crops_or_undefined, crops));
    if(stamps_wait_first_seen_waiting_for_these_crops) {
      if(now == NULL) {
        rc = ft_fail(error, "step: no now to stamp task %g's wait", id);
        goto end;
      }
      write_key_with_comma_unless_first("wait", &none, out);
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
      j->has_wait = true;
      j->wait_crops_or_undefined = crops;
    }
    if(!is(j->kind, "preview") || !ended(state)) {
      write_member("state", state, &none, out, &undefined);
      j->state = state;
    }
    ft_append_text(out, "},");
    write_comma_led_paths_as_list(undefined_text, out);
    ft_append_text(out, "]");
    if(stamps_wait_first_seen_waiting_for_these_crops && j->has_body)
      write_task_action("keep", id, out);
    bool taken = js_includes_number(took_over, id);
    if(!is(state, "queued") && !taken) write_task_action("pull", id, out);
    if((state_contains_word(state, "running") ||
        state_contains_word(state, "waiting")) &&
       !j->closed)
      write_task_action("follow", id, out);
    if(is(state, "waiting") && !taken) write_task_action("answer", id, out);
    if(ended(state) && !j->closed && !j->ending) {
      j->ending = true;
      ft_append_text(out, ",[\"set\",");
      qx_json_write_number(id, out);
      ft_append_text(out, ",{\"ending\":1},[]]");
      write_task_action("done", id, out);
    }
  }
  for(size_t i = 0; i < count; i++) {
    bool snapshot_is_newer_than_the_task =
      tasks[i].id < top || js_includes_number(live, tasks[i].id);
    if(is(tasks[i].state, "queued") &&
       snapshot_is_newer_than_the_task &&
       !in_snapshot(snapshot, tasks[i].id)) {
      write_task_action("drop", tasks[i].id, out);
    }
  }
  ft_append_text(out, ",[\"show\"]");
  if(qx_json_is_js_truthy(get(in, "full")) && freed)
    ft_append_text(out, ",[\"start\"]");
end:
  free(tasks);
  ft_append_text(out, "]}");
  return rc;
}

static const qx_json* page_task_of_the_record_this_boot(const page_facts* page,
                                                        const qx_json* in,
                                                        const qx_json* r) {
  if(!is_js_strictly_equal(get(r, "boot"), get(in, "boot"))) return NULL;
  FOR_EACH_MEMBER(t, page->task_map) {
    if(number_or_nan(get(t, "id")) == number_or_nan(get(r, "id"))) return t;
  }
  return NULL;
}

static const qx_json* frames_of_the_records_task_or_null(const page_facts* page,
                                                         const qx_json* in,
                                                         const qx_json* r) {
  const qx_json* frames =
    get(page_task_of_the_record_this_boot(page, in, r), "frames");
  return frames != NULL && frames->type == QX_JSON_ARRAY ? frames : NULL;
}

static bool record_covers_frame(const qx_json* r,
                                const qx_json* task_frames_or_null,
                                double number) {
  if(task_frames_or_null != NULL)
    return js_includes_number(task_frames_or_null, number);
  return number_or_nan(get(r, "frame")) == number;
}

static bool is_written(const page_facts* page, const qx_json* frame) {
  return is_number(frame) &&
         js_includes_number(page->written_frames, frame->number);
}

static bool has_an_unwritten_frame(const page_facts* page, const qx_json* r,
                                   const qx_json* task_frames_or_null) {
  if(task_frames_or_null == NULL) return !is_written(page, get(r, "frame"));
  FOR_EACH_MEMBER(n, task_frames_or_null) {
    if(!is_written(page, n)) return true;
  }
  return false;
}

static bool is_frame_left_to_scan(const page_facts* page, const qx_json* in,
                                  double n) {
  const qx_json* q = get(in, "q");
  bool busy = false;
  FOR_EACH_MEMBER(x, get(q, "tasks")) {
    if(!is_js_strictly_equal(get(x, "strip"), get(in, "strip")) ||
       ended(get(x, "state")) ||
       !js_includes_number(get(x, "frames"), n)) {
      continue;
    }
    const qx_json* x_id = get(x, "id");
    bool over = false;
    FOR_EACH_MEMBER(r, get(in, "ring")) {
      over = over || (is_js_strictly_equal(get(r, "boot"), get(q, "boot")) &&
                      number_or_nan(get(r, "id")) == number_or_nan(x_id));
    }
    busy = busy || !over;
  }
  FOR_EACH_MEMBER(w, get(in, "writing"))
  busy = busy || js_includes_number(w, n);
  return is(decision_of_frame(page, n), "confirmed") &&
         !js_includes_number(page->written_frames, n) &&
         first_open_window_task_of_frame(page, n) == NULL &&
         !busy &&
         !js_includes_number(get(in, "led_failed"), n);
}

typedef struct said_record {
  size_t ring_index;
  const qx_json* record;
  const qx_json* task_frames_or_null;
  bool is_scanned_again;
} said_record;

typedef struct recover_facts {
  const page_facts* page;
  const qx_json* in;
  const said_record* said;
  size_t said_count;
} recover_facts;

static bool is_named_while_away(const recover_facts* facts, double number) {
  for(size_t i = 0; i < facts->said_count; i++) {
    const said_record* s = &facts->said[i];
    if(!s->is_scanned_again &&
       record_covers_frame(s->record, s->task_frames_or_null, number) &&
       !js_includes_number(facts->page->written_frames, number))
      return true;
  }
  return false;
}

static const qx_json* latest_frame_record_covering(const recover_facts* facts,
                                                   double number) {
  const qx_json* latest = NULL;
  FOR_EACH_MEMBER(r, get(facts->in, "ring")) {
    if(is(get(r, "kind"), "scan") &&
       record_covers_frame(
         r, frames_of_the_records_task_or_null(facts->page, facts->in, r),
         number)) {
      latest = r;
    }
  }
  return latest;
}

static bool is_scanned_again_after_this_failed_record(
  const recover_facts* facts, const qx_json* r, double number) {
  return is_frame_left_to_scan(facts->page, facts->in, number) &&
         !is_named_while_away(facts, number) &&
         latest_frame_record_covering(facts, number) == r;
}

static bool is_said_scanned_again(const recover_facts* facts,
                                  const qx_json* r) {
  if(!is(get(r, "kind"), "scan") || !is(get(r, "result"), "failed"))
    return false;
  FOR_EACH_MEMBER(f, facts->page->frame_numbers_in_strip_order) {
    if(is_number(f) &&
       is_scanned_again_after_this_failed_record(facts, r, f->number))
      return true;
  }
  return false;
}

static bool is_frame_named(const recover_facts* facts, const said_record* s,
                           const qx_json* frame) {
  if(s->is_scanned_again) {
    return is_number(frame) && is_scanned_again_after_this_failed_record(
                                 facts, s->record, frame->number);
  }
  return !is_written(facts->page, frame);
}

static void write_frames_named(const recover_facts* facts, const said_record* s,
                               ft_text_buffer* out) {
  const qx_json* candidates = s->is_scanned_again
                                ? facts->page->frame_numbers_in_strip_order
                                : s->task_frames_or_null;
  if(candidates == NULL) {
    write_frame(facts->page, get(s->record, "frame"), out);
    return;
  }
  size_t count = 0;
  FOR_EACH_MEMBER(n, candidates) {
    if(is_frame_named(facts, s, n)) count++;
  }
  ft_append_text(out, count > 1 ? "frames " : "frame ");
  bool first = true;
  FOR_EACH_MEMBER(n, candidates) {
    if(!is_frame_named(facts, s, n)) continue;
    if(!first) ft_append_text(out, ", ");
    qx_frame_label_write(facts->page->labels_by_n, n, out);
    first = false;
  }
}

static void write_said_record(const recover_facts* facts, const said_record* s,
                              ft_text_buffer* out) {
  write_frames_named(facts, s, out);
  ft_append_text(out, " ");
  write_js_string_of(get(s->record, "result"), out);
  if(qx_json_is_js_truthy(get(s->record, "reason"))) {
    ft_append_text(out, " (");
    write_js_string_of(get(s->record, "reason"), out);
    ft_append_text(out, ")");
  }
}

static bool write_said_records(const recover_facts* facts,
                               bool is_scanned_again, const char* lead,
                               ft_text_buffer* out) {
  bool is_any_said = false;
  for(size_t i = 0; i < facts->said_count; i++) {
    const said_record* s = &facts->said[i];
    if(s->is_scanned_again != is_scanned_again) continue;
    ft_append_text(out, is_any_said ? ", " : lead);
    is_any_said = true;
    write_said_record(facts, s, out);
  }
  return is_any_said;
}

static int32_t write_recover_text(const void* recover_facts_context,
                                  ft_text_buffer* out, ft_err* error) {
  (void)error;
  const recover_facts* facts = recover_facts_context;
  bool is_away_said = write_said_records(facts, false, "while away: ", out);
  write_said_records(
    facts, true,
    is_away_said ? " \xc2\xb7 scanning again: " : "scanning again: ", out);
  return 0;
}

static int call_recover(const qx_json* in, ft_text_buffer* out) {
  page_facts page;
  facts_read(in, &page);
  const qx_json* ring = get(in, "ring");
  size_t ring_count = count_of_members_walked(ring);
  said_record* said = calloc(ring_count + 1, sizeof *said);
  const qx_json** said_keys = calloc(ring_count + 1, sizeof *said_keys);
  if(said == NULL || said_keys == NULL) {
    free(said);
    free(said_keys);
    return -1;
  }
  size_t said_count = 0;
  const qx_json* key = first_of(get(in, "keys"));
  size_t index = 0;
  FOR_EACH_MEMBER(r, ring) {
    const qx_json* j = page_task_of_the_record_this_boot(&page, in, r);
    const qx_json* task_frames =
      frames_of_the_records_task_or_null(&page, in, r);
    bool skip = !is(get(r, "kind"), "scan") ||
                !has_an_unwritten_frame(&page, r, task_frames) ||
                (j != NULL && !qx_json_is_js_truthy(get(j, "seenEnded")));
    FOR_EACH_MEMBER(k, get(in, "said"))
    skip = skip || is_js_strictly_equal(k, key);
    for(size_t i = 0; i < said_count; i++)
      skip = skip || is_js_strictly_equal(said_keys[i], key);
    if(!skip && said_count < ring_count) {
      said_keys[said_count] = key;
      said[said_count++] = (said_record){index, r, task_frames, false};
    }
    index++;
    key = key != NULL ? key->next : NULL;
  }
  free(said_keys);
  size_t said_while_away_count = said_count;
  recover_facts facts = {&page, in, said, said_while_away_count};
  index = 0;
  FOR_EACH_MEMBER(r, ring) {
    bool is_said_away = false;
    for(size_t i = 0; i < said_while_away_count; i++)
      is_said_away = is_said_away || said[i].ring_index == index;
    if(!is_said_away && is_said_scanned_again(&facts, r)) {
      said[said_count++] = (said_record){
        index, r, frames_of_the_records_task_or_null(&page, in, r), true};
    }
    index++;
  }
  facts.said_count = said_count;
  ft_append_text(out, "{\"said\":[");
  bool first = true;
  for(index = 0; index < ring_count; index++) {
    for(size_t i = 0; i < said_count; i++) {
      if(said[i].ring_index != index) continue;
      write_comma_unless_first(&first, out);
      ft_append_format(out, "%lu", (unsigned long)index);
    }
  }
  ft_append_text(out, "],\"text\":");
  int rc = 0;
  if(said_count > 0) {
    rc = write_as_json_string(out, write_recover_text, &facts);
  } else {
    ft_append_text(out, "\"\"");
  }
  free(said);
  ft_append_text(out, ",\"left\":[");
  first = true;
  FOR_EACH_MEMBER(f, page.frame_numbers_in_strip_order) {
    if(is_frame_left_to_scan(&page, in, f->number)) {
      write_comma_unless_first(&first, out);
      qx_json_write_number(f->number, out);
    }
  }
  ft_append_text(out, "]}");
  return rc;
}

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
  uint32_t hash = ft_hash_label(label->string, label->string_length);
  size_t index = 0;
  bool first = true;
  FOR_EACH_MEMBER(r, ledger) {
    if(r->type == QX_JSON_NULL)
      return ft_fail(error, "Cannot read properties of null (reading 'scan')");
    if(number_or_nan(get(r, "scan")) == (double)hash) {
      write_comma_unless_first(&first, out);
      ft_append_format(out, "%lu", (unsigned long)index);
    }
    index++;
  }
  ft_append_text(out, "]");
  return 0;
}

static double rank_of(const qx_json* whole, const qx_json* boot) {
  const qx_json* task_id = whole->first->next;
  return (is_js_strictly_equal(task_id->next, boot)
            ? THIS_RUN_RANK_ABOVE_ANY_TASK_ID
            : 0) +
         task_id->number;
}

static void sort_by_rank_stably(const qx_json** kept, size_t* index,
                                size_t kept_count, const qx_json* boot) {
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
}

static int call_win_files(const qx_json* in, ft_text_buffer* out) {
  const qx_json* wholes = get(in, "wholes");
  const qx_json* boot = get(in, "boot");
  size_t count = count_of_members_walked(wholes);
  const qx_json** kept = calloc(count + 1, sizeof *kept);
  size_t* index = calloc(count + 1, sizeof *index);
  if(kept == NULL || index == NULL) {
    free(kept);
    free(index);
    return -1;
  }
  size_t kept_count = 0;
  size_t at = 0;
  FOR_EACH_MEMBER(w, wholes) {
    uint32_t frames[QX_WINDOW_FRAMES_MAX];
    if(count_of(w) == 3 &&
       frames_of_window_name(w->first, frames) != QX_WINDOW_NOT_A_WINDOW_NAME) {
      size_t slot = 0;
      while(slot < kept_count &&
            !is_js_strictly_equal(kept[slot]->first, w->first))
        slot++;
      if(slot == kept_count && kept_count == count) break;
      if(slot == kept_count) kept_count++;
      if(!(kept[slot] != NULL &&
           rank_of(kept[slot], boot) > rank_of(w, boot))) {
        kept[slot] = w;
        index[slot] = at;
      }
    }
    at++;
  }
  sort_by_rank_stably(kept, index, kept_count, boot);
  ft_append_text(out, "[");
  for(size_t i = 0; i < kept_count; i++)
    ft_append_format(out, "%s%lu", i > 0 ? "," : "", (unsigned long)index[i]);
  ft_append_text(out, "]");
  free(kept);
  free(index);
  return 0;
}

static void add_name_once(const qx_json* value, const qx_json** names,
                          size_t* count, size_t capacity) {
  for(size_t i = 0; i < *count; i++)
    if(is_js_strictly_equal(names[i], value)) return;
  if(*count < capacity) names[(*count)++] = value;
}

static void write_names(const char* key, const qx_json* const* names,
                        size_t count, ft_text_buffer* out) {
  ft_append_format(out, "\"%s\":[", key);
  for(size_t i = 0; i < count; i++) {
    if(i > 0) ft_append_text(out, ",");
    qx_json_write(names[i], out);
  }
  ft_append_text(out, "]");
}

static int call_spool_sweep(const qx_json* in, ft_text_buffer* out) {
  const qx_json* spools = get(in, "spools");
  const qx_json* landed = get(in, "landed");
  size_t count = count_of_members_walked(spools);
  const qx_json** have = calloc(2 * count + 1, sizeof *have);
  if(have == NULL) return -1;
  const qx_json** gone = have + count;
  size_t have_count = 0;
  size_t gone_count = 0;
  FOR_EACH_MEMBER(spool, spools) {
    if(count_of(spool) != 3) continue;
    const qx_json* name = spool->first;
    const qx_json* id = name->next;
    const qx_json* boot = spool->last;
    if(is(name, "strip")) continue;
    bool keep = false;
    if(is_js_strictly_equal(boot, get(in, "boot"))) {
      FOR_EACH_MEMBER(t, get(in, "tasks")) {
        if(count_of(t) == 2 && is_js_strictly_equal(t->first, id)) {
          keep = !ended(t->first->next);
          break;
        }
      }
    }
    FOR_EACH_MEMBER(w, get(in, "wholes")) {
      if(keep ||
         count_of(w) != 3 ||
         !is_js_strictly_equal(w->first, name) ||
         !is_js_strictly_equal(w->first->next, id) ||
         !is_js_strictly_equal(w->last, boot)) {
        continue;
      }
      uint32_t frames[QX_WINDOW_FRAMES_MAX];
      int32_t frame_count = frames_of_window_name(name, frames);
      for(int32_t at = 0; at < frame_count && !keep; at++)
        keep = !js_includes_number(landed, frames[at]);
      break;
    }
    if(keep) {
      add_name_once(name, have, &have_count, count);
    } else {
      add_name_once(name, gone, &gone_count, count);
    }
  }
  ft_append_text(out, "{");
  write_names("have", have, have_count, out);
  ft_append_text(out, ",");
  write_names("gone", gone, gone_count, out);
  ft_append_text(out, "}");
  free(have);
  return 0;
}

static int call_undo_trim(const qx_json* in, ft_text_buffer* out) {
  const qx_json* up = first_of(get(in, "up"));
  const qx_json* re = first_of(get(in, "re"));
  size_t count = count_of(get(in, "up")) + count_of(get(in, "re"));
  double bytes = 0;
  FOR_EACH_MEMBER(m, get(in, "up"))
  bytes += m->number + UNDO_ENTRY_BYTES_BESIDE_JOB_TEXT;
  FOR_EACH_MEMBER(m, get(in, "re"))
  bytes += m->number + UNDO_ENTRY_BYTES_BESIDE_JOB_TEXT;
  size_t up_gone = 0;
  size_t re_gone = 0;
  while(count > QX_QUEUE_UNDO_MAX_ENTRIES ||
        (bytes > QX_QUEUE_UNDO_MAX_JOB_TEXT_BYTES && count > 1)) {
    const qx_json** stack = up != NULL ? &up : &re;
    bytes -= (*stack)->number + UNDO_ENTRY_BYTES_BESIDE_JOB_TEXT;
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

static int call_undo_refusal(const qx_json* in, ft_text_buffer* out) {
  page_facts page;
  facts_read(in, &page);
  const qx_json* dir = get(in, "dir");
  ft_append_text(out, "{\"text\":\"");
  FOR_EACH_MEMBER(m, get(in, "changed")) {
    double n = m->number;
    if(is_frame_started(&page, n) &&
       !js_includes_number(get(in, "before"), n) &&
       !js_includes_number(page.rescan_frames, n)) {
      write_frame(&page, m, out);
      ft_append_format(
        out, " is %s since: %s would change it",
        js_includes_number(page.written_frames, n) ? "done" : "queued",
        is_number(dir) && dir->number < 0 ? "undo" : "redo");
      break;
    }
  }
  ft_append_text(out, "\"}");
  return 0;
}

static bool is_x_width_pair(const qx_json* value) {
  return count_of(value) == 2 &&
         is_number(value->first) &&
         is_number(value->last);
}

static int call_nearest(const qx_json* in, ft_text_buffer* out, ft_err* error) {
  const qx_json* f = get(in, "f");
  const qx_json* frames = get(in, "frames");
  if(count_of(frames) == 0 || count_of(f) != 2)
    return ft_fail(error, "Reduce of empty array with no initial value");
  if(is_x_width_pair(f) == false)
    return ft_fail(error, "nearest: f is not an [x, width] pair");
  size_t checked = 0;
  FOR_EACH_MEMBER(o, frames) {
    if(is_x_width_pair(o) == false)
      return ft_fail(error, "nearest: frame %zu is not an [x, width] pair",
                     checked);
    checked++;
  }
  double f_x = f->first->number;
  double f_w = f->last->number;
  const qx_json* best = frames->first;
  size_t best_index = 0;
  size_t index = 0;
  FOR_EACH_MEMBER(o, frames) {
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

typedef enum post_group {
  POST_RESCANS,
  POST_ADDS,
  POST_GROUP_COUNT
} post_group;

static bool is_frame_to_post_now(const page_facts* page, double number) {
  return is(decision_of_frame(page, number), "confirmed") &&
         first_open_window_task_of_frame(page, number) == NULL;
}

static bool is_in_post_group(const page_facts* page, double number,
                             post_group group) {
  bool is_rescan = js_includes_number(page->rescan_frames, number);
  switch(group) {
    case POST_RESCANS:
      return is_rescan;
    case POST_ADDS:
      return is_rescan == false;
    case POST_GROUP_COUNT:
      break;
  }
  return false;
}

static int call_post(const qx_json* in, ft_text_buffer* out) {
  page_facts page;
  facts_read(in, &page);
  const qx_json* todo = get(in, "todo");
  bool first_group = true;
  ft_append_text(out, "[");
  for(int group = POST_RESCANS; group < POST_GROUP_COUNT; group++) {
    bool first_frame = true;
    FOR_EACH_MEMBER(f, todo) {
      if(is_number(f) == false ||
         is_frame_to_post_now(&page, f->number) == false ||
         is_in_post_group(&page, f->number, (post_group)group) == false)
        continue;
      if(first_frame) {
        write_comma_unless_first(&first_group, out);
        ft_append_text(out, "{\"frames\":[");
      } else {
        ft_append_text(out, ",");
      }
      qx_json_write_number(f->number, out);
      first_frame = false;
    }
    if(first_frame == false)
      ft_append_format(out, "],\"rescan\":%d}", group == POST_RESCANS);
  }
  ft_append_text(out, "]");
  return 0;
}

static int call_redo(const qx_json* in, ft_text_buffer* out) {
  const qx_json* strip = get(in, "strip");
  const qx_json* name = get(in, "name");
  bool first = true;
  ft_append_text(out, "{\"delete\":[");
  FOR_EACH_MEMBER(x, get(in, "tasks")) {
    if(is_js_strictly_equal(get(x, "strip"), strip) == false ||
       is_js_strictly_equal(get(x, "name"), name) == false ||
       ended(get(x, "state")) == false ||
       get(x, "id") == NULL)
      continue;
    write_comma_unless_first(&first, out);
    qx_json_write(get(x, "id"), out);
  }
  ft_append_text(out, "]}");
  return 0;
}

static int32_t write_delete_refusal_words(const void* context,
                                          ft_text_buffer* out, ft_err* error) {
  (void)error;
  const qx_json* live = context;
  qx_json_write_js_text(get(live, "strip"), out);
  ft_append_text(out, " has a ");
  qx_json_write_js_text(get(live, "kind"), out);
  ft_append_text(out, " ");
  qx_json_write_js_text(get(live, "state"), out);
  ft_append_text(out, ": stop it first");
  return 0;
}

static bool is_one_of_the_strips(const qx_json* strip, const qx_json* strips) {
  FOR_EACH_MEMBER(s, strips) {
    if(is_js_strictly_equal(strip, s)) return true;
  }
  return false;
}

static int call_delete_refusal(const qx_json* in, ft_text_buffer* out,
                               ft_err* error) {
  const qx_json* strips = get(in, "strips");
  const qx_json* live = NULL;
  FOR_EACH_MEMBER(x, get(in, "tasks")) {
    if(is_one_of_the_strips(get(x, "strip"), strips) &&
       ended(get(x, "state")) == false) {
      live = x;
      break;
    }
  }
  ft_append_text(out, "{\"why\":");
  if(live == NULL) {
    ft_append_text(out, "\"\"}");
    return 0;
  }
  char* why = qx_write_into_new_text(write_delete_refusal_words, live, error);
  if(why == NULL) return ft_fail(error, "out of memory");
  qx_json_write_string(why, out);
  free(why);
  ft_append_text(out, "}");
  return 0;
}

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
  CALL_POST,
  CALL_REDO,
  CALL_DELETE_REFUSAL,
  CALL_COUNT
} call_kind;

static const char* const CALL_NAMES[CALL_COUNT] = {
  "table",    "step",        "recover", "ledger", "winFiles", "spoolSweep",
  "undoTrim", "undoRefusal", "nearest", "post",   "redo",     "deleteRefusal",
};

static int32_t write_call(const void* context, ft_text_buffer* out,
                          ft_err* error) {
  const qx_json_call* call = context;
  const qx_json* in = call->in;
  switch((call_kind)call->kind) {
    case CALL_TABLE:
      return call_table(in, out, error);
    case CALL_STEP:
      return call_step(in, out, error);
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
    case CALL_POST:
      return call_post(in, out);
    case CALL_REDO:
      return call_redo(in, out);
    case CALL_DELETE_REFUSAL:
      return call_delete_refusal(in, out, error);
    case CALL_COUNT:
      break;
  }
  return -1;
}

char* qx_queue(const char* call, const char* text, size_t length,
               ft_err* error) {
  return qx_json_run_call(CALL_NAMES, CALL_COUNT, "queue call", call, text,
                          length, write_call, error);
}
