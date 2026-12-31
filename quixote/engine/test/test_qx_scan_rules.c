/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdlib.h>
#include <string.h>

#include "ft_emulsion.h"
#include "ft_render.h"
#include "qx_scan_rules.h"
#include "test/ftest.h"

static int call_gives_exactly(const char* call, const char* input,
                              const char* want) {
  ft_err error;
  char* got = qx_scan_rules(call, input, strlen(input), &error);
  int same = got != NULL && strcmp(got, want) == 0;
  if(!same) fprintf(stderr, "%s gave %s\n", call, got ? got : error.message);
  free(got);
  return same;
}

static int call_is_refused_with(const char* call, const char* input,
                                const char* why) {
  ft_err error;
  char* got = qx_scan_rules(call, input, strlen(input), &error);
  int refused = got == NULL && strncmp(error.message, why, strlen(why)) == 0;
  if(!refused) fprintf(stderr, "%s gave %s\n", call, got ? got : "-");
  free(got);
  return refused;
}

static const char* first_stock_of_mode(ft_render_mode mode) {
  for(uint32_t index = 0; ft_get_emulsion_at(index) != NULL; index++) {
    if(ft_get_emulsion_at(index)->mode == mode)
      return ft_get_emulsion_at(index)->id;
  }
  return "";
}

static int facts_are(const char* scan, const char* holder, const char* stock,
                     const char* film) {
  char input[512];
  char want[512];
  snprintf(input, sizeof input, "{\"scan\":%s}", scan);
  snprintf(want, sizeof want,
           "{\"holder\":\"%s\",\"emulsion\":\"%s\",\"film\":\"%s\"}", holder,
           stock, film);
  return call_gives_exactly("facts", input, want);
}

static void test_holder_is_the_barcode_type_else_a_choice_not_auto(void) {
  const char* negative = first_stock_of_mode(FT_RENDER_NEGATIVE);
  CHECK(facts_are("{\"holder\":{\"choice\":\"auto\",\"type\":\"35mm\"}}",
                  "35mm", negative, "neg"));
  CHECK(facts_are("{\"holder\":{\"choice\":\"auto\",\"type\":null}}", "",
                  negative, "neg"));
  CHECK(facts_are("{\"holder\":{\"choice\":\"120\",\"type\":\"\"}}", "120",
                  negative, "neg"));
  CHECK(facts_are("null", "", negative, "neg"));
}

static void test_stock_is_the_scans_else_the_first_negative(void) {
  const char* slide = first_stock_of_mode(FT_RENDER_SLIDE);
  char scan[256];
  snprintf(scan, sizeof scan, "{\"emulsion\":\"%s\"}", slide);
  CHECK(facts_are(scan, "", slide, "slide"));
  CHECK(
    facts_are("{\"emulsion\":\"no-such-stock\"}", "", "no-such-stock", "neg"));
  CHECK(facts_are("{\"emulsion\":\"\"}", "",
                  first_stock_of_mode(FT_RENDER_NEGATIVE), "neg"));
}

static void test_proxy_is_raw_preview_dng_with_the_scans_words(void) {
  char want[512];
  snprintf(want, sizeof want,
           "{\"words\":{\"holder\":\"35mm\",\"scan\":\"roll 1\","
           "\"emulsion\":\"%s\",\"preview\":\"strip\"},"
           "\"file\":\"preview.dng\",\"proxy\":\"raw/preview.dng\"}",
           first_stock_of_mode(FT_RENDER_NEGATIVE));
  CHECK(call_gives_exactly(
    "proxy", "{\"scan\":{\"holder\":{\"type\":\"35mm\"}},\"id\":\"roll 1\"}",
    want));
}

static void test_proxy_names_the_preview_file_it_is_given(void) {
  char want[512];
  snprintf(want, sizeof want,
           "{\"words\":{\"holder\":\"35mm\",\"scan\":\"roll 1\","
           "\"emulsion\":\"%s\",\"preview\":\"strip\"},"
           "\"file\":\"preview2.dng\",\"proxy\":\"raw/preview2.dng\"}",
           first_stock_of_mode(FT_RENDER_NEGATIVE));
  CHECK(call_gives_exactly("proxy",
                           "{\"scan\":{\"holder\":{\"type\":\"35mm\"}},"
                           "\"id\":\"roll 1\",\"preview_file\":"
                           "\"preview2.dng\"}",
                           want));
}

