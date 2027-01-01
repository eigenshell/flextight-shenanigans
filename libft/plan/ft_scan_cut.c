/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ft_scan_cut.h"

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ft_geom.h"
#include "ft_holder.h"
#include "ft_text.h"

#define MM_PER_INCH 25.4
#define MIN_LOCATED_FRAME_SIDE_PIXELS 8
#define MIN_PPI 525
#define MAX_PPI 6300
#define MAX_PIXELS 20000
#define MAX_BIN 12
#define MIN_TARGET_LONG_SIDE_PIXELS 100
#define MAX_TARGET_LONG_SIDE_PIXELS 20000
#define MAX_FILM_BASE_DENSITY 4.5
#define FRAME_MM_FAR_BEYOND_ANY_HOLDER 10000.0
#define KEY_BYTES 32
#define VALUE_BYTES 160
#define SCAN_FRAME_KEY "scan_frame"
#define SCAN_FRAME_KEY_OF_OLDER_FILES "share_frame"

static bool parse_type(const char* word, ft_frame_type* type) {
  for(size_t index = 0; index < FT_FRAME_TYPE_COUNT; index++) {
    if(strcmp(word, ft_frame_type_words[index]) == 0) {
      *type = (ft_frame_type)index;
      return true;
    }
  }
  return false;
}

static size_t read_key_value_line_cut_to_fit(const char* text,
                                             size_t text_length,
                                             size_t position, char* key,
                                             size_t key_capacity, char* value,
                                             size_t value_capacity) {
  size_t line_end = position;
  while(line_end < text_length && text[line_end] != '\n') line_end++;
  size_t key_length = 0;
  size_t value_length = 0;
  size_t cursor = position;
  for(; cursor < line_end && text[cursor] != '='; cursor++) {
    if(key_length + 1 < key_capacity) {
      key[key_length] = text[cursor];
      key_length++;
    }
  }
  key[key_length] = '\0';
  bool has_equals_sign = cursor < line_end;
  if(has_equals_sign) {
    size_t after_equals_sign = cursor + 1;
    for(cursor = after_equals_sign; cursor < line_end && text[cursor] != '\r';
        cursor++) {
      if(value_length + 1 < value_capacity) {
        value[value_length] = text[cursor];
        value_length++;
      }
    }
  }
  value[value_length] = '\0';
  return line_end < text_length ? line_end + 1 : text_length;
}

static bool parse_whole_finite_number(const char* value, double* out) {
  char* end;
  *out = strtod(value, &end);
  return end != value && *end == '\0' && isfinite(*out);
}

static bool parse_whole_integer(const char* value, int64_t* out) {
  char* end;
  long long number = strtoll(value, &end, 10);
  *out = number;
  return end != value && *end == '\0';
}

static bool parse_0_or_1(const char* value, bool* out) {
  int64_t number;
  if(parse_whole_integer(value, &number) == false) return false;
  if(number != 0 && number != 1) return false;
  *out = number == 1;
  return true;
}

static bool parse_three_film_base_densities(const char* value,
                                            double density[3]) {
  char character_after_three_numbers;
  if(sscanf(value, "%lf %lf %lf %c", &density[0], &density[1], &density[2],
            &character_after_three_numbers) != 3) {
    return false;
  }
  for(uint32_t channel = 0; channel < 3; channel++) {
    if(!(density[channel] >= 0 && density[channel] <= MAX_FILM_BASE_DENSITY)) {
      return false;
    }
  }
  return true;
}

enum required_key_bit {
  SEEN_PPI = 1,
  SEEN_PIXELS = 2,
  SEEN_X = 4,
  SEEN_Y = 8,
  SEEN_BIN = 16,
  SEEN_TARGET_PIXELS = 32,
  SEEN_ALL = 63
};

static bool is_length_on_a_holder(double mm) {
  return mm > 0 && mm <= FRAME_MM_FAR_BEYOND_ANY_HOLDER;
}

static bool is_position_on_a_holder(double mm) {
  return mm >= -FRAME_MM_FAR_BEYOND_ANY_HOLDER &&
         mm <= FRAME_MM_FAR_BEYOND_ANY_HOLDER;
}

