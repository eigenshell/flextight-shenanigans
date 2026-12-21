/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ft_job.h"

#include <errno.h>
#include <inttypes.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ft_holder.h"
#include "ft_plan.h"
#include "ft_text.h"

#define WORD_COUNT(words) (sizeof words / sizeof words[0])

#define MAX_LINE_BYTES 256
#define MAX_FRAME_NUMBER 1000000
#define MIN_TARGET_LONG_SIDE_PIXELS 100
#define MAX_TARGET_LONG_SIDE_PIXELS 20000
#define MAX_FILM_BASE_DENSITY 4.5
#define MAX_TILT_DEGREES 45
#define MAX_BIN 12
#define WHERE_BYTES 48

typedef enum strip_key {
  STRIP_HOLDER,
  STRIP_FILM,
  STRIP_FOCUS,
  STRIP_FOCUS_OFFSET,
  STRIP_FILM_BASE,
  STRIP_TARGET_PIXELS,
  STRIP_EVERY_FRAME_AT_STRIP_PPI,
  STRIP_NEXT_FRAME
} strip_key;
static const char* const STRIP_KEYS[] = {"holder",
                                         "film",
                                         "focus",
                                         "focus_offset",
                                         "film_base",
                                         FT_TARGET_PIXELS_KEY,
                                         FT_EVERY_FRAME_AT_STRIP_PPI_KEY,
                                         "next_frame"};

typedef enum frame_key {
  FRAME_TYPE,
  FRAME_INCLUDE,
  FRAME_PPI,
  FRAME_WINDOW,
  FRAME_TILT,
  FRAME_SPROCKETS,
  FRAME_STRAIGHTEN,
  FRAME_CONFIDENCE,
  FRAME_FOCUS_OFFSET,
  FRAME_DONE,
  FRAME_BIN,
  FRAME_SCAN,
  FRAME_TARGET_PIXELS,
  FRAME_FOCUS_PROBE,
  FRAME_FASTEST,
  FRAME_HDR
} frame_key;
static const char* const FRAME_KEYS[] = {"type",
                                         "include",
                                         "ppi",
                                         "window",
                                         "tilt",
                                         "sprockets",
                                         "straighten",
                                         "confidence",
                                         "focus_offset",
                                         "done",
                                         "bin",
                                         "scan",
                                         FT_TARGET_PIXELS_KEY,
                                         "focus_probe",
                                         "fastest",
                                         "hdr"};

typedef struct key_of_older_files {
  const char* word;
  int32_t key_index;
} key_of_older_files;
static const key_of_older_files STRIP_KEYS_OF_OLDER_FILES[] = {
  {FT_TARGET_PIXELS_KEY_OF_OLDER_FILES, STRIP_TARGET_PIXELS},
  {FT_EVERY_FRAME_AT_STRIP_PPI_KEY_OF_OLDER_FILES,
   STRIP_EVERY_FRAME_AT_STRIP_PPI}};
static const key_of_older_files FRAME_KEYS_OF_OLDER_FILES[] = {
  {"group", FRAME_SCAN}, {"share_px", FRAME_TARGET_PIXELS}};

static const char* yes_or_no(bool value) { return value ? "yes" : "no"; }

int32_t ft_get_frame_bin(const ft_job_frame* frame, double scale_ceiling_ppi) {
  if(frame->bin_or_0_fastest != 0) return frame->bin_or_0_fastest;
  return ft_get_bin_for_ppi(frame->output_ppi, scale_ceiling_ppi);
}

double ft_get_frame_target_long_side_pixels(const ft_job* job,
                                            const ft_job_frame* frame) {
  if(frame->target_long_side_pixels_or_0 > 0)
    return frame->target_long_side_pixels_or_0;
  return job->target_long_side_pixels_or_0;
}

static double get_job_scale_ceiling_ppi(const ft_job* job) {
  const ft_holder* holder = ft_find_holder(job->holder_type);
  return holder != NULL ? ft_get_holder_scale_ceiling_ppi(holder)
                        : FT_SCALE_MAX_PPI;
}

