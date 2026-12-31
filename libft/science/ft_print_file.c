/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ft_print_file.h"

#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "ft_emulsion.h"
#include "ft_paper.h"
#include "ft_text.h"

#define MAX_FRAME_NUMBER 9999
#define MAX_LINE_BYTES 256
#define MAX_ROTATION_DEGREES 270
#define BEFORE_ANY_FRAME (-1)
#define NO_PAPER_WORD "none"
#define NAME_RULE "is not 1..64 of A-Z a-z 0-9 . _ - (not starting with .)"

static bool parse_whole_numbers(const char* text, uint32_t count, double limit,
                                int32_t* out) {
  for(uint32_t index = 0; index < count; index++) {
    char* end;
    double value = strtod(text, &end);
    if(end == text ||
       !(value == floor(value)) ||
       value < -limit ||
       value > limit) {
      return false;
    }
    out[index] = (int32_t)value;
    text = end;
  }
  return ft_is_blank(text);
}

void ft_init_print_file(ft_print_file* print_file, const char* emulsion_id) {
  memset(print_file, 0, sizeof *print_file);
  size_t length = strlen(emulsion_id);
  if(length < sizeof print_file->emulsion) {
    memcpy(print_file->emulsion, emulsion_id, length + 1);
  }
}

static int32_t find_frame_slot_or_minus_1(const ft_print_file* print_file,
                                          int32_t index) {
  for(uint32_t slot = 0; slot < print_file->frame_count; slot++) {
    if(print_file->frames[slot].frame_number == index) return (int32_t)slot;
  }
  return -1;
}

static int32_t insert_frame_slot_in_order_or_minus_1(ft_print_file* print_file,
                                                     int32_t index) {
  if(print_file->frame_count >= FT_MAX_FRAMES_PER_STRIP) return -1;
  uint32_t slot = 0;
  while(slot < print_file->frame_count &&
        print_file->frames[slot].frame_number < index) {
    slot++;
  }
  memmove(&print_file->frames[slot + 1], &print_file->frames[slot],
          (print_file->frame_count - slot) * sizeof print_file->frames[0]);
  memset(&print_file->frames[slot], 0, sizeof print_file->frames[slot]);
  print_file->frames[slot].frame_number = index;
  print_file->frame_count++;
  return (int32_t)slot;
}

static bool is_rotation_valid(int32_t degrees) {
  return degrees == 0 || degrees == 90 || degrees == 180 || degrees == 270;
}

static bool is_frame_number(int32_t frame) {
  return frame >= 0 && frame <= MAX_FRAME_NUMBER;
}

static bool is_file_safe_name(const char* name) {
  size_t length = strlen(name);
  if(length < 1 || length >= FT_PRINT_NAME_BYTES || name[0] == '.') {
    return false;
  }
  for(size_t index = 0; index < length; index++) {
    char character = name[index];
    bool is_allowed = (character >= 'a' && character <= 'z') ||
                      (character >= 'A' && character <= 'Z') ||
                      (character >= '0' && character <= '9') ||
                      character == '.' ||
                      character == '_' ||
                      character == '-';
    if(is_allowed == false) return false;
  }
  return true;
}

static bool are_clicks_auto(ft_cmyd clicks) {
  return clicks.cyan == 0 &&
         clicks.magenta == 0 &&
         clicks.yellow == 0 &&
         clicks.density == 0;
}

static void drop_frame_if_empty(ft_print_file* print_file, int32_t slot) {
  if(slot < 0) return;
  const ft_print_file_frame* frame = &print_file->frames[slot];
  if(are_clicks_auto(frame->clicks) == false ||
     ft_is_tone_zero(frame->tone) == false ||
     frame->clockwise_rotation_degrees != 0 ||
     frame->has_own_paper ||
     frame->file_name_or_empty[0] != '\0') {
    return;
  }
  memmove(&print_file->frames[slot], &print_file->frames[slot + 1],
          (print_file->frame_count - (uint32_t)slot - 1) *
            sizeof print_file->frames[0]);
  print_file->frame_count--;
}

