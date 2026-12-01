/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ft_progress.h"

#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static const char* const TYPE_WORDS[] = {
  [FT_PROGRESS_BEGIN] = "begin",
  [FT_PROGRESS_UNIT] = "unit",
  [FT_PROGRESS_LINES] = "lines",
  [FT_PROGRESS_FILE] = "file",
  [FT_PROGRESS_END] = "end",
  [FT_PROGRESS_FOCUS] = "focus",
  [FT_PROGRESS_SHARP] = "sharp",
  [FT_PROGRESS_FOCUSED] = "focused",
  [FT_PROGRESS_CALIBRATION] = "calibration"};
static const char* const KIND_WORDS[] = {[FT_PROGRESS_PREVIEW] = "preview",
                                         [FT_PROGRESS_WINDOW] = "window",
                                         [FT_PROGRESS_FRAME] = "frame",
                                         [FT_PROGRESS_PASS] = "pass",
                                         [FT_PROGRESS_UPLOAD] = "upload"};
static const char* const STATUS_WORDS[] = {[FT_PROGRESS_OK] = "ok",
                                           [FT_PROGRESS_STOPPED] = "stopped",
                                           [FT_PROGRESS_FAILED] = "failed",
                                           [FT_PROGRESS_REFUSED] = "refused"};
static const char* const HOW_WORDS[] = {
  [FT_PROGRESS_FOCUS_MEASURED_BY_BRACKET] = "measured",
  [FT_PROGRESS_FOCUS_CHECKED_AT_HIGHER_MAGNIFICATION] = "checked",
  [FT_PROGRESS_FOCUS_CARRIED_FROM_EARLIER_UNIT] = "carried",
  [FT_PROGRESS_FOCUS_NO_PEAK] = "none"};

#define SHARPNESS_ON_LINE_BELOW 1e9
#define FIELD_OUT_OF_RANGE -1

static size_t length_up_to_capacity(const char* text, size_t capacity) {
  size_t length = 0;
  while(length < capacity && text[length] != '\0') length++;
  return length;
}

static bool has_no_line_break(const char* text, size_t length) {
  return memchr(text, '\n', length) == NULL &&
         memchr(text, '\r', length) == NULL;
}

static bool is_enum_value_within(int value, int last_value) {
  return value >= 0 && value <= last_value;
}

size_t ft_format_progress(const ft_progress* progress, char* line_out,
                          size_t line_capacity) {
  const ft_progress* p = progress;
  char* line = line_out;
  int written = FIELD_OUT_OF_RANGE;
  if(line_capacity > 0) line[0] = '\0';

  bool is_kind_valid = is_enum_value_within((int)p->kind, FT_PROGRESS_UPLOAD);
  switch(p->type) {
    case FT_PROGRESS_BEGIN:
      if(is_kind_valid && p->number >= 0) {
        written =
          snprintf(line, line_capacity, "progress begin %s %" PRId32 "\n",
                   KIND_WORDS[p->kind], p->number);
      }
      break;
    case FT_PROGRESS_UNIT:
      if(is_kind_valid && p->number >= 1 && p->label >= 0) {
        written = snprintf(line, line_capacity,
                           "progress unit %s %" PRId32 " %" PRId32 "\n",
                           KIND_WORDS[p->kind], p->number, p->label);
      }
      break;
    case FT_PROGRESS_LINES:
    case FT_PROGRESS_CALIBRATION:
      if(p->step >= 0 && p->step <= p->total) {
        written =
          snprintf(line, line_capacity, "progress %s %" PRId64 "/%" PRId64 "\n",
                   TYPE_WORDS[p->type], p->step, p->total);
      }
      break;
    case FT_PROGRESS_FILE: {
      size_t path_length = length_up_to_capacity(p->path, sizeof p->path);
      if(path_length > 0 &&
         path_length < sizeof p->path &&
         has_no_line_break(p->path, path_length)) {
        written = snprintf(line, line_capacity, "progress file %s\n", p->path);
      }
      break;
    }
    case FT_PROGRESS_END:
      if(is_enum_value_within((int)p->status, FT_PROGRESS_REFUSED)) {
        written = snprintf(line, line_capacity, "progress end %s\n",
                           STATUS_WORDS[p->status]);
      }
      break;
    case FT_PROGRESS_FOCUS:
      if(p->step >= 1 && p->label > 0) {
        written = snprintf(line, line_capacity,
                           "progress focus %" PRId64 " frame %" PRId32
                           " at %+" PRId64 "\n",
                           p->step, p->label, p->focus_offset_steps);
      }
      if(p->step >= 1 && p->label == 0) {
        written = snprintf(line, line_capacity, "progress focus %" PRId64 "\n",
                           p->step);
      }
      break;
    case FT_PROGRESS_SHARP:
      if(p->sharpness >= 0 && p->sharpness < SHARPNESS_ON_LINE_BELOW) {
        written =
          snprintf(line, line_capacity, "progress sharp %+" PRId64 " %.4f\n",
                   p->focus_offset_steps, p->sharpness);
      }
      break;
    case FT_PROGRESS_FOCUSED:
      if(is_enum_value_within((int)p->focus_source,
                              FT_PROGRESS_FOCUS_NO_PEAK)) {
        written =
          snprintf(line, line_capacity, "progress focused %+" PRId64 " %s\n",
                   p->focus_offset_steps, HOW_WORDS[p->focus_source]);
      }
      break;
  }
  if(written < 0) {
    if(line_capacity > 0) line[0] = '\0';
    return FT_PROGRESS_BAD;
  }
  return (size_t)written;
}
