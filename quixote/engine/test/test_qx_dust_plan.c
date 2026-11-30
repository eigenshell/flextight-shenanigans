/* SPDX-License-Identifier: GPL-2.0-or-later */
/* qx_dust_plan: the page's dust removal planned as the old dust.js
 * worked it out as it went (its dustMake, tileRow, tile and repair; node
 * compared both over many frames, word for word): the refusals, the
 * buffers, a frame of one tile, a frame of three rows of tiles, and the
 * scale plane's float at every resolution. */
#include <stdlib.h>
#include <string.h>

#include "qx_dust_plan.h"
#include "qx_json.h"
#include "test/ftest.h"

/* the pinned network's channels per level */
static const uint32_t WIDTHS[QX_DUST_LEVELS] = {16, 32, 48, 48, 48};

/* member number index of array (0 the first), or NULL */
static const qx_json* item(const qx_json* array, size_t index) {
  if(array == NULL) return NULL;
  const qx_json* member = array->first;
  for(size_t i = 0; i < index && member != NULL; i++) member = member->next;
  return member;
}

/* object[key]'s number (NaN when it has none) */
static double number(const qx_json* object, const char* key) {
  const qx_json* value = qx_json_get(object, key);
  return value != NULL && value->type == QX_JSON_NUMBER ? value->number : NAN;
}

/* whether array holds the numbers want (count of them) */
static bool numbers_are(const qx_json* array, const double* want,
                        size_t count) {
  if(array == NULL || array->count != count) return false;
  const qx_json* member = array->first;
  for(size_t i = 0; i < count; i++, member = member->next) {
    if(member->number != want[i]) return false;
  }
  return true;
}

/* the plan of columns x rows at ppi, parsed */
static qx_json* plan_of(int32_t columns, int32_t rows, double ppi) {
  ft_err error;
  char* text = qx_dust_plan(columns, rows, ppi, WIDTHS, &error);
  CHECK(text != NULL);
  qx_json* plan = qx_json_parse(text, strlen(text), NULL);
  CHECK(plan != NULL);
  free(text);
  return plan;
}

static void test_refusals(void) {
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
  CHECK(qx_dust_plan_check(640, 480, 1000, &error) == -1);
  CHECK(strcmp(error.message,
               "dust removal is not measured at 1000 ppi (only 525, 1220, "
               "1730, 2450, 3000, 3460, 4000, 4800, 6300)") == 0);
  /* String(ppi): a fraction its shortest, NaN by name */
  CHECK(qx_dust_plan_check(640, 480, 1220.5, &error) == -1);
  CHECK(strstr(error.message, " at 1220.5 ppi ") != NULL);
  CHECK(qx_dust_plan_check(640, 480, NAN, &error) == -1);
  CHECK(strstr(error.message, " at NaN ppi ") != NULL);
  /* the plan refuses the same */
  CHECK(qx_dust_plan(640, 480, 1000, WIDTHS, &error) == NULL);
  CHECK(strstr(error.message, "not measured at 1000 ppi") != NULL);
}

