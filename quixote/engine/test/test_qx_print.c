/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdlib.h>
#include <string.h>

#include "ft_emulsion.h"
#include "qx_print.h"
#include "test/ftest.h"

#define A_FRAME 3
#define ANOTHER_FRAME 4
#define QUARTER_TURN_DEGREES 90
#define SOURCE_LONG_EDGE 40
#define SOURCE_SHORT_EDGE 20

static const ft_emulsion* find_emulsion_rendering(ft_render_mode mode) {
  const ft_emulsion* emulsion;
  for(uint32_t i = 0; (emulsion = ft_get_emulsion_at(i)) != NULL; i++)
    if(emulsion->mode == mode) return emulsion;
  return NULL;
}

static void test_every_edit_wants_a_print_first(void) {
  qx_print print;
  qx_out reply = {0};
  ft_err error = {""};
  ft_cmyd clicks;
  memset(&print, 0, sizeof print);
  CHECK(qx_print_clicks_of(&print, A_FRAME, &clicks, &error) == -1);
  CHECK(strcmp(error.message, "no strip.print") == 0);
  CHECK(qx_print_text(&print, &reply, NULL) == -1);
  CHECK(qx_print_state_json(&print, &reply, NULL) == -1);
  CHECK(qx_print_new(&print, "not-a-stock", &error) == -1);
  CHECK(strcmp(error.message, "not an emulsion") == 0);
  CHECK(qx_print_clockwise_degrees(&print, A_FRAME) == 0);
  qx_out_free(&reply);
}

static void test_a_new_emulsion_keeps_tone_rotation_and_name(void) {
  const ft_emulsion* negative = find_emulsion_rendering(FT_RENDER_NEGATIVE);
  qx_print print;
  qx_out reply = {0};
  memset(&print, 0, sizeof print);
  CHECK(qx_print_new(&print, negative->id, NULL) == 0);
  CHECK(qx_print_set_rotation(&print, A_FRAME, QUARTER_TURN_DEGREES, NULL) ==
        0);
  CHECK(qx_print_set_name(&print, A_FRAME, "harbour", NULL) == 0);
  CHECK(qx_print_set_tone(&print, A_FRAME, (ft_tone){20, 30, -40, 50}, NULL) ==
        0);
  CHECK(qx_print_change_emulsion(&print, "generic-bw", &reply, NULL) == 0);
  CHECK(qx_print_change_emulsion(&print, negative->id, &reply, NULL) == 0);
  CHECK(reply.length == strlen(negative->id));
  CHECK(qx_print_rotation_of(&print, A_FRAME, NULL) == QUARTER_TURN_DEGREES);
  CHECK(qx_print_clockwise_degrees(&print, QX_PRINT_WHOLE_WINDOW_FRAME) == 0);
  CHECK(qx_print_state_json(&print, &reply, NULL) == 1);
  CHECK(qx_out_append_bytes(&reply, "", 1, NULL) == 0);
  CHECK(strstr((const char*)reply.bytes, "\"harbour\"") != NULL);
  CHECK(strstr((const char*)reply.bytes, "\"tone\":[20,30,-40,50]") != NULL);
  qx_out_free(&reply);
}

static bool is_paper(const qx_print* print, int32_t frame, const char* paper) {
  return strcmp(qx_print_paper_of_or_null(print, frame, NULL), paper) == 0;
}

static void test_a_frames_paper_changes_that_frames_print_alone(void) {
  qx_print print;
  qx_frame_print first, second, strip;
  ft_err error = {""};
  memset(&print, 0, sizeof print);
  CHECK(qx_print_set_frame_paper(&print, A_FRAME, "", &error) == -1);
  CHECK(qx_print_paper_of_or_null(&print, A_FRAME, &error) == NULL);
  CHECK(qx_print_new(&print, "kodak-gold-200", NULL) == 0);
  CHECK(qx_print_set_frame_paper(&print, A_FRAME, "kodak-royal", NULL) == 0);
  CHECK(is_paper(&print, A_FRAME, "kodak-royal"));
  CHECK(is_paper(&print, ANOTHER_FRAME, ""));
  CHECK(qx_print_make_frame_print(&print, A_FRAME, &first, NULL) == 0);
  CHECK(qx_print_make_frame_print(&print, ANOTHER_FRAME, &second, NULL) == 0);
  CHECK(memcmp(&first.finish, &second.finish, sizeof first.finish) != 0);
  CHECK(qx_print_make_whole_strip_print(&print, A_FRAME, &strip, NULL) == 0);
  CHECK(memcmp(&strip.finish, &first.finish, sizeof first.finish) == 0);
  CHECK(qx_print_set_frame_paper(&print, A_FRAME, "ilfochrome", NULL) == -1);
  CHECK(is_paper(&print, A_FRAME, "kodak-royal"));
}

