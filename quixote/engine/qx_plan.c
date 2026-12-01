/* SPDX-License-Identifier: GPL-2.0-or-later */
/* qx_plan: the review's planning of a strip's windows (qx_plan.h). */
#include "qx_plan.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "ft_text.h"
#include "qx_json.h"

/* a text's writer, run twice: counted, then filled */
typedef void write_function(const void* context, ft_text_buffer* buffer);

static char* text_of(write_function* write, const void* context,
                     ft_err* error) {
  ft_text_buffer count = {NULL, 0, 0};
  write(context, &count);
  char* text = malloc(count.length + 1);
  if(text == NULL) {
    ft_fail(error, "out of memory");
    return NULL;
  }
  ft_text_buffer fill = {text, count.length + 1, 0};
  write(context, &fill);
  return text;
}

int32_t qx_plan_to_int32(double number) {
  if(!isfinite(number)) return 0;
  double whole = fmod(trunc(number), 4294967296.0);
  if(whole < 0) whole += 4294967296.0;
  if(whole >= 2147483648.0) whole -= 4294967296.0;
  return (int32_t)whole;
}

double qx_plan_round(double number) {
  double below = floor(number);
  double rounded = number - below >= 0.5 ? below + 1 : below;
  /* JS keeps the sign of what rounds to 0 */
  return rounded == 0 ? copysign(0.0, number) : rounded;
}

/* a value as JS's || sees it (NULL: undefined) */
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

/* a value as a number passed to wasm (NULL: undefined, NaN) */
static double number_of(const qx_json* value) {
  if(value == NULL) return NAN;
  if(value->type == QX_JSON_NUMBER) return value->number;
  if(value->type == QX_JSON_BOOL) return value->is_true ? 1 : 0;
  return value->type == QX_JSON_NULL ? 0 : NAN;
}

/* a number as JS's String writes it: whole numbers exactly, others as
 * the shortest %g that reads back (the page's numbers here are whole) */
static void write_js_number(double number, ft_text_buffer* buffer) {
  if(number == 0) {
    ft_append_text(buffer, "0");
  } else if(number == floor(number)) {
    qx_json_write_js_whole(number, buffer);
  } else {
    char text[32];
    for(int digits = 1; digits <= 17; digits++) {
      ft_text_buffer try_buffer = {text, sizeof text, 0};
      ft_append_format(&try_buffer, "%.*g", digits, number);
      if(strtod(text, NULL) == number) break;
    }
    ft_append_text(buffer, text);
  }
}

/* a value as JS's + and join write it (joined: join's, where null and
 * undefined are "") */
static void write_js(const qx_json* value, ft_text_buffer* buffer,
                     bool joined) {
  if(value == NULL || value->type == QX_JSON_NULL) {
    if(joined == false) ft_append_text(buffer, value ? "null" : "undefined");
    return;
  }
  switch(value->type) {
    case QX_JSON_BOOL:
      ft_append_text(buffer, value->is_true ? "true" : "false");
      break;
    case QX_JSON_NUMBER:
      write_js_number(value->number, buffer);
      break;
    case QX_JSON_STRING:
      ft_append_text(buffer, value->string);
      break;
    case QX_JSON_ARRAY:
      for(const qx_json* m = value->first; m != NULL; m = m->next) {
        if(m != value->first) ft_append_text(buffer, ",");
        write_js(m, buffer, true);
      }
      break;
    case QX_JSON_NULL:
    case QX_JSON_OBJECT:
      ft_append_text(buffer, "[object Object]");
      break;
  }
}

/* "frame 1" / "frames 1, 2": review.js's what() of a window */
static void write_what(const qx_json* frames, ft_text_buffer* buffer) {
  ft_append_text(buffer, frames->count > 1 ? "frames " : "frame ");
  for(const qx_json* m = frames->first; m != NULL; m = m->next) {
    if(m != frames->first) ft_append_text(buffer, ", ");
    write_js(m, buffer, true);
  }
}

/* a number as JSON that reads back the same double */
static void write_number(double number, ft_text_buffer* buffer) {
  ft_append_format(buffer, "%.17g", number);
}

