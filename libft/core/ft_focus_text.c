/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ft_focus_text.h"

#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "ft_geom.h"
#include "ft_text.h"

#define LARGEST_CORRECTION_STEPS 50000
#define INT32_MAX_DIGITS 10
#define FIRST_PRINTABLE_CHARACTER ' '
#define LAST_PRINTABLE_CHARACTER '~'

static bool copy_line_and_tell_if_too_long(char* line, size_t line_capacity,
                                           const char* line_start,
                                           size_t line_length) {
  bool is_too_long = line_length >= line_capacity - 1;
  size_t copy_length = is_too_long ? line_capacity - 1 : line_length;
  memcpy(line, line_start, copy_length);
  line[copy_length] = '\0';
  return is_too_long;
}

static bool is_blank(char character) {
  return character == ' ' || character == '\t';
}

static bool is_digit(char character) {
  return character >= '0' && character <= '9';
}

static const char* skip_blanks(const char* cursor) {
  while(is_blank(*cursor)) cursor++;
  return cursor;
}

static bool is_line_end(const char* cursor) {
  return cursor[0] == '\0' || (cursor[0] == '\r' && cursor[1] == '\0');
}

static bool starts_with_keyword(const char* cursor, const char* keyword) {
  size_t length = strlen(keyword);
  return strncmp(cursor, keyword, length) == 0 &&
         (is_blank(cursor[length]) || cursor[length] == '=');
}

static const char* after_keyword_and_equals_or_null(const char* cursor,
                                                    const char* keyword) {
  cursor = skip_blanks(cursor + strlen(keyword));
  if(*cursor != '=') return NULL;
  return skip_blanks(cursor + 1);
}

static const char* read_int32_or_null(const char* cursor, int32_t* value) {
  bool is_negative = *cursor == '-';
  if(is_negative) cursor++;
  if(is_digit(*cursor) == false) return NULL;
  int64_t magnitude = 0;
  for(uint32_t digits = 0; is_digit(*cursor); digits++, cursor++) {
    if(digits == INT32_MAX_DIGITS) return NULL;
    magnitude = magnitude * 10 + (*cursor - '0');
  }
  int64_t signed_value = is_negative ? -magnitude : magnitude;
  if(signed_value < INT32_MIN || signed_value > INT32_MAX) return NULL;
  *value = (int32_t)signed_value;
  return cursor;
}

static const char* read_index_or_null(const char* cursor, uint32_t count,
                                      uint32_t* index) {
  int32_t value;
  cursor = read_int32_or_null(cursor, &value);
  if(cursor == NULL || value < 0 || (uint32_t)value >= count) return NULL;
  *index = (uint32_t)value;
  return cursor;
}

static int32_t read_kept_slot(ft_kept_motor_positions* kept, const char* cursor,
                              uint32_t line_number, ft_err* error) {
  uint32_t slot;
  int32_t steps[FT_MOTOR_POSITIONS_COLUMN_COUNT];
  cursor = after_keyword_and_equals_or_null(cursor, "slot");
  if(cursor != NULL) {
    cursor = read_index_or_null(cursor, FT_MOTOR_POSITIONS_SLOT_COUNT, &slot);
  }
  for(uint32_t column = 0;
      cursor != NULL && column < FT_MOTOR_POSITIONS_COLUMN_COUNT; column++) {
    if(is_blank(*cursor) == false) {
      cursor = NULL;
      break;
    }
    cursor = read_int32_or_null(skip_blanks(cursor), &steps[column]);
  }
  if(cursor == NULL || is_line_end(skip_blanks(cursor)) == false) {
    return ft_fail(error,
                   "focus file line %u: expected slot = 0 to 19, then CCD, "
                   "OPTIC and DRUM steps",
                   (unsigned)line_number);
  }
  if(kept->has_slot[slot]) {
    return ft_fail(error, "focus file line %u: slot %u twice",
                   (unsigned)line_number, (unsigned)slot);
  }
  kept->has_slot[slot] = true;
  memcpy(kept->slot_ccd_optic_drum_steps[slot], steps, sizeof steps);
  return 0;
}

static bool is_printable_text(const char* text, size_t length) {
  for(size_t position = 0; position < length; position++) {
    if(text[position] < FIRST_PRINTABLE_CHARACTER ||
       text[position] > LAST_PRINTABLE_CHARACTER) {
      return false;
    }
  }
  return true;
}

