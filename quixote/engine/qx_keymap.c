/* SPDX-License-Identifier: GPL-2.0-or-later */
/* qx_keymap: the review's keyboard presets (qx_keymap.h). */
#include "qx_keymap.h"

#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include "ft_text.h"
#include "qx_json.h"

/* one key and its action */
typedef struct binding {
  const char* key;
  const char* action;
} binding;

/* every preset's: the same physical block. "0" first: JS lists a key
 * that is an array index before the others (Object.keys), and the page
 * walked them in that order */
static const binding COMMON[] = {
  {"0", "reset"},    {"arrowleft", "prev"}, {"arrowright", "next"},
  {"home", "first"}, {"end", "last"},       {"enter", "confirm"},
  {"x", "skip"},     {"backspace", "undo"}, {"escape", "esc"},
  {"?", "keys"},     {"/", "keys"},         {NULL, NULL},
};

static const binding QWERTY[] = {
  {"q", "d+"},         {"a", "d-"},         {"w", "c+"},   {"s", "c-"},
  {"e", "m+"},         {"d", "m-"},         {"r", "y+"},   {"f", "y-"},
  {"t", "left"},       {"g", "right"},      {"n", "name"}, {"z", "zoom"},
  {"c", "split-here"}, {"v", "merge-next"}, {"u", "res+"}, {"j", "res-"},
  {"m", "peek"},       {NULL, NULL},
};

static const binding DVORAK[] = {
  {"'", "d+"},         {"\"", "d+"},  {"a", "d-"},   {",", "c+"},
  {"<", "c+"},         {"o", "c-"},   {".", "m+"},   {">", "m+"},
  {"e", "m-"},         {"p", "y+"},   {"u", "y-"},   {"y", "left"},
  {"i", "right"},      {"b", "name"}, {"f", "zoom"}, {"j", "split-here"},
  {"k", "merge-next"}, {"g", "res+"}, {"h", "res-"}, {"m", "peek"},
  {NULL, NULL},
};

