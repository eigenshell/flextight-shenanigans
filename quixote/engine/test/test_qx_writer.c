/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdlib.h>
#include <string.h>

#include "qx_writer.h"
#include "test/ftest.h"

static int call_gives_exactly(const char* call, const char* input,
                              const char* want) {
  ft_err error;
  char* got = qx_writer(call, input, strlen(input), &error);
  int same = got != NULL && strcmp(got, want) == 0;
  if(!same) fprintf(stderr, "%s gave %s\n", call, got ? got : error.message);
  free(got);
  return same;
}

static int call_is_refused_with(const char* call, const char* input,
                                const char* why) {
  ft_err error;
  char* got = qx_writer(call, input, strlen(input), &error);
  int refused = got == NULL && strncmp(error.message, why, strlen(why)) == 0;
  if(!refused) fprintf(stderr, "%s gave %s\n", call, got ? got : "-");
  free(got);
  return refused;
}

static void test_todo_is_the_tasks_frames_this_task_has_not_written(void) {
  CHECK(call_gives_exactly("todo", "{\"frames\":[3,1,2],\"written\":[1]}",
                           "[3,2]"));
  CHECK(
    call_gives_exactly("todo", "{\"frames\":[4,5],\"written\":[4,5]}", "[]"));
  CHECK(call_gives_exactly("todo", "{\"frames\":[6]}", "[6]"));
}

static void test_chunk_is_whole_lines_up_to_one_mib_and_at_least_one(void) {
  CHECK(call_gives_exactly("chunk", "{\"line_bytes\":1000}",
                           "{\"bytes\":1048000}"));
  CHECK(call_gives_exactly("chunk", "{\"line_bytes\":1024}",
                           "{\"bytes\":1048576}"));
  CHECK(call_gives_exactly("chunk", "{\"line_bytes\":3000000}",
                           "{\"bytes\":3000000}"));
  CHECK(
    call_is_refused_with("chunk", "{\"line_bytes\":0}", "writer: line_bytes"));
  CHECK(call_is_refused_with("chunk", "{}", "writer: line_bytes"));
}

static void test_window_end_drops_a_frame_without_dng_keeps_a_dng(void) {
  CHECK(call_gives_exactly(
    "end",
    "{\"frames\":[{\"n\":1,\"dng_done\":0,\"done\":0,\"dead\":0},"
    "{\"n\":2,\"dng_done\":1,\"done\":0,\"dead\":0},"
    "{\"n\":3,\"dng_done\":1,\"done\":1,\"dead\":0},"
    "{\"n\":4,\"dng_done\":0,\"done\":0,\"dead\":1}]}",
    "[{\"act\":\"drop\",\"why\":\"the window ended before its last row\"},"
    "{\"act\":\"keep_dng\",\"why\":\"the window ended before its last row\"},"
    "{\"act\":\"leave\"},{\"act\":\"leave\"}]"));
  CHECK(call_gives_exactly("end", "{\"frames\":[]}", "[]"));
}

static void test_stop_the_open_task_once_every_frame_to_write_failed(void) {
  CHECK(call_gives_exactly("stop",
                           "{\"halted\":0,\"open\":true,\"frames_to_write\":2,"
                           "\"frames\":[{\"dead\":1},{\"dead\":1}]}",
                           "{\"stop\":true}"));
  CHECK(call_gives_exactly("stop",
                           "{\"halted\":0,\"open\":true,\"frames_to_write\":3,"
                           "\"frames\":[{\"dead\":1},{\"dead\":1}]}",
                           "{\"stop\":false}"));
  CHECK(call_gives_exactly("stop",
                           "{\"halted\":0,\"open\":true,\"frames_to_write\":2,"
                           "\"frames\":[{\"dead\":1},{\"dead\":0}]}",
                           "{\"stop\":false}"));
  CHECK(call_gives_exactly("stop",
                           "{\"halted\":1,\"open\":true,\"frames_to_write\":1,"
                           "\"frames\":[{\"dead\":1}]}",
                           "{\"stop\":false}"));
  CHECK(call_gives_exactly("stop",
                           "{\"halted\":0,\"open\":false,\"frames_to_write\":1,"
                           "\"frames\":[{\"dead\":1}]}",
                           "{\"stop\":false}"));
}

static void test_a_fail_closed_or_after_stop_is_a_stop_else_short(void) {
  CHECK(call_gives_exactly("fail", "{\"said\":\"closed\"}",
                           "{\"why\":\"stopped\",\"short\":false}"));
  CHECK(call_gives_exactly("fail",
                           "{\"said\":\"spool full\",\"stop_pressed\":true}",
                           "{\"why\":\"stopped\",\"short\":false}"));
  CHECK(call_gives_exactly("fail", "{\"said\":\"spool full\"}",
                           "{\"why\":\"spool full\",\"short\":true}"));
}

static void test_not_written_fails_the_unbegun_frames_of_a_short_task(void) {
  CHECK(call_gives_exactly("not_written",
                           "{\"short\":true,\"todo\":[1,2,3],\"begun\":[1],"
                           "\"frames\":[1,2,3],\"why\":\"spool full\"}",
                           "{\"failed\":[2,3],\"say\":\"\"}"));
  CHECK(call_gives_exactly("not_written",
                           "{\"short\":false,\"todo\":[1,2],\"begun\":[1],"
                           "\"frames\":[1,2],\"why\":\"x\"}",
                           "{\"failed\":[],\"say\":\"\"}"));
}

static void test_not_written_says_so_when_no_frame_began_unless_stopped(void) {
  CHECK(call_gives_exactly(
    "not_written",
    "{\"short\":true,\"todo\":[4,5],\"begun\":[],"
    "\"frames\":[4,5],\"why\":\"spool full\"}",
    "{\"failed\":[4,5],\"say\":\"frames 4, 5: not written: spool full\"}"));
  CHECK(call_gives_exactly(
    "not_written",
    "{\"todo\":[6],\"begun\":[],\"frames\":[6],\"why\":\"gone\"}",
    "{\"failed\":[],\"say\":\"frame 6: not written: gone\"}"));
  CHECK(call_gives_exactly(
    "not_written",
    "{\"todo\":[6],\"begun\":[],\"frames\":[6],\"why\":\"stopped\"}",
    "{\"failed\":[],\"say\":\"\"}"));
}

static void test_writer_refuses_an_unknown_call_and_input_not_json(void) {
  CHECK(call_is_refused_with("other", "{}", "no writer call other"));
  CHECK(call_is_refused_with("todo", "{", "unexpected end"));
}

int main(void) {
  test_todo_is_the_tasks_frames_this_task_has_not_written();
  test_chunk_is_whole_lines_up_to_one_mib_and_at_least_one();
  test_window_end_drops_a_frame_without_dng_keeps_a_dng();
  test_stop_the_open_task_once_every_frame_to_write_failed();
  test_a_fail_closed_or_after_stop_is_a_stop_else_short();
  test_not_written_fails_the_unbegun_frames_of_a_short_task();
  test_not_written_says_so_when_no_frame_began_unless_stopped();
  test_writer_refuses_an_unknown_call_and_input_not_json();
  return TEST_DONE();
}