typedef struct parser {
  ft_print_file* print_file;
  const ft_emulsion* emulsion;
  bool has_paper;
  int32_t current_slot;
  uint32_t line_number;
  bool has_clicks;
  bool has_tone;
  bool has_rotation;
  bool has_name;
  bool has_frame_paper;
} parser;

static int32_t start_frame(parser* state, char* section_without_brackets,
                           ft_err* error) {
  char* name = section_without_brackets;
  unsigned line_number = state->line_number;
  bool is_frame =
    strlen(name) >= 6 && memcmp(name, "frame", 5) == 0 && ft_is_space(name[5]);
  if(is_frame == false) {
    return ft_fail(error, "line %u: unknown section [%.40s]", line_number,
                   name);
  }
  int32_t index;
  if(parse_whole_numbers(name + 5, 1, MAX_FRAME_NUMBER, &index) == false ||
     index < 0) {
    return ft_fail(error, "line %u: '[%.40s]': the frame is a number (0..%d)",
                   line_number, name, MAX_FRAME_NUMBER);
  }
  if(find_frame_slot_or_minus_1(state->print_file, index) >= 0) {
    return ft_fail(error, "line %u: [frame %d] twice", line_number, (int)index);
  }
  state->current_slot =
    insert_frame_slot_in_order_or_minus_1(state->print_file, index);
  if(state->current_slot < 0) {
    return ft_fail(error, "line %u: more than %d frames", line_number,
                   FT_MAX_FRAMES_PER_STRIP);
  }
  state->print_file->frames[state->current_slot].source_line_number =
    state->line_number;
  state->has_clicks = false;
  state->has_tone = false;
  state->has_rotation = false;
  state->has_name = false;
  state->has_frame_paper = false;
  return 0;
}

static int32_t read_tone(parser* state, const char* value,
                         ft_print_file_frame* frame, ft_err* error) {
  unsigned line_number = state->line_number;
  int32_t values[4];
  if(state->has_tone) {
    return ft_fail(error, "line %u: tone: set twice", line_number);
  }
  if(parse_whole_numbers(value, 4, FT_TONE_MAX, values) == false) {
    return ft_fail(error,
                   "line %u: tone: '%.40s' is not four whole numbers "
                   "(blacks shadows highlights whites, -%d..%d)",
                   line_number, value, FT_TONE_MAX, FT_TONE_MAX);
  }
  frame->tone = (ft_tone){values[0], values[1], values[2], values[3]};
  state->has_tone = true;
  return 0;
}

static int32_t read_paper(parser* state, const char* value, bool* was_set,
                          char* paper_id, ft_err* error) {
  unsigned line_number = state->line_number;
  if(state->emulsion == NULL) {
    return ft_fail(error, "line %u: paper: before emulsion", line_number);
  }
  if(*was_set) {
    return ft_fail(error, "line %u: paper: set twice", line_number);
  }
  const ft_paper* paper = ft_find_paper(value);
  if(paper == NULL) {
    return ft_fail(error, "line %u: paper: '%.40s' is not a paper", line_number,
                   value);
  }
  ft_err inner_error;
  if(ft_check_paper(paper, state->emulsion, &inner_error) != 0) {
    return ft_fail(error, "line %u: paper: %.180s", line_number,
                   inner_error.message);
  }
  memcpy(paper_id, paper->id, strlen(paper->id) + 1);
  *was_set = true;
  return 0;
}

static int32_t read_frame_paper(parser* state, const char* value,
                                ft_print_file_frame* frame, ft_err* error) {
  frame->has_own_paper = true;
  bool is_no_paper =
    state->has_frame_paper == false && strcmp(value, NO_PAPER_WORD) == 0;
  if(is_no_paper) {
    state->has_frame_paper = true;
    return 0;
  }
  return read_paper(state, value, &state->has_frame_paper,
                    frame->own_paper_id_or_empty, error);
}

