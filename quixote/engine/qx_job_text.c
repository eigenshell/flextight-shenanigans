/* SPDX-License-Identifier: GPL-2.0-or-later */
/* qx_job_text: the job text as the review reads it (qx_job_text.h). */
#include "qx_job_text.h"

#include <stdlib.h>
#include <string.h>

#include "ft_text.h"

/* 2^32 - 2: the largest number JS keeps as an array index, listed first
 * and in order by Object.keys */
#define LARGEST_INDEX 4294967294.0

/* one line of a text: where it starts and how long it is (no \n) */
typedef struct line {
  const char* start;
  size_t length;
} line;

/* The line starting at *at in text (length bytes), *at moved past its
 * \n. false when there is none left: a text ending in \n has an empty
 * last line, as JS's split("\n") gives it. */
static bool next_line(const char* text, size_t length, size_t* at, bool* done,
                      line* out) {
  if(*done) return false;
  size_t start = *at;
  size_t end = start;
  while(end < length && text[end] != '\n') end++;
  out->start = text + start;
  out->length = end - start;
  if(end < length) {
    *at = end + 1;
  } else {
    *done = true;
  }
  return true;
}

/* whether the line starts with prefix (NUL-terminated) */
static bool starts_with(const line* l, const char* prefix) {
  size_t length = strlen(prefix);
  return l->length >= length && memcmp(l->start, prefix, length) == 0;
}

static bool is_digit(char c) { return c >= '0' && c <= '9'; }

/* Digits from *at in the line (at least one): their value in *number
 * (as JS's +"0042": 42), *at after them. */
static bool read_digits(const line* l, size_t* at, double* number) {
  size_t start = *at;
  double value = 0;
  while(*at < l->length && is_digit(l->start[*at])) {
    value = value * 10 + (l->start[*at] - '0');
    (*at)++;
  }
  *number = value;
  return *at > start;
}

/* "[frame N]" at the line's start: N in *number. whole: the line is only
 * that (/^\[frame (\d+)\]$/), else anything may follow (no $). */
static bool is_frame_line(const line* l, bool whole, double* number) {
  if(starts_with(l, "[frame ") == false) return false;
  size_t at = sizeof "[frame " - 1;
  if(read_digits(l, &at, number) == false) return false;
  if(at >= l->length || l->start[at] != ']') return false;
  return whole == false || at + 1 == l->length;
}

/* /^key = (\d+)/: the digits' value */
static bool read_number_after(const line* l, const char* key, double* number) {
  if(starts_with(l, key) == false) return false;
  size_t at = strlen(key);
  return read_digits(l, &at, number);
}

/* /\w/: a letter, a digit or _ */
static bool is_word_character(char c) {
  return is_digit(c) ||
         (c >= 'a' && c <= 'z') ||
         (c >= 'A' && c <= 'Z') ||
         c == '_';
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
    /* /^type = (\w+)/ whose word is "user": "user" not followed by more
     * of the word */
    const size_t USER_END = sizeof "type = user" - 1;
    if(starts_with(&l, "type = user") &&
       (l.length == USER_END || is_word_character(l.start[USER_END]) == false))
      has_user_frame = true;
    if(read_number_after(&l, "next_frame = ", &number)) next = number;
  }
  return has_user_frame || next > highest + 1;
}

/* ---- the frames two texts differ in ---- */

/* what one frame's lines say (the page's jobFrames): each a part of the
 * text, white space cut */
typedef struct frame_words {
  /* the frame's number */
  double number;
  /* its type, window and include ("" "" "yes" when the text has none) */
  line type;
  line window;
  line include;
} frame_words;

/* the frames of one text, in the order their numbers first came */
typedef struct frame_list {
  frame_words* frames;
  size_t count;
  size_t room;
} frame_list;

static bool is_space(char c) {
  return c == ' ' || c == '\t' || c == '\r' || c == '\v' || c == '\f';
}

/* /^key = ([^#]*)/ with the value's white space cut (JS's trim) */
static bool read_value(const line* l, const char* key, line* value) {
  if(starts_with(l, key) == false) return false;
  size_t start = strlen(key);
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
    if(list->frames[i].number == number) return &list->frames[i];
  }
  return NULL;
}

/* A text's frames: each "[frame N]" starts (or starts again) frame N;
 * type, window and include lines after it are its, until the next frame
 * line (another section in between does not end it: the page read it so).
 * -1 when memory ran out. */
