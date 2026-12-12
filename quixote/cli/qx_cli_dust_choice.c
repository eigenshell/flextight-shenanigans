/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qx_cli_dust_choice.h"

#include <stdbool.h>

static bool is_frame_number(const qx_json* entry) {
  const qx_json* n = qx_json_get(entry, "n");
  return n != NULL && n->type == QX_JSON_NUMBER;
}

static bool has_its_jpeg_with_dust_removal(const qx_json* entry) {
  return qx_json_is_js_truthy(qx_json_get(qx_json_get(entry, "out"), "dust"));
}

static bool is_dust_removal_off(const qx_json* entry) {
  return qx_json_is_js_truthy(qx_json_get(entry, "dust")) == false;
}

static bool has_room_for_another_frame(const qx_cli_dust_choice* chosen) {
  return chosen->kept_on_count < QX_CLI_DUST_CHOICE_FRAMES_MAX &&
         chosen->rendered_count < QX_CLI_DUST_CHOICE_FRAMES_MAX;
}

void qx_cli_dust_choose_one_frame(const qx_json* entry, int32_t frame,
                                  qx_cli_dust_choice* chosen) {
  if(has_room_for_another_frame(chosen) == false) return;
  if(is_dust_removal_off(entry)) {
    chosen->kept_on[chosen->kept_on_count++] = frame;
  }
  chosen->rendered[chosen->rendered_count++] = frame;
}

void qx_cli_dust_choose_every_scanned_frame(const qx_json* scan,
                                            qx_cli_dust_choice* chosen) {
  const qx_json* list = qx_json_get(scan, "frames");
  for(const qx_json* entry = list != NULL ? list->first : NULL;
      entry != NULL && has_room_for_another_frame(chosen);
      entry = entry->next) {
    if(is_frame_number(entry) == false ||
       qx_json_is_js_truthy(qx_json_get(entry, "raw")) == false) {
      continue;
    }
    int32_t frame = (int32_t)qx_json_get(entry, "n")->number;
    if(is_dust_removal_off(entry)) {
      chosen->kept_on[chosen->kept_on_count++] = frame;
    }
    if(has_its_jpeg_with_dust_removal(entry) == false) {
      chosen->rendered[chosen->rendered_count++] = frame;
    }
  }
}