static int32_t read_key_value(parser* state, const char* key, const char* value,
                              ft_err* error) {
  unsigned line_number = state->line_number;
  if(state->current_slot == BEFORE_ANY_FRAME && strcmp(key, "paper") == 0) {
    return read_paper(state, value, &state->has_paper,
                      state->print_file->paper_id_or_empty, error);
  }
  if(state->current_slot == BEFORE_ANY_FRAME) {
    if(strcmp(key, "emulsion") != 0) {
      return ft_fail(error, "line %u: unknown key '%.40s'", line_number, key);
    }
    if(state->emulsion != NULL) {
      return ft_fail(error, "line %u: emulsion: set twice", line_number);
    }
    state->emulsion = ft_find_emulsion(value);
    if(state->emulsion == NULL) {
      return ft_fail(error, "line %u: emulsion: '%.40s' is not an emulsion",
                     line_number, value);
    }
    memcpy(state->print_file->emulsion, state->emulsion->id,
           strlen(state->emulsion->id) + 1);
    return 0;
  }
  ft_print_file_frame* frame = &state->print_file->frames[state->current_slot];
  if(strcmp(key, "name") == 0) {
    if(state->has_name) {
      return ft_fail(error, "line %u: name: set twice", line_number);
    }
    if(is_file_safe_name(value) == false) {
      return ft_fail(error, "line %u: name: '%.40s' " NAME_RULE, line_number,
                     value);
    }
    memcpy(frame->file_name_or_empty, value, strlen(value) + 1);
    state->has_name = true;
    return 0;
  }
  if(strcmp(key, "rotate") == 0) {
    int32_t degrees;
    if(state->has_rotation) {
      return ft_fail(error, "line %u: rotate: set twice", line_number);
    }
    if(parse_whole_numbers(value, 1, MAX_ROTATION_DEGREES, &degrees) == false ||
       is_rotation_valid(degrees) == false) {
      return ft_fail(error, "line %u: rotate: '%.40s' is not 0, 90, 180 or 270",
                     line_number, value);
    }
    frame->clockwise_rotation_degrees = degrees;
    state->has_rotation = true;
    return 0;
  }
  if(strcmp(key, "paper") == 0) {
    return read_frame_paper(state, value, frame, error);
  }
  if(strcmp(key, "tone") == 0) return read_tone(state, value, frame, error);
  if(strcmp(key, "cmyd") != 0) {
    return ft_fail(error, "line %u: unknown key '%.40s' in [frame %d]",
                   line_number, key, (int)frame->frame_number);
  }
  if(state->has_clicks) {
    return ft_fail(error, "line %u: cmyd: set twice", line_number);
  }
  int32_t values[4];
  if(parse_whole_numbers(value, 4, FT_PRINT_CLICKS_MAX, values) == false) {
    return ft_fail(error,
                   "line %u: cmyd: '%.40s' is not four whole numbers "
                   "(c m y d, -%d..%d)",
                   line_number, value, FT_PRINT_CLICKS_MAX,
                   FT_PRINT_CLICKS_MAX);
  }
  frame->clicks.cyan = values[0];
  frame->clicks.magenta = values[1];
  frame->clicks.yellow = values[2];
  frame->clicks.density = values[3];
  state->has_clicks = true;
  return 0;
}