static void test_a_new_emulsion_drops_only_the_papers_it_cannot_print(void) {
  qx_print print;
  qx_out reply = {0};
  memset(&print, 0, sizeof print);
  CHECK(qx_print_new(&print, "kodak-gold-200", NULL) == 0);
  CHECK(qx_print_set_paper(&print, "kodak-endura", &reply, NULL) == 0);
  CHECK(qx_print_set_frame_paper(&print, A_FRAME, "kodak-royal", NULL) == 0);
  CHECK(qx_print_change_emulsion(&print, "kodak-portra-160", &reply, NULL) ==
        0);
  CHECK(is_paper(&print, A_FRAME, "kodak-royal"));
  CHECK(is_paper(&print, ANOTHER_FRAME, "kodak-endura"));
  CHECK(qx_print_change_emulsion(&print, "generic-neg", &reply, NULL) == 0);
  CHECK(is_paper(&print, A_FRAME, ""));
  CHECK(is_paper(&print, ANOTHER_FRAME, ""));
  qx_out_free(&reply);
}

static void test_a_scan_record_gives_each_frame_its_paper(void) {
  static const char RECORD[] =
    "{\"emulsion\":\"kodak-gold-200\",\"paper\":\"kodak-endura\","
    "\"frames\":[{\"n\":3,\"cmyd\":[0,0,0,0],\"paper\":\"\"},"
    "{\"n\":4,\"cmyd\":[0,0,0,0],\"paper\":\"kodak-endura\"}]}";
  qx_scan_record_print record;
  qx_print print;
  memset(&print, 0, sizeof print);
  CHECK(qx_scan_record_print_read(RECORD, strlen(RECORD), &record, NULL) == 0);
  CHECK(qx_print_from_scan_record(&print, &record, NULL) == 0);
  CHECK(is_paper(&print, A_FRAME, ""));
  CHECK(is_paper(&print, ANOTHER_FRAME, "kodak-endura"));
  CHECK(print.file.frame_count == 1);
  qx_scan_record_print_free(&record);
}

static void test_details_forget_the_oldest_frame_when_full(void) {
  qx_print print;
  ft_err error = {""};
  memset(&print, 0, sizeof print);
  CHECK(qx_print_set_detail(&print, A_FRAME, 17, 0, &error) == -1);
  CHECK(strcmp(error.message, "detail: a strength from 0 to 16") == 0);
  for(int32_t frame = 1; frame <= FT_MAX_FRAMES_PER_STRIP + 1; frame++)
    CHECK(qx_print_set_detail(&print, frame, 2, 1, NULL) == 0);
  CHECK(print.frame_detail_count == FT_MAX_FRAMES_PER_STRIP);
  CHECK(print.frame_details[0].frame == 2);
  CHECK(qx_print_set_detail(&print, ANOTHER_FRAME, 5, 1, NULL) == 0);
  CHECK(print.frame_detail_count == FT_MAX_FRAMES_PER_STRIP);
}

static void test_the_whole_strip_prints_without_clicks_tone_or_turn(void) {
  const ft_emulsion* negative = find_emulsion_rendering(FT_RENDER_NEGATIVE);
  const ft_cmyd clicks = {1, 0, 0, 0};
  qx_print print;
  qx_frame_print frame_print, strip_print;
  memset(&print, 0, sizeof print);
  CHECK(qx_print_new(&print, negative->id, NULL) == 0);
  CHECK(qx_print_set_clicks(&print, A_FRAME, clicks, NULL) == 0);
  CHECK(qx_print_set_tone(&print, A_FRAME, (ft_tone){0, 60, 0, 0}, NULL) == 0);
  CHECK(qx_print_set_rotation(&print, A_FRAME, QUARTER_TURN_DEGREES, NULL) ==
        0);
  CHECK(qx_print_set_detail(&print, A_FRAME, 3, 1, NULL) == 0);
  CHECK(qx_print_make_frame_print(&print, A_FRAME, &frame_print, NULL) == 0);
  CHECK(frame_print.clicks.cyan == 1);
  CHECK(frame_print.tone.shadows == 60);
  CHECK(frame_print.clockwise_degrees == QUARTER_TURN_DEGREES);
  CHECK_NEAR(frame_print.detail.nr_sensor_sigmas, 3, 1e-12);
  CHECK(qx_print_make_whole_strip_print(&print, A_FRAME, &strip_print, NULL) ==
        0);
  CHECK(strip_print.clicks.cyan == 0);
  CHECK(ft_is_tone_zero(strip_print.tone));
  CHECK(strip_print.clockwise_degrees == 0);
  CHECK(qx_print_srgb_or_null(&print, NULL) != NULL);
  CHECK(qx_print_srgb_or_null(&print, NULL) == print.srgb_or_null);
  qx_print_free(&print);
  CHECK(print.srgb_or_null == NULL);
}