static void append_bin_options(ft_text_buffer* out, const ft_job* job,
                               const ft_job_frame* frame) {
  uint32_t bins[6];
  uint32_t bin_count = ft_find_bins_for_ppi(
    frame->output_ppi, get_job_scale_ceiling_ppi(job), bins);
  if(bin_count < 2) return;
  ft_append_format(out,
                   "# bin options at %g ppi (time, light):", frame->output_ppi);
  for(uint32_t index = 0; index < bin_count; index++) {
    double light = ft_estimate_relative_light(&ft_lens_default,
                                              frame->output_ppi * bins[index]);
    double seconds = ft_estimate_scan_seconds(frame->output_ppi, bins[index],
                                              frame->along_length_mm);
    ft_append_format(out, "%s %u: %.0f s %.1fx", index > 0 ? " |" : "",
                     (unsigned)bins[index], seconds, light);
  }
  ft_append_format(out, "\n");
}

static bool is_job_in_range(const ft_job* job) {
  for(uint32_t index = 0; index < job->frame_count; index++) {
    if(!ft_is_frame_type_known(job->frames[index].type)) return false;
  }
  return true;
}

static void append_frame(ft_text_buffer* out, const ft_job* job,
                         const ft_job_frame* frame) {
  ft_append_format(out,
                   "\n[frame %u]\ntype = %s\ninclude = %s\nppi = %g\n"
                   "bin = %d   # 0 = fastest; smaller = more light, slower\n",
                   (unsigned)frame->number, ft_frame_type_words[frame->type],
                   yes_or_no(frame->is_included), frame->output_ppi,
                   (int)frame->bin_or_0_fastest);
  append_bin_options(out, job, frame);
  ft_append_format(
    out,
    "window = %.3f %.3f %.3f %.3f   # y0 x0 length width, mm\n"
    "tilt = %.2f\nsprockets = %s\nstraighten = %s\n"
    "confidence = %s\nfocus_offset = %" PRId64 "\ndone = %s\n",
    frame->along_start_mm, frame->across_start_mm, frame->along_length_mm,
    frame->across_width_mm, frame->tilt_degrees,
    yes_or_no(frame->has_sprockets_in_window),
    yes_or_no(frame->should_straighten),
    frame->is_detection_unsure ? "low" : "high",
    frame->measured_focus_offset_steps, yes_or_no(frame->was_scanned));
  if(job->target_long_side_pixels_or_0 > 0) {
    ft_append_format(
      out, "scan = %d   # frames with one scan number are scanned together\n",
      (int)frame->scan_or_0);
  }
  if(frame->target_long_side_pixels_or_0 > 0) {
    ft_append_format(out,
                     FT_TARGET_PIXELS_KEY
                     " = %g   # this frame's target, px on its long side\n",
                     frame->target_long_side_pixels_or_0);
  }
  if(frame->has_focus_probe_before_window) {
    ft_append_format(out,
                     "focus_probe = yes   # a focus probe before its window\n");
  }
  if(frame->prefers_speed_over_dmax) {
    ft_append_format(
      out, "fastest = yes   # planned for speed, not the most light\n");
  }
  if(frame->wants_hdr) {
    ft_append_format(out,
                     "hdr = yes   # the preview's advised longer exposure\n");
  }
}

static uint32_t find_highest_frame_index(const ft_job* job) {
  uint32_t highest = 0;
  for(uint32_t index = 0; index < job->frame_count; index++) {
    if(job->frames[index].number > highest) highest = job->frames[index].number;
  }
  return highest;
}

size_t ft_format_job(const ft_job* job, char* text, size_t text_capacity) {
  ft_text_buffer buffer = {
    .text = text, .capacity = text_capacity, .length = 0};
  ft_text_buffer* out = &buffer;
  if(text_capacity > 0) text[0] = '\0';
  if(is_job_in_range(job) == false) return FT_JOB_FIELD_OUT_OF_RANGE;

  ft_append_format(
    out,
    "[strip]\nholder = %s\nfilm = %s\nfocus = %s\n"
    "focus_offset = %" PRId64 "\n",
    job->holder_type, job->film == FT_FILM_SLIDE ? "slide" : "negative",
    job->focus_mode == FT_FOCUS_PER_FRAME ? "per-frame" : "shifted",
    job->shifted_focus_offset_steps);
  if(job->has_film_base) {
    ft_append_format(
      out, "film_base = %.4f %.4f %.4f   # D r g b: unexposed film\n",
      job->base_or_slide_black_density[0], job->base_or_slide_black_density[1],
      job->base_or_slide_black_density[2]);
  }
  if(job->target_long_side_pixels_or_0 > 0) {
    ft_append_format(out,
                     FT_TARGET_PIXELS_KEY
                     " = %g   # target: px on each frame's long "
                     "side\n" FT_EVERY_FRAME_AT_STRIP_PPI_KEY " = %s\n",
                     job->target_long_side_pixels_or_0,
                     yes_or_no(job->every_frame_at_strip_ppi));
  }
  if(job->next_frame_number > find_highest_frame_index(job) + 1) {
    ft_append_format(out, "next_frame = %u\n",
                     (unsigned)job->next_frame_number);
  }
  for(uint32_t index = 0; index < job->frame_count; index++) {
    append_frame(out, job, &job->frames[index]);
  }
  return buffer.length;
}

