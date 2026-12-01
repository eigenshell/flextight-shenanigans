/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdlib.h>
#include <string.h>

#include "qx_dust_plan.h"
#include "qx_json.h"
#include "test/ftest.h"

static const uint32_t MEASURED_CHANNELS[QX_DUST_LEVELS] = {16, 32, 48, 48, 48};

static const qx_json* member_at(const qx_json* array, size_t zero_based_index) {
  if(array == NULL) return NULL;
  const qx_json* member = array->first;
  for(size_t i = 0; i < zero_based_index && member != NULL; i++)
    member = member->next;
  return member;
}

static double number_or_nan(const qx_json* object, const char* key) {
  const qx_json* value = qx_json_get(object, key);
  return value != NULL && value->type == QX_JSON_NUMBER ? value->number : NAN;
}

static bool numbers_are(const qx_json* array, const double* want,
                        size_t count) {
  if(array == NULL || array->count != count) return false;
  const qx_json* member = array->first;
  for(size_t i = 0; i < count; i++, member = member->next) {
    if(member->number != want[i]) return false;
  }
  return true;
}

static qx_json* parsed_plan(int32_t columns, int32_t rows, double ppi) {
  ft_err error;
  char* text = qx_dust_plan(columns, rows, ppi, MEASURED_CHANNELS, &error);
  CHECK(text != NULL);
  qx_json* plan = qx_json_parse(text, strlen(text), NULL);
  CHECK(plan != NULL);
  free(text);
  return plan;
}

static void test_frames_under_64_pixels_a_side_are_refused(void) {
  ft_err error;
  CHECK(qx_dust_plan_check(64, 64, 6300, &error) == 0);
  CHECK(qx_dust_plan_check(63, 900, 6300, &error) == -1);
  CHECK(strcmp(error.message,
               "a frame of 63 x 900 pixels is too small for dust "
               "removal") == 0);
  CHECK(qx_dust_plan_check(-1, 64, 6300, &error) == -1);
  CHECK(strcmp(error.message,
               "a frame of -1 x 64 pixels is too small for dust "
               "removal") == 0);
}

static void test_unmeasured_ppi_is_refused_listing_the_measured_ones(void) {
  ft_err error;
  CHECK(qx_dust_plan_check(640, 480, 1000, &error) == -1);
  CHECK(strcmp(error.message,
               "dust removal is not measured at 1000 ppi (only 525, 1220, "
               "1730, 2450, 3000, 3460, 4000, 4800, 6300)") == 0);
}

static void test_refusal_writes_ppi_as_js_string_does(void) {
  ft_err error;
  CHECK(qx_dust_plan_check(640, 480, 1220.5, &error) == -1);
  CHECK(strstr(error.message, " at 1220.5 ppi ") != NULL);
  CHECK(qx_dust_plan_check(640, 480, NAN, &error) == -1);
  CHECK(strstr(error.message, " at NaN ppi ") != NULL);
  CHECK(qx_dust_plan_check(640, 480, -0.0, &error) == -1);
  CHECK(strstr(error.message, " at 0 ppi ") != NULL);
  CHECK(qx_dust_plan_check(640, 480, -INFINITY, &error) == -1);
  CHECK(strstr(error.message, " at -Infinity ppi ") != NULL);
}

static void test_plan_refuses_as_its_check_does(void) {
  ft_err error;
  CHECK(qx_dust_plan(640, 480, 1000, MEASURED_CHANNELS, &error) == NULL);
  CHECK(strstr(error.message, "not measured at 1000 ppi") != NULL);
}

static void test_one_tile_buffers_hold_the_largest_tile_band_and_lift(void) {
  qx_json* plan = parsed_plan(64, 64, 6300);
  const qx_json* buffers = qx_json_get(plan, "buffers");
  const double float_bytes = 4, sample_bytes = 2, lift_pixel_bytes = 8;
  const double span = 512 + 2 * 48, columns = 64, colours = 3;
  CHECK(number_or_nan(buffers, "input") == 7 * span * span * float_bytes);
  CHECK(number_or_nan(buffers, "blur") == 4435968);
  CHECK(number_or_nan(buffers, "band") ==
        624 * columns * colours * sample_bytes);
  CHECK(number_or_nan(buffers, "lift") == 576 * columns * lift_pixel_bytes);
  CHECK(number_or_nan(buffers, "plane") == 49152);
  CHECK(number_or_nan(buffers, "planes3") == 147456);
  CHECK(number_or_nan(buffers, "out") == 49152);
  const double conv[] = {23658496, 11829248, 4435968, 1108992, 277248};
  CHECK(numbers_are(qx_json_get(buffers, "conv"), conv, 5));
  const double pool[] = {5914624, 2957312, 1108992, 277248};
  CHECK(numbers_are(qx_json_get(buffers, "pool"), pool, 4));
  qx_json_free(plan);
}