static void test_one_tile(void) {
  qx_json* plan = plan_of(64, 64, 6300);
  const qx_json* buffers = qx_json_get(plan, "buffers");
  /* 7 planes of 608 x 608 floats; the band 624 rows of 64 x 3 16-bit
   * samples; the lift 576 rows of 8 bytes a pixel */
  CHECK(number(buffers, "input") == 10350592);
  CHECK(number(buffers, "blur") == 4435968);
  CHECK(number(buffers, "band") == 239616);
  CHECK(number(buffers, "lift") == 294912);
  CHECK(number(buffers, "plane") == 49152);
  CHECK(number(buffers, "planes3") == 147456);
  CHECK(number(buffers, "out") == 49152);
  const double conv[] = {23658496, 11829248, 4435968, 1108992, 277248};
  CHECK(numbers_are(qx_json_get(buffers, "conv"), conv, 5));
  const double pool[] = {5914624, 2957312, 1108992, 277248};
  CHECK(numbers_are(qx_json_get(buffers, "pool"), pool, 4));

  const qx_json* rows = qx_json_get(plan, "rows");
  CHECK(rows->count == 1);
  const qx_json* row = item(rows, 0);
  CHECK(number(row, "ready") == 64 && number(row, "keep") == 448);
  CHECK(number(row, "top") == 0 && number(row, "samples") == 12288);
  CHECK(number(row, "lift") == 0);
  CHECK(qx_json_get(row, "carry")->type == QX_JSON_NULL);
  const qx_json* tile = item(qx_json_get(row, "tiles"), 0);
  const double median[] = {0, 64, 0, 64};
  CHECK(numbers_are(qx_json_get(tile, "median"), median, 4));
  const qx_json* dispatches = qx_json_get(tile, "dispatches");
  /* prep, two blurs, 4 pools, 18 convs, the head */
  CHECK(dispatches->count == 26);
  const qx_json* prep = item(dispatches, 0);
  CHECK(qx_json_string_is(qx_json_get(prep, "slot"), "prep"));
  const double prep_words[] = {64, 0, 0, 64, 64, 0, 0, 0, 0};
  CHECK(numbers_are(qx_json_get(prep, "words"), prep_words, 9));
  const double blur_y[] = {64, 64, 3, 1, 0, 64, 16, 0, 0, 12288};
  CHECK(numbers_are(qx_json_get(item(dispatches, 2), "words"), blur_y, 10));
  /* the first up conv: level 3 (8 x 8) reads level 4 (4 x 4) */
  const qx_json* up = item(dispatches, 17);
  CHECK(qx_json_string_is(qx_json_get(up, "slot"), "conv10"));
  const double up_groups[] = {1, 1, 3};
  CHECK(numbers_are(qx_json_get(up, "groups"), up_groups, 3));
  qx_dust_model network;
  qx_dust_model_place(WIDTHS, &network);
  const double up_words[] = {
    8, 8, 48, 48, 48, network.weights_at[10] / 4, network.biases_at[10],
    1, 4, 4,  1};
  CHECK(numbers_are(qx_json_get(up, "words"), up_words, 11));
  const qx_json* head = item(dispatches, 25);
  CHECK(qx_json_string_is(qx_json_get(head, "slot"), "head0"));
  const double head_words[] = {64, 64, 0, 0, 64, 64, 64, 0, 0, 301200, 301248};
  CHECK(numbers_are(qx_json_get(head, "words"), head_words, 11));

  const qx_json* subs = qx_json_get(row, "subs");
  CHECK(subs->count == 1);
  const qx_json* sub = item(subs, 0);
  CHECK(number(sub, "read") == 24576 && number(sub, "bytes") == 24576);
  const qx_json* repair = qx_json_get(sub, "dispatches");
  CHECK(repair->count == 13);
  const double grow[] = {64, 64, 0, 64, 0, 0, 0, 64, 2, 5242852};
  CHECK(qx_json_string_is(qx_json_get(item(repair, 2), "slot"), "grow"));
  CHECK(numbers_are(qx_json_get(item(repair, 2), "words"), grow, 10));
  const double colour_y[] = {64, 64, 3, 1, 0, 64, 16, 55, 0, 0};
  CHECK(numbers_are(qx_json_get(item(repair, 11), "words"), colour_y, 10));
  const qx_json* out = item(repair, 12);
  CHECK(qx_json_string_is(qx_json_get(out, "slot"), "out"));
  const double out_groups[] = {24, 1, 1};
  CHECK(numbers_are(qx_json_get(out, "groups"), out_groups, 3));
  qx_json_free(plan);
}

static void test_three_rows(void) {
  qx_json* plan = plan_of(1100, 1300, 3000);
  const qx_json* rows = qx_json_get(plan, "rows");
  CHECK(rows->count == 3);
  /* the second row: its band from row 448, the first's last 64 lift
   * rows carried from the first's row 448 */
  const qx_json* row = item(rows, 1);
  CHECK(number(row, "ready") == 1072 && number(row, "keep") == 960);
  CHECK(number(row, "top") == 448 && number(row, "lift") == 1);
  CHECK(number(row, "samples") == 624 * 3300);
  const double carry[] = {448 * 8800, 64 * 8800};
  CHECK(numbers_are(qx_json_get(row, "carry"), carry, 2));
  CHECK(qx_json_get(row, "tiles")->count == 3);
  /* the last tile: columns 1024 .. 1100, with context from 976 */
  const qx_json* last = item(qx_json_get(row, "tiles"), 2);
  const double median[] = {464, 1072, 976, 1100};
  CHECK(numbers_are(qx_json_get(last, "median"), median, 4));
  /* rows 480 .. 992: four sub-bands */
  const qx_json* subs = qx_json_get(row, "subs");
  CHECK(subs->count == 4);
  const double accept[] = {1100, 192, 448, 1300, 448, 448, 480, 128};
  CHECK(numbers_are(
    qx_json_get(item(qx_json_get(item(subs, 0), "dispatches"), 0), "words"),
    accept, 8));
  /* the last row finishes the frame: rows 992 .. 1300 */
  const qx_json* end = item(rows, 2);
  CHECK(number(end, "ready") == 1300);
  const qx_json* end_subs = qx_json_get(end, "subs");
  CHECK(end_subs->count == 3);
  CHECK(number(item(end_subs, 2), "bytes") == 52.0 * 3300 * 2);
  qx_json_free(plan);
}

static void test_scale(void) {
  /* node's Math.fround(Math.log2(6300 / ppi) / 4), as bits */
  const double ppis[] = {525, 1220, 1730, 2450, 3000, 3460, 4000, 4800, 6300};
  const double bits[] = {1063612423, 1058510086, 1055828621,
                         1051617458, 1049166468, 1046304026,
                         1042793763, 1036574164, 0};
  for(size_t n = 0; n < sizeof ppis / sizeof ppis[0]; n++) {
    qx_json* plan = plan_of(64, 64, ppis[n]);
    const qx_json* tile =
      item(qx_json_get(item(qx_json_get(plan, "rows"), 0), "tiles"), 0);
    const qx_json* prep = item(qx_json_get(tile, "dispatches"), 0);
    CHECK(item(qx_json_get(prep, "words"), 8)->number == bits[n]);
    qx_json_free(plan);
  }
}

int main(void) {
  test_refusals();
  test_one_tile();
  test_three_rows();
  test_scale();
  return TEST_DONE();
}