/* with Ctrl held, in both: Ctrl+Z, Ctrl+Shift+Z */
static const binding CTRL[] = {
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

/* every action and what it does, in the dialog's order */
static const binding ACTIONS[] = {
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
  {"peek", "focus peek on / off"},
  {NULL, NULL},
};

/* the most keys one preset may have, the common ones with them */
#define MAX_KEYS 48

/* A preset's keys with the common ones, as the page merged them
 * (Object.assign({}, COMMON, preset)): the common ones in their order, a
 * preset key that is also common taking its place, the preset's others
 * after them. Returns how many, in merged (room for MAX_KEYS). */
static size_t merge_keys(const binding* preset, binding* merged) {
  size_t count = 0;
  for(const binding* b = COMMON; b->key != NULL; b++) merged[count++] = *b;
  for(const binding* b = preset; b->key != NULL; b++) {
    bool replaced = false;
    for(size_t i = 0; i < count; i++) {
      if(strcmp(merged[i].key, b->key) == 0) {
        merged[i].action = b->action;
        replaced = true;
      }
    }
    if(replaced == false && count < MAX_KEYS) merged[count++] = *b;
  }
  return count;
}

/* a Ctrl key as the page writes it: Ctrl+Z, Ctrl+Shift+Z */
static void append_ctrl_label(ft_text_buffer* buffer, const char* key) {
  bool is_upper = key[0] >= 'A' && key[0] <= 'Z';
  char upper[2] = {is_upper || key[0] < 'a' || key[0] > 'z'
                     ? key[0]
                     : (char)(key[0] - 'a' + 'A'),
                   '\0'};
  ft_append_text(buffer, is_upper ? "Ctrl+Shift+" : "Ctrl+");
  ft_append_text(buffer, upper);
}

/* a key as the control's hint shows it: arrows and Enter by name, the
 * rest as typed */
static const char* hint_of(const char* key) {
  if(strcmp(key, "arrowleft") == 0) return "\xe2\x86\x90";
  if(strcmp(key, "arrowright") == 0) return "\xe2\x86\x92";
  if(strcmp(key, "enter") == 0) return "Enter";
  return key;
}

/* a key as the dialog shows it: a name capitalised (Arrowleft), a
 * character upper-cased (Q) */
static void append_dialog_label(ft_text_buffer* buffer, const char* key) {
  for(size_t i = 0; key[i] != '\0'; i++) {
    char c = key[i];
    bool upper = i == 0;
    if(upper && c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
    char one[2] = {c, '\0'};
    ft_append_text(buffer, one);
  }
}

/* a JSON string of a label written by fill (into a small buffer first) */
static void write_label(ft_text_buffer* buffer, const char* key, bool ctrl,
                        bool dialog) {
  char label[64];
  ft_text_buffer text = {label, sizeof label, 0};
  if(ctrl) {
    append_ctrl_label(&text, key);
  } else if(dialog) {
    append_dialog_label(&text, key);
  } else {
    ft_append_text(&text, hint_of(key));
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

/* each action's first key (its hint), the preset's keys before Ctrl's */
static void write_hints(ft_text_buffer* buffer, const binding* merged,
                        size_t count) {
  ft_append_text(buffer, "{");
  bool first = true;
  for(const binding* a = ACTIONS; a->key != NULL; a++) {
    const char* key = NULL;
    bool ctrl = false;
    for(size_t i = 0; i < count && key == NULL; i++) {
      if(strcmp(merged[i].action, a->key) == 0) key = merged[i].key;
    }
    for(const binding* c = CTRL; c->key != NULL && key == NULL; c++) {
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

/* the dialog's rows: each action with a key, its keys, what it does */
static void write_rows(ft_text_buffer* buffer, const binding* merged,
                       size_t count) {
  ft_append_text(buffer, "[");
  bool first_row = true;
  for(const binding* a = ACTIONS; a->key != NULL; a++) {
    bool first_key = true;
    for(size_t i = 0; i < count; i++) {
      if(strcmp(merged[i].action, a->key) != 0) continue;
      ft_append_text(buffer, first_key ? (first_row ? "[[" : ",[[") : ",");
      write_label(buffer, merged[i].key, false, true);
      first_key = false;
      first_row = false;
    }
    for(const binding* c = CTRL; c->key != NULL; c++) {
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

static void write_keymap(ft_text_buffer* buffer) {
  binding merged[PRESET_COUNT][MAX_KEYS];
  size_t counts[PRESET_COUNT];
  for(size_t p = 0; p < PRESET_COUNT; p++)
    counts[p] = merge_keys(PRESETS[p].keys, merged[p]);
  /* the four maps of every preset, one after another */
  static const char* const PARTS[] = {"keys", "ctrl", "hint", "rows"};
  ft_append_text(buffer, "{\"presets\":[");
  for(size_t p = 0; p < PRESET_COUNT; p++) {
    if(p > 0) ft_append_text(buffer, ",");
    qx_json_write_string(PRESETS[p].name, buffer);
  }
  ft_append_text(buffer, "]");
  for(size_t part = 0; part < 4; part++) {
    ft_append_text(buffer, ",");
    qx_json_write_string(PARTS[part], buffer);
    ft_append_text(buffer, ":{");
    for(size_t p = 0; p < PRESET_COUNT; p++) {
      if(p > 0) ft_append_text(buffer, ",");
      qx_json_write_string(PRESETS[p].name, buffer);
      ft_append_text(buffer, ":");
      if(part == 0) write_bindings(buffer, merged[p], counts[p]);
      if(part == 1) write_bindings(buffer, CTRL, 2);
      if(part == 2) write_hints(buffer, merged[p], counts[p]);
      if(part == 3) write_rows(buffer, merged[p], counts[p]);
    }
    ft_append_text(buffer, "}");
  }
  ft_append_text(buffer, "}");
}

char* qx_keymap_json(void) {
  /* written twice: once to count the bytes, once into a text that size */
  ft_text_buffer count = {NULL, 0, 0};
  write_keymap(&count);
  char* text = malloc(count.length + 1);
  if(text == NULL) return NULL;
  ft_text_buffer fill = {text, count.length + 1, 0};
  write_keymap(&fill);
  return text;
}