/* ,"key":value (first: no comma) */
static void write_key(const char* key, bool first, ft_text_buffer* buffer) {
  if(first == false) ft_append_text(buffer, ",");
  qx_json_write_string(key, buffer);
  ft_append_text(buffer, ":");
}

/* ,"key":value when value is there (JSON has no undefined) */
static void write_member(const char* key, const qx_json* value,
                         ft_text_buffer* buffer) {
  if(value == NULL) return;
  write_key(key, false, buffer);
  qx_json_write(value, buffer);
}

/* whether list (an array) holds the string text */
static bool holds(const qx_json* list, const char* text, size_t length) {
  if(list == NULL || list->type != QX_JSON_ARRAY) return false;
  for(const qx_json* m = list->first; m != NULL; m = m->next) {
    if(m->type == QX_JSON_STRING &&
       m->string_length == length &&
       memcmp(m->string, text, length) == 0)
      return true;
  }
  return false;
}

/* the member of object named number as JS's String names it */
static qx_json* member_at(const qx_json* object, double number) {
  char key[32];
  ft_text_buffer buffer = {key, sizeof key, 0};
  write_js_number(number, &buffer);
  return qx_json_get(object, key);
}

static qx_json* parse(const char* text, size_t length, ft_err* error) {
  if(text == NULL) {
    ft_fail(error, "plan: no JSON");
    return NULL;
  }
  return qx_json_parse(text, length, error);
}

/* ------------------------------------------------------------ sizes */

int qx_plan_sizes_read(const char* text, size_t length, qx_plan_sizes* sizes,
                       ft_err* error) {
  *sizes = (qx_plan_sizes){NULL, NULL, 0, false};
  qx_json* spec = parse(text, length, error);
  if(spec == NULL) return -1;
  const qx_json* frames = qx_json_get(spec, "frames");
  if(frames == NULL || frames->type != QX_JSON_ARRAY) {
    qx_json_free(spec);
    return ft_fail(error, "plan: no frames");
  }
  size_t count = frames->count;
  sizes->px = malloc((count ? count : 1) * sizeof *sizes->px);
  sizes->peeks = malloc((count ? count : 1) * sizeof *sizes->peeks);
  if(sizes->px == NULL || sizes->peeks == NULL) {
    qx_json_free(spec);
    qx_plan_sizes_free(sizes);
    return ft_fail(error, "out of memory");
  }
  const qx_json* planned = qx_json_get(spec, "planned");
  const qx_json* pairs = qx_json_get(spec, "px");
  bool is_any = false;
  for(const qx_json* f = frames->first; f != NULL; f = f->next) {
    double n = number_of(f);
    double px = 0;
    bool is_planned = false;
    for(const qx_json* p = planned ? planned->first : NULL; p; p = p->next)
      is_planned = is_planned || number_of(p) == n;
    /* ppiOf: the frame's, else the scan's; pxOf: the engine's for it */
    const qx_json* ppi = member_at(qx_json_get(spec, "ppi"), n);
    if(truthy(ppi) == false) ppi = qx_json_get(spec, "scan_ppi");
    for(const qx_json* p = pairs ? pairs->first : NULL; p && is_planned;
        p = p->next) {
      const qx_json* key = p->first;
      bool is_same = key != NULL &&
                     ppi != NULL &&
                     key->type == QX_JSON_NUMBER &&
                     ppi->type == QX_JSON_NUMBER &&
                     key->number == ppi->number;
      if(is_same && truthy(key->next)) px = number_of(key->next);
      if(is_same) break;
    }
    const qx_json* peek = member_at(qx_json_get(spec, "peek"), n);
    if(peek == NULL || peek->type == QX_JSON_NULL)
      peek = qx_json_get(spec, "peek_on");
    sizes->px[sizes->count] = px;
    sizes->peeks[sizes->count] = qx_plan_to_int32(number_of(peek));
    sizes->count++;
    is_any = is_any || px > 0;
  }
  sizes->is_empty = truthy(qx_json_get(spec, "some")) && is_any == false;
  qx_json_free(spec);
  return 0;
}

void qx_plan_sizes_free(qx_plan_sizes* sizes) {
  free(sizes->px);
  free(sizes->peeks);
  *sizes = (qx_plan_sizes){NULL, NULL, 0, false};
}

/* ------------------------------------------------------------ dofs */