static int read_frames(const char* text, size_t length, frame_list* list) {
  static const line NONE = {"", 0};
  static const line YES = {"yes", 3};
  frame_words* current = NULL;
  size_t at = 0;
  bool done = false;
  line l;
  while(next_line(text, length, &at, &done, &l)) {
    double number = 0;
    if(is_frame_line(&l, true, &number)) {
      frame_words* frame = find_frame(list, number);
      if(frame == NULL) {
        if(list->count == list->room) {
          size_t room = list->room ? list->room * 2 : 16;
          frame_words* more = realloc(list->frames, room * sizeof *more);
          if(more == NULL) return -1;
          list->frames = more;
          list->room = room;
        }
        frame = &list->frames[list->count++];
      }
      *frame = (frame_words){number, NONE, NONE, YES};
      /* frame 0 is listed but takes no lines: the page's "if(!n)" */
      current = number != 0 ? frame : NULL;
      continue;
    }
    if(current == NULL) continue;
    line value;
    if(read_value(&l, "type = ", &value)) current->type = value;
    if(read_value(&l, "window = ", &value)) current->window = value;
    if(read_value(&l, "include = ", &value)) current->include = value;
  }
  return 0;
}

/* qsort's order for Object.keys: array indexes first, ascending; the
 * other numbers after them, as they came (index: their place) */
typedef struct keyed {
  double number;
  size_t place;
} keyed;

static int compare_keys(const void* a, const void* b) {
  const keyed* x = a;
  const keyed* y = b;
  bool x_index = x->number <= LARGEST_INDEX;
  bool y_index = y->number <= LARGEST_INDEX;
  if(x_index != y_index) return x_index ? -1 : 1;
  if(x_index && x->number != y->number) return x->number < y->number ? -1 : 1;
  return x->place < y->place ? -1 : x->place > y->place ? 1 : 0;
}

/* the list's numbers in Object.keys order, appended to keys (room for
 * them); returns how many */
static size_t append_in_key_order(const frame_list* list, keyed* keys) {
  for(size_t i = 0; i < list->count; i++) {
    keys[i] = (keyed){list->frames[i].number, i};
  }
  qsort(keys, list->count, sizeof *keys, compare_keys);
  return list->count;
}

static bool same_line(const line* a, const line* b) {
  return a->length == b->length && memcmp(a->start, b->start, a->length) == 0;
}

static bool same_words(const frame_words* a, const frame_words* b) {
  return same_line(&a->type, &b->type) &&
         same_line(&a->window, &b->window) &&
         same_line(&a->include, &b->include);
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
  /* every number once: the old text's, then the new one's not in it */
  order = malloc((before.count + after.count + 1) * sizeof *order);
  if(order == NULL) goto done;
  size_t count = append_in_key_order(&before, order);
  keyed* added = order + count;
  size_t added_count = append_in_key_order(&after, added);
  for(size_t i = 0; i < added_count; i++) {
    if(find_frame(&before, added[i].number) == NULL) order[count++] = added[i];
  }
  /* written twice: once to count the bytes, once into a text that size */
  ft_text_buffer measure = {NULL, 0, 0};
  for(int pass = 0; pass < 2; pass++) {
    ft_text_buffer fill = {text, measure.length + 1, 0};
    ft_text_buffer* buffer = pass == 0 ? &measure : &fill;
    ft_append_text(buffer, "[");
    bool first = true;
    for(size_t i = 0; i < count; i++) {
      const frame_words* a = find_frame(&before, order[i].number);
      const frame_words* b = find_frame(&after, order[i].number);
      if(a != NULL && b != NULL && same_words(a, b)) continue;
      if(first == false) ft_append_text(buffer, ",");
      ft_append_format(buffer, "%.17g", order[i].number);
      first = false;
    }
    ft_append_text(buffer, "]");
    if(pass == 0) {
      text = malloc(measure.length + 1);
      if(text == NULL) goto done;
    }
  }
done:
  free(before.frames);
  free(after.frames);
  free(order);
  return text;
}

/* ---- the text with the page's peeks ---- */

/* whether frame number peeks: its pair's peek, else the default */
static bool does_peek(double number, const int32_t* peeks, size_t count,
                      int32_t default_peek) {
  for(size_t i = 0; i < count; i++) {
    if(peeks[2 * i] == number) return peeks[2 * i + 1] != 0;
  }
  return default_peek != 0;
}

char* qx_job_text_with_peeks(const char* text, size_t length,
                             const int32_t* peeks, size_t count,
                             int32_t default_peek) {
  static const char PEEK_LINE[] = "\npeek = yes";
  /* at most one peek line per line of the text: room for the lines */
  size_t lines = 1;
  for(size_t i = 0; i < length; i++) lines += text[i] == '\n';
  char* out = malloc(length + lines * (sizeof PEEK_LINE - 1) + 1);
  if(out == NULL) return NULL;
  size_t used = 0;
  bool first = true;
  size_t at = 0;
  bool done = false;
  line l;
  while(next_line(text, length, &at, &done, &l)) {
    if(starts_with(&l, "peek = ")) continue;
    if(first == false) out[used++] = '\n';
    first = false;
    memcpy(out + used, l.start, l.length);
    used += l.length;
    double number = 0;
    if(is_frame_line(&l, true, &number) &&
       does_peek(number, peeks, count, default_peek)) {
      memcpy(out + used, PEEK_LINE, sizeof PEEK_LINE - 1);
      used += sizeof PEEK_LINE - 1;
    }
  }
  out[used] = '\0';
  return out;
}