static bool is_gpu_buffer_size(double bytes) {
  return bytes >= 16 && (uint64_t)bytes % 16 == 0;
}

static void test_every_buffer_is_whole_16_bytes_and_at_least_16(void) {
  qx_json* plan = parsed_plan(65, 65, 6300);
  const qx_json* buffers = qx_json_get(plan, "buffers");
  for(const qx_json* buffer = buffers->first; buffer != NULL;
      buffer = buffer->next) {
    if(buffer->type == QX_JSON_NUMBER) {
      CHECK(is_gpu_buffer_size(buffer->number));
      continue;
    }
    for(const qx_json* level = buffer->first; level != NULL;
        level = level->next)
      CHECK(is_gpu_buffer_size(level->number));
  }
  qx_json_free(plan);
}

static void test_band_samples_fill_whole_u32s(void) {
  qx_json* plan = parsed_plan(65, 65, 6300);
  const qx_json* row = member_at(qx_json_get(plan, "rows"), 0);
  CHECK(number_or_nan(row, "samples") == 65 * 65 * 3 + 1);
  qx_json_free(plan);
}

static void test_one_tile_row_waits_for_the_frame_and_carries_nothing(void) {
  qx_json* plan = parsed_plan(64, 64, 6300);
  const qx_json* rows = qx_json_get(plan, "rows");
  CHECK(rows->count == 1);
  const qx_json* row = member_at(rows, 0);
  CHECK(number_or_nan(row, "ready") == 64 && number_or_nan(row, "keep") == 448);
  CHECK(number_or_nan(row, "top") == 0 &&
        number_or_nan(row, "samples") == 12288);
  CHECK(number_or_nan(row, "lift") == 0);
  CHECK(qx_json_get(row, "carry")->type == QX_JSON_NULL);
  const qx_json* tile = member_at(qx_json_get(row, "tiles"), 0);
  const double median[] = {0, 64, 0, 64};
  CHECK(numbers_are(qx_json_get(tile, "median"), median, 4));
  qx_json_free(plan);
}

static const qx_json* one_tile_dispatches(const qx_json* plan) {
  const qx_json* row = member_at(qx_json_get(plan, "rows"), 0);
  const qx_json* tile = member_at(qx_json_get(row, "tiles"), 0);
  return qx_json_get(tile, "dispatches");
}

static void test_tile_dispatches_prep_2_blurs_4_pools_18_convs_a_head(void) {
  qx_json* plan = parsed_plan(64, 64, 6300);
  const qx_json* dispatches = one_tile_dispatches(plan);
  const size_t prep = 1, blurs = 2, pools = 4, convs = 18, head = 1;
  CHECK(dispatches->count == prep + blurs + pools + convs + head);
  const double blur_y[] = {64, 64, 3, 1, 0, 64, 16, 0, 0, 12288};
  CHECK(
    numbers_are(qx_json_get(member_at(dispatches, 2), "words"), blur_y, 10));
  const qx_json* head_dispatch = member_at(dispatches, 25);
  CHECK(qx_json_string_is(qx_json_get(head_dispatch, "slot"), "head0"));
  const double head_words[] = {64, 64, 0, 0, 64, 64, 64, 0, 0, 301200, 301248};
  CHECK(numbers_are(qx_json_get(head_dispatch, "words"), head_words, 11));
  qx_json_free(plan);
}

