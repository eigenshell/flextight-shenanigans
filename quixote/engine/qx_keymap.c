/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qx_keymap.h"

#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include "ft_text.h"
#include "qx_json.h"
#include "qx_text.h"

typedef struct binding {
  const char* key;
  const char* action;
} binding;

static const binding COMMON_TO_EVERY_PRESET[] = {
  {"0", "reset"},    {"arrowleft", "prev"}, {"arrowright", "next"},
  {"home", "first"}, {"end", "last"},       {"enter", "confirm"},
  {"x", "skip"},     {"backspace", "undo"}, {"escape", "esc"},
  {"?", "keys"},     {"/", "keys"},         {NULL, NULL},
};

static const binding QWERTY[] = {
  {"q", "d+"},          {"a", "d-"},         {"w", "c+"},   {"s", "c-"},
  {"e", "m+"},          {"d", "m-"},         {"r", "y+"},   {"f", "y-"},
  {"t", "left"},        {"g", "right"},      {"n", "name"}, {"z", "zoom"},
  {"c", "split-here"},  {"v", "merge-next"}, {"u", "res+"}, {"j", "res-"},
  {"m", "probe-focus"}, {"i", "invert"},     {NULL, NULL},
};

static const binding DVORAK[] = {
  {"'", "d+"},         {"\"", "d+"},  {"a", "d-"},   {",", "c+"},
  {"<", "c+"},         {"o", "c-"},   {".", "m+"},   {">", "m+"},
  {"e", "m-"},         {"p", "y+"},   {"u", "y-"},   {"y", "left"},
  {"i", "right"},      {"b", "name"}, {"f", "zoom"}, {"j", "split-here"},
  {"k", "merge-next"}, {"g", "res+"}, {"h", "res-"}, {"m", "probe-focus"},
  {"c", "invert"},     {NULL, NULL},
};

static const binding WITH_CTRL_HELD_IN_EVERY_PRESET[] = {
  {"z", "undo-edit"},
  {"Z", "redo-edit"},
  {NULL, NULL},
};

static const struct {
  const char* name;
  const binding* keys;
} PRESETS[] = {
  {"qwerty", QWERTY},
  {"dvorak", DVORAK},
};
#define PRESET_COUNT (sizeof PRESETS / sizeof PRESETS[0])

static const binding ACTIONS_IN_DIALOG_ORDER[] = {
  {"c+", "C +"},
  {"c-", "C \xe2\x88\x92"},
  {"m+", "M +"},
  {"m-", "M \xe2\x88\x92"},
  {"y+", "Y +"},
  {"y-", "Y \xe2\x88\x92"},
  {"d+", "D +"},
  {"d-", "D \xe2\x88\x92"},
  {"left", "turn left"},
  {"right", "turn right"},
  {"name", "edit the name"},
  {"zoom", "zoom 1:1 / fit"},
  {"prev", "previous frame"},
  {"next", "next frame"},
  {"first", "first frame"},
  {"last", "last frame"},
  {"confirm", "confirm, next"},
  {"skip", "skip, next"},
  {"undo", "back to pending"},
  {"reset", "reset C/M/Y/D"},
  {"esc", "close / leave"},
  {"keys", "this keymap"},
  {"split-here", "split here"},
  {"merge-next", "merge with next"},
  {"undo-edit", "undo last edit"},
  {"redo-edit", "redo"},
  {"res+", "resolution up"},
  {"res-", "resolution down"},
  {"probe-focus", "probe focus on / off"},
  {"invert", "strip printed / as scanned"},
  {NULL, NULL},
};

#define MAX_KEYS_OF_A_PRESET_WITH_THE_COMMON_ONES 48

static size_t merge_as_object_assign_common_then_preset(
  const binding* preset,
  binding merged[MAX_KEYS_OF_A_PRESET_WITH_THE_COMMON_ONES]) {
  size_t count = 0;
  for(const binding* b = COMMON_TO_EVERY_PRESET; b->key != NULL; b++)
    merged[count++] = *b;
  for(const binding* b = preset; b->key != NULL; b++) {
    bool replaced = false;
    for(size_t i = 0; i < count; i++) {
      if(strcmp(merged[i].key, b->key) == 0) {
        merged[i].action = b->action;
        replaced = true;
      }
    }
    if(replaced == false && count < MAX_KEYS_OF_A_PRESET_WITH_THE_COMMON_ONES)
      merged[count++] = *b;
  }
  return count;
}

static void append_ctrl_label(ft_text_buffer* buffer, const char* key) {
  bool is_upper = key[0] >= 'A' && key[0] <= 'Z';
  char upper[2] = {is_upper || key[0] < 'a' || key[0] > 'z'
                     ? key[0]
                     : (char)(key[0] - 'a' + 'A'),
                   '\0'};
  ft_append_text(buffer, is_upper ? "Ctrl+Shift+" : "Ctrl+");
  ft_append_text(buffer, upper);
}

static const char* hint_label_of(const char* key) {
  if(strcmp(key, "arrowleft") == 0) return "\xe2\x86\x90";
  if(strcmp(key, "arrowright") == 0) return "\xe2\x86\x92";
  if(strcmp(key, "enter") == 0) return "Enter";
  return key;
}