static bool parse_yes_no(const char* value, bool* out) {
  if(strcmp(value, "yes") == 0) {
    *out = true;
    return true;
  }
  if(strcmp(value, "no") == 0) {
    *out = false;
    return true;
  }
  return false;
}

static bool parse_integer(const char* value, int64_t* out) {
  char* end;
  errno = 0;
  long long number = strtoll(value, &end, 10);
  *out = number;
  return end != value && *ft_trim(end) == '\0' && errno != ERANGE;
}

static bool parse_integer_in(const char* value, int32_t minimum,
                             int32_t maximum, int32_t* out) {
  int64_t number;
  if(parse_integer(value, &number) == false) return false;
  if(number < minimum || number > maximum) return false;
  *out = (int32_t)number;
  return true;
}

static bool parse_word(const char* const* words, size_t word_count,
                       const char* value, uint32_t* out) {
  for(size_t index = 0; index < word_count; index++) {
    if(strcmp(words[index], value) == 0) {
      *out = (uint32_t)index;
      return true;
    }
  }
  return false;
}

#define NOT_A_KEY (-1)

static int32_t find_key(const char* const* keys, size_t key_count,
                        const char* key) {
  for(size_t index = 0; index < key_count; index++) {
    if(strcmp(keys[index], key) == 0) return (int32_t)index;
  }
  return NOT_A_KEY;
}

static int32_t find_key_or_its_older_word(const char* const* keys,
                                          size_t key_count,
                                          const key_of_older_files* older_keys,
                                          size_t older_key_count,
                                          const char* key) {
  int32_t key_index = find_key(keys, key_count, key);
  for(size_t index = 0; index < older_key_count && key_index == NOT_A_KEY;
      index++) {
    if(strcmp(older_keys[index].word, key) == 0)
      key_index = older_keys[index].key_index;
  }
  return key_index;
}

static bool is_target_long_side_in_range(double target_long_side_pixels) {
  return target_long_side_pixels >= MIN_TARGET_LONG_SIDE_PIXELS &&
         target_long_side_pixels <= MAX_TARGET_LONG_SIDE_PIXELS;
}

static bool parse_strip_value(ft_job* job, strip_key key, const char* value) {
  switch(key) {
    case STRIP_HOLDER:
      if(value[0] == '\0' || strlen(value) >= sizeof job->holder_type)
        return false;
      strcpy(job->holder_type, value);
      return true;
    case STRIP_FILM:
      return ft_parse_film(value, &job->film);
    case STRIP_FOCUS:
      if(strcmp(value, "shifted") == 0) {
        job->focus_mode = FT_FOCUS_SHIFTED_FROM_MEASURED;
        return true;
      }
      if(strcmp(value, "per-frame") == 0) {
        job->focus_mode = FT_FOCUS_PER_FRAME;
        return true;
      }
      return false;
    case STRIP_FOCUS_OFFSET:
      return parse_integer(value, &job->shifted_focus_offset_steps);
    case STRIP_FILM_BASE: {
      double* density = job->base_or_slide_black_density;
      char character_after_three_numbers;
      bool is_valid = sscanf(value, "%lf %lf %lf %c", &density[0], &density[1],
                             &density[2], &character_after_three_numbers) == 3;
      for(uint32_t channel = 0; channel < 3 && is_valid; channel++) {
        is_valid =
          density[channel] >= 0 && density[channel] <= MAX_FILM_BASE_DENSITY;
      }
      job->has_film_base = is_valid;
      return is_valid;
    }
    case STRIP_TARGET_PIXELS:
      return ft_parse_number(value, &job->target_long_side_pixels_or_0) &&
             is_target_long_side_in_range(job->target_long_side_pixels_or_0);
    case STRIP_EVERY_FRAME_AT_STRIP_PPI:
      return parse_yes_no(value, &job->every_frame_at_strip_ppi);
    case STRIP_NEXT_FRAME: {
      int32_t number;
      if(parse_integer_in(value, 1, MAX_FRAME_NUMBER, &number) == false) {
        return false;
      }
      job->next_frame_number = (uint32_t)number;
      return true;
    }
  }
  return false;
}