static int32_t read_kept_info(ft_kept_motor_positions* kept, const char* cursor,
                              uint32_t line_number, ft_err* error) {
  uint32_t index;
  cursor = after_keyword_and_equals_or_null(cursor, "info");
  if(cursor != NULL) {
    cursor = read_index_or_null(cursor, FT_MOTOR_POSITIONS_INFO_COUNT, &index);
  }
  if(cursor == NULL || (is_line_end(cursor) == false && *cursor != ' ')) {
    return ft_fail(error,
                   "focus file line %u: expected info = 0 to 5, then text",
                   (unsigned)line_number);
  }
  const char* text = is_line_end(cursor) ? cursor : cursor + 1;
  size_t length = strlen(text);
  if(length > 0 && text[length - 1] == '\r') length--;
  if(length > FT_MOTOR_POSITIONS_INFO_MAX_CHARACTERS) {
    return ft_fail(error, "focus file line %u: info longer than %d characters",
                   (unsigned)line_number,
                   FT_MOTOR_POSITIONS_INFO_MAX_CHARACTERS);
  }
  if(is_printable_text(text, length) == false) {
    return ft_fail(error, "focus file line %u: info is not printable text",
                   (unsigned)line_number);
  }
  if(kept->has_info[index]) {
    return ft_fail(error, "focus file line %u: info %u twice",
                   (unsigned)line_number, (unsigned)index);
  }
  kept->has_info[index] = true;
  memcpy(kept->info[index], text, length);
  kept->info[index][length] = '\0';
  return 0;
}

static const char* after_equals_or_null(const char* text) {
  text = ft_skip_spaces(text);
  return *text == '=' ? text + 1 : NULL;
}

static const char* after_lowercase_key_or_null(const char* text, char* key,
                                               size_t key_capacity) {
  size_t length = 0;
  while(text[length] >= 'a' && text[length] <= 'z') {
    if(length == key_capacity - 1) return NULL;
    key[length] = text[length];
    length++;
  }
  key[length] = '\0';
  return length == 0 ? NULL : text + length;
}

int32_t ft_parse_lens(ft_lens* lens, const char* focus_file_text,
                      size_t focus_file_length_bytes, ft_err* error) {
  ft_kept_motor_positions kept;
  return ft_parse_lens_and_kept_motor_positions(lens, &kept, focus_file_text,
                                                focus_file_length_bytes, error);
}

