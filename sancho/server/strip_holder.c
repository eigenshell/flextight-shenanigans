/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "strip_holder.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "ft_holder.h"
#include "ft_holder_code.h"
#include "http.h"
#include "sc_run.h"
#include "task.h"

/* a value in strip.scan at its longest (with its NUL) */
#define VALUE_MAX 64
/* a note at its longest (with its NUL) */
#define NOTE_MAX 200

/* The lines strip_holder_update writes itself. */
typedef enum line_kind {
  /* any other line: kept */
  LINE_OTHER,
  LINE_HOLDER,
  LINE_CHOICE,
  LINE_CODE,
  LINE_NOTE
} line_kind;

/* What line (length bytes, no newline) is; its value into value. */
static line_kind classify_line(const char* line, size_t length,
                               char value[VALUE_MAX]) {
  static const struct {
    const char* key;
    line_kind kind;
  } KEYS[] = {
    {"holder = ", LINE_HOLDER},
    {"holder_choice = ", LINE_CHOICE},
    {"holder_code = ", LINE_CODE},
    {"holder_note = ", LINE_NOTE},
  };
  for(size_t index = 0; index < sizeof KEYS / sizeof KEYS[0]; index++) {
    size_t key_length = strlen(KEYS[index].key);
    if(length < key_length || strncmp(line, KEYS[index].key, key_length) != 0) {
      continue;
    }
    size_t value_length = length - key_length;
    if(value_length >= VALUE_MAX) value_length = VALUE_MAX - 1;
    memcpy(value, line + key_length, value_length);
    value[value_length] = 0;
    return KEYS[index].kind;
  }
  return LINE_OTHER;
}

/* Decides the holder and the note from the choice and the reading.
 * holder receives the holder's name ("auto" when none), note "" or what
 * the page should say, code_text the code's text. */
static void decide(const char* choice, const sc_scan_result* result,
                   char holder[VALUE_MAX], char note[NOTE_MAX],
                   char code_text[VALUE_MAX]) {
  bool is_auto = strcmp(choice, STRIP_HOLDER_AUTO) == 0;
  snprintf(holder, VALUE_MAX, "%s", choice);
  note[0] = 0;
  switch(result->holder_code_outcome) {
    case FT_HOLDER_CODE_NOT_READ:
      break;
    case FT_HOLDER_CODE_FOUND: {
      uint16_t code = result->holder_code;
      snprintf(code_text, VALUE_MAX, "%04X", code);
      const ft_holder* ours = ft_find_holder_by_code(code);
      const char* flexcolor_name = ft_find_flexcolor_holder_name(code);
      if(ours != NULL && is_auto) {
        snprintf(holder, VALUE_MAX, "%s", ours->name);
      } else if(ours != NULL && strcmp(ours->name, choice) != 0) {
        snprintf(note, NOTE_MAX, "the barcode reads %s, not the %s picked",
                 ours->name, choice);
      } else if(ours == NULL && flexcolor_name != NULL && is_auto) {
        /* a holder type FlexColor knows: no geometry here yet */
        snprintf(note, NOTE_MAX,
                 "barcode %04X: FlexColor %s, not supported yet", code,
                 flexcolor_name);
      } else if(ours == NULL && is_auto) {
        snprintf(note, NOTE_MAX, "barcode %04X unknown", code);
      } else if(ours == NULL && flexcolor_name != NULL) {
        snprintf(note, NOTE_MAX,
                 "barcode %04X: FlexColor %s, not the %s picked", code,
                 flexcolor_name, choice);
      } else if(ours == NULL) {
        snprintf(note, NOTE_MAX, "barcode %04X unknown, not the %s picked",
                 code, choice);
      }
      break;
    }
    case FT_HOLDER_CODE_NO_CODE:
      snprintf(code_text, VALUE_MAX, "none");
      if(is_auto) {
        snprintf(note, NOTE_MAX,
                 "no barcode read off the holder: pick the holder and scan "
                 "again");
      }
      break;
    case FT_HOLDER_CODE_CONFLICT:
      snprintf(code_text, VALUE_MAX, "unclear");
      if(is_auto) {
        snprintf(note, NOTE_MAX,
                 "the barcode read differently on its lines: pick the holder "
                 "and scan again");
      }
      break;
  }
}