static bool parse_frame_value(ft_job_frame* frame, frame_key key,
                              const char* value) {
  uint32_t word;
  switch(key) {
    case FRAME_TYPE:
      if(parse_word(ft_frame_type_words, FT_FRAME_TYPE_COUNT, value, &word) ==
         false) {
        return false;
      }
      frame->type = (ft_frame_type)word;
      return true;
    case FRAME_INCLUDE:
      return parse_yes_no(value, &frame->is_included);
    case FRAME_PPI:
      return ft_parse_number(value, &frame->output_ppi);
    case FRAME_WINDOW: {
      char extra;
      bool is_valid =
        sscanf(value, "%lf %lf %lf %lf %c", &frame->along_start_mm,
               &frame->across_start_mm, &frame->along_length_mm,
               &frame->across_width_mm, &extra) == 4;
      return is_valid &&
             isfinite(frame->along_start_mm) &&
             isfinite(frame->across_start_mm) &&
             isfinite(frame->along_length_mm) &&
             isfinite(frame->across_width_mm);
    }
    case FRAME_TILT:
      return ft_parse_number(value, &frame->tilt_degrees);
    case FRAME_SPROCKETS:
      return parse_yes_no(value, &frame->has_sprockets_in_window);
    case FRAME_STRAIGHTEN:
      return parse_yes_no(value, &frame->should_straighten);
    case FRAME_CONFIDENCE:
      if(strcmp(value, "low") == 0) {
        frame->is_detection_unsure = true;
        return true;
      }
      if(strcmp(value, "high") == 0) {
        frame->is_detection_unsure = false;
        return true;
      }
      return false;
    case FRAME_FOCUS_OFFSET:
      return parse_integer(value, &frame->measured_focus_offset_steps);
    case FRAME_DONE:
      return parse_yes_no(value, &frame->was_scanned);
    case FRAME_BIN:
      return parse_integer_in(value, 0, MAX_BIN, &frame->bin_or_0_fastest);
    case FRAME_SCAN:
      return parse_integer_in(value, 0, FT_MAX_FRAMES_PER_STRIP,
                              &frame->scan_or_0);
    case FRAME_TARGET_PIXELS:
      return ft_parse_number(value, &frame->target_long_side_pixels_or_0) &&
             is_target_long_side_in_range(frame->target_long_side_pixels_or_0);
    case FRAME_FOCUS_PROBE:
      return parse_yes_no(value, &frame->has_focus_probe_before_window);
    case FRAME_FASTEST:
      return parse_yes_no(value, &frame->prefers_speed_over_dmax);
    case FRAME_HDR:
      return parse_yes_no(value, &frame->wants_hdr);
  }
  return false;
}

static bool has_seen_key(uint32_t seen_key_bits, int32_t key_index) {
  return (seen_key_bits & (1u << key_index)) != 0;
}

static int32_t check_frame_has_ppi_and_window(const ft_job_frame* frame,
                                              uint32_t seen_key_bits,
                                              ft_err* error) {
  if(has_seen_key(seen_key_bits, FRAME_PPI) == false) {
    return ft_fail(error, "line %u: frame %u has no ppi",
                   (unsigned)frame->source_line_or_0, (unsigned)frame->number);
  }
  if(has_seen_key(seen_key_bits, FRAME_WINDOW) == false) {
    return ft_fail(error, "line %u: frame %u has no window",
                   (unsigned)frame->source_line_or_0, (unsigned)frame->number);
  }
  return 0;
}

static bool parse_frame_header(const char* header, uint32_t* number_out) {
  const char* number_start = header + strlen("[frame ");
  char* end;
  errno = 0;
  long long number = strtoll(number_start, &end, 10);
  bool is_valid = end != number_start &&
                  end[0] == ']' &&
                  end[1] == '\0' &&
                  errno != ERANGE &&
                  number >= 1 &&
                  number <= MAX_FRAME_NUMBER;
  if(is_valid) *number_out = (uint32_t)number;
  return is_valid;
}

