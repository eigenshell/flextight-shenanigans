/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ft_share_cut.h"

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
/* a located frame needs at least this many lines and pixels */
#define MIN_FRAME_SIDE 8
/* the window's ppi, pixel and share ranges */
#define MIN_PPI 525
#define MAX_PPI 6300
#define MAX_PIXELS 20000
#define MAX_BIN 12
#define MIN_SHARE_PIXELS 100
#define MAX_SHARE_PIXELS 20000
/* the largest film base density */
#define MAX_FILM_BASE_DENSITY 4.5
/* key and value room on one line */
#define KEY_BYTES 32
#define VALUE_BYTES 160

static bool parse_type(const char* word, ft_frame_type* type) {
  for(size_t index = 0; index < FT_FRAME_TYPE_COUNT; index++) {
    if(strcmp(word, ft_frame_type_words[index]) == 0) {
      *type = (ft_frame_type)index;
      return true;
    }
  }
  return false;
}

/* Read the "key=value" line at position: key and value are copied (cut
 * to their buffers). Returns the position after the line; text_length at
 * the end. */
static size_t read_key_value(const char* text, size_t text_length,
                             size_t position, char* key, size_t key_capacity,
                             char* value, size_t value_capacity) {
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
  if(cursor < line_end) {
    /* skip the '='; the value ends at the line's end or a '\r' */
    for(cursor++; cursor < line_end && text[cursor] != '\r'; cursor++) {
      if(value_length + 1 < value_capacity) {
        value[value_length] = text[cursor];
        value_length++;
      }
    }
  }
  value[value_length] = '\0';
  return line_end < text_length ? line_end + 1 : text_length;
}

/* a finite number, nothing after it */
static bool parse_number(const char* value, double* out) {
  char* end;
  *out = strtod(value, &end);
  return end != value && *end == '\0' && isfinite(*out);
}

/* a whole number, nothing after it */
static bool parse_integer(const char* value, int64_t* out) {
  char* end;
  long long number = strtoll(value, &end, 10);
  *out = number;
  return end != value && *end == '\0';
}

/* 0 or 1 as a bool */
static bool parse_flag(const char* value, bool* out) {
  int64_t number;
  if(parse_integer(value, &number) == false) return false;
  if(number != 0 && number != 1) return false;
  *out = number == 1;
  return true;
}

/* three densities within 0..MAX_FILM_BASE_DENSITY */
static bool parse_film_base(const char* value, double density[3]) {
  /* a 4th match means something follows the three numbers */
  char extra;
  if(sscanf(value, "%lf %lf %lf %c", &density[0], &density[1], &density[2],
            &extra) != 3) {
    return false;
  }
  for(uint32_t channel = 0; channel < 3; channel++) {
    if(!(density[channel] >= 0 && density[channel] <= MAX_FILM_BASE_DENSITY)) {
      return false;
    }
  }
  return true;
}

/* the keys a window .txt must have, as bits */
enum {
  SEEN_PPI = 1,
  SEEN_PIXELS = 2,
  SEEN_X = 4,
  SEEN_Y = 8,
  SEEN_BIN = 16,
  SEEN_SHARE = 32,
  SEEN_ALL = 63
};

/* Read one share_frame value into the next frame. Returns 0, or -1 with
 * error filled (bad value, or a frame listed twice). */
static int32_t parse_share_frame(ft_share_metadata* metadata, const char* value,
                                 ft_err* error) {
  ft_share_frame* frame = &metadata->frames[metadata->frame_count];
  char type_word[16];
  char extra;
  int index;
  bool is_valid =
    sscanf(value, "%d %15s %lf %lf %lf %lf %c", &index, type_word,
           &frame->along_start_mm, &frame->length_mm, &frame->across_start_mm,
           &frame->width_mm, &extra) == 6 &&
    parse_type(type_word, &frame->type) &&
    index >= 1 &&
    frame->length_mm > 0 &&
    frame->width_mm > 0 &&
    isfinite(frame->along_start_mm) &&
    isfinite(frame->across_start_mm);
  if(is_valid == false) {
    return ft_fail(error, "share meta: bad share_frame=%s", value);
  }
  frame->index = (uint32_t)index;
  for(uint32_t other = 0; other < metadata->frame_count; other++) {
    if(metadata->frames[other].index == frame->index) {
      return ft_fail(error, "share meta: frame %d listed twice", index);
    }
  }
  metadata->frame_count++;
  return 0;
}

