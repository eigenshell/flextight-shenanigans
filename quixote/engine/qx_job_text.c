/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qx_job_text.h"

#include <stdlib.h>
#include <string.h>

#include "ft_text.h"
#include "qx_json.h"
#include "qx_text.h"

#define LARGEST_ARRAY_INDEX 4294967294.0

typedef struct line {
  const char* start;
  size_t length;
} line;

static bool next_line(const char* text, size_t length, size_t* line_start,
                      bool* is_past_last_line, line* out) {
  if(*is_past_last_line) return false;
  size_t start = *line_start;
  size_t end = start;
  while(end < length && text[end] != '\n') end++;
  out->start = text + start;
  out->length = end - start;
  if(end < length) {
    *line_start = end + 1;
  } else {
    *is_past_last_line = true;
  }
  return true;
}

static bool starts_with(const line* l, const char* prefix) {
  size_t length = strlen(prefix);
  return l->length >= length && memcmp(l->start, prefix, length) == 0;
}

static bool is_digit(char c) { return c >= '0' && c <= '9'; }

static bool read_decimal_digits(const line* l, size_t* at, double* number) {
  size_t start = *at;
  double value = 0;
  while(*at < l->length && is_digit(l->start[*at])) {
    value = value * 10 + (l->start[*at] - '0');
    (*at)++;
  }
  *number = value;
  return *at > start;
}

static bool is_frame_line(const line* l, bool must_be_whole_line,
                          double* number) {
  if(starts_with(l, "[frame ") == false) return false;
  size_t at = sizeof "[frame " - 1;
  if(read_decimal_digits(l, &at, number) == false) return false;
  if(at >= l->length || l->start[at] != ']') return false;
  return must_be_whole_line == false || at + 1 == l->length;
}

static bool read_number_after_prefix(const line* l, const char* prefix,
                                     double* number) {
  if(starts_with(l, prefix) == false) return false;
  size_t at = strlen(prefix);
  return read_decimal_digits(l, &at, number);
}

static bool is_js_word_character(char c) {
  return is_digit(c) ||
         (c >= 'a' && c <= 'z') ||
         (c >= 'A' && c <= 'Z') ||
         c == '_';
}

static bool is_user_type_line(const line* l) {
  const size_t USER_END = sizeof "type = user" - 1;
  return starts_with(l, "type = user") &&
         (l->length == USER_END ||
          is_js_word_character(l->start[USER_END]) == false);
}

bool qx_job_text_is_structural(const char* text, size_t length) {
  double highest = 0;
  double next = 0;
  bool has_user_frame = false;
  size_t at = 0;
  bool done = false;
  line l;
  while(next_line(text, length, &at, &done, &l)) {
    double number = 0;
    if(is_frame_line(&l, false, &number) && number > highest) {
      highest = number;
    }
    if(is_user_type_line(&l)) has_user_frame = true;
    if(read_number_after_prefix(&l, "next_frame = ", &number)) next = number;
  }
  return has_user_frame || next > highest + 1;
}

typedef struct frame_words {
  double number;
  line type;
  line window;
} frame_words;

typedef struct frame_list {
  frame_words* frames_in_order_first_seen;
  size_t count;
  size_t capacity;
} frame_list;

static bool is_space(char c) {
  return c == ' ' || c == '\t' || c == '\r' || c == '\v' || c == '\f';
}

static bool read_trimmed_value_before_hash(const line* l, const char* prefix,
                                           line* value) {
  if(starts_with(l, prefix) == false) return false;
  size_t start = strlen(prefix);
  size_t end = start;
  while(end < l->length && l->start[end] != '#') end++;
  while(start < end && is_space(l->start[start])) start++;
  while(end > start && is_space(l->start[end - 1])) end--;
  value->start = l->start + start;
  value->length = end - start;
  return true;
}

static frame_words* find_frame(const frame_list* list, double number) {
  for(size_t i = 0; i < list->count; i++) {
    if(list->frames_in_order_first_seen[i].number == number)
      return &list->frames_in_order_first_seen[i];
  }
  return NULL;
}

static int read_frames(const char* text, size_t length, frame_list* list) {
  static const line NONE = {"", 0};
  frame_words* current = NULL;
  size_t at = 0;
  bool done = false;
  line l;
  while(next_line(text, length, &at, &done, &l)) {
    double number = 0;
    if(is_frame_line(&l, true, &number)) {
      frame_words* frame = find_frame(list, number);
      if(frame == NULL) {
        if(list->count == list->capacity) {
          size_t capacity = list->capacity ? list->capacity * 2 : 16;
          frame_words* more =
            realloc(list->frames_in_order_first_seen, capacity * sizeof *more);
          if(more == NULL) return -1;
          list->frames_in_order_first_seen = more;
          list->capacity = capacity;
        }
        frame = &list->frames_in_order_first_seen[list->count++];
      }
      *frame = (frame_words){number, NONE, NONE};
      current = number != 0 ? frame : NULL;
      continue;
    }
    if(current == NULL) continue;
    line value;
    if(read_trimmed_value_before_hash(&l, "type = ", &value))
      current->type = value;
    if(read_trimmed_value_before_hash(&l, "window = ", &value))
      current->window = value;
  }
  return 0;
}