int32_t ft_parse_lens_and_kept_motor_positions(ft_lens* lens,
                                               ft_kept_motor_positions* kept,
                                               const char* focus_file_text,
                                               size_t focus_file_length_bytes,
                                               ft_err* error) {
  enum {
    SEEN_FILM = 1,
    SEEN_GAP_OFFSET = 2,
    SEEN_FOCAL_LENGTH = 4,
    SEEN_PIXEL_PITCH = 8,
    SEEN_ALL = 15
  };
  ft_lens parsed = {0};
  ft_kept_motor_positions parsed_kept;
  memset(&parsed_kept, 0, sizeof parsed_kept);
  uint32_t seen = 0;
  bool has_ccd_focal_length = false;
  uint32_t line_number = 0;
  size_t position = 0;

  while(position < focus_file_length_bytes) {
    char line[160];
    const char* line_start = focus_file_text + position;
    const char* newline =
      memchr(line_start, '\n', focus_file_length_bytes - position);
    size_t line_length = newline != NULL ? (size_t)(newline - line_start)
                                         : focus_file_length_bytes - position;
    position += line_length + (newline != NULL ? 1 : 0);
    line_number++;

    bool is_too_long = copy_line_and_tell_if_too_long(line, sizeof line,
                                                      line_start, line_length);

    const char* cursor = line;
    while(*cursor == ' ' || *cursor == '\t') cursor++;
    ft_is_scanner_mark(line, strlen(line), parsed.scanner_id_or_empty);
    if(*cursor == '#' || *cursor == '\0' || *cursor == '\r') continue;
    if(is_too_long) {
      return ft_fail(error, "focus file line %u: too long",
                     (unsigned)line_number);
    }

    if(starts_with_keyword(cursor, "slot")) {
      if(read_kept_slot(&parsed_kept, cursor, line_number, error) != 0) {
        return -1;
      }
      continue;
    }
    if(starts_with_keyword(cursor, "info")) {
      if(read_kept_info(&parsed_kept, cursor, line_number, error) != 0) {
        return -1;
      }
      continue;
    }

    bool is_correction = strncmp(cursor, "correct", 7) == 0 &&
                         (cursor[7] == ' ' || cursor[7] == '=');
    if(is_correction) {
      double scale_ppi = 0;
      double offset_steps = 0;
      const char* at = after_equals_or_null(cursor + 7);
      if(at != NULL) at = ft_after_number_or_null(at, &scale_ppi);
      if(at != NULL) at = ft_after_number_or_null(at, &offset_steps);
      if(!ft_is_the_end(at)) {
        return ft_fail(error,
                       "focus file line %u: expected correct = scale offset",
                       (unsigned)line_number);
      }
      if(isfinite(scale_ppi) == false ||
         isfinite(offset_steps) == false ||
         !(scale_ppi > 0) ||
         fabs(offset_steps) > LARGEST_CORRECTION_STEPS) {
        return ft_fail(error, "focus file line %u: correction out of range",
                       (unsigned)line_number);
      }
      uint32_t count = parsed.correction_count;
      if(count == FT_LENS_CORRECTION_MAX) {
        return ft_fail(error, "focus file line %u: more than %d corrections",
                       (unsigned)line_number, FT_LENS_CORRECTION_MAX);
      }
      if(count > 0 && !(scale_ppi > parsed.correction_scale_ppi[count - 1])) {
        return ft_fail(error,
                       "focus file line %u: correction scales must ascend",
                       (unsigned)line_number);
      }
      parsed.correction_scale_ppi[count] = scale_ppi;
      parsed.correction_tandem_steps[count] = offset_steps;
      parsed.correction_count = count + 1;
      continue;
    }

    char key[16];
    double value = 0;
    const char* at = after_lowercase_key_or_null(cursor, key, sizeof key);
    if(at != NULL) at = after_equals_or_null(at);
    if(at != NULL) at = ft_after_number_or_null(at, &value);
    if(!ft_is_the_end(at)) {
      return ft_fail(error, "focus file line %u: expected key = number",
                     (unsigned)line_number);
    }
    if(isfinite(value) == false) {
      return ft_fail(error, "focus file line %u: value not finite",
                     (unsigned)line_number);
    }
    if(strcmp(key, "film") == 0) {
      parsed.film_steps = value;
      seen |= SEEN_FILM;
    } else if(strcmp(key, "w") == 0) {
      parsed.image_distance_offset_steps = value;
      seen |= SEEN_GAP_OFFSET;
    } else if(strcmp(key, "fl") == 0) {
      parsed.focal_length_steps = value;
      seen |= SEEN_FOCAL_LENGTH;
    } else if(strcmp(key, "flc") == 0) {
      parsed.ccd_focal_length_steps_or_0_same_as_lens = value;
      has_ccd_focal_length = true;
    } else if(strcmp(key, "p") == 0) {
      parsed.pixel_pitch_inches = value;
      seen |= SEEN_PIXEL_PITCH;
    } else {
      return ft_fail(error, "focus file line %u: unknown key %s",
                     (unsigned)line_number, key);
    }
  }
  if(seen != SEEN_ALL) {
    return ft_fail(error, "focus file: needs film, w, fl and p");
  }
  if(!(parsed.focal_length_steps > 0) ||
     !(parsed.pixel_pitch_inches > 0) ||
     isfinite(parsed.film_steps) == false) {
    return ft_fail(error, "focus file: fl and p must be positive");
  }
  if(has_ccd_focal_length &&
     !(parsed.ccd_focal_length_steps_or_0_same_as_lens > 0)) {
    return ft_fail(error, "focus file: flc must be positive");
  }
  parsed.ccd_centre_pixel = ft_get_usable_ccd_centre_pixel(
    parsed_kept.slot_ccd_optic_drum_steps[FT_MOTOR_POSITIONS_CCD_CENTRE_SLOT]
                                         [FT_MOTOR_POSITIONS_DRUM]);
  *lens = parsed;
  *kept = parsed_kept;
  return 0;
}