static void cut_comment(char* line) {
  char* hash = strchr(line, '#');
  if(hash != NULL) *hash = '\0';
}

static void settle_next_frame(ft_job* job) {
  uint32_t highest = find_highest_frame_index(job);
  if(job->next_frame_number <= highest) job->next_frame_number = highest + 1;
  if(job->next_frame_number < 1) job->next_frame_number = 1;
}

int32_t ft_parse_job(ft_job* job, const char* text, size_t text_length,
                     ft_err* error) {
  const char* cursor = text;
  const char* text_end = text + text_length;
  uint32_t line_number = 0;
  uint32_t strip_header_line = 0;
  bool is_in_strip = false;
  uint32_t seen_key_bits = 0;
  ft_job_frame* current_frame = NULL;

  memset(job, 0, sizeof *job);
  while(cursor < text_end) {
    const char* newline = memchr(cursor, '\n', (size_t)(text_end - cursor));
    const char* line_end = newline != NULL ? newline : text_end;
    size_t length = (size_t)(line_end - cursor);
    line_number++;
    if(memchr(cursor, '\0', length) != NULL) {
      return ft_fail(error, "line %u: NUL byte", (unsigned)line_number);
    }
    char line[MAX_LINE_BYTES];
    if(length >= sizeof line - 1) {
      return ft_fail(error, "line %u: too long", (unsigned)line_number);
    }
    memcpy(line, cursor, length);
    line[length] = '\0';
    cursor = newline != NULL ? newline + 1 : text_end;

    cut_comment(line);
    char* content = ft_trim(line);
    if(content[0] == '\0') continue;

    if(content[0] == '[') {
      if(strcmp(content, "[strip]") == 0) {
        if(current_frame != NULL && check_frame_has_ppi_and_window(
                                      current_frame, seen_key_bits, error) != 0)
          return -1;
        if(strip_header_line != 0) {
          return ft_fail(error,
                         "line %u: duplicate [strip] section "
                         "(first at line %u)",
                         (unsigned)line_number, (unsigned)strip_header_line);
        }
        strip_header_line = line_number;
        is_in_strip = true;
        current_frame = NULL;
        seen_key_bits = 0;
        continue;
      }
      if(strncmp(content, "[frame ", 7) == 0) {
        uint32_t number;
        if(parse_frame_header(content, &number) == false) {
          return ft_fail(error, "line %u: bad frame header %s",
                         (unsigned)line_number, content);
        }
        if(current_frame != NULL && check_frame_has_ppi_and_window(
                                      current_frame, seen_key_bits, error) != 0)
          return -1;
        for(uint32_t index = 0; index < job->frame_count; index++) {
          if(job->frames[index].number == number) {
            return ft_fail(error,
                           "line %u: frame %d repeated (first at line %u)",
                           (unsigned)line_number, (int)number,
                           (unsigned)job->frames[index].source_line_or_0);
          }
        }
        if(job->frame_count == FT_MAX_FRAMES_PER_STRIP) {
          return ft_fail(error, "line %u: more than %d frames",
                         (unsigned)line_number, FT_MAX_FRAMES_PER_STRIP);
        }
        current_frame = &job->frames[job->frame_count];
        job->frame_count++;
        current_frame->number = number;
        current_frame->source_line_or_0 = line_number;
        current_frame->is_included = true;
        is_in_strip = false;
        seen_key_bits = 0;
        continue;
      }
      return ft_fail(error, "line %u: unknown section %s",
                     (unsigned)line_number, content);
    }

    char* value = strchr(content, '=');
    if(value == NULL) {
      return ft_fail(error, "line %u: expected key = value",
                     (unsigned)line_number);
    }
    *value = '\0';
    value++;
    char* key = ft_trim(content);
    value = ft_trim(value);

    int32_t key_index;
    if(is_in_strip) {
      key_index = find_key_or_its_older_word(
        STRIP_KEYS, WORD_COUNT(STRIP_KEYS), STRIP_KEYS_OF_OLDER_FILES,
        WORD_COUNT(STRIP_KEYS_OF_OLDER_FILES), key);
    } else if(current_frame != NULL) {
      key_index = find_key_or_its_older_word(
        FRAME_KEYS, WORD_COUNT(FRAME_KEYS), FRAME_KEYS_OF_OLDER_FILES,
        WORD_COUNT(FRAME_KEYS_OF_OLDER_FILES), key);
    } else {
      return ft_fail(error, "line %u: %s outside a section",
                     (unsigned)line_number, key);
    }
    if(key_index == NOT_A_KEY) {
      return ft_fail(error, "line %u: unknown key %s", (unsigned)line_number,
                     key);
    }
    if(has_seen_key(seen_key_bits, key_index)) {
      return ft_fail(error, "line %u: duplicate key %s", (unsigned)line_number,
                     key);
    }
    seen_key_bits |= 1u << key_index;

    bool is_valid;
    if(is_in_strip) {
      is_valid = parse_strip_value(job, (strip_key)key_index, value);
    } else {
      is_valid = parse_frame_value(current_frame, (frame_key)key_index, value);
    }
    if(is_valid == false) {
      return ft_fail(error, "line %u: bad value for %s: %s",
                     (unsigned)line_number, key, value);
    }
  }
  if(current_frame != NULL &&
     check_frame_has_ppi_and_window(current_frame, seen_key_bits, error) != 0)
    return -1;
  if(strip_header_line == 0) return ft_fail(error, "no [strip] section");
  settle_next_frame(job);
  if(job->holder_type[0] == '\0') {
    return ft_fail(error, "line %u: [strip] has no holder",
                   (unsigned)strip_header_line);
  }
  return 0;
}