int32_t ft_parse_print_file(const char* text, size_t text_length,
                            ft_print_file* print_file, ft_err* error) {
  parser state;
  memset(&state, 0, sizeof state);
  state.print_file = print_file;
  state.current_slot = BEFORE_ANY_FRAME;
  memset(print_file, 0, sizeof *print_file);
  size_t position = 0;
  while(position < text_length && text[position] != '\0') {
    char line[MAX_LINE_BYTES];
    size_t length = 0;
    state.line_number++;
    while(position < text_length &&
          text[position] != '\0' &&
          text[position] != '\n') {
      if(length + 1 >= sizeof line) {
        return ft_fail(error, "line %u: too long", (unsigned)state.line_number);
      }
      line[length] = text[position];
      length++;
      position++;
    }
    if(position < text_length && text[position] == '\n') position++;
    line[length] = '\0';
    char* hash = strchr(line, '#');
    if(hash != NULL) *hash = '\0';
    char* content = ft_trim(line);
    if(content[0] == '\0') continue;
    if(content[0] == '[') {
      size_t content_length = strlen(content);
      if(content[content_length - 1] != ']') {
        return ft_fail(error, "line %u: '%.40s' is not a [section]",
                       (unsigned)state.line_number, content);
      }
      content[content_length - 1] = '\0';
      if(start_frame(&state, ft_trim(content + 1), error) != 0) return -1;
      continue;
    }
    char* equals = strchr(content, '=');
    if(equals == NULL) {
      return ft_fail(error, "line %u: expected key = value",
                     (unsigned)state.line_number);
    }
    *equals = '\0';
    if(read_key_value(&state, ft_trim(content), ft_trim(equals + 1), error) !=
       0) {
      return -1;
    }
  }
  if(state.emulsion == NULL) {
    return ft_fail(error, "emulsion: missing (emulsion = <id>)");
  }
  for(uint32_t slot = 0; slot < print_file->frame_count; slot++) {
    ft_err inner_error;
    if(ft_check_print_clicks(state.emulsion, print_file->frames[slot].clicks,
                             &inner_error) != 0) {
      return ft_fail(error, "line %u: %.180s",
                     (unsigned)print_file->frames[slot].source_line_number,
                     inner_error.message);
    }
  }
  return 0;
}

static void append_four_numbers(ft_text_buffer* buffer, const char* key,
                                int32_t first, int32_t second, int32_t third,
                                int32_t fourth) {
  ft_append_text(buffer, key);
  ft_append_integer(buffer, first);
  ft_append_text(buffer, " ");
  ft_append_integer(buffer, second);
  ft_append_text(buffer, " ");
  ft_append_integer(buffer, third);
  ft_append_text(buffer, " ");
  ft_append_integer(buffer, fourth);
  ft_append_text(buffer, "\n");
}

size_t ft_format_print_file(const ft_print_file* print_file, char* text,
                            size_t text_capacity_bytes) {
  ft_text_buffer buffer = {
    .text = text, .capacity = text_capacity_bytes, .length = 0};
  if(text_capacity_bytes > 0) text[0] = '\0';
  ft_append_text(&buffer, "emulsion = ");
  ft_append_text(&buffer, print_file->emulsion);
  ft_append_text(&buffer, "\n");
  if(print_file->paper_id_or_empty[0] != '\0') {
    ft_append_text(&buffer, "paper = ");
    ft_append_text(&buffer, print_file->paper_id_or_empty);
    ft_append_text(&buffer, "\n");
  }
  for(uint32_t slot = 0; slot < print_file->frame_count; slot++) {
    const ft_print_file_frame* frame = &print_file->frames[slot];
    const ft_cmyd* clicks = &frame->clicks;
    ft_append_text(&buffer, "\n[frame ");
    ft_append_integer(&buffer, frame->frame_number);
    ft_append_text(&buffer, "]\n");
    if(frame->file_name_or_empty[0] != '\0') {
      ft_append_text(&buffer, "name = ");
      ft_append_text(&buffer, frame->file_name_or_empty);
      ft_append_text(&buffer, "\n");
    }
    if(frame->has_own_paper) {
      ft_append_text(&buffer, "paper = ");
      ft_append_text(&buffer, frame->own_paper_id_or_empty[0] != '\0'
                                ? frame->own_paper_id_or_empty
                                : NO_PAPER_WORD);
      ft_append_text(&buffer, "\n");
    }
    bool is_alone = frame->has_own_paper == false &&
                    frame->clockwise_rotation_degrees == 0 &&
                    frame->file_name_or_empty[0] == '\0' &&
                    ft_is_tone_zero(frame->tone);
    if(are_clicks_auto(*clicks) == false || is_alone) {
      append_four_numbers(&buffer, "cmyd = ", clicks->cyan, clicks->magenta,
                          clicks->yellow, clicks->density);
    }
    if(ft_is_tone_zero(frame->tone) == false) {
      append_four_numbers(&buffer, "tone = ", frame->tone.blacks,
                          frame->tone.shadows, frame->tone.highlights,
                          frame->tone.whites);
    }
    if(frame->clockwise_rotation_degrees != 0) {
      ft_append_text(&buffer, "rotate = ");
      ft_append_integer(&buffer, frame->clockwise_rotation_degrees);
      ft_append_text(&buffer, "\n");
    }
  }
  return buffer.length;
}