static void write_dofs(const void* context, ft_text_buffer* buffer) {
  const qx_json* frames = context;
  bool first = true;
  ft_append_text(buffer, "{");
  for(const qx_json* f = frames ? frames->first : NULL; f; f = f->next) {
    const qx_json* dof = qx_json_get(f, "dof");
    if(truthy(qx_json_get(f, "group")) == false) continue;
    char key[32];
    ft_text_buffer key_buffer = {key, sizeof key, 0};
    write_js(qx_json_get(f, "n"), &key_buffer, false);
    write_key(key, first, buffer);
    if(dof != NULL) {
      qx_json_write(dof, buffer);
    } else {
      ft_append_text(buffer, "null");
    }
    first = false;
  }
  ft_append_text(buffer, "}");
}

char* qx_plan_dofs(const char* job_json, size_t length, ft_err* error) {
  qx_json* job = parse(job_json, length, error);
  if(job == NULL) return NULL;
  char* text = text_of(write_dofs, qx_json_get(job, "frames"), error);
  qx_json_free(job);
  return text;
}

/* ------------------------------------------------------------ task */

/* the first frame of a window's name (review.js's WIN:
 * w<NN>(.<NN>)*_h<8 hex>(_g<k>)?), or -1 when it is none */
static int window_first_frame(const qx_json* name) {
  if(name == NULL || name->type != QX_JSON_STRING) return -1;
  const char* s = name->string;
  size_t length = name->string_length, at = 1;
  if(length < 3 || s[0] != 'w') return -1;
  /* two digits, then .<two digits> while they come */
  for(;;) {
    bool is_pair = at + 2 <= length &&
                   s[at] >= '0' &&
                   s[at] <= '9' &&
                   s[at + 1] >= '0' &&
                   s[at + 1] <= '9';
    if(is_pair == false) return -1;
    at += 2;
    if(at >= length || s[at] != '.') break;
    at++;
  }
  if(at + 10 > length || s[at] != '_' || s[at + 1] != 'h') return -1;
  for(size_t k = at + 2; k < at + 10; k++) {
    bool is_hex = (s[k] >= '0' && s[k] <= '9') || (s[k] >= 'a' && s[k] <= 'f');
    if(is_hex == false) return -1;
  }
  at += 10;
  if(at < length) {
    if(at + 3 > length || s[at] != '_' || s[at + 1] != 'g') return -1;
    for(at += 2; at < length; at++)
      if(s[at] < '0' || s[at] > '9') return -1;
  }
  return (s[1] - '0') * 10 + (s[2] - '0');
}

/* what a task's record is made of */
typedef struct task_parts {
  /* the input and its task */
  const qx_json* in;
  const qx_json* t;
  /* the name it posts under */
  const char* name;
  /* t.task's frames */
  const qx_json* frames;
  /* the window's first frame */
  int frame;
} task_parts;

/* the posted body: t.task with its name */
static void write_body(const task_parts* p, ft_text_buffer* buffer) {
  const qx_json* task = qx_json_get(p->t, "task");
  bool has_name = false;
  ft_append_text(buffer, "{");
  for(const qx_json* m = task ? task->first : NULL; m; m = m->next) {
    if(task->type != QX_JSON_OBJECT) break;
    write_key(m->key, m == task->first, buffer);
    if(strcmp(m->key, "name") == 0) {
      qx_json_write_string(p->name, buffer);
      has_name = true;
    } else {
      qx_json_write(m, buffer);
    }
  }
  if(has_name == false) {
    write_key(
      "name",
      task == NULL || task->first == NULL || task->type != QX_JSON_OBJECT,
      buffer);
    qx_json_write_string(p->name, buffer);
  }
  ft_append_text(buffer, "}");
}

/* a record's member from the task: key, from t[from] (NULL: from dof,
 * the window's depth of field: its first frame's); otherwise NULL: as
 * it is (none when t has none), else t[from] || otherwise */
typedef struct record_field {
  const char* key;
  const char* from;
  const char* otherwise;
} record_field;

