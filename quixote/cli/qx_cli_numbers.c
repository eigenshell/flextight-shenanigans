/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qx_cli_numbers.h"

#include <stdlib.h>
#include <string.h>

#include "qx_cli_engine.h"
#include "qx_cli_library.h"

typedef struct numbered_frame {
  int32_t n;
  int32_t number;
} numbered_frame;

typedef struct numbers_question {
  const qx_cli_library_contents* contents;
  const qx_json* scan;
  const numbered_frame* chosen;
  uint32_t chosen_count;
  int32_t number_or_0_for_the_next;
} numbers_question;

static void write_held_numbers(const qx_json* scan, int32_t number_left_out,
                               bool* is_first, ft_text_buffer* out) {
  const qx_json* frames = qx_json_get(scan, "frames");
  for(const qx_json* frame = frames != NULL ? frames->first : NULL;
      frame != NULL; frame = frame->next) {
    const qx_json* number = qx_json_get(frame, "number");
    if(number == NULL ||
       number->type != QX_JSON_NUMBER ||
       number->number == number_left_out) {
      continue;
    }
    ft_append_text(out, *is_first ? "" : ",");
    qx_json_write_js_number(number->number, out);
    *is_first = false;
  }
}

static int32_t write_numbers_question(const void* context, ft_text_buffer* out,
                                      ft_err* error) {
  (void)error;
  const numbers_question* question = context;
  int32_t number = question->number_or_0_for_the_next;
  if(number == 0) {
    ft_append_text(out, "{\"held\":[");
  } else {
    ft_append_format(out, "{\"number\":%d,\"held_by_others\":[", (int)number);
  }
  bool is_first = true;
  for(uint32_t index = 0; index < question->contents->state_count; index++) {
    write_held_numbers(qx_json_get(question->contents->states[index], "scan"),
                       number, &is_first, out);
  }
  write_held_numbers(question->scan, number, &is_first, out);
  for(uint32_t index = 0; index < question->chosen_count; index++) {
    ft_append_format(out, "%s%d", is_first ? "" : ",",
                     (int)question->chosen[index].number);
    is_first = false;
  }
  ft_append_text(out, "],\"names\":");
  qx_cli_library_write_file_names(question->contents, out);
  ft_append_text(out, "}");
  return 0;
}

static int32_t ask_next_number(ftw* engine, const numbers_question* question,
                               int32_t* number, ft_err* error) {
  qx_json* answer = qx_cli_engine_library(
    engine, "next_number", write_numbers_question, question, error);
  if(answer == NULL) return -1;
  const qx_json* next = qx_json_get(answer, "number");
  int32_t result = 0;
  if(next == NULL || next->type != QX_JSON_NUMBER) {
    result = ft_fail(error, "next frame number: not a number");
  } else {
    *number = (int32_t)next->number;
  }
  qx_json_free(answer);
  return result;
}

static int compare_places(const void* one, const void* other) {
  const numbered_frame* a = one;
  const numbered_frame* b = other;
  return (a->n > b->n) - (a->n < b->n);
}

static uint32_t pick_frames_without_a_number(const qx_cli_scan_file* scan,
                                             const int32_t* frames,
                                             uint32_t count,
                                             numbered_frame* picked) {
  uint32_t picked_count = 0;
  for(uint32_t index = 0; index < count; index++) {
    if(qx_cli_library_frame_number_or_0(scan->scan, frames[index]) != 0) {
      continue;
    }
    picked[picked_count].n = frames[index];
    picked[picked_count].number = 0;
    picked_count++;
  }
  qsort(picked, picked_count, sizeof *picked, compare_places);
  return picked_count;
}