static void test_prep_words_5_to_7_are_zero_for_the_page_to_fill_medians(void) {
  qx_json* plan = parsed_plan(64, 64, 6300);
  const qx_json* prep = member_at(one_tile_dispatches(plan), 0);
  CHECK(qx_json_string_is(qx_json_get(prep, "slot"), "prep"));
  const double prep_words[] = {64, 0, 0, 64, 64, 0, 0, 0, 0};
  CHECK(numbers_are(qx_json_get(prep, "words"), prep_words, 9));
  qx_json_free(plan);
}

static void test_first_up_conv_at_level_3_8x8_reads_level_4_4x4(void) {
  qx_json* plan = parsed_plan(64, 64, 6300);
  const qx_json* up = member_at(one_tile_dispatches(plan), 17);
  CHECK(qx_json_string_is(qx_json_get(up, "slot"), "conv10"));
  const double up_groups[] = {1, 1, 3};
  CHECK(numbers_are(qx_json_get(up, "groups"), up_groups, 3));
  qx_dust_model network;
  qx_dust_model_place_convs(MEASURED_CHANNELS, &network);
  const double up_words[] = {8,
                             8,
                             48,
                             48,
                             48,
                             network.weights_offset_floats[10] / 4,
                             network.biases_offset_floats[10],
                             1,
                             4,
                             4,
                             1};
  CHECK(numbers_are(qx_json_get(up, "words"), up_words, 11));
  qx_json_free(plan);
}

static void test_one_tile_repair_is_one_sub_band_of_13_dispatches(void) {
  qx_json* plan = parsed_plan(64, 64, 6300);
  const qx_json* row = member_at(qx_json_get(plan, "rows"), 0);
  const qx_json* subs = qx_json_get(row, "subs");
  CHECK(subs->count == 1);
  const qx_json* sub = member_at(subs, 0);
  CHECK(number_or_nan(sub, "read") == 24576 &&
        number_or_nan(sub, "bytes") == 24576);
  const qx_json* repair = qx_json_get(sub, "dispatches");
  CHECK(repair->count == 13);
  const double grow[] = {64, 64, 0, 64, 0, 0, 0, 64, 2, 5242852};
  CHECK(qx_json_string_is(qx_json_get(member_at(repair, 2), "slot"), "grow"));
  CHECK(numbers_are(qx_json_get(member_at(repair, 2), "words"), grow, 10));
  const double colour_y[] = {64, 64, 3, 1, 0, 64, 16, 55, 0, 0};
  CHECK(numbers_are(qx_json_get(member_at(repair, 11), "words"), colour_y, 10));
  const qx_json* out = member_at(repair, 12);
  CHECK(qx_json_string_is(qx_json_get(out, "slot"), "out"));
  const double out_groups[] = {24, 1, 1};
  CHECK(numbers_are(qx_json_get(out, "groups"), out_groups, 3));
  qx_json_free(plan);
}

static void test_repair_reach_covers_spots_grows_and_both_blurs(void) {
  const uint32_t spots_shader_reach_rows = 5;
  const uint32_t spot_grow_rows = 2, gate_edge_grow_rows = 1;
  qx_dust_kernel_span spans[QX_DUST_BLUR_COUNT];
  qx_dust_place_blur_kernels(spans);
  CHECK(QX_DUST_REPAIR_REACH_ROWS >=
        spots_shader_reach_rows +
          spot_grow_rows +
          spans[QX_DUST_BLUR_COLOUR_SMOOTHING].radius_taps +
          gate_edge_grow_rows +
          spans[QX_DUST_BLUR_GATE_EDGE].radius_taps);
}

static void test_three_rows_of_tiles(void) {
  qx_json* plan = parsed_plan(1100, 1300, 3000);
  CHECK(qx_json_get(plan, "rows")->count == 3);
  qx_json_free(plan);
}

static void test_second_tile_row_carries_the_first_rows_last_64_lift_rows(
  void) {
  qx_json* plan = parsed_plan(1100, 1300, 3000);
  const qx_json* row = member_at(qx_json_get(plan, "rows"), 1);
  CHECK(number_or_nan(row, "ready") == 1072 &&
        number_or_nan(row, "keep") == 960);
  CHECK(number_or_nan(row, "top") == 448 && number_or_nan(row, "lift") == 1);
  CHECK(number_or_nan(row, "samples") == 624 * 3300);
  const double first_rows_band_top = 448, carried_rows = 64;
  const double lift_row_bytes = 1100 * 8;
  const double carry[] = {first_rows_band_top * lift_row_bytes,
                          carried_rows * lift_row_bytes};
  CHECK(numbers_are(qx_json_get(row, "carry"), carry, 2));
  CHECK(qx_json_get(row, "tiles")->count == 3);
  qx_json_free(plan);
}