static int32_t parse_next_scan_frame(ft_scan_metadata* metadata,
                                     const char* value, ft_err* error) {
  ft_scan_frame* frame = &metadata->preview_frames[metadata->frame_count];
  char type_word[16];
  char extra;
  int index;
  bool is_valid =
    sscanf(value, "%d %15s %lf %lf %lf %lf %c", &index, type_word,
           &frame->along_start_mm, &frame->length_mm, &frame->across_start_mm,
           &frame->width_mm, &extra) == 6 &&
    parse_type(type_word, &frame->type) &&
    index >= 1 &&
    is_length_on_a_holder(frame->length_mm) &&
    is_length_on_a_holder(frame->width_mm) &&
    is_position_on_a_holder(frame->along_start_mm) &&
    is_position_on_a_holder(frame->across_start_mm);
  if(is_valid == false) {
    return ft_fail(error, "scan meta: bad " SCAN_FRAME_KEY "=%s", value);
  }
  frame->job_frame_number = (uint32_t)index;
  for(uint32_t other = 0; other < metadata->frame_count; other++) {
    if(metadata->preview_frames[other].job_frame_number ==
       frame->job_frame_number) {
      return ft_fail(error, "scan meta: frame %d listed twice", index);
    }
  }
  metadata->frame_count++;
  return 0;
}

static bool is_key_or_its_older_word(const char* key, const char* word,
                                     const char* older_word) {
  return strcmp(key, word) == 0 || strcmp(key, older_word) == 0;
}

int32_t ft_parse_scan_metadata(const char* text, size_t text_length,
                               ft_scan_metadata* metadata, ft_err* error) {
  char key[KEY_BYTES];
  char value[VALUE_BYTES];
  size_t position = 0;
  uint32_t seen = 0;
  memset(metadata, 0, sizeof *metadata);
  metadata->film = FT_FILM_NEGATIVE;
  strcpy(metadata->holder, "24x217");
  while(position < text_length) {
    position = read_key_value_line_cut_to_fit(text, text_length, position, key,
                                              sizeof key, value, sizeof value);
    if(key[0] == '\0') continue;
    int64_t number;
    bool is_valid = true;
    if(strcmp(key, "ppi") == 0) {
      is_valid = parse_whole_finite_number(value, &metadata->ppi) &&
                 metadata->ppi >= MIN_PPI &&
                 metadata->ppi <= MAX_PPI;
      seen |= SEEN_PPI;
    } else if(strcmp(key, "px") == 0) {
      is_valid = parse_whole_integer(value, &number) &&
                 number >= 1 &&
                 number <= MAX_PIXELS;
      metadata->pixels_per_line = (int32_t)number;
      seen |= SEEN_PIXELS;
    } else if(strcmp(key, "x") == 0) {
      is_valid =
        parse_whole_integer(value, &metadata->first_output_pixel_across) &&
        metadata->first_output_pixel_across >= 0;
      seen |= SEEN_X;
    } else if(strcmp(key, "y") == 0) {
      is_valid = parse_whole_integer(value, &metadata->first_line_along) &&
                 metadata->first_line_along >= 0;
      seen |= SEEN_Y;
    } else if(strcmp(key, "lines") == 0) {
      is_valid = parse_whole_integer(value, &metadata->planned_lines_or_0) &&
                 metadata->planned_lines_or_0 >= 0;
    } else if(strcmp(key, "bin") == 0) {
      bool does_bin_divide_12 = parse_whole_integer(value, &number) &&
                                number >= 1 &&
                                number <= MAX_BIN &&
                                MAX_BIN % number == 0;
      is_valid = does_bin_divide_12;
      metadata->bin = (int32_t)number;
      seen |= SEEN_BIN;
    } else if(is_key_or_its_older_word(key, FT_TARGET_PIXELS_KEY,
                                       FT_TARGET_PIXELS_KEY_OF_OLDER_FILES)) {
      is_valid =
        parse_whole_finite_number(value, &metadata->target_long_side_pixels) &&
        metadata->target_long_side_pixels >= MIN_TARGET_LONG_SIDE_PIXELS &&
        metadata->target_long_side_pixels <= MAX_TARGET_LONG_SIDE_PIXELS;
      seen |= SEEN_TARGET_PIXELS;
    } else if(is_key_or_its_older_word(
                key, FT_EVERY_FRAME_AT_STRIP_PPI_KEY,
                FT_EVERY_FRAME_AT_STRIP_PPI_KEY_OF_OLDER_FILES)) {
      is_valid = parse_0_or_1(value, &metadata->every_frame_at_strip_ppi);
    } else if(strcmp(key, FT_CCD_CENTRE_KEY) == 0) {
      is_valid = parse_whole_integer(value, &number) &&
                 number >= 1 &&
                 number <= FT_CCD_PIXELS_READ;
      metadata->ccd_centre_pixel_or_0_not_recorded = (int32_t)number;
    } else if(strcmp(key, "film") == 0) {
      is_valid = ft_parse_film(value, &metadata->film);
    } else if(strcmp(key, "holder") == 0) {
      is_valid = value[0] != '\0' && strlen(value) < sizeof metadata->holder;
      if(is_valid) strcpy(metadata->holder, value);
    } else if(strcmp(key, "film_base") == 0) {
      is_valid =
        parse_three_film_base_densities(value, metadata->film_base_density);
      metadata->has_film_base = is_valid;
    } else if(is_key_or_its_older_word(key, SCAN_FRAME_KEY,
                                       SCAN_FRAME_KEY_OF_OLDER_FILES)) {
      if(metadata->frame_count == FT_MAX_FRAMES_PER_STRIP) {
        return ft_fail(error, "scan meta: more than %d " SCAN_FRAME_KEY,
                       FT_MAX_FRAMES_PER_STRIP);
      }
      if(parse_next_scan_frame(metadata, value, error) != 0) return -1;
    }
    if(is_valid == false) {
      return ft_fail(error, "scan meta: bad %s=%s", key, value);
    }
  }
  if((seen & SEEN_ALL) != SEEN_ALL) {
    const char* missing = FT_TARGET_PIXELS_KEY;
    if((seen & SEEN_PPI) == 0) {
      missing = "ppi";
    } else if((seen & SEEN_PIXELS) == 0) {
      missing = "px";
    } else if((seen & SEEN_X) == 0) {
      missing = "x";
    } else if((seen & SEEN_Y) == 0) {
      missing = "y";
    } else if((seen & SEEN_BIN) == 0) {
      missing = "bin";
    }
    return ft_fail(error, "scan meta: missing %s", missing);
  }
  if(metadata->frame_count == 0) {
    return ft_fail(error, "scan meta: no " SCAN_FRAME_KEY);
  }
  if(ft_find_holder(metadata->holder) == NULL) {
    return ft_fail(error, "scan meta: unknown holder %s", metadata->holder);
  }
  return 0;
}