static int32_t find_canonical_paper_id(const ft_print_file* print_file,
                                       const char* paper_id_or_empty,
                                       const char** canonical_id,
                                       ft_err* error) {
  *canonical_id = "";
  if(paper_id_or_empty[0] == '\0') return 0;
  const ft_paper* paper = ft_find_paper(paper_id_or_empty);
  if(paper == NULL) {
    return ft_fail(error, "paper: '%.40s' is not a paper", paper_id_or_empty);
  }
  if(ft_check_paper(paper, ft_find_emulsion(print_file->emulsion), error) !=
     0) {
    return -1;
  }
  *canonical_id = paper->id;
  return 0;
}

int32_t ft_set_print_paper(ft_print_file* print_file,
                           const char* paper_id_or_empty, ft_err* error) {
  const char* paper_id;
  if(find_canonical_paper_id(print_file, paper_id_or_empty, &paper_id, error) !=
     0) {
    return -1;
  }
  memcpy(print_file->paper_id_or_empty, paper_id, strlen(paper_id) + 1);
  return 0;
}

ft_cmyd ft_get_print_clicks(const ft_print_file* print_file, int32_t frame) {
  static const ft_cmyd NONE = {0, 0, 0, 0};
  int32_t slot = find_frame_slot_or_minus_1(print_file, frame);
  return slot < 0 ? NONE : print_file->frames[slot].clicks;
}

static int32_t get_or_create_slot(ft_print_file* print_file, int32_t frame,
                                  bool should_create, int32_t* slot,
                                  ft_err* error) {
  *slot = find_frame_slot_or_minus_1(print_file, frame);
  if(*slot >= 0 || should_create == false) return 0;
  *slot = insert_frame_slot_in_order_or_minus_1(print_file, frame);
  if(*slot < 0)
    return ft_fail(error, "more than %d frames", FT_MAX_FRAMES_PER_STRIP);
  return 0;
}

const char* ft_get_print_frame_paper(const ft_print_file* print_file,
                                     int32_t frame) {
  int32_t slot = find_frame_slot_or_minus_1(print_file, frame);
  bool has_own_paper = slot >= 0 && print_file->frames[slot].has_own_paper;
  return has_own_paper ? print_file->frames[slot].own_paper_id_or_empty
                       : print_file->paper_id_or_empty;
}

int32_t ft_set_print_frame_paper(ft_print_file* print_file, int32_t frame,
                                 const char* paper_id_or_empty, ft_err* error) {
  if(is_frame_number(frame) == false) {
    return ft_fail(error, "frame %d (0..%d)", (int)frame, MAX_FRAME_NUMBER);
  }
  const char* paper_id;
  if(find_canonical_paper_id(print_file, paper_id_or_empty, &paper_id, error) !=
     0) {
    return -1;
  }
  bool is_own = strcmp(paper_id, print_file->paper_id_or_empty) != 0;
  int32_t slot;
  if(get_or_create_slot(print_file, frame, is_own, &slot, error) != 0) {
    return -1;
  }
  if(slot < 0) return 0;
  print_file->frames[slot].has_own_paper = is_own;
  memcpy(print_file->frames[slot].own_paper_id_or_empty, is_own ? paper_id : "",
         is_own ? strlen(paper_id) + 1 : 1);
  drop_frame_if_empty(print_file, slot);
  return 0;
}