static void test_last_tile_spans_columns_1024_to_1100_context_from_976(void) {
  qx_json* plan = parsed_plan(1100, 1300, 3000);
  const qx_json* row = member_at(qx_json_get(plan, "rows"), 1);
  const qx_json* last = member_at(qx_json_get(row, "tiles"), 2);
  const double median[] = {464, 1072, 976, 1100};
  CHECK(numbers_are(qx_json_get(last, "median"), median, 4));
  qx_json_free(plan);
}

static void test_second_tile_row_finishes_rows_480_to_992_in_4_sub_bands(void) {
  qx_json* plan = parsed_plan(1100, 1300, 3000);
  const qx_json* row = member_at(qx_json_get(plan, "rows"), 1);
  const qx_json* subs = qx_json_get(row, "subs");
  CHECK(subs->count == 4);
  const double accept[] = {1100, 192, 448, 1300, 448, 448, 480, 128};
  CHECK(numbers_are(
    qx_json_get(member_at(qx_json_get(member_at(subs, 0), "dispatches"), 0),
                "words"),
    accept, 8));
  qx_json_free(plan);
}

static void test_last_tile_row_finishes_the_frame_rows_992_to_1300(void) {
  qx_json* plan = parsed_plan(1100, 1300, 3000);
  const qx_json* end = member_at(qx_json_get(plan, "rows"), 2);
  CHECK(number_or_nan(end, "ready") == 1300);
  const qx_json* end_subs = qx_json_get(end, "subs");
  CHECK(end_subs->count == 3);
  CHECK(number_or_nan(member_at(end_subs, 2), "bytes") == 52.0 * 3300 * 2);
  qx_json_free(plan);
}

static void test_scale_bits_are_node_fround_of_log2_6300_over_ppi_over_4(void) {
  const double ppis[] = {525, 1220, 1730, 2450, 3000, 3460, 4000, 4800, 6300};
  const double bits[] = {1063612423, 1058510086, 1055828621,
                         1051617458, 1049166468, 1046304026,
                         1042793763, 1036574164, 0};
  for(size_t n = 0; n < sizeof ppis / sizeof ppis[0]; n++) {
    qx_json* plan = parsed_plan(64, 64, ppis[n]);
    const qx_json* prep = member_at(one_tile_dispatches(plan), 0);
    CHECK(member_at(qx_json_get(prep, "words"), 8)->number == bits[n]);
    qx_json_free(plan);
  }
}

int main(void) {
  test_frames_under_64_pixels_a_side_are_refused();
  test_unmeasured_ppi_is_refused_listing_the_measured_ones();
  test_refusal_writes_ppi_as_js_string_does();
  test_plan_refuses_as_its_check_does();
  test_one_tile_buffers_hold_the_largest_tile_band_and_lift();
  test_every_buffer_is_whole_16_bytes_and_at_least_16();
  test_band_samples_fill_whole_u32s();
  test_one_tile_row_waits_for_the_frame_and_carries_nothing();
  test_tile_dispatches_prep_2_blurs_4_pools_18_convs_a_head();
  test_prep_words_5_to_7_are_zero_for_the_page_to_fill_medians();
  test_first_up_conv_at_level_3_8x8_reads_level_4_4x4();
  test_one_tile_repair_is_one_sub_band_of_13_dispatches();
  test_repair_reach_covers_spots_grows_and_both_blurs();
  test_three_rows_of_tiles();
  test_second_tile_row_carries_the_first_rows_last_64_lift_rows();
  test_last_tile_spans_columns_1024_to_1100_context_from_976();
  test_second_tile_row_finishes_rows_480_to_992_in_4_sub_bands();
  test_last_tile_row_finishes_the_frame_rows_992_to_1300();
  test_scale_bits_are_node_fround_of_log2_6300_over_ppi_over_4();
  return TEST_DONE();
}