static void test_a_slide_strip_refuses_a_negative_emulsion(void) {
  const ft_emulsion* negative = find_emulsion_rendering(FT_RENDER_NEGATIVE);
  ft_job job;
  ft_image proxy;
  ft_print_roll roll;
  ft_print_frame balance_frame;
  ft_err error = {""};
  memset(&job, 0, sizeof job);
  job.film = FT_FILM_SLIDE;
  ft_init_image(&proxy);
  CHECK(qx_print_measure_balance(&job, negative, &proxy, &roll, &balance_frame,
                                 &error) == -1);
  CHECK(strcmp(error.message,
               "the strip is slide film; the emulsion prints negatives") == 0);
}

static void test_a_frame_without_a_highlight_is_refused_not_guessed(void) {
  const ft_emulsion* negative = find_emulsion_rendering(FT_RENDER_NEGATIVE);
  ft_image proxy;
  ft_print_roll roll;
  ft_print_frame balance_frame;
  ft_err error = {""};
  ft_init_image(&proxy);
  CHECK(ft_allocate_image(&proxy, SOURCE_LONG_EDGE, SOURCE_SHORT_EDGE, NULL) ==
        0);
  for(size_t k = 0; k < (size_t)SOURCE_LONG_EDGE * SOURCE_SHORT_EDGE * 3; k++)
    proxy.pixels[k] = 0.3f;
  CHECK(qx_print_measure_balance(NULL, negative, &proxy, &roll, &balance_frame,
                                 &error) == -1);
  CHECK(strcmp(error.message,
               "print: no green highlight above the film base") == 0);
  ft_free_image(&proxy);
}

static void test_a_shrink_never_makes_the_image_bigger(void) {
  ft_image source, shrunk;
  ft_init_image(&source);
  CHECK(ft_allocate_image(&source, SOURCE_LONG_EDGE, SOURCE_SHORT_EDGE, NULL) ==
        0);
  memset(source.pixels, 0,
         (size_t)SOURCE_LONG_EDGE * SOURCE_SHORT_EDGE * 3 * sizeof(float));
  CHECK(qx_print_shrink_to_long_edge(&source, 4 * SOURCE_LONG_EDGE, &shrunk,
                                     NULL) == 0);
  CHECK(shrunk.width == SOURCE_LONG_EDGE);
  CHECK(shrunk.height == SOURCE_SHORT_EDGE);
  ft_free_image(&shrunk);
  CHECK(qx_print_shrink_to_long_edge(&source, SOURCE_LONG_EDGE / 2, &shrunk,
                                     NULL) == 0);
  CHECK(shrunk.width == SOURCE_LONG_EDGE / 2);
  ft_free_image(&shrunk);
  ft_free_image(&source);
}

int main(void) {
  CHECK(find_emulsion_rendering(FT_RENDER_NEGATIVE) != NULL);
  test_every_edit_wants_a_print_first();
  test_a_new_emulsion_keeps_tone_rotation_and_name();
  test_a_frames_paper_changes_that_frames_print_alone();
  test_a_new_emulsion_drops_only_the_papers_it_cannot_print();
  test_a_scan_record_gives_each_frame_its_paper();
  test_details_forget_the_oldest_frame_when_full();
  test_the_whole_strip_prints_without_clicks_tone_or_turn();
  test_a_slide_strip_refuses_a_negative_emulsion();
  test_a_frame_without_a_highlight_is_refused_not_guessed();
  test_a_shrink_never_makes_the_image_bigger();
  return TEST_DONE();
}
