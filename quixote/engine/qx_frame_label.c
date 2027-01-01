/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qx_frame_label.h"

#include <stdbool.h>
#include <stddef.h>

#define LETTERS_IN_THE_ALPHABET 26
#define MOST_LETTERS 8

void qx_frame_label_write_letters(uint32_t place_on_the_strip_from_0,
                                  ft_text_buffer* out) {
  char letters[MOST_LETTERS + 1];
  size_t start = MOST_LETTERS;
  uint32_t left = place_on_the_strip_from_0;
  letters[start] = '\0';
  for(bool is_last = false; is_last == false;) {
    letters[--start] = (char)('A' + left % LETTERS_IN_THE_ALPHABET);
    is_last = left < LETTERS_IN_THE_ALPHABET;
    if(is_last == false) left = left / LETTERS_IN_THE_ALPHABET - 1;
  }
  ft_append_text(out, letters + start);
}

static const qx_json* first_or_null(const qx_json* list) {
  return list != NULL && list->type == QX_JSON_ARRAY ? list->first : NULL;
}

static bool is_number(const qx_json* value) {
  return value != NULL && value->type == QX_JSON_NUMBER;
}

static double first_frame_of(const qx_json* scan, double n) {
  const qx_json* recorded = qx_json_get(scan, "first_frame");
  double first = n;
  if(is_number(recorded)) return recorded->number <= n ? recorded->number : n;
  for(const qx_json* frame = first_or_null(qx_json_get(scan, "frames"));
      frame != NULL; frame = frame->next) {
    const qx_json* other = qx_json_get(frame, "n");
    if(is_number(other) && other->number < first) first = other->number;
  }
  return first;
}

void qx_frame_label_write_letter_of_n(const qx_json* scan, int32_t n,
                                      ft_text_buffer* out) {
  qx_frame_label_write_letters((uint32_t)(n - first_frame_of(scan, n)), out);
}

void qx_frame_label_write_of_frame(const qx_json* scan, const qx_json* frame,
                                   ft_text_buffer* out) {
  const qx_json* n = qx_json_get(frame, "n");
  const qx_json* number = qx_json_get(frame, "number");
  if(is_number(number)) {
    qx_json_write_js_number(number->number, out);
  } else if(is_number(n)) {
    qx_frame_label_write_letter_of_n(scan, (int32_t)n->number, out);
  }
}

const qx_json* qx_frame_label_or_null(const qx_json* labels_by_n,
                                      const qx_json* n) {
  char key[QX_JSON_JS_NUMBER_TEXT_BYTES];
  ft_text_buffer key_text = {key, sizeof key, 0};
  if(n == NULL || n->type != QX_JSON_NUMBER) return NULL;
  qx_json_write_js_number(n->number, &key_text);
  return qx_json_get(labels_by_n, key);
}

void qx_frame_label_write(const qx_json* labels_by_n, const qx_json* n,
                          ft_text_buffer* out) {
  const qx_json* label = qx_frame_label_or_null(labels_by_n, n);
  qx_json_write_js_text(label != NULL ? label : n, out);
}

void qx_frame_label_write_list(const qx_json* labels_by_n,
                               const qx_json* frames, ft_text_buffer* out) {
  bool is_list = frames != NULL && frames->type == QX_JSON_ARRAY;
  ft_append_text(out, is_list && frames->count > 1 ? "frames " : "frame ");
  for(const qx_json* n = is_list ? frames->first : NULL; n != NULL;
      n = n->next) {
    if(n != frames->first) ft_append_text(out, ", ");
    qx_frame_label_write(labels_by_n, n, out);
  }
}

void qx_frame_label_write_all(const qx_json* scan, ft_text_buffer* out) {
  bool is_first = true;
  ft_append_text(out, "{");
  for(const qx_json* frame = first_or_null(qx_json_get(scan, "frames"));
      frame != NULL; frame = frame->next) {
    const qx_json* n = qx_json_get(frame, "n");
    const qx_json* number = qx_json_get(frame, "number");
    if(is_number(n) == false) continue;
    ft_append_text(out, is_first ? "\"" : ",\"");
    qx_json_write_js_number(n->number, out);
    ft_append_text(out, "\":");
    if(is_number(number) == false) ft_append_text(out, "\"");
    qx_frame_label_write_of_frame(scan, frame, out);
    if(is_number(number) == false) ft_append_text(out, "\"");
    is_first = false;
  }
  ft_append_text(out, "}");
}