static const record_field FIELDS[] = {
  {"keys", "keys", NULL},          {"src", "source", NULL},
  {"bucket", "bucket", NULL},      {"scan", "scan", NULL},
  {"step", "step", NULL},          {"width", "width", "0"},
  {"reference", "reference", "0"}, {"typical", "typical", "0"},
  {"lean", "lean", "1"},           {"frame", "frame", "0"},
  {"band", "band", NULL},          {"dof", NULL, "0"}};

static void write_task(const void* context, ft_text_buffer* buffer) {
  const task_parts* p = context;
  const qx_json* t = p->t;
  const qx_json* window = qx_json_get(qx_json_get(t, "task"), "window");
  const qx_json* scan = qx_json_get(t, "scan");
  ft_append_text(buffer, "{\"record\":{\"kind\":\"share\",\"op\":\"scan\"");
  write_key("name", false, buffer);
  qx_json_write_string(p->name, buffer);
  ft_append_text(buffer, ",\"state\":\"queued\",\"srv\":\"queued\"");
  write_member("frames", p->frames, buffer);
  write_key("body", false, buffer);
  write_body(p, buffer);
  for(size_t k = 0; k < sizeof FIELDS / sizeof *FIELDS; k++) {
    const record_field* f = &FIELDS[k];
    const qx_json* value = f->from
                             ? qx_json_get(t, f->from)
                             : member_at(qx_json_get(p->in, "dofs"), p->frame);
    if(f->otherwise == NULL) {
      write_member(f->key, value, buffer);
    } else {
      write_key(f->key, false, buffer);
      if(truthy(value)) {
        qx_json_write(value, buffer);
      } else {
        ft_append_text(buffer, f->otherwise);
      }
    }
  }
  write_member("rescan", qx_json_get(p->in, "rescan"), buffer);
  ft_append_text(buffer, ",\"sharp\":[],\"more\":[]},\"say\":");
  /* rule 9: this holder's history says its frames need no crops here */
  if(truthy(qx_json_get(t, "skipped"))) {
    char said[256];
    ft_text_buffer say = {said, sizeof said, 0};
    write_what(p->frames, &say);
    ft_append_text(&say, " \xc2\xb7 focus ");
    if(scan && scan->type == QX_JSON_NUMBER && scan->number > 0)
      ft_append_text(&say, "+");
    write_js(scan, &say, false);
    ft_append_text(&say,
                   " from history (the peek is not needed at this "
                   "resolution)");
    qx_json_write_string(said, buffer);
  } else {
    ft_append_text(buffer, "\"\"");
  }
  /* the scan records what its frames used (spec 9) */
  ft_append_text(buffer, ",\"focus\":");
  if(qx_json_string_is(qx_json_get(t, "source"), "offset")) {
    ft_append_text(buffer, "{\"offset\":");
    if(scan != NULL) {
      qx_json_write(scan, buffer);
    } else {
      ft_append_text(buffer, "null");
    }
    ft_append_text(buffer, ",\"scale\":");
    write_number(number_of(qx_json_get(window, "ppi")) *
                   number_of(qx_json_get(window, "bin")),
                 buffer);
    ft_append_text(buffer, ",\"source\":\"offset\"}");
  } else {
    ft_append_text(buffer, "null");
  }
  /* the queue full (507): the frames asked wait */
  const qx_json* asked = qx_json_get(p->in, "asked");
  char said[256];
  ft_text_buffer full = {said, sizeof said, 0};
  ft_append_text(&full, "the queue is full: frame");
  ft_append_text(&full, asked && asked->count > 1 ? "s " : " ");
  for(const qx_json* m = asked ? asked->first : NULL; m; m = m->next) {
    if(m != asked->first) ft_append_text(&full, ", ");
    write_js(m, &full, true);
  }
  ft_append_text(&full, " wait for a task to end");
  ft_append_text(buffer, ",\"full\":");
  qx_json_write_string(said, buffer);
  ft_append_text(buffer, "}");
}

/* the name it posts under: t.name, else <name>_g<k> (k from 1, the
 * first not done) -> name (NUL-terminated, room for the suffix) */
static void rescan_name(const qx_json* name, const qx_json* wins, char* text,
                        size_t size) {
  for(long g = 1;; g++) {
    ft_text_buffer buffer = {text, size, 0};
    ft_append_text(&buffer, name->string);
    ft_append_format(&buffer, "_g%ld", g);
    if(holds(wins, text, buffer.length) == false) return;
  }
}

