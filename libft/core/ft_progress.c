/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ft_progress.h"

#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* the words on the line, in the order of their enums */
static const char* const TYPE_WORDS[] = {"begin", "unit",    "lines",
                                         "file",  "end",     "focus",
                                         "sharp", "focused", "calibration"};
static const char* const KIND_WORDS[] = {"preview", "window", "frame", "pass",
                                         "upload"};
static const char* const STATUS_WORDS[] = {"ok", "stopped", "failed",
                                           "refused"};
static const char* const HOW_WORDS[] = {"measured", "checked", "carried",
                                        "none"};

/* the largest sharpness the line can carry */
#define SHARPNESS_LIMIT 1e9

static bool has_no_line_break(const char* text, size_t length) {
  return memchr(text, '\n', length) == NULL &&
         memchr(text, '\r', length) == NULL;
}

size_t ft_format_progress(const ft_progress* progress, char* line,
                          size_t line_capacity) {
  const ft_progress* p = progress;
  /* snprintf's answer; stays -1 when a field is out of range */
  int written = -1;
  if(line_capacity > 0) line[0] = '\0';

  /* the casts to unsigned also catch enum values below 0 */
  bool is_kind_valid = (unsigned)p->kind <= FT_PROGRESS_UPLOAD;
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
      /* the path's length; sizeof p->path when it has no NUL */
      size_t path_length = 0;
      while(path_length < sizeof p->path && p->path[path_length] != '\0') {
        path_length++;
      }
      if(path_length > 0 &&
         path_length < sizeof p->path &&
         has_no_line_break(p->path, path_length)) {
        written = snprintf(line, line_capacity, "progress file %s\n", p->path);
      }
      break;
    }
    case FT_PROGRESS_END:
      if((unsigned)p->status <= FT_PROGRESS_REFUSED) {
        written = snprintf(line, line_capacity, "progress end %s\n",
                           STATUS_WORDS[p->status]);
      }
      break;
    case FT_PROGRESS_FOCUS:
      if(p->step >= 1 && p->label > 0) {
        written = snprintf(line, line_capacity,
                           "progress focus %" PRId64 " frame %" PRId32
                           " at %+" PRId64 "\n",
                           p->step, p->label, p->offset);
      }
      if(p->step >= 1 && p->label == 0) {
        written = snprintf(line, line_capacity, "progress focus %" PRId64 "\n",
                           p->step);
      }
      break;
    case FT_PROGRESS_SHARP:
      if(p->sharpness >= 0 && p->sharpness < SHARPNESS_LIMIT) {
        written =
          snprintf(line, line_capacity, "progress sharp %+" PRId64 " %.4f\n",
                   p->offset, p->sharpness);
      }
      break;
    case FT_PROGRESS_FOCUSED:
      if((unsigned)p->how <= FT_PROGRESS_NONE) {
        written =
          snprintf(line, line_capacity, "progress focused %+" PRId64 " %s\n",
                   p->offset, HOW_WORDS[p->how]);
      }
      break;
  }
  if(written < 0) {
    if(line_capacity > 0) line[0] = '\0';
    return FT_PROGRESS_BAD;
  }
  /* safe: written is not negative here */
  return (size_t)written;
}