static int32_t choose_numbers(qx_cli_scan_file* scan, numbered_frame* picked,
                              uint32_t count, ft_err* error) {
  qx_cli_library_contents contents;
  if(qx_cli_library_read_contents(scan->engine, scan->library_folder,
                                  &scan->place, false, &contents, error) != 0) {
    return -1;
  }
  numbers_question question = {&contents, scan->scan, picked, 0, 0};
  int32_t result = 0;
  while(result == 0 && question.chosen_count < count) {
    result = ask_next_number(scan->engine, &question,
                             &picked[question.chosen_count].number, error);
    question.chosen_count++;
  }
  qx_cli_library_free_contents(&contents);
  return result;
}

typedef struct number_change {
  const numbered_frame* frames;
  uint32_t count;
} number_change;

static int32_t write_number_change(const void* context, ft_text_buffer* out,
                                   ft_err* error) {
  (void)error;
  const number_change* change = context;
  ft_append_text(out, "{\"op\":\"number\",\"frames\":[");
  for(uint32_t index = 0; index < change->count; index++) {
    ft_append_format(out, "%s{\"n\":%d,\"number\":%d}", index > 0 ? "," : "",
                     (int)change->frames[index].n,
                     (int)change->frames[index].number);
  }
  ft_append_text(out, "]}");
  return 0;
}

static int32_t write_give_back_change(const void* context, ft_text_buffer* out,
                                      ft_err* error) {
  (void)error;
  const int32_t* n = context;
  ft_append_format(out, "{\"op\":\"give_back\",\"n\":%d}", (int)*n);
  return 0;
}

int32_t qx_cli_numbers_save_before_the_files(qx_cli_scan_file* scan,
                                             const int32_t* frames,
                                             uint32_t count, ft_err* error) {
  numbered_frame* picked = calloc(count + 1, sizeof *picked);
  if(picked == NULL) return ft_fail(error, "out of memory");
  uint32_t picked_count =
    pick_frames_without_a_number(scan, frames, count, picked);
  int32_t result =
    picked_count > 0 ? choose_numbers(scan, picked, picked_count, error) : 0;
  if(result == 0 && picked_count > 0) {
    number_change change = {picked, picked_count};
    result = qx_cli_scan_file_change(scan, write_number_change, &change, error);
    for(uint32_t left = picked_count; result != 0 && left > 0; left--) {
      ft_err ignored = {""};
      qx_cli_scan_file_change(scan, write_give_back_change, &picked[left - 1].n,
                              &ignored);
    }
  }
  free(picked);
  return result;
}

static bool is_any_file_recorded(const qx_json* entry) {
  const qx_json* earlier = qx_json_get(entry, "earlier");
  return qx_json_is_object(qx_json_get(entry, "raw")) ||
         qx_json_is_object(qx_json_get(entry, "out")) ||
         (earlier != NULL && earlier->first != NULL);
}

int32_t qx_cli_numbers_give_back_if_nothing_kept(qx_cli_scan_file* scan,
                                                 int32_t n, bool* is_given_back,
                                                 ft_err* error) {
  *is_given_back = false;
  int32_t number = qx_cli_library_frame_number_or_0(scan->scan, n);
  if(number == 0 ||
     is_any_file_recorded(qx_cli_library_frame_or_null(scan->scan, n))) {
    return 0;
  }
  qx_cli_library_contents contents;
  if(qx_cli_library_read_contents(scan->engine, scan->library_folder,
                                  &scan->place, false, &contents, error) != 0) {
    return -1;
  }
  numbers_question question = {&contents, scan->scan, NULL, 0, number};
  qx_json* answer = qx_cli_engine_library(
    scan->engine, "number_free", write_numbers_question, &question, error);
  qx_cli_library_free_contents(&contents);
  if(answer == NULL) return -1;
  bool is_free = qx_json_is_js_truthy(qx_json_get(answer, "free"));
  qx_json_free(answer);
  if(is_free == false) return 0;
  if(qx_cli_scan_file_change(scan, write_give_back_change, &n, error) != 0)
    return -1;
  *is_given_back = true;
  return 0;
}