static void test_proxy_refuses_a_preview_file_that_is_not_a_plain_name(void) {
  const char* bad[] = {"\"../x.dng\"", "\"a/b.dng\"", "\"a\\\\b.dng\"",
                       "\".hidden\"",  "\"\"",        "7",
                       "null"};
  for(size_t i = 0; i < sizeof bad / sizeof *bad; i++) {
    char in[256];
    snprintf(in, sizeof in,
             "{\"scan\":{\"holder\":{\"type\":\"35mm\"}},\"id\":\"roll 1\","
             "\"preview_file\":%s}",
             bad[i]);
    CHECK(call_is_refused_with("proxy", in,
                               "proxy: preview_file is not a plain file name"));
  }
}

static int next_preview_file_is(const char* preview_file, const char* names,
                                const char* want) {
  char input[512];
  char wanted[64];
  snprintf(input, sizeof input,
           "{\"scan\":{\"holder\":{\"type\":\"35mm\"}},"
           "\"id\":\"roll 1\",\"preview_file\":\"%s\"%s}",
           preview_file, names);
  snprintf(wanted, sizeof wanted, "\"file\":\"%s\",\"proxy\":\"raw/%s\"", want,
           want);
  ft_err error;
  char* got = qx_scan_rules("proxy", input, strlen(input), &error);
  int same = got != NULL && strstr(got, wanted) != NULL;
  if(!same) fprintf(stderr, "proxy gave %s\n", got ? got : error.message);
  free(got);
  return same;
}

static void test_the_next_preview_gets_the_next_free_name(void) {
  CHECK(next_preview_file_is("preview.dng", ",\"names\":[]", "preview.dng"));
  CHECK(next_preview_file_is("preview.dng", ",\"names\":[\"preview.dng\"]",
                             "preview_002.dng"));
  CHECK(next_preview_file_is("preview.dng",
                             ",\"names\":[\"preview.dng\",\"preview_007.dng\"]",
                             "preview_008.dng"));
  CHECK(next_preview_file_is("preview.dng", "", "preview.dng"));
  CHECK(next_preview_file_is(
    "preview1.dng",
    ",\"names\":[\"preview1.dng\",\"preview2.dng\",\"preview2_004.dng\"]",
    "preview1_002.dng"));
  CHECK(next_preview_file_is("preview.dng", ",\"names\":[\"strip.dng\"]",
                             "preview.dng"));
}

static void test_header_keeps_a_whole_part_header_else_the_standard(void) {
  CHECK(
    call_gives_exactly("header",
                       "{\"head\":\"crop=0\\npx=800\\nx=4\\nbin=6\\n\","
                       "\"px\":900}",
                       "{\"header\":\"crop=0\\npx=800\\nx=4\\nbin=6\\n\"}"));
  CHECK(call_gives_exactly(
    "header", "{\"head\":\"cal_from=2\\n\",\"px\":900}",
    "{\"header\":\"px=900\\nx=2\\nbin=12\\ncal_from=2\\n\"}"));
  CHECK(call_gives_exactly("header", "{\"head\":\"px=1\\nbin=2\\n\",\"px\":0}",
                           "{\"header\":\"px=666\\nx=2\\nbin=12\\n"
                           "px=1\\nbin=2\\n\"}"));
  CHECK(call_gives_exactly("header", "{\"head\":null}",
                           "{\"header\":\"px=666\\nx=2\\nbin=12\\n\"}"));
  char* header = qx_scan_rules_part_header("cal_from=2\n", 11, 900);
  CHECK(header != NULL &&
        strcmp(header, "px=900\nx=2\nbin=12\ncal_from=2\n") == 0);
  free(header);
  header = qx_scan_rules_part_header(NULL, 0, 0);
  CHECK(header != NULL && strcmp(header, "px=666\nx=2\nbin=12\n") == 0);
  free(header);
}