static int64_t round_half_up_to_int64(double value) {
  return (int64_t)floor(value + 0.5);
}

static int64_t get_aligned_row_from_along_mm(const ft_scan_metadata* metadata,
                                             double along_mm,
                                             int32_t row_offset) {
  return round_half_up_to_int64(along_mm / MM_PER_INCH * metadata->ppi) -
         metadata->first_line_along -
         row_offset;
}

static int64_t get_output_column_from_across_mm(
  const ft_scan_metadata* metadata, double across_mm, double scale_ppi,
  int32_t ccd_centre_pixel) {
  double ccd_pixel = ft_get_ccd_pixel_from_holder_mm(
    ft_find_holder(metadata->holder), across_mm, scale_ppi, ccd_centre_pixel);
  return round_half_up_to_int64((ccd_pixel - FT_CCD_PIXEL_AT_WINDOW_X_0) /
                                metadata->bin) -
         metadata->first_output_pixel_across;
}

int32_t ft_locate_scan_frame(const ft_scan_metadata* metadata, uint32_t index,
                             int32_t ccd_centre_pixel_if_not_recorded,
                             int64_t box[FT_FRAME_BOX_COUNT], ft_err* error) {
  const ft_scan_frame* preview = NULL;
  for(uint32_t slot = 0; slot < metadata->frame_count; slot++) {
    if(metadata->preview_frames[slot].job_frame_number == index)
      preview = &metadata->preview_frames[slot];
  }
  if(preview == NULL) {
    return ft_fail(error, "scan: frame %u is not in the window",
                   (unsigned)index);
  }
  int32_t row_offset = FT_CCD_ROW_SPACING_LINES_AT_BIN_1 / metadata->bin;
  double scale_ppi = metadata->ppi * metadata->bin;
  int32_t ccd_centre_pixel = metadata->ccd_centre_pixel_or_0_not_recorded;
  if(ccd_centre_pixel == 0) ccd_centre_pixel = ccd_centre_pixel_if_not_recorded;
  int64_t first_row = get_aligned_row_from_along_mm(
    metadata, preview->along_start_mm, row_offset);
  int64_t end_row = get_aligned_row_from_along_mm(
    metadata, preview->along_start_mm + preview->length_mm, row_offset);
  int64_t first_column = get_output_column_from_across_mm(
    metadata, preview->across_start_mm, scale_ppi, ccd_centre_pixel);
  int64_t end_column = get_output_column_from_across_mm(
    metadata, preview->across_start_mm + preview->width_mm, scale_ppi,
    ccd_centre_pixel);
  int64_t aligned_lines = metadata->planned_lines_or_0;
  if(aligned_lines > 2 * row_offset) aligned_lines -= 2 * row_offset;
  if(first_row < 0) first_row = 0;
  if(first_column < 0) first_column = 0;
  if(aligned_lines > 0 && end_row > aligned_lines) end_row = aligned_lines;
  if(end_column > metadata->pixels_per_line)
    end_column = metadata->pixels_per_line;
  if(end_row - first_row < MIN_LOCATED_FRAME_SIDE_PIXELS ||
     end_column - first_column < MIN_LOCATED_FRAME_SIDE_PIXELS) {
    return ft_fail(error, "scan: frame %u is outside the scanned window",
                   (unsigned)index);
  }
  box[FT_FRAME_BOX_FIRST_ALIGNED_ROW] = first_row;
  box[FT_FRAME_BOX_FIRST_COLUMN] = first_column;
  box[FT_FRAME_BOX_ROWS] = end_row - first_row;
  box[FT_FRAME_BOX_COLUMNS] = end_column - first_column;
  return 0;
}