typedef struct keyed {
  double number;
  size_t place_in_text;
} keyed;

static int compare_in_object_keys_order(const void* a, const void* b) {
  const keyed* x = a;
  const keyed* y = b;
  bool x_index = x->number <= LARGEST_ARRAY_INDEX;
  bool y_index = y->number <= LARGEST_ARRAY_INDEX;
  if(x_index != y_index) return x_index ? -1 : 1;
  if(x_index && x->number != y->number) return x->number < y->number ? -1 : 1;
  if(x->place_in_text < y->place_in_text) return -1;
  return x->place_in_text > y->place_in_text ? 1 : 0;
}

static size_t put_numbers_in_object_keys_order(const frame_list* list,
                                               keyed* keys) {
  for(size_t i = 0; i < list->count; i++) {
    keys[i] = (keyed){list->frames_in_order_first_seen[i].number, i};
  }
  qsort(keys, list->count, sizeof *keys, compare_in_object_keys_order);
  return list->count;
}

static bool same_line(const line* a, const line* b) {
  return a->length == b->length && memcmp(a->start, b->start, a->length) == 0;
}

static bool same_words(const frame_words* a, const frame_words* b) {
  return same_line(&a->type, &b->type) && same_line(&a->window, &b->window);
}

typedef struct changed_frames {
  const frame_list* before;
  const frame_list* after;
  const keyed* order;
  size_t count;
} changed_frames;

static int32_t write_changed_numbers(const void* context,
                                     ft_text_buffer* buffer, ft_err* error) {
  (void)error;
  const changed_frames* changed = context;
  ft_append_text(buffer, "[");
  bool first = true;
  for(size_t i = 0; i < changed->count; i++) {
    double number = changed->order[i].number;
    const frame_words* a = find_frame(changed->before, number);
    const frame_words* b = find_frame(changed->after, number);
    if(a != NULL && b != NULL && same_words(a, b)) continue;
    if(first == false) ft_append_text(buffer, ",");
    qx_json_write_number(number, buffer);
    first = false;
  }
  ft_append_text(buffer, "]");
  return 0;
}

char* qx_job_text_changed(const char* was, size_t was_length, const char* now,
                          size_t now_length) {
  frame_list before = {NULL, 0, 0};
  frame_list after = {NULL, 0, 0};
  keyed* order = NULL;
  char* text = NULL;
  if(read_frames(was, was_length, &before) != 0 ||
     read_frames(now, now_length, &after) != 0)
    goto done;
  order = malloc((before.count + after.count + 1) * sizeof *order);
  if(order == NULL) goto done;
  size_t count = put_numbers_in_object_keys_order(&before, order);
  keyed* added = order + count;
  size_t added_count = put_numbers_in_object_keys_order(&after, added);
  for(size_t i = 0; i < added_count; i++) {
    if(find_frame(&before, added[i].number) == NULL) order[count++] = added[i];
  }
  changed_frames changed = {&before, &after, order, count};
  text = qx_write_into_new_text(write_changed_numbers, &changed, NULL);
done:
  free(before.frames_in_order_first_seen);
  free(after.frames_in_order_first_seen);
  free(order);
  return text;
}

static bool does_probe(double number, const int32_t* frame_and_probe_pairs,
                       size_t pair_count, int32_t default_probe) {
  for(size_t i = 0; i < pair_count; i++) {
    if(frame_and_probe_pairs[2 * i] == number)
      return frame_and_probe_pairs[2 * i + 1] != 0;
  }
  return default_probe != 0;
}

static const char PROBE_LINE[] = "\nfocus_probe = yes";

static size_t capacity_for_a_probe_line_after_every_line(const char* text,
                                                         size_t length) {
  size_t lines = 1;
  for(size_t i = 0; i < length; i++) lines += text[i] == '\n';
  return length + lines * (sizeof PROBE_LINE - 1) + 1;
}

char* qx_job_text_with_probes(const char* text, size_t length,
                              const int32_t* frame_and_probe_pairs,
                              size_t pair_count, int32_t default_probe) {
  char* out = malloc(capacity_for_a_probe_line_after_every_line(text, length));
  if(out == NULL) return NULL;
  size_t used = 0;
  bool first = true;
  size_t at = 0;
  bool done = false;
  line l;
  while(next_line(text, length, &at, &done, &l)) {
    if(starts_with(&l, "focus_probe = ")) continue;
    if(first == false) out[used++] = '\n';
    first = false;
    memcpy(out + used, l.start, l.length);
    used += l.length;
    double number = 0;
    if(is_frame_line(&l, true, &number) &&
       does_probe(number, frame_and_probe_pairs, pair_count, default_probe)) {
      memcpy(out + used, PROBE_LINE, sizeof PROBE_LINE - 1);
      used += sizeof PROBE_LINE - 1;
    }
  }
  out[used] = '\0';
  return out;
}
