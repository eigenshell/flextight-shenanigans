/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ft_focus_text.h"

#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "ft_geom.h"
#include "ft_motor_positions_page.h"
#include "ft_text.h"

#define LARGEST_CORRECTION_STEPS 50000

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

static bool starts_with_keyword(const char* cursor, const char* keyword) {
  size_t length = strlen(keyword);
  return strncmp(cursor, keyword, length) == 0 &&
         (is_blank(cursor[length]) || cursor[length] == '=');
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

static void read_ccd_centre_when_in_slot(const char* cursor,
                                         int32_t* ccd_centre_pixel) {
  double slot = 0;
  double steps[FT_MOTOR_POSITIONS_COLUMN_COUNT];
  const char* at = after_equals_or_null(cursor + strlen("slot"));
  if(at != NULL) at = ft_after_number_or_null(at, &slot);
  for(uint32_t column = 0;
      at != NULL && column < FT_MOTOR_POSITIONS_COLUMN_COUNT; column++) {
    at = ft_after_number_or_null(at, &steps[column]);
  }
  if(ft_is_the_end(at) == false ||
     slot != FT_MOTOR_POSITIONS_CCD_CENTRE_SLOT ||
     !(fabs(steps[FT_MOTOR_POSITIONS_DRUM]) <= INT32_MAX)) {
    return;
  }
  *ccd_centre_pixel =
    ft_get_usable_ccd_centre_pixel((int32_t)steps[FT_MOTOR_POSITIONS_DRUM]);
}

int32_t ft_parse_lens(ft_lens* lens, const char* focus_file_text,
                      size_t focus_file_length_bytes, ft_err* error) {
  enum {
    SEEN_FILM = 1,
    SEEN_GAP_OFFSET = 2,
    SEEN_FOCAL_LENGTH = 4,
    SEEN_PIXEL_PITCH = 8,
    SEEN_ALL = 15
  };
  ft_lens parsed = {.ccd_centre_pixel = FT_DEFAULT_CCD_CENTRE_PIXEL};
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
      read_ccd_centre_when_in_slot(cursor, &parsed.ccd_centre_pixel);
      continue;
    }
    bool is_kept_by_an_earlier_import = starts_with_keyword(cursor, "info");
    if(is_kept_by_an_earlier_import) continue;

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
  *lens = parsed;
  return 0;
}