static void describe_frame(char* text, size_t capacity,
                           const ft_job_frame* frame) {
  if(frame->source_line_or_0 > 0) {
    snprintf(text, capacity, "line %u (frame %u)",
             (unsigned)frame->source_line_or_0, (unsigned)frame->number);
  } else {
    snprintf(text, capacity, "frame %u", (unsigned)frame->number);
  }
}

static int32_t check_no_scans(const ft_job* job, ft_err* error) {
  char where[WHERE_BYTES];
  for(uint32_t index = 0; index < job->frame_count; index++) {
    if(job->frames[index].scan_or_0 != 0) {
      describe_frame(where, sizeof where, &job->frames[index]);
      return ft_fail(
        error, "%s: scan without " FT_TARGET_PIXELS_KEY " in [strip]", where);
    }
  }
  for(uint32_t index = 0; index < job->frame_count; index++) {
    if(job->frames[index].target_long_side_pixels_or_0 > 0) {
      describe_frame(where, sizeof where, &job->frames[index]);
      return ft_fail(error,
                     "%s: frame " FT_TARGET_PIXELS_KEY
                     " without " FT_TARGET_PIXELS_KEY " in [strip]",
                     where);
    }
  }
  return 0;
}

static int32_t check_scans(const ft_job* job, ft_err* error) {
  if(!(job->target_long_side_pixels_or_0 > 0))
    return check_no_scans(job, error);

  const ft_job_frame* previous_included = NULL;
  for(uint32_t index = 0; index < job->frame_count; index++) {
    const ft_job_frame* frame = &job->frames[index];
    if(frame->is_included == false) continue;
    char where[WHERE_BYTES];
    describe_frame(where, sizeof where, frame);
    if(frame->scan_or_0 < 1) {
      return ft_fail(error, "%s: frame without a scan number", where);
    }
    if(previous_included == NULL) {
      previous_included = frame;
      continue;
    }
    if(frame->along_start_mm < previous_included->along_start_mm) {
      return ft_fail(error, "%s: scanned frames must follow the strip", where);
    }
    if(frame->scan_or_0 != previous_included->scan_or_0) {
      for(const ft_job_frame* earlier = job->frames;
          earlier < previous_included; earlier++) {
        if(earlier->is_included && earlier->scan_or_0 == frame->scan_or_0) {
          return ft_fail(error, "%s: scan %d is split by scan %d", where,
                         (int)frame->scan_or_0,
                         (int)previous_included->scan_or_0);
        }
      }
      previous_included = frame;
      continue;
    }
    if(frame->output_ppi != previous_included->output_ppi ||
       frame->bin_or_0_fastest != previous_included->bin_or_0_fastest) {
      return ft_fail(error, "%s: frames of scan %d differ in ppi or bin", where,
                     (int)frame->scan_or_0);
    }
    if(ft_get_frame_target_long_side_pixels(job, frame) !=
       ft_get_frame_target_long_side_pixels(job, previous_included)) {
      return ft_fail(error,
                     "%s: frames of scan %d differ in " FT_TARGET_PIXELS_KEY,
                     where, (int)frame->scan_or_0);
    }
    if(frame->has_focus_probe_before_window !=
       previous_included->has_focus_probe_before_window) {
      return ft_fail(error, "%s: frames of scan %d differ in focus_probe",
                     where, (int)frame->scan_or_0);
    }
    if(frame->prefers_speed_over_dmax !=
       previous_included->prefers_speed_over_dmax) {
      return ft_fail(error, "%s: frames of scan %d differ in fastest", where,
                     (int)frame->scan_or_0);
    }
    if(frame->wants_hdr != previous_included->wants_hdr) {
      return ft_fail(error, "%s: frames of scan %d differ in hdr", where,
                     (int)frame->scan_or_0);
    }
    previous_included = frame;
  }
  return 0;
}