static void test_the_standard_stock_is_the_first_negative(void) {
  CHECK(strcmp(qx_scan_rules_standard_stock(),
               first_stock_of_mode(FT_RENDER_NEGATIVE)) == 0);
}

static void test_sync_fills_each_frames_defaults(void) {
  CHECK(call_gives_exactly(
    "sync",
    "{\"frames\":[1,2],\"scan_ppi\":3200,\"focus_probe_on\":1,"
    "\"decision\":{\"2\":\"skipped\"},\"ppi\":{\"2\":1600},"
    "\"focus_probe\":{\"2\":0},\"fastest\":{\"2\":true},"
    "\"dust\":{\"1\":true},\"detail\":{\"2\":{\"nr_sensor\":0,"
    "\"nr_chroma\":0}},\"film\":{\"emulsion\":\"e\",\"paper\":\"p\"}}",
    "{\"op\":\"sync\",\"frames\":["
    "{\"n\":1,\"ppi\":3200,\"focus_probe\":1,\"fastest\":false,"
    "\"hdr\":false,\"dust\":true,"
    "\"detail\":{\"nr_sensor\":1,\"nr_chroma\":2}},"
    "{\"n\":2,\"decision\":\"skipped\",\"ppi\":1600,\"focus_probe\":0,"
    "\"fastest\":true,\"hdr\":false,\"dust\":false,"
    "\"detail\":{\"nr_sensor\":0,\"nr_chroma\":0}}],"
    "\"film\":{\"emulsion\":\"e\",\"paper\":\"p\"}}"));
}

static void test_sync_writes_the_print_only_once_it_is_read(void) {
  CHECK(call_gives_exactly(
    "sync",
    "{\"frames\":[3,4],\"scan_ppi\":800,\"print\":{\"name\":{\"3\":\"a\"},"
    "\"cmyd\":{\"3\":[1,2,3,4]},"
    "\"tone\":{\"3\":[5,6,7,8]},\"rotate\":{\"4\":90},"
    "\"paper\":{\"3\":\"\"}},\"film\":{\"paper\":\"p\"}}",
    "{\"op\":\"sync\",\"frames\":["
    "{\"n\":3,\"ppi\":800,\"focus_probe\":0,\"fastest\":false,"
    "\"hdr\":false,\"dust\":false,"
    "\"detail\":{\"nr_sensor\":1,\"nr_chroma\":2},"
    "\"print\":{\"name\":\"a\",\"cmyd\":[1,2,3,4],"
    "\"tone\":[5,6,7,8],\"rotate\":0,\"paper\":\"\"}},"
    "{\"n\":4,\"ppi\":800,\"focus_probe\":0,\"fastest\":false,"
    "\"hdr\":false,\"dust\":false,"
    "\"detail\":{\"nr_sensor\":1,\"nr_chroma\":2},"
    "\"print\":{\"cmyd\":[0,0,0,0],\"tone\":[0,0,0,0],"
    "\"rotate\":90,\"paper\":\"p\"}}],\"film\":{\"paper\":\"p\"}}"));
  CHECK(call_gives_exactly("sync", "{\"frames\":[]}",
                           "{\"op\":\"sync\",\"frames\":[]}"));
}

static void test_an_unknown_call_or_bad_json_is_refused(void) {
  CHECK(call_is_refused_with("nothing", "{}", "no scan rule nothing"));
  CHECK(call_is_refused_with("facts", "{", ""));
}

int main(void) {
  test_holder_is_the_barcode_type_else_a_choice_not_auto();
  test_stock_is_the_scans_else_the_first_negative();
  test_proxy_is_raw_preview_dng_with_the_scans_words();
  test_proxy_names_the_preview_file_it_is_given();
  test_proxy_refuses_a_preview_file_that_is_not_a_plain_name();
  test_the_next_preview_gets_the_next_free_name();
  test_header_keeps_a_whole_part_header_else_the_standard();
  test_the_standard_stock_is_the_first_negative();
  test_sync_fills_each_frames_defaults();
  test_sync_writes_the_print_only_once_it_is_read();
  test_an_unknown_call_or_bad_json_is_refused();
  return TEST_DONE();
}