char* qx_plan_task(const char* text, size_t length, ft_err* error) {
  qx_json* in = parse(text, length, error);
  if(in == NULL) return NULL;
  task_parts p = {in, qx_json_get(in, "task"), NULL, NULL, 0};
  const qx_json* name = qx_json_get(p.t, "name");
  const qx_json* wins = qx_json_get(in, "wins");
  char* out = NULL;
  char renamed[96];
  p.frame = window_first_frame(name);
  p.frames = qx_json_get(qx_json_get(p.t, "task"), "frames");
  if(p.frame < 0 || name->string_length > 64) {
    ft_fail(error, "plan: a task's name is no window's");
  } else if(p.frames == NULL || p.frames->type != QX_JSON_ARRAY) {
    ft_fail(error, "plan: a task without frames");
  } else if(holds(qx_json_get(in, "open"), name->string, name->string_length) ||
            (holds(wins, name->string, name->string_length) &&
             truthy(qx_json_get(in, "rescan")) == false)) {
    /* open already, or done and not asked again */
    out = malloc(sizeof "null");
    if(out != NULL) memcpy(out, "null", sizeof "null");
    if(out == NULL) ft_fail(error, "out of memory");
  } else {
    p.name = name->string;
    if(holds(wins, name->string, name->string_length)) {
      rescan_name(name, wins, renamed, sizeof renamed);
      p.name = renamed;
    }
    out = text_of(write_task, &p, error);
  }
  qx_json_free(in);
  return out;
}

/* ------------------------------------------------------------ band */

static void write_band(const void* context, ft_text_buffer* buffer) {
  const double* band = context;
  ft_append_text(buffer, "{\"y0\":");
  write_number(band[0], buffer);
  ft_append_text(buffer, ",\"ny\":");
  write_number(band[1], buffer);
  ft_append_text(buffer, ",\"x0\":");
  write_number(band[2], buffer);
  ft_append_text(buffer, ",\"nx\":");
  write_number(band[3], buffer);
  ft_append_text(buffer, "}");
}

char* qx_plan_band(const double numbers[8], ft_err* error) {
  double ppi = numbers[0], bin = numbers[1];
  /* um to the scan's lines and pixels (25400 um an inch); the colour
   * rows' alignment drops 12 / bin lines: a margin each side */
  double per = ppi / 25400, margin = ceil(12 / bin) + 1;
  double y0 = floor((numbers[5] - numbers[3]) * per) - margin;
  double x0 = floor((numbers[4] - numbers[2]) * per);
  double band[4] = {y0 > 0 ? y0 : 0, ceil(numbers[7] * per) + 2 * margin,
                    x0 > 0 ? x0 : 0, floor(numbers[6] * per)};
  for(int k = 0; k < 4; k++) {
    if(!isfinite(band[k])) {
      ft_fail(error, "band: the window and its crop in um");
      return NULL;
    }
  }
  return text_of(write_band, band, error);
}

/* ------------------------------------------------------------ sharp */

int qx_plan_sharp_read(const char* text, size_t length, qx_plan_sharp* sharp,
                       ft_err* error) {
  *sharp = (qx_plan_sharp){NULL, NULL, 0, -INFINITY};
  qx_json* list = parse(text, length, error);
  if(list == NULL) return -1;
  size_t count = list->type == QX_JSON_ARRAY ? list->count : 0;
  sharp->offsets = malloc((count ? count : 1) * sizeof *sharp->offsets);
  sharp->scores = malloc((count ? count : 1) * sizeof *sharp->scores);
  int rc = 0;
  if(list->type != QX_JSON_ARRAY) rc = ft_fail(error, "sweep: no crops");
  if(rc == 0 && (sharp->offsets == NULL || sharp->scores == NULL))
    rc = ft_fail(error, "out of memory");
  for(const qx_json* m = list->first; m != NULL && rc == 0; m = m->next) {
    if(m->type != QX_JSON_ARRAY) {
      rc = ft_fail(error, "sweep: a crop is no [offset, score]");
      break;
    }
    const qx_json* offset = m->first;
    const qx_json* score = offset ? offset->next : NULL;
    sharp->offsets[sharp->count] = number_of(offset);
    sharp->scores[sharp->count] =
      score == NULL || score->type == QX_JSON_NULL ? NAN : number_of(score);
    /* the best: Math.max of v || 0 */
    double best = truthy(score) ? number_of(score) : 0;
    if(best > sharp->best || isnan(best)) sharp->best = best;
    sharp->count++;
  }
  qx_json_free(list);
  if(rc != 0) qx_plan_sharp_free(sharp);
  return rc;
}

