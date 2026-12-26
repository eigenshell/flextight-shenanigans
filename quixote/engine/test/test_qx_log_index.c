/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <string.h>

#include "qx_log_index.h"
#include "test/ftest.h"

static qx_log_text text_of(const char* word) {
  qx_log_text text = {(const uint8_t*)word, strlen(word)};
  return text;
}

static bool index_is(const qx_log_map* map, const qx_log_summary* summary,
                     const char* want) {
  qx_out json = {NULL, 0, 0};
  ft_err error = {""};
  bool same = qx_log_map_write_index(map, summary, QX_LOG_OUTPUT_LIMIT_BYTES,
                                     &json, &error) == 0 &&
              json.length == strlen(want) &&
              memcmp(json.bytes, want, json.length) == 0;
  if(same == false)
    fprintf(stderr, "gave %.*s\n", (int)json.length,
            json.bytes ? (const char*)json.bytes : "");
  qx_out_free(&json);
  return same;
}

static void test_an_empty_map_has_an_empty_index(void) {
  qx_log_map map = {0};
  qx_log_summary summary = {8, 0, 0, QX_LOG_END_WHOLE};
  CHECK(index_is(&map, &summary,
                 "{\"whole_bytes\":8,\"last_block\":0,\"lines\":0,"
                 "\"topics\":{},\"frames\":{},\"end\":\"whole\"}"));
}

static void test_the_latest_id_of_a_topic_and_of_a_frame_wins(void) {
  qx_log_map map = {0};
  ft_err error = {""};
  qx_log_summary summary = {99, 2, 4, QX_LOG_END_CUT_OFF};
  CHECK(qx_log_map_remember_topic(&map, text_of("a"), (qx_log_id){1, 1},
                                  &error) == 0);
  CHECK(qx_log_map_remember_topic(&map, text_of("b"), (qx_log_id){1, 2},
                                  &error) == 0);
  CHECK(qx_log_map_remember_topic(&map, text_of("a"), (qx_log_id){2, 1},
                                  &error) == 0);
  CHECK(qx_log_map_remember_frame(&map, 10, text_of("a"), (qx_log_id){1, 1},
                                  &error) == 0);
  CHECK(qx_log_map_remember_frame(&map, 3, text_of("a"), (qx_log_id){1, 1},
                                  &error) == 0);
  CHECK(qx_log_map_remember_frame(&map, 10, text_of("b"), (qx_log_id){1, 2},
                                  &error) == 0);
  CHECK(qx_log_map_remember_frame(&map, 10, text_of("a"), (qx_log_id){2, 1},
                                  &error) == 0);
  CHECK(index_is(&map, &summary,
                 "{\"whole_bytes\":99,\"last_block\":2,\"lines\":4,"
                 "\"topics\":{\"a\":\"2.1\",\"b\":\"1.2\"},"
                 "\"frames\":{\"3\":{\"a\":\"1.1\"},"
                 "\"10\":{\"a\":\"2.1\",\"b\":\"1.2\"}},\"end\":\"cut_off\"}"));
  qx_log_map_free(&map);
}

static void test_many_entries_keep_every_one(void) {
  qx_log_map map = {0};
  ft_err error = {""};
  qx_log_summary summary = {8, 1, 5000, QX_LOG_END_WHOLE};
  qx_out json = {NULL, 0, 0};
  for(uint64_t frame = 0; frame < 5000; frame++)
    CHECK(qx_log_map_remember_frame(&map, frame, text_of("a"),
                                    (qx_log_id){1, frame + 1}, &error) == 0);
  CHECK(qx_log_map_write_index(&map, &summary, QX_LOG_OUTPUT_LIMIT_BYTES, &json,
                               &error) == 0);
  CHECK(strstr((const char*)json.bytes, "\"4999\":{\"a\":\"1.5000\"}") != NULL);
  CHECK(strstr((const char*)json.bytes, "\"0\":{\"a\":\"1.1\"},\"1\":") !=
        NULL);
  qx_out_free(&json);
  qx_log_map_free(&map);
}

static void test_an_index_over_the_limit_is_refused(void) {
  qx_log_map map = {0};
  ft_err error = {""};
  qx_log_summary summary = {8, 1, 1, QX_LOG_END_WHOLE};
  qx_out json = {NULL, 0, 0};
  CHECK(qx_log_map_remember_topic(&map, text_of("a"), (qx_log_id){1, 1},
                                  &error) == 0);
  CHECK(qx_log_map_remember_topic(&map, text_of("some topic"),
                                  (qx_log_id){1, 1}, &error) == 0);
  CHECK(qx_log_map_write_index(&map, &summary, 10, &json, &error) == -1);
  CHECK(strcmp(error.message, "this log holds too much to read") == 0);
  qx_out_free(&json);
  qx_log_map_free(&map);
}

int main(void) {
  test_an_empty_map_has_an_empty_index();
  test_the_latest_id_of_a_topic_and_of_a_frame_wins();
  test_many_entries_keep_every_one();
  test_an_index_over_the_limit_is_refused();
  return TEST_DONE();
}
