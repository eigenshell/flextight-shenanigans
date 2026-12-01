/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The focus curve file (focus.txt) from text in memory. Apart from
 * ft_focus.c, which the scanner links: parsing needs sscanf. */
#include "ft_focus_text.h"

#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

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

int32_t ft_parse_lens(ft_lens* lens, const char* focus_file_text,
                      size_t focus_file_length_bytes, ft_err* error) {
  enum {
    SEEN_FILM = 1,
    SEEN_GAP_OFFSET = 2,
    SEEN_FOCAL_LENGTH = 4,
    SEEN_PIXEL_PITCH = 8,
    SEEN_ALL = 15
  };
  ft_lens parsed = {0};
  uint32_t seen = 0;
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
    if(*cursor == '#' || *cursor == '\0' || *cursor == '\r') continue;
    if(is_too_long) {
      return ft_fail(error, "focus file line %u: too long",
                     (unsigned)line_number);
    }

    int parsed_characters = 0;
    bool is_correction = strncmp(cursor, "correct", 7) == 0 &&
                         (cursor[7] == ' ' || cursor[7] == '=');
    if(is_correction) {
      double scale_ppi;
      double offset_steps;
      if(sscanf(cursor, "correct = %lf %lf %n", &scale_ppi, &offset_steps,
                &parsed_characters) != 2 ||
         cursor[parsed_characters] != '\0') {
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
    double value;
    if(sscanf(cursor, "%15[a-z] = %lf %n", key, &value, &parsed_characters) !=
         2 ||
       cursor[parsed_characters] != '\0') {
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
  *lens = parsed;
  return 0;
}