int32_t ft_set_print_clicks(ft_print_file* print_file, int32_t frame,
                            ft_cmyd clicks, ft_err* error) {
  const ft_emulsion* emulsion = ft_find_emulsion(print_file->emulsion);
  if(emulsion == NULL) {
    return ft_fail(error, "emulsion: '%.40s' is not an emulsion",
                   print_file->emulsion);
  }
  if(is_frame_number(frame) == false) {
    return ft_fail(error, "frame %d (0..%d)", (int)frame, MAX_FRAME_NUMBER);
  }
  if(ft_check_print_clicks(emulsion, clicks, error) != 0) return -1;
  int32_t slot;
  if(get_or_create_slot(print_file, frame, are_clicks_auto(clicks) == false,
                        &slot, error) != 0) {
    return -1;
  }
  if(slot < 0) return 0;
  print_file->frames[slot].clicks = clicks;
  drop_frame_if_empty(print_file, slot);
  return 0;
}

ft_tone ft_get_print_tone(const ft_print_file* print_file, int32_t frame) {
  static const ft_tone ZERO = {0, 0, 0, 0};
  int32_t slot = find_frame_slot_or_minus_1(print_file, frame);
  return slot < 0 ? ZERO : print_file->frames[slot].tone;
}

int32_t ft_set_print_tone(ft_print_file* print_file, int32_t frame,
                          ft_tone tone, ft_err* error) {
  if(is_frame_number(frame) == false) {
    return ft_fail(error, "frame %d (0..%d)", (int)frame, MAX_FRAME_NUMBER);
  }
  if(ft_check_tone(tone, error) != 0) return -1;
  int32_t slot;
  if(get_or_create_slot(print_file, frame, ft_is_tone_zero(tone) == false,
                        &slot, error) != 0) {
    return -1;
  }
  if(slot < 0) return 0;
  print_file->frames[slot].tone = tone;
  drop_frame_if_empty(print_file, slot);
  return 0;
}

int32_t ft_get_print_clockwise_degrees(const ft_print_file* print_file,
                                       int32_t frame) {
  int32_t slot = find_frame_slot_or_minus_1(print_file, frame);
  return slot < 0 ? 0 : print_file->frames[slot].clockwise_rotation_degrees;
}

int32_t ft_set_print_rotation(ft_print_file* print_file, int32_t frame,
                              int32_t clockwise_degrees, ft_err* error) {
  if(is_frame_number(frame) == false) {
    return ft_fail(error, "frame %d (0..%d)", (int)frame, MAX_FRAME_NUMBER);
  }
  if(is_rotation_valid(clockwise_degrees) == false) {
    return ft_fail(error, "rotate: %d is not 0, 90, 180 or 270",
                   (int)clockwise_degrees);
  }
  int32_t slot;
  if(get_or_create_slot(print_file, frame, clockwise_degrees != 0, &slot,
                        error) != 0)
    return -1;
  if(slot < 0) return 0;
  print_file->frames[slot].clockwise_rotation_degrees = clockwise_degrees;
  drop_frame_if_empty(print_file, slot);
  return 0;
}

int32_t ft_set_print_name(ft_print_file* print_file, int32_t frame,
                          const char* name_or_empty, ft_err* error) {
  if(is_frame_number(frame) == false) {
    return ft_fail(error, "frame %d (0..%d)", (int)frame, MAX_FRAME_NUMBER);
  }
  if(name_or_empty[0] != '\0' && is_file_safe_name(name_or_empty) == false) {
    return ft_fail(error, "name: '%.40s' " NAME_RULE, name_or_empty);
  }
  int32_t slot;
  if(get_or_create_slot(print_file, frame, name_or_empty[0] != '\0', &slot,
                        error) != 0) {
    return -1;
  }
  if(slot < 0) return 0;
  memcpy(print_file->frames[slot].file_name_or_empty, name_or_empty,
         strlen(name_or_empty) + 1);
  drop_frame_if_empty(print_file, slot);
  return 0;
}