void qx_plan_sharp_free(qx_plan_sharp* sharp) {
  free(sharp->offsets);
  free(sharp->scores);
  *sharp = (qx_plan_sharp){NULL, NULL, 0, -INFINITY};
}

double qx_plan_found_offset(const char* found, size_t length) {
  qx_json* value = found ? qx_json_parse(found, length, NULL) : NULL;
  double peak = number_of(qx_json_get(value, "peak"));
  qx_json_free(value);
  return qx_plan_round(peak);
}

/* ------------------------------------------------------------ after */

typedef struct after_parts {
  /* ftw_search_after's result, the search's, the frames said */
  const qx_json* after;
  const qx_json* found;
  const char* what;
  /* the band's score, the crops' best */
  double score, best;
} after_parts;

static void write_after(const void* context, ft_text_buffer* buffer) {
  const after_parts* p = context;
  const qx_json* a = p->after;
  double off = number_of(qx_json_get(a, "off"));
  double dof = number_of(qx_json_get(a, "dof"));
  /* the window's band unlike the crops (its score under half or over
   * twice their best), or a fit more than 2 DOF95 off the search's own
   * peak: it says nothing, kept as found */
  bool is_trusted = truthy(qx_json_get(a, "none")) == false &&
                    off <= 2 * dof &&
                    p->score >= p->best / 2 &&
                    p->score <= p->best * 2;
  bool is_soft = truthy(qx_json_get(a, "soft"));
  ft_append_text(buffer, "{\"say\":");
  if(is_trusted && is_soft) {
    char said[256];
    ft_text_buffer say = {said, sizeof said, 0};
    ft_append_text(&say, p->what);
    ft_append_text(&say, ": its focus was off by ");
    write_js_number(off, &say);
    ft_append_text(&say, " steps (more than DOF95/2 = ");
    write_js_number(qx_plan_round(dof / 2), &say);
    ft_append_text(&say, "): soft, rescan it");
    qx_json_write_string(said, buffer);
  } else {
    ft_append_text(buffer, "\"\"");
  }
  if(is_trusted == false) {
    write_member("peak", qx_json_get(p->found, "peak"), buffer);
    write_member("top", qx_json_get(p->found, "top"), buffer);
    write_member("width", qx_json_get(p->found, "width"), buffer);
  } else {
    /* the band's in-focus score: its own when it was in focus; soft,
     * the fit's top */
    write_member("peak", qx_json_get(a, "peak"), buffer);
    write_key("top", false, buffer);
    if(is_soft && qx_json_get(a, "top") != NULL) {
      qx_json_write(qx_json_get(a, "top"), buffer);
    } else if(is_soft) {
      ft_append_text(buffer, "null");
    } else {
      write_number(p->score, buffer);
    }
    const qx_json* width = qx_json_get(a, "width");
    write_member(
      "width", truthy(width) ? width : qx_json_get(p->found, "width"), buffer);
  }
  write_member("crops", qx_json_get(p->found, "crops"), buffer);
  ft_append_text(buffer, "}");
}

char* qx_plan_after(const char* after, size_t after_length, double score,
                    double best, const char* found, size_t found_length,
                    const char* what, ft_err* error) {
  qx_json* a = parse(after, after_length, error);
  qx_json* f = a ? parse(found, found_length, error) : NULL;
  char* text = NULL;
  if(f != NULL) {
    after_parts p = {a, f, what, score, best};
    text = text_of(write_after, &p, error);
  }
  qx_json_free(a);
  qx_json_free(f);
  return text;
}

/* ------------------------------------------------------------ answer */

typedef struct answer_parts {
  /* ftw_search_decide's result, the frames said */
  const qx_json* d;
  const char* what;
  /* the window's depth of field, ppi and bin */
  double dof, ppi, bin;
} answer_parts;