static void append_dialog_label(ft_text_buffer* buffer, const char* key) {
  for(size_t i = 0; key[i] != '\0'; i++) {
    char c = key[i];
    bool upper = i == 0;
    if(upper && c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
    char one[2] = {c, '\0'};
    ft_append_text(buffer, one);
  }
}

static void write_label(ft_text_buffer* buffer, const char* key,
                        bool is_ctrl_held, bool is_for_dialog) {
  char label[64];
  ft_text_buffer text = {label, sizeof label, 0};
  if(is_ctrl_held) {
    append_ctrl_label(&text, key);
  } else if(is_for_dialog) {
    append_dialog_label(&text, key);
  } else {
    ft_append_text(&text, hint_label_of(key));
  }
  qx_json_write_string(label, buffer);
}

static void write_bindings(ft_text_buffer* buffer, const binding* keys,
                           size_t count) {
  ft_append_text(buffer, "{");
  for(size_t i = 0; i < count; i++) {
    if(i > 0) ft_append_text(buffer, ",");
    qx_json_write_string(keys[i].key, buffer);
    ft_append_text(buffer, ":");
    qx_json_write_string(keys[i].action, buffer);
  }
  ft_append_text(buffer, "}");
}

static void write_first_key_of_each_action(ft_text_buffer* buffer,
                                           const binding* merged,
                                           size_t count) {
  ft_append_text(buffer, "{");
  bool first = true;
  for(const binding* a = ACTIONS_IN_DIALOG_ORDER; a->key != NULL; a++) {
    const char* key = NULL;
    bool ctrl = false;
    for(size_t i = 0; i < count && key == NULL; i++) {
      if(strcmp(merged[i].action, a->key) == 0) key = merged[i].key;
    }
    for(const binding* c = WITH_CTRL_HELD_IN_EVERY_PRESET;
        c->key != NULL && key == NULL; c++) {
      if(strcmp(c->action, a->key) == 0) {
        key = c->key;
        ctrl = true;
      }
    }
    if(key == NULL) continue;
    if(first == false) ft_append_text(buffer, ",");
    first = false;
    qx_json_write_string(a->key, buffer);
    ft_append_text(buffer, ":");
    write_label(buffer, key, ctrl, false);
  }
  ft_append_text(buffer, "}");
}

static void write_dialog_rows(ft_text_buffer* buffer, const binding* merged,
                              size_t count) {
  ft_append_text(buffer, "[");
  bool first_row = true;
  for(const binding* a = ACTIONS_IN_DIALOG_ORDER; a->key != NULL; a++) {
    bool first_key = true;
    for(size_t i = 0; i < count; i++) {
      if(strcmp(merged[i].action, a->key) != 0) continue;
      ft_append_text(buffer, first_key ? (first_row ? "[[" : ",[[") : ",");
      write_label(buffer, merged[i].key, false, true);
      first_key = false;
      first_row = false;
    }
    for(const binding* c = WITH_CTRL_HELD_IN_EVERY_PRESET; c->key != NULL;
        c++) {
      if(strcmp(c->action, a->key) != 0) continue;
      ft_append_text(buffer, first_key ? (first_row ? "[[" : ",[[") : ",");
      write_label(buffer, c->key, true, true);
      first_key = false;
      first_row = false;
    }
    if(first_key) continue;
    ft_append_text(buffer, "],");
    qx_json_write_string(a->action, buffer);
    ft_append_text(buffer, "]");
  }
  ft_append_text(buffer, "]");
}

static int32_t write_keymap(const void* context, ft_text_buffer* buffer,
                            ft_err* error) {
  (void)error;
  (void)context;
  binding merged[PRESET_COUNT][MAX_KEYS_OF_A_PRESET_WITH_THE_COMMON_ONES];
  size_t counts[PRESET_COUNT];
  for(size_t p = 0; p < PRESET_COUNT; p++)
    counts[p] =
      merge_as_object_assign_common_then_preset(PRESETS[p].keys, merged[p]);
  static const char* const MAPS_OF_EVERY_PRESET[] = {"keys", "ctrl", "hint",
                                                     "rows"};
  ft_append_text(buffer, "{\"presets\":[");
  for(size_t p = 0; p < PRESET_COUNT; p++) {
    if(p > 0) ft_append_text(buffer, ",");
    qx_json_write_string(PRESETS[p].name, buffer);
  }
  ft_append_text(buffer, "]");
  for(size_t part = 0; part < 4; part++) {
    ft_append_text(buffer, ",");
    qx_json_write_string(MAPS_OF_EVERY_PRESET[part], buffer);
    ft_append_text(buffer, ":{");
    for(size_t p = 0; p < PRESET_COUNT; p++) {
      if(p > 0) ft_append_text(buffer, ",");
      qx_json_write_string(PRESETS[p].name, buffer);
      ft_append_text(buffer, ":");
      if(part == 0) write_bindings(buffer, merged[p], counts[p]);
      if(part == 1) write_bindings(buffer, WITH_CTRL_HELD_IN_EVERY_PRESET, 2);
      if(part == 2)
        write_first_key_of_each_action(buffer, merged[p], counts[p]);
      if(part == 3) write_dialog_rows(buffer, merged[p], counts[p]);
    }
    ft_append_text(buffer, "}");
  }
  ft_append_text(buffer, "}");
  return 0;
}

char* qx_keymap_json(void) {
  return qx_write_into_new_text(write_keymap, NULL, NULL);
}