static bool is_window_inside(const ft_job_frame* frame,
                             const ft_holder* holder) {
  return frame->along_length_mm > 0 &&
         frame->across_width_mm > 0 &&
         frame->along_start_mm >= 0 &&
         frame->across_start_mm >= 0 &&
         frame->along_start_mm + frame->along_length_mm <= holder->end_mm &&
         frame->across_start_mm + frame->across_width_mm <= holder->width_mm;
}

static int32_t check_frame(const ft_job* job, uint32_t frame_index,
                           const ft_holder* holder, const ft_lens* lens,
                           ft_err* error) {
  const ft_job_frame* frame = &job->frames[frame_index];
  char where[WHERE_BYTES];
  describe_frame(where, sizeof where, frame);

  double scale_ceiling_ppi = ft_get_holder_scale_ceiling_ppi(holder);
  if(isfinite(frame->output_ppi) == false ||
     ft_is_ppi_supported(frame->output_ppi, scale_ceiling_ppi) == false) {
    return ft_fail(error, "%s: ppi %g not supported on %s (scale ceiling %.0f)",
                   where, frame->output_ppi, holder->id, scale_ceiling_ppi);
  }
  if(frame->bin_or_0_fastest != 0 &&
     ft_is_bin_usable(frame->output_ppi, frame->bin_or_0_fastest,
                      scale_ceiling_ppi) == false) {
    return ft_fail(error,
                   "%s: bin %d not usable at %g ppi (the optics "
                   "ppi x bin must be 1500..%.0f)",
                   where, (int)frame->bin_or_0_fastest, frame->output_ppi,
                   scale_ceiling_ppi);
  }
  if(is_window_inside(frame, holder) == false) {
    return ft_fail(error, "%s: window outside the holder (%.0f x %.0f mm)",
                   where, holder->end_mm, holder->width_mm);
  }
  if(!(fabs(frame->tilt_degrees) <= MAX_TILT_DEGREES)) {
    return ft_fail(error, "%s: tilt %g out of range (+-45 degrees)", where,
                   frame->tilt_degrees);
  }
  int64_t offset_steps = job->focus_mode == FT_FOCUS_PER_FRAME
                           ? frame->measured_focus_offset_steps
                           : job->shifted_focus_offset_steps;
  int64_t ccd_steps;
  int64_t lens_steps;
  bool is_offset_small_enough_to_add = offset_steps >= -FT_SCAN_CCD_MAX_STEPS &&
                                       offset_steps <= FT_SCAN_CCD_MAX_STEPS;
  bool is_safe =
    is_offset_small_enough_to_add &&
    ft_find_focused_optics_positions(
      lens, frame->output_ppi * ft_get_frame_bin(frame, scale_ceiling_ppi),
      offset_steps, &ccd_steps, &lens_steps) == 0 &&
    ft_are_positions_safe(ccd_steps, lens_steps);
  if(is_safe == false) {
    return ft_fail(error,
                   "%s: focus offset %" PRId64
                   " puts the CCD/lens outside the safe range",
                   where, offset_steps);
  }
  return 0;
}

int32_t ft_validate_job(const ft_job* job, const ft_lens* lens, ft_err* error) {
  const ft_holder* holder = ft_find_holder(job->holder_type);
  if(holder == NULL)
    return ft_fail(error, "unknown holder '%s'", job->holder_type);
  if(job->frame_count == 0) return ft_fail(error, "no frames");
  if(check_scans(job, error) != 0) return -1;
  for(uint32_t index = 0; index < job->frame_count; index++) {
    if(job->frames[index].is_included == false) continue;
    if(check_frame(job, index, holder, lens, error) != 0) return -1;
  }
  return 0;
}