static bool is_listed_in_scan_metadata(
  const ft_job_frame* frame, int32_t scan_or_0,
  const int32_t* frame_numbers_without_scan, int32_t frame_number_count) {
  if(scan_or_0 > 0) return frame->is_included && frame->scan_or_0 == scan_or_0;
  for(int32_t index = 0; index < frame_number_count; index++) {
    if(frame_numbers_without_scan[index] == (int32_t)frame->number) {
      return true;
    }
  }
  return false;
}

int32_t ft_format_scan_metadata(char* text_or_null, size_t capacity,
                                const ft_job* job, int32_t scan_or_0,
                                const int32_t* frame_numbers_without_scan,
                                int32_t frame_number_count,
                                double target_long_side_pixels) {
  ft_text_buffer buffer = {
    .text = text_or_null, .capacity = capacity, .length = 0};
  if(text_or_null != NULL && capacity > 0) text_or_null[0] = '\0';
  ft_append_format(&buffer, "film=%s\nholder=%s\n" FT_TARGET_PIXELS_KEY "=%g\n",
                   job->film == FT_FILM_SLIDE ? "slide" : "negative",
                   job->holder_type, target_long_side_pixels);
  ft_append_format(&buffer, FT_EVERY_FRAME_AT_STRIP_PPI_KEY "=%d\n",
                   job->every_frame_at_strip_ppi ? 1 : 0);
  if(job->has_film_base) {
    ft_append_format(&buffer, "film_base=%.4f %.4f %.4f\n",
                     job->base_or_slide_black_density[0],
                     job->base_or_slide_black_density[1],
                     job->base_or_slide_black_density[2]);
  }
  for(uint32_t index = 0; index < job->frame_count; index++) {
    const ft_job_frame* frame = &job->frames[index];
    if(is_listed_in_scan_metadata(frame, scan_or_0, frame_numbers_without_scan,
                                  frame_number_count) == false ||
       !ft_is_frame_type_known(frame->type)) {
      continue;
    }
    ft_append_format(&buffer, SCAN_FRAME_KEY "=%u %s %.3f %.3f %.3f %.3f\n",
                     (unsigned)frame->number, ft_frame_type_words[frame->type],
                     frame->along_start_mm, frame->along_length_mm,
                     frame->across_start_mm, frame->across_width_mm);
  }
  return (int32_t)buffer.length;
}