/* Appends format's text to text at *used; false when it does not fit. */
static bool append(char* text, size_t capacity, size_t* used,
                   const char* format, const char* value) {
  int written = snprintf(text + *used, capacity - *used, format, value);
  if(written < 0 || (size_t)written >= capacity - *used) return false;
  *used += (size_t)written;
  return true;
}

int32_t strip_holder_update(const char* scan_text, const sc_scan_result* result,
                            char* text, size_t capacity) {
  if(result->holder_code_outcome == FT_HOLDER_CODE_NOT_READ) return -1;
  /* the first pass finds the holder and the choice */
  char holder_value[VALUE_MAX] = "";
  char choice[VALUE_MAX] = "";
  bool has_holder = false;
  const char* line = scan_text;
  while(*line != 0) {
    size_t length = strcspn(line, "\n");
    char value[VALUE_MAX];
    line_kind kind = classify_line(line, length, value);
    if(kind == LINE_HOLDER) {
      has_holder = true;
      snprintf(holder_value, sizeof holder_value, "%s", value);
    }
    if(kind == LINE_CHOICE) snprintf(choice, sizeof choice, "%s", value);
    line += length;
    if(*line == '\n') line++;
  }
  if(has_holder == false) return -1;
  /* the first preview: the pick is the holder line as the page wrote it */
  if(choice[0] == 0) snprintf(choice, sizeof choice, "%s", holder_value);
  char holder[VALUE_MAX], note[NOTE_MAX], code_text[VALUE_MAX];
  decide(choice, result, holder, note, code_text);
  /* the second pass writes: the holder in its place, every other line
   * as it was, the holder_* keys after */
  size_t used = 0;
  text[0] = 0;
  line = scan_text;
  while(*line != 0) {
    size_t length = strcspn(line, "\n");
    char value[VALUE_MAX];
    line_kind kind = classify_line(line, length, value);
    bool fits = true;
    switch(kind) {
      case LINE_OTHER:
        if(length + 2 > capacity - used) return -1;
        memcpy(text + used, line, length);
        used += length;
        text[used++] = '\n';
        text[used] = 0;
        break;
      case LINE_HOLDER:
        fits = append(text, capacity, &used, "holder = %s\n", holder);
        break;
      case LINE_CHOICE:
      case LINE_CODE:
      case LINE_NOTE:
        break;
    }
    if(fits == false) return -1;
    line += length;
    if(*line == '\n') line++;
  }
  if(append(text, capacity, &used, "holder_choice = %s\n", choice) == false ||
     append(text, capacity, &used, "holder_code = %s\n", code_text) == false) {
    return -1;
  }
  if(note[0] != 0 &&
     append(text, capacity, &used, "holder_note = %s\n", note) == false) {
    return -1;
  }
  return 0;
}

int32_t strip_holder_record(const char* scan_path,
                            const sc_scan_result* result) {
  if(result->holder_code_outcome == FT_HOLDER_CODE_NOT_READ) return -1;
  char scan_text[STRIP_HOLDER_TEXT_MAX];
  FILE* file = http_fopen_read(scan_path);
  if(file == NULL) return -1;
  size_t length = fread(scan_text, 1, sizeof scan_text - 1, file);
  fclose(file);
  scan_text[length] = 0;
  char text[STRIP_HOLDER_TEXT_MAX];
  if(strip_holder_update(scan_text, result, text, sizeof text) != 0) {
    return -1;
  }
  return task_write_file(scan_path, text, strlen(text)) == 0 ? 0 : -1;
}
