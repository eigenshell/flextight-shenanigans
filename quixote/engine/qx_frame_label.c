/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qx_frame_label.h"

#include <stdbool.h>
#include <stddef.h>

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
  const qx_json* frames = qx_json_get(scan, "frames");
  bool is_list = frames != NULL && frames->type == QX_JSON_ARRAY;
  bool is_first = true;
  ft_append_text(out, "{");
  for(const qx_json* frame = is_list ? frames->first : NULL; frame != NULL;
      frame = frame->next) {
    const qx_json* n = qx_json_get(frame, "n");
    const qx_json* number = qx_json_get(frame, "number");
    if(n == NULL || n->type != QX_JSON_NUMBER || number == NULL) continue;
    ft_append_text(out, is_first ? "\"" : ",\"");
    qx_json_write_js_number(n->number, out);
    ft_append_text(out, "\":");
    qx_json_write(number, out);
    is_first = false;
  }
  ft_append_text(out, "}");
}
