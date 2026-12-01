/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qx_queue.h"

#include <math.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include "ft_text.h"
#include "qx_json.h"
#include "qx_plan.h"

#define FNV1A_32_OFFSET_BASIS 2166136261u
#define FNV1A_32_PRIME 16777619u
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
  const qx_json* task_map;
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

static bool is_js_truthy(const qx_json* value) {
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

static int64_t js_to_int32(double value) { return qx_plan_js_to_int32(value); }

static bool js_includes_number(const qx_json* list, double number) {
  FOR_EACH_MEMBER(m, list) {
    if(is_number(m) &&
       (m->number == number || (isnan(m->number) && isnan(number)))) {
      return true;
    }
  }
  return false;
}

static void write_js_string_of_number(double number, ft_text_buffer* out) {
  if(number == 0) {
    ft_append_text(out, "0");
  } else if(isfinite(number) && number == floor(number)) {
    qx_json_write_js_whole(number, out);
  } else {
    ft_append_format(out, "%.17g", number);
  }
}

static void write_json_number(double number, ft_text_buffer* out) {
  ft_append_format(out, "%.17g", number);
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
      write_js_string_of_number(value->number, out);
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
  write_js_string_of_number(number, &buffer);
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
    if(!is_js_truthy(get(task, "closed")) &&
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
  page->task_map = get(in, "tasks");
}

typedef struct unique_numbers {
  double* at;
  size_t count;
} unique_numbers;

static bool numbers_add(unique_numbers* set, double number,
                        size_t capacity_when_allocated) {
  for(size_t i = 0; i < set->count; i++)
    if(set->at[i] == number) return true;
  if(set->at == NULL)
    set->at = malloc((capacity_when_allocated + 1) * sizeof *set->at);
  if(set->at == NULL) return false;
  set->at[set->count++] = number;
  return true;
}

static void write_numbers(const unique_numbers* set, ft_text_buffer* out) {
  ft_append_text(out, "[");
  for(size_t i = 0; i < set->count; i++) {
    if(i > 0) ft_append_text(out, ",");
    write_json_number(set->at[i], out);
  }
  ft_append_text(out, "]");
}

static const qx_json* first_of(const qx_json* list) {
  return list != NULL ? list->first : NULL;
}

static size_t count_of(const qx_json* list) {
  return list != NULL && list->type == QX_JSON_ARRAY ? list->count : 0;
}

static void write_frame(double number, ft_text_buffer* out) {
  ft_append_text(out, "frame ");
  write_js_string_of_number(number, out);
}

static int write_as_json_string(ft_text_buffer* out,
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

static void write_decision(const page_facts* page, double number,
                           const char* decision_word, ft_text_buffer* out) {
  const qx_json* job = first_open_window_task_of_frame(page, number);
  const char* state = shown_state_of_frame(page, number);
  bool confirm = strcmp(decision_word, "confirmed") == 0;
  if(job != NULL && !confirm && strcmp(state, "done") != 0) {
    if(is(get(job, "state"), "queued")) {
      ft_append_text(out, "\"unconfirm\"");
      return;
    }
    ft_append_text(out, "\"");
    write_frame(number, out);
    ft_append_text(out,
                   " is in the job scanning now: Stop ends that job "
                   "(its frames to retry)\"");
    return;
  }
  if(is_started_state(state) && strcmp(decision_word, "pending") == 0) {
    char said[200];
    ft_text_buffer text = {said, sizeof said, 0};
    write_frame(number, &text);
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

static int call_table(const qx_json* in, ft_text_buffer* out) {
  page_facts page;
  facts_read(in, &page);
  size_t frame_count = count_of(page.frame_numbers_in_strip_order);
  ft_append_text(out, "{\"state\":{");
  FOR_EACH_MEMBER(f, page.frame_numbers_in_strip_order) {
    if(f != page.frame_numbers_in_strip_order->first) ft_append_text(out, ",");
    ft_append_text(out, "\"");
    write_js_string_of_number(f->number, out);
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
      if(!first) ft_append_text(out, ",");
      write_json_number(n, out);
      first = false;
    }
  }
  unique_numbers started = {NULL, 0};
  size_t room = frame_count +
                count_of(page.written_frames) +
                count_of(page.scanning_frames);
  const qx_json* sources[] = {page.frame_numbers_in_strip_order,
                              page.written_frames, page.scanning_frames};
  for(size_t s = 0; s < 3; s++) {
    FOR_EACH_MEMBER(m, sources[s]) {
      if(is_number(m) &&
         is_frame_started(&page, m->number) &&
         !numbers_add(&started, m->number, room)) {
        return -1;
      }
    }
  }
  sort_ascending(&started);
  ft_append_text(out, "],\"started\":");
  write_numbers(&started, out);
  free(started.at);
  unique_numbers left = {NULL, 0};
  bool queued = false;
  room = 0;
  FOR_EACH_MEMBER(task, page.task_map) room += count_of(get(task, "frames"));
  FOR_EACH_MEMBER(task, page.task_map) {
    if(is_js_truthy(get(task, "closed")) || is(get(task, "kind"), "preview"))
      continue;
    if(is(get(task, "state"), "queued")) queued = true;
    FOR_EACH_MEMBER(m, get(task, "frames")) {
      if(is_number(m) &&
         (!js_includes_number(page.written_frames, m->number) ||
          js_includes_number(page.rescan_frames, m->number)) &&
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
  FOR_EACH_MEMBER(f, page.frame_numbers_in_strip_order) {
    if(f != page.frame_numbers_in_strip_order->first) ft_append_text(out, ",");
    ft_append_text(out, "\"");
    write_js_string_of_number(f->number, out);
    ft_append_text(out, "\":{\"next\":");
    const qx_json* next = next_pending_frame_wrapping(&page, index);
    if(next != NULL) {
      write_json_number(next->number, out);
    } else {
      ft_append_text(out, "null");
    }
    static const char* const DECISIONS[] = {"confirmed", "skipped", "pending"};
    for(size_t d = 0; d < 3; d++) {
      ft_append_format(out, ",\"%s\":", DECISIONS[d]);
      write_decision(&page, f->number, DECISIONS[d], out);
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
  ft_append_text(out, "}}");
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
  if(!*first) ft_append_text(out, ",");
  *first = false;
  qx_json_write_string(key, out);
  ft_append_text(out, ":");
}

static void write_member(const char* key, const qx_json* value_or_undefined,
                         bool* first, ft_text_buffer* out,
                         ft_text_buffer* undefined_paths) {
  const qx_json* value = value_or_undefined;
  if(value == NULL) {
    ft_append_format(undefined_paths, ",[\"%s\"]", key);
    return;
  }
  write_key_with_comma_unless_first(key, first, out);
  qx_json_write(value, out);
}

static void write_or_empty_list_when_falsy(const qx_json* value,
                                           ft_text_buffer* out) {
  if(is_js_truthy(value)) {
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
  write_json_number(id, out);
  ft_append_text(out, "]");
}

static bool in_snapshot(const qx_json* snapshot, double id) {
  FOR_EACH_MEMBER(x, snapshot) {
    const qx_json* x_id = get(x, "id");
    if(is_number(x_id) && x_id->number == id) return true;
  }
  return false;
}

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
  write_key_with_comma_unless_first("op", &first, out);
  ft_append_text(out,
                 is(get(x, "kind"), "preview") ? "\"preview\"" : "\"scan\"");
  write_member("name", get(x, "name"), &first, out, &undefined);
  write_member("state", get(x, "state"), &first, out, &undefined);
  write_member("srv", get(x, "state"), &first, out, &undefined);
  write_member("frames", get(x, "frames"), &first, out, &undefined);
  write_member("body", get(k, "body"), &first, out, &undefined);
  write_member("keys", get(k, "keys"), &first, out, &undefined);
  write_key_with_comma_unless_first("sharp", &first, out);
  write_or_empty_list_when_falsy(get(k, "sharp"), out);
  write_key_with_comma_unless_first("more", &first, out);
  write_or_empty_list_when_falsy(get(k, "more"), out);
  write_member("wait", get(k, "wait"), &first, out, &undefined);
  const qx_json* fm = get(k, "fm");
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

static int call_step(const qx_json* in, ft_text_buffer* out) {
  const qx_json* q = get(in, "q");
  const qx_json* last = get(in, "last");
  const qx_json* snapshot = get(q, "tasks");
  const qx_json* rev = get(q, "rev");
  const qx_json* last_rev = get(last, "rev");
  ft_append_text(out, "{\"do\":[");
  if(is_js_strictly_equal(get(q, "boot"), get(last, "boot")) &&
     is_number(rev) &&
     is_number(last_rev) &&
     rev->number < last_rev->number) {
    ft_append_text(out, "]}");
    return 0;
  }
  page_facts page;
  facts_read(in, &page);
  size_t room = count_of(page.task_map) + count_of(snapshot);
  task* tasks = calloc(room + 1, sizeof *tasks);
  if(tasks == NULL) return -1;
  size_t count = 0;
  const qx_json* live = get(in, "live");
  bool new_run = get(last, "boot") != NULL &&
                 !is_js_strictly_equal(get(q, "boot"), get(last, "boot"));
  if(new_run) {
    ft_append_text(out, "[\"newRun\"],");
    live = NULL;
  } else {
    FOR_EACH_MEMBER(j, page.task_map) {
      const qx_json* wait = get(j, "wait");
      tasks[count++] = (task){
        .id = is_number(get(j, "id")) ? get(j, "id")->number : NAN,
        .kind = get(j, "kind"),
        .state = get(j, "state"),
        .closed = is_js_truthy(get(j, "closed")),
        .ending = is_js_truthy(get(j, "ending")),
        .has_wait = wait != NULL && wait->type == QX_JSON_ARRAY,
        .wait_crops_or_undefined = wait != NULL ? wait->first : NULL,
        .has_body = is_js_truthy(get(j, "body")),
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
      if(!first) ft_append_text(out, ",");
      qx_json_write(id, out);
      first = false;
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
  if(!is_js_truthy(strip) || !is_js_truthy(get(in, "review"))) goto end;
  if(!is_js_truthy(get(in, "control"))) {
    ft_append_text(out, ",[\"viewer\"]");
    goto end;
  }
  if(!is_js_strictly_equal(get(in, "reviewed"), strip)) goto end;
  const qx_json* kept = first_of(get(in, "kept"));
  const qx_json* took_over = get(in, "took_over");
  bool preview_live = is_js_truthy(get(in, "preview_live"));
  const qx_json* now = get(in, "now");
  for(const qx_json* x = snapshot ? snapshot->first : NULL; x != NULL;
      x = x->next, kept = kept ? kept->next : NULL) {
    if(!is_js_strictly_equal(get(x, "strip"), strip)) continue;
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
        .has_wait = is_js_truthy(wait),
        .wait_crops_or_undefined =
          wait != NULL && wait->type == QX_JSON_ARRAY ? wait->first : NULL,
        .has_body = is_js_truthy(get(k, "body")),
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
              ft_append_text(out, ",[\"fail\",");
              write_json_number(n->number, out);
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
    write_json_number(id, out);
    ft_append_text(out, ",{");
    write_member("srv", state, &none, out, &undefined);
    write_member("reason", get(x, "reason"), &none, out, &undefined);
    write_member("crops", crops, &none, out, &undefined);
    bool stamps_wait_first_seen_waiting_for_these_crops =
      is(state, "waiting") &&
      (!j->has_wait ||
       !is_js_strictly_equal(j->wait_crops_or_undefined, crops));
    if(stamps_wait_first_seen_waiting_for_these_crops) {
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
      write_json_number(id, out);
      ft_append_text(out, ",{\"ending\":1},[]]");
      write_task_action("done", id, out);
    }
  }
  for(size_t i = 0; i < count; i++) {
    if(is(tasks[i].state, "queued") &&
       tasks[i].id < top &&
       !in_snapshot(snapshot, tasks[i].id)) {
      write_task_action("drop", tasks[i].id, out);
    }
  }
  ft_append_text(out, ",[\"show\"]");
  if(is_js_truthy(get(in, "full")) && freed)
    ft_append_text(out, ",[\"start\"]");
end:
  free(tasks);
  ft_append_text(out, "]}");
  return rc;
}

static void write_while_away_text(ft_text_buffer* out,
                                  const void* null_ended_records) {
  const qx_json* const* said = null_ended_records;
  ft_append_text(out, "while away: ");
  for(size_t i = 0; said[i] != NULL; i++) {
    const qx_json* r = said[i];
    if(i > 0) ft_append_text(out, ", ");
    ft_append_text(out, "frame ");
    write_js_string_of(get(r, "frame"), out);
    ft_append_text(out, " ");
    write_js_string_of(get(r, "result"), out);
    if(is_js_truthy(get(r, "reason"))) {
      ft_append_text(out, " (");
      write_js_string_of(get(r, "reason"), out);
      ft_append_text(out, ")");
    }
  }
}

static double low_16_bits_of_task_id(double task_id) {
  return (double)(js_to_int32(task_id) & 0xffff);
}

static const qx_json* task_whose_low_16_id_bits_are_the_records_id(
  const page_facts* page, const qx_json* r) {
  const qx_json* r_id = get(r, "id");
  FOR_EACH_MEMBER(t, page->task_map) {
    const qx_json* id = get(t, "id");
    if(is_number(id) &&
       is_number(r_id) &&
       low_16_bits_of_task_id(id->number) == r_id->number) {
      return t;
    }
  }
  return NULL;
}

static int call_recover(const qx_json* in, ft_text_buffer* out) {
  page_facts page;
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
  ft_append_text(out, "{\"said\":[");
  size_t said_count = 0;
  const qx_json* key = first_of(get(in, "keys"));
  size_t index = 0;
  FOR_EACH_MEMBER(r, ring) {
    const qx_json* j =
      is_js_strictly_equal(get(r, "boot"), get(in, "boot"))
        ? task_whose_low_16_id_bits_are_the_records_id(&page, r)
        : NULL;
    const qx_json* frame = get(r, "frame");
    bool skip = !is(get(r, "kind"), "share") ||
                (is_number(frame) &&
                 js_includes_number(page.written_frames, frame->number)) ||
                (j != NULL && !is_js_truthy(get(j, "seenEnded")));
    FOR_EACH_MEMBER(k, get(in, "said"))
    skip = skip || is_js_strictly_equal(k, key);
    for(size_t i = 0; i < said_count; i++)
      skip = skip || is_js_strictly_equal(said_keys[i], key);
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
    rc = write_as_json_string(out, write_while_away_text, said);
  } else {
    ft_append_text(out, "\"\"");
  }
  free(said);
  const qx_json* q = get(in, "q");
  ft_append_text(out, ",\"left\":[");
  bool first = true;
  FOR_EACH_MEMBER(f, page.frame_numbers_in_strip_order) {
    double n = f->number;
    bool busy = false;
    FOR_EACH_MEMBER(x, get(q, "tasks")) {
      if(!is_js_strictly_equal(get(x, "strip"), get(in, "strip")) ||
         ended(get(x, "state")) ||
         !js_includes_number(get(x, "frames"), n)) {
        continue;
      }
      const qx_json* x_id = get(x, "id");
      bool over = false;
      FOR_EACH_MEMBER(r, ring) {
        over = over ||
               (is_js_strictly_equal(get(r, "boot"), get(q, "boot")) &&
                is_number(x_id) &&
                is_number(get(r, "id")) &&
                get(r, "id")->number == low_16_bits_of_task_id(x_id->number));
      }
      busy = busy || !over;
    }
    FOR_EACH_MEMBER(w, get(in, "writing"))
    busy = busy || js_includes_number(w, n);
    if(is(decision_of_frame(&page, n), "confirmed") &&
       !js_includes_number(page.written_frames, n) &&
       first_open_window_task_of_frame(&page, n) == NULL &&
       !busy &&
       !js_includes_number(get(in, "led_failed"), n)) {
      if(!first) ft_append_text(out, ",");
      write_json_number(n, out);
      first = false;
    }
  }
  ft_append_text(out, "]}");
  return rc;
}

uint32_t qx_queue_hash_label(const char* label, size_t length) {
  const unsigned char* bytes = (const unsigned char*)label;
  uint32_t hash = FNV1A_32_OFFSET_BASIS;
  for(size_t i = 0; i < length; i++) {
    hash ^= bytes[i];
    hash *= FNV1A_32_PRIME;
  }
  return hash;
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
  uint32_t hash = qx_queue_hash_label(label->string, label->string_length);
  size_t index = 0;
  bool first = true;
  FOR_EACH_MEMBER(r, ledger) {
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

static bool is_window_name(const qx_json* name, size_t* frame_digits_end) {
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
  *frame_digits_end = (size_t)(at - name->string);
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
  FOR_EACH_MEMBER(w, wholes) {
    size_t frame_digits_end = 0;
    if(count_of(w) == 3 && is_window_name(w->first, &frame_digits_end)) {
      size_t slot = 0;
      while(slot < kept_count &&
            !is_js_strictly_equal(kept[slot]->first, w->first))
        slot++;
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

static double digits_value(const char* at, const char* end) {
  double value = 0;
  for(; at < end; at++) value = value * 10 + (*at - '0');
  return value;
}

static void add_name_once(const qx_json* value, const qx_json** names,
                          size_t* count) {
  for(size_t i = 0; i < *count; i++)
    if(is_js_strictly_equal(names[i], value)) return;
  names[(*count)++] = value;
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
  size_t count = count_of(spools);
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
      size_t frame_digits_end = 0;
      if(!is_window_name(name, &frame_digits_end)) break;
      for(size_t at = 1; at + 2 <= frame_digits_end && !keep; at += 3)
        keep = !js_includes_number(
          landed, digits_value(name->string + at, name->string + at + 2));
      break;
    }
    if(keep) {
      add_name_once(name, have, &have_count);
    } else {
      add_name_once(name, gone, &gone_count);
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
      write_frame(n, out);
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