int32_t ft_parse_share_metadata(const char* text, size_t text_length,
                                ft_share_metadata* metadata, ft_err* error) {
  char key[KEY_BYTES];
  char value[VALUE_BYTES];
  size_t position = 0;
  uint32_t seen = 0;
  memset(metadata, 0, sizeof *metadata);
  metadata->film = FT_FILM_NEGATIVE;
  strcpy(metadata->holder, "24x217");
  while(position < text_length) {
    position = read_key_value(text, text_length, position, key, sizeof key,
                              value, sizeof value);
    if(key[0] == '\0') continue;
    int64_t number;
    bool is_valid = true;
    if(strcmp(key, "ppi") == 0) {
      is_valid = parse_number(value, &metadata->ppi) &&
                 metadata->ppi >= MIN_PPI &&
                 metadata->ppi <= MAX_PPI;
      seen |= SEEN_PPI;
    } else if(strcmp(key, "px") == 0) {
      is_valid =
        parse_integer(value, &number) && number >= 1 && number <= MAX_PIXELS;
      metadata->pixel_count = (int32_t)number;
      seen |= SEEN_PIXELS;
    } else if(strcmp(key, "x") == 0) {
      is_valid = parse_integer(value, &metadata->first_pixel) &&
                 metadata->first_pixel >= 0;
      seen |= SEEN_X;
    } else if(strcmp(key, "y") == 0) {
      is_valid = parse_integer(value, &metadata->first_line) &&
                 metadata->first_line >= 0;
      seen |= SEEN_Y;
    } else if(strcmp(key, "lines") == 0) {
      is_valid = parse_integer(value, &metadata->lines) && metadata->lines >= 0;
    } else if(strcmp(key, "bin") == 0) {
      /* the bin must divide 12 */
      is_valid = parse_integer(value, &number) &&
                 number >= 1 &&
                 number <= MAX_BIN &&
                 MAX_BIN % number == 0;
      metadata->bin = (int32_t)number;
      seen |= SEEN_BIN;
    } else if(strcmp(key, "share") == 0) {
      is_valid = parse_number(value, &metadata->share_pixels) &&
                 metadata->share_pixels >= MIN_SHARE_PIXELS &&
                 metadata->share_pixels <= MAX_SHARE_PIXELS;
      seen |= SEEN_SHARE;
    } else if(strcmp(key, "hf_half_res") == 0) {
      is_valid = parse_flag(value, &metadata->half_frames_at_full_frame_ppi);
    } else if(strcmp(key, "film") == 0) {
      is_valid = ft_parse_film(value, &metadata->film);
    } else if(strcmp(key, "holder") == 0) {
      is_valid = value[0] != '\0' && strlen(value) < sizeof metadata->holder;
      if(is_valid) strcpy(metadata->holder, value);
    } else if(strcmp(key, "film_base") == 0) {
      is_valid = parse_film_base(value, metadata->film_base_density);
      metadata->has_film_base = is_valid;
    } else if(strcmp(key, "share_frame") == 0) {
      if(metadata->frame_count == FT_MAX_FRAMES) {
        return ft_fail(error, "share meta: more than %d share_frame",
                       FT_MAX_FRAMES);
      }
      if(parse_share_frame(metadata, value, error) != 0) return -1;
    }
    if(is_valid == false) {
      return ft_fail(error, "share meta: bad %s=%s", key, value);
    }
  }
  if((seen & SEEN_ALL) != SEEN_ALL) {
    const char* missing = "share";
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
    return ft_fail(error, "share meta: missing %s", missing);
  }
  if(metadata->frame_count == 0) {
    return ft_fail(error, "share meta: no share_frame");
  }
  if(ft_find_holder(metadata->holder) == NULL) {
    return ft_fail(error, "share meta: unknown holder %s", metadata->holder);
  }
  return 0;
}

/* round to the nearest integer, halves up */
static int64_t round_to_int64(double value) {
  return (int64_t)floor(value + 0.5);
}

/* the aligned row at holder mm along, as Sancho's write_crop maps it */
static int64_t get_row(const ft_share_metadata* metadata, double along_mm,
                       int32_t row_offset) {
  return round_to_int64(along_mm / MM_PER_INCH * metadata->ppi) -
         metadata->first_line -
         row_offset;
}