static void write_answer(const void* context, ft_text_buffer* buffer) {
  const answer_parts* p = context;
  const qx_json* d = p->d;
  const qx_json* peak = qx_json_get(d, "peak");
  char said[256];
  ft_text_buffer say = {said, sizeof said, 0};
  ft_append_text(buffer, "{");
  for(const qx_json* m = d->first; m != NULL; m = m->next) {
    write_key(m->key, m == d->first, buffer);
    qx_json_write(m, buffer);
  }
  const qx_json* next = qx_json_get(d, "next");
  if(next != NULL && next->type != QX_JSON_NULL) {
    ft_append_text(buffer, "}");
    return;
  }
  ft_append_text(&say, p->what);
  if(peak != NULL && peak->type != QX_JSON_NULL) {
    double offset = qx_plan_round(number_of(peak));
    double half = p->dof != 0 && !isnan(p->dof) ? qx_plan_round(p->dof / 2) : 0;
    const qx_json* crops = qx_json_get(d, "crops");
    ft_append_text(&say, " \xc2\xb7 focus ");
    if(offset > 0) ft_append_text(&say, "+");
    write_js_number(offset, &say);
    ft_append_text(&say, " (");
    write_js(crops, &say, false);
    ft_append_text(&say, number_of(crops) > 1 ? " crops)" : " crop)");
    if(half != 0) {
      ft_append_text(&say, " \xc2\xb7 DOF \xc2\xb1");
      write_js_number(half, &say);
      ft_append_text(&say, " steps");
    }
    ft_append_text(buffer, ",\"offset\":");
    write_number(offset, buffer);
    ft_append_text(buffer, ",\"half\":");
    write_number(half, buffer);
    ft_append_text(buffer, ",\"focus\":{\"offset\":");
    write_number(offset, buffer);
    ft_append_text(buffer, ",\"scale\":");
    write_number(p->ppi * p->bin, buffer);
    ft_append_text(buffer, ",\"source\":\"search\"}");
  } else {
    ft_append_text(&say, ": no focus peak (");
    write_js(qx_json_get(d, "none"), &say, false);
    ft_append_text(&say, "): not scanned; Confirm sends them again");
  }
  ft_append_text(buffer, ",\"say\":");
  qx_json_write_string(said, buffer);
  ft_append_text(buffer, "}");
}

char* qx_plan_answer(const char* decide, size_t length, double dof, double ppi,
                     double bin, const char* what, ft_err* error) {
  qx_json* d = parse(decide, length, error);
  if(d == NULL) return NULL;
  char* text = NULL;
  if(qx_json_is_object(d) == false) {
    ft_fail(error, "answer: the search's result is no object");
  } else {
    answer_parts p = {d, what, dof, ppi, bin};
    text = text_of(write_answer, &p, error);
  }
  qx_json_free(d);
  return text;
}

/* ------------------------------------------------------------ frames */

static void write_names(const void* context, ft_text_buffer* buffer) {
  const char* nn = context;
  ft_append_text(buffer, "{\"names\":[");
  for(int k = 1; k <= 999; k++) {
    ft_append_text(buffer, k == 1 ? "\"" : ",\"");
    ft_append_text(buffer, nn);
    if(k > 1) ft_append_format(buffer, "_%d", k);
    ft_append_text(buffer, "\"");
  }
  ft_append_text(buffer, "],\"full\":\"library: too many ");
  ft_append_text(buffer, nn);
  ft_append_text(buffer, " files\"}");
}

char* qx_plan_frame_names(double frame) {
  /* NN: String(n), padded to two with 0s */
  char nn[40];
  ft_text_buffer buffer = {nn + 1, sizeof nn - 1, 0};
  write_js_number(frame, &buffer);
  const char* from = nn + 1;
  if(buffer.length < 2) {
    nn[0] = '0';
    from = nn;
  }
  return text_of(write_names, from, NULL);
}

double qx_plan_split_cut(double x, double width, double cut, double tap_frame,
                         double tap_x, double frame) {
  /* the split line (hover), else the last tap on it (touch), else the
   * middle along */
  if(cut > x && cut < x + width) return cut;
  if(tap_frame == frame && tap_x > x && tap_x < x + width) return tap_x;
  return x + width / 2;
}