/* the pixel at holder mm across, as Sancho's write_crop maps it */
static int64_t get_column(const ft_share_metadata* metadata, double across_mm,
                          double scale_ppi) {
  double ccd_pixel = ft_get_ccd_pixel_from_mm(across_mm, scale_ppi);
  return round_to_int64((ccd_pixel - FT_CCD_FIRST_PIXEL) / metadata->bin) -
         metadata->first_pixel;
}

int32_t ft_locate_share_frame(const ft_share_metadata* metadata, uint32_t index,
                              int64_t box[4], ft_err* error) {
  const ft_share_frame* preview = NULL;
  for(uint32_t slot = 0; slot < metadata->frame_count; slot++) {
    if(metadata->frames[slot].index == index) preview = &metadata->frames[slot];
  }
  if(preview == NULL) {
    return ft_fail(error, "share: frame %u is not in the window",
                   (unsigned)index);
  }
  int32_t row_offset = FT_CCD_ROW_SPACING_LINES / metadata->bin;
  double scale_ppi = metadata->ppi * metadata->bin;
  int64_t first_row = get_row(metadata, preview->along_start_mm, row_offset);
  int64_t end_row =
    get_row(metadata, preview->along_start_mm + preview->length_mm, row_offset);
  int64_t first_column =
    get_column(metadata, preview->across_start_mm, scale_ppi);
  int64_t end_column = get_column(
    metadata, preview->across_start_mm + preview->width_mm, scale_ppi);
  /* the box inside the scan's rows and columns: the aligned lines are
   * lines= less twice the row spacing */
  int64_t aligned_lines = metadata->lines;
  if(aligned_lines > 2 * row_offset) aligned_lines -= 2 * row_offset;
  if(first_row < 0) first_row = 0;
  if(first_column < 0) first_column = 0;
  if(aligned_lines > 0 && end_row > aligned_lines) end_row = aligned_lines;
  if(end_column > metadata->pixel_count) end_column = metadata->pixel_count;
  if(end_row - first_row < MIN_FRAME_SIDE ||
     end_column - first_column < MIN_FRAME_SIDE) {
    return ft_fail(error, "share: frame %u is outside the scanned window",
                   (unsigned)index);
  }
  box[0] = first_row;
  box[1] = first_column;
  box[2] = end_row - first_row;
  box[3] = end_column - first_column;
  return 0;
}

/* frame is one the share keys list: group's included ones (group > 0),
 * else one of frames[0..frame_count) */
static bool is_share_frame(const ft_job_frame* frame, int32_t group,
                           const int32_t* frames, int32_t frame_count) {
  if(group > 0) return frame->is_included && frame->group == group;
  for(int32_t index = 0; index < frame_count; index++) {
    if(frames[index] == (int32_t)frame->index) return true;
  }
  return false;
}

int32_t ft_format_share_metadata(char* text, size_t capacity, const ft_job* job,
                                 int32_t group, const int32_t* frames,
                                 int32_t frame_count, double share_pixels) {
  ft_text_buffer buffer = {.text = text, .capacity = capacity, .length = 0};
  if(text != NULL && capacity > 0) text[0] = '\0';
  ft_append_format(&buffer, "film=%s\nholder=%s\nshare=%g\nhf_half_res=%d\n",
                   job->film == FT_FILM_SLIDE ? "slide" : "negative",
                   job->holder, share_pixels,
                   job->half_frames_at_full_frame_ppi ? 1 : 0);
  if(job->has_film_base) {
    ft_append_format(&buffer, "film_base=%.4f %.4f %.4f\n",
                     job->film_base_density[0], job->film_base_density[1],
                     job->film_base_density[2]);
  }
  for(uint32_t index = 0; index < job->frame_count; index++) {
    const ft_job_frame* frame = &job->frames[index];
    /* the cast to unsigned also catches values below 0 */
    if(is_share_frame(frame, group, frames, frame_count) == false ||
       (unsigned)frame->type >= FT_FRAME_TYPE_COUNT) {
      continue;
    }
    ft_append_format(&buffer, "share_frame=%u %s %.3f %.3f %.3f %.3f\n",
                     (unsigned)frame->index, ft_frame_type_words[frame->type],
                     frame->along_start_mm, frame->length_mm,
                     frame->across_start_mm, frame->width_mm);
  }
  return (int32_t)buffer.length;
}
