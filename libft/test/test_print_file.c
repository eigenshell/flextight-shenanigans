/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <string.h>

#include "ft_print_file.h"
#include "test/ftest.h"

static ft_print_file pf, pf2;
static char buf[8192], buf2[8192];

static int parse(const char* t, ft_err* e) {
  return ft_parse_print_file(t, strlen(t), &pf, e);
}

static void fails(const char* t, const char* msg) {
  ft_err e;
  CHECK(parse(t, &e) == -1);
  if(strcmp(e.message, msg) != 0)
    fprintf(stderr, "got: %s\nwant: %s\n", e.message, msg);
  CHECK(strcmp(e.message, msg) == 0);
}

static const char* TEXT =
  "# roll 12, Portra\n"
  "  emulsion=generic-neg\n"
  "[frame 7]\n"
  "cmyd = -1 0 0 +3   # warmer, darker\n"
  "\n"
  "[ frame 3 ]\n"
  "cmyd = 0 2 0 -1\n";
static const char* CANON =
  "emulsion = generic-neg\n"
  "\n"
  "[frame 3]\n"
  "cmyd = 0 2 0 -1\n"
  "\n"
  "[frame 7]\n"
  "cmyd = -1 0 0 3\n";
static ft_err e;
static size_t n;

static void test_parse_sorts_frames_and_writes_byte_stable_canonical_text(
  void) {
  ft_cmyd k;
  CHECK(parse(TEXT, &e) == 0);
  CHECK(strcmp(pf.emulsion, "generic-neg") == 0);
  CHECK(pf.frame_count == 2 &&
        pf.frames[0].frame_number == 3 &&
        pf.frames[1].frame_number == 7);
  k = ft_get_print_clicks(&pf, 7);
  CHECK(k.cyan == -1 && k.magenta == 0 && k.yellow == 0 && k.density == 3);
  k = ft_get_print_clicks(&pf, 5);
  CHECK(k.cyan == 0 && k.magenta == 0 && k.yellow == 0 && k.density == 0);
  n = ft_format_print_file(&pf, buf, sizeof buf);
  CHECK(n == strlen(CANON) && strcmp(buf, CANON) == 0);
  CHECK(ft_parse_print_file(buf, n, &pf2, &e) == 0);
  CHECK(ft_format_print_file(&pf2, buf2, sizeof buf2) == n);
  CHECK(strcmp(buf, buf2) == 0);
}

static void test_a_short_buffer_gets_the_full_length_and_cut_text(void) {
  CHECK(ft_format_print_file(&pf, buf, 10) == n);
  CHECK(strlen(buf) == 9);
}

static void test_a_file_without_frames_is_one_line(void) {
  CHECK(parse("emulsion = generic-bw\n", &e) == 0);
  CHECK(ft_format_print_file(&pf, buf, sizeof buf) == 22);
  CHECK(strcmp(buf, "emulsion = generic-bw\n") == 0);
}

static void test_setting_clicks_adds_sorts_drops_and_checks_sections(void) {
  ft_init_print_file(&pf, "generic-neg");
  CHECK(pf.frame_count == 0);
  CHECK(ft_set_print_clicks(&pf, 9, (ft_cmyd){0, 0, 1, 0}, &e) == 0);
  CHECK(ft_set_print_clicks(&pf, 2, (ft_cmyd){1, 0, 0, -2}, &e) == 0);
  CHECK(pf.frame_count == 2 &&
        pf.frames[0].frame_number == 2 &&
        pf.frames[1].frame_number == 9);
  CHECK(ft_set_print_clicks(&pf, 2, (ft_cmyd){0, 0, 0, 5}, &e) == 0);
  CHECK(ft_get_print_clicks(&pf, 2).density == 5 &&
        ft_get_print_clicks(&pf, 2).cyan == 0);
  CHECK(ft_set_print_clicks(&pf, 9, (ft_cmyd){0, 0, 0, 0}, &e) == 0);
  CHECK(pf.frame_count == 1 && pf.frames[0].frame_number == 2);
  CHECK(ft_set_print_clicks(&pf, 4, (ft_cmyd){0, 0, 0, 298}, &e) == -1);
  CHECK(strcmp(e.message, "cmyd: D 298 is out of range (-297..297)") == 0);
  CHECK(ft_set_print_clicks(&pf, 10000, (ft_cmyd){0, 0, 0, 1}, &e) == -1);
  CHECK(strcmp(e.message, "frame 10000 (0..9999)") == 0);
  ft_init_print_file(&pf, "generic-bw");
  CHECK(ft_set_print_clicks(&pf, 1, (ft_cmyd){0, 1, 0, 0}, &e) == -1);
  CHECK(strcmp(e.message,
               "cmyd: generic-bw is black and white: C, M and Y "
               "must be 0") == 0);
  ft_init_print_file(&pf, "nope");
  CHECK(ft_set_print_clicks(&pf, 1, (ft_cmyd){0, 0, 0, 1}, &e) == -1);
  CHECK(strcmp(e.message, "emulsion: 'nope' is not an emulsion") == 0);
}

static void test_source_line_is_the_section_line_or_0_when_set(void) {
  CHECK(parse(TEXT, &e) == 0);
  CHECK(pf.frames[0].source_line_number == 6 &&
        pf.frames[1].source_line_number == 3);
  CHECK(ft_set_print_clicks(&pf, 9, (ft_cmyd){0, 0, 1, 0}, &e) == 0);
  CHECK(pf.frames[2].frame_number == 9 && pf.frames[2].source_line_number == 0);
}

static void test_any_frame_number_is_kept_and_written_back(void) {
  CHECK(parse("emulsion = generic-neg\n[frame 3]\ncmyd = 1 0 0 0\n"
              "[frame 7]\ncmyd = 0 0 0 1\n",
              &e) == 0);
  n = ft_format_print_file(&pf, buf, sizeof buf);
  CHECK(n < sizeof buf && strstr(buf, "[frame 7]\ncmyd = 0 0 0 1\n") != NULL);
}

static void test_rotate_has_its_own_line_and_keeps_its_section(void) {
  static const char* ROT =
    "emulsion = generic-neg\n"
    "\n"
    "[frame 2]\n"
    "rotate = 90\n"
    "\n"
    "[frame 5]\n"
    "cmyd = 1 0 0 0\n"
    "rotate = 270\n";
  CHECK(parse("emulsion = generic-neg\n[frame 5]\nrotate = 270\n"
              "cmyd = 1 0 0 0\n[frame 2]\ncmyd = 0 0 0 0\n"
              "rotate = 90\n",
              &e) == 0);
  CHECK(ft_get_print_clockwise_degrees(&pf, 2) == 90 &&
        ft_get_print_clockwise_degrees(&pf, 5) == 270 &&
        ft_get_print_clockwise_degrees(&pf, 3) == 0);
  n = ft_format_print_file(&pf, buf, sizeof buf);
  CHECK(strcmp(buf, ROT) == 0);
  CHECK(ft_parse_print_file(buf, n, &pf2, &e) == 0);
  CHECK(ft_format_print_file(&pf2, buf2, sizeof buf2) == n &&
        strcmp(buf, buf2) == 0);
  CHECK(ft_set_print_clicks(&pf, 5, (ft_cmyd){0, 0, 0, 0}, &e) == 0);
  CHECK(pf.frame_count == 2 && ft_get_print_clockwise_degrees(&pf, 5) == 270);
  CHECK(ft_set_print_rotation(&pf, 5, 0, &e) == 0);
  CHECK(pf.frame_count == 1 && pf.frames[0].frame_number == 2);
  CHECK(ft_set_print_rotation(&pf, 8, 0, &e) == 0);
  CHECK(pf.frame_count == 1);
  CHECK(ft_set_print_rotation(&pf, 8, 180, &e) == 0);
  CHECK(pf.frame_count == 2 &&
        pf.frames[1].frame_number == 8 &&
        ft_get_print_clicks(&pf, 8).density == 0);
  CHECK(ft_set_print_rotation(&pf, 8, 45, &e) == -1);
  CHECK(strcmp(e.message, "rotate: 45 is not 0, 90, 180 or 270") == 0);
  CHECK(ft_set_print_rotation(&pf, -1, 90, &e) == -1);
  CHECK(strcmp(e.message, "frame -1 (0..9999)") == 0);
}

static void test_rotate_0_is_never_written(void) {
  CHECK(parse("emulsion = generic-neg\n[frame 1]\nrotate = 0\n", &e) == 0);
  ft_format_print_file(&pf, buf, sizeof buf);
  CHECK(strcmp(buf,
               "emulsion = generic-neg\n\n[frame 1]\n"
               "cmyd = 0 0 0 0\n") == 0);
}

static void test_every_parse_error_names_its_line(void) {
  fails("emulsion = generic-neg\n[frame 2]\nrotate = 45\n",
        "line 3: rotate: '45' is not 0, 90, 180 or 270");
  fails("emulsion = generic-neg\n[frame 2]\nrotate = -90\n",
        "line 3: rotate: '-90' is not 0, 90, 180 or 270");
  fails("emulsion = generic-neg\n[frame 2]\nrotate = 90\nrotate = 90\n",
        "line 4: rotate: set twice");
  fails("[frame 1]\ncmyd = 0 0 0 1\n", "emulsion: missing (emulsion = <id>)");
  fails("emulsion = portra400\n",
        "line 1: emulsion: 'portra400' is not an emulsion");
  fails("emulsion = generic-neg\nemulsion = generic-neg\n",
        "line 2: emulsion: set twice");
  fails("emulsion = generic-neg\nexposure = 1\n",
        "line 2: unknown key 'exposure'");
  fails("emulsion = generic-neg\n[frame 2]\ntint = 1\n",
        "line 3: unknown key 'tint' in [frame 2]");
  fails("emulsion = generic-neg\njust words\n", "line 2: expected key = value");
  fails("emulsion = generic-neg\n[taste]\n", "line 2: unknown section [taste]");
  fails("emulsion = generic-neg\n[frame 2\n",
        "line 2: '[frame 2' is not a [section]");
  fails("emulsion = generic-neg\n[frame x]\n",
        "line 2: '[frame x]': the frame is a number (0..9999)");
  fails("emulsion = generic-neg\n[frame -1]\n",
        "line 2: '[frame -1]': the frame is a number (0..9999)");
  fails("emulsion = generic-neg\n[frame 2]\n[frame 2]\n",
        "line 3: [frame 2] twice");
  fails("emulsion = generic-neg\n[frame 2]\ncmyd = 1 2 3\n",
        "line 3: cmyd: '1 2 3' is not four whole numbers (c m y d, "
        "-297..297)");
  fails("emulsion = generic-neg\n[frame 2]\ncmyd = 1 2 3 4.5\n",
        "line 3: cmyd: '1 2 3 4.5' is not four whole numbers (c m y d, "
        "-297..297)");
  fails("emulsion = generic-neg\n[frame 2]\ncmyd = 0 0 0 298\n",
        "line 3: cmyd: '0 0 0 298' is not four whole numbers (c m y d, "
        "-297..297)");
  fails(
    "emulsion = generic-neg\n[frame 2]\ncmyd = 1 0 0 0\ncmyd = 1 0 0 "
    "0\n",
    "line 4: cmyd: set twice");
  fails("emulsion = generic-bw\n[frame 5]\ncmyd = 0 1 0 0\n",
        "line 2: cmyd: generic-bw is black and white: C, M and Y must "
        "be 0");
  fails("[frame 5]\nemulsion = generic-neg\n",
        "line 2: unknown key 'emulsion' in [frame 5]");
  {
    char big[600];
    memset(big, 'x', sizeof big - 1);
    big[sizeof big - 1] = 0;
    fails(big, "line 1: too long");
  }
}

static void test_more_frames_than_a_job_holds_is_an_error(void) {
  size_t at = 0;
  int i;
  at += (size_t)sprintf(buf + at, "emulsion = generic-neg\n");
  for(i = 0; i <= FT_MAX_FRAMES_PER_STRIP; i++)
    at += (size_t)sprintf(buf + at, "[frame %d]\n", i);
  fails(buf, "line 66: more than 64 frames");
}

static void test_a_name_is_written_first_and_must_be_file_safe(void) {
  static const char* NAMED =
    "emulsion = generic-neg\n\n[frame 2]\nname = beach_01\n"
    "\n[frame 4]\nname = dog\ncmyd = 1 0 0 0\nrotate = 90\n";
  CHECK(parse(NAMED, &e) == 0);
  CHECK(ft_format_print_file(&pf, buf, sizeof buf) == strlen(NAMED));
  CHECK(strcmp(buf, NAMED) == 0);
  CHECK(ft_set_print_name(&pf, 2, "", &e) == 0);
  CHECK(pf.frame_count == 1);
  CHECK(ft_set_print_name(&pf, 7, "x-7.a", &e) == 0);
  CHECK(ft_set_print_rotation(&pf, 4, 0, &e) == 0);
  ft_format_print_file(&pf, buf, sizeof buf);
  CHECK(strcmp(buf,
               "emulsion = generic-neg\n\n[frame 4]\nname = dog\n"
               "cmyd = 1 0 0 0\n\n[frame 7]\nname = x-7.a\n") == 0);
  CHECK(ft_set_print_name(&pf, 7, "a b", &e) == -1);
  CHECK(strcmp(e.message,
               "name: 'a b' is not 1..64 of A-Z a-z 0-9 . _ - "
               "(not starting with .)") == 0);
  CHECK(ft_set_print_name(&pf, 7, ".x", &e) == -1);
  fails("emulsion = generic-neg\n[frame 2]\nname = a/b\n",
        "line 3: name: 'a/b' is not 1..64 of A-Z a-z 0-9 . _ - (not "
        "starting with .)");
  fails("emulsion = generic-neg\n[frame 2]\nname = a\nname = b\n",
        "line 4: name: set twice");
}

static void test_paper_comes_after_the_emulsion_and_must_suit_it(void) {
  CHECK(parse("emulsion = kodak-gold-200\npaper = kodak-endura\n[frame 1]\n"
              "cmyd = 1 0 0 0\n",
              &e) == 0);
  CHECK(strcmp(pf.paper_id_or_empty, "kodak-endura") == 0);
  ft_format_print_file(&pf, buf, sizeof buf);
  CHECK(strcmp(buf,
               "emulsion = kodak-gold-200\npaper = kodak-endura\n\n"
               "[frame 1]\ncmyd = 1 0 0 0\n") == 0);
  CHECK(parse("emulsion = kodak-gold-200\n", &e) == 0 &&
        pf.paper_id_or_empty[0] == 0);
  fails("paper = kodak-endura\nemulsion = kodak-gold-200\n",
        "line 1: paper: before emulsion");
  fails(
    "emulsion = kodak-gold-200\npaper = kodak-endura\n"
    "paper = kodak-royal\n",
    "line 3: paper: set twice");
  fails("emulsion = kodak-gold-200\npaper = matte\n",
        "line 2: paper: 'matte' is not a paper");
  fails("emulsion = kodak-gold-200\npaper = ilfochrome\n",
        "line 2: paper: Ilfochrome Classic prints slides; kodak-gold-200 is "
        "colour negative");
  fails("emulsion = generic-neg\npaper = kodak-endura\n",
        "line 2: paper: generic-neg prints on its own only (no papers)");
  ft_init_print_file(&pf, "kodak-gold-200");
  CHECK(ft_set_print_paper(&pf, "kodak-royal", &e) == 0);
  CHECK(strcmp(pf.paper_id_or_empty, "kodak-royal") == 0);
  CHECK(ft_set_print_paper(&pf, "fuji-type-r", &e) == -1);
  CHECK(strcmp(pf.paper_id_or_empty, "kodak-royal") == 0);
  CHECK(ft_set_print_paper(&pf, "nope", &e) == -1);
  CHECK(ft_set_print_paper(&pf, "", &e) == 0 && pf.paper_id_or_empty[0] == 0);
}

static void test_a_frames_own_paper_leaves_the_other_frames_alone(void) {
  static const char* const TWO_PAPERS =
    "emulsion = kodak-gold-200\npaper = kodak-endura\n\n"
    "[frame 2]\npaper = kodak-royal\ncmyd = 1 0 0 0\n\n"
    "[frame 3]\nname = dog\npaper = none\n";
  CHECK(parse(TWO_PAPERS, &e) == 0);
  CHECK(strcmp(ft_get_print_frame_paper(&pf, 1), "kodak-endura") == 0);
  CHECK(strcmp(ft_get_print_frame_paper(&pf, 2), "kodak-royal") == 0);
  CHECK(strcmp(ft_get_print_frame_paper(&pf, 3), "") == 0);
  ft_format_print_file(&pf, buf, sizeof buf);
  CHECK(strcmp(buf, TWO_PAPERS) == 0);

  CHECK(ft_set_print_frame_paper(&pf, 1, "kodak-royal", &e) == 0);
  CHECK(ft_set_print_frame_paper(&pf, 2, "kodak-endura", &e) == 0);
  CHECK(ft_set_print_frame_paper(&pf, 4, "kodak-endura", &e) == 0);
  ft_format_print_file(&pf, buf, sizeof buf);
  CHECK(strcmp(buf,
               "emulsion = kodak-gold-200\npaper = kodak-endura\n\n"
               "[frame 1]\npaper = kodak-royal\n\n"
               "[frame 2]\ncmyd = 1 0 0 0\n\n"
               "[frame 3]\nname = dog\npaper = none\n") == 0);
  CHECK(ft_set_print_frame_paper(&pf, 1, "kodak-endura", &e) == 0);
  CHECK(pf.frame_count == 2);

  CHECK(ft_set_print_frame_paper(&pf, 2, "ilfochrome", &e) == -1);
  CHECK(ft_set_print_frame_paper(&pf, 2, "nope", &e) == -1);
  CHECK(strcmp(e.message, "paper: 'nope' is not a paper") == 0);
  CHECK(ft_set_print_frame_paper(&pf, 10000, "", &e) == -1);
  CHECK(strcmp(ft_get_print_frame_paper(&pf, 2), "kodak-endura") == 0);

  fails(
    "emulsion = kodak-gold-200\n[frame 1]\npaper = none\n"
    "paper = kodak-royal\n",
    "line 4: paper: set twice");
  fails("emulsion = kodak-gold-200\n[frame 1]\npaper = matte\n",
        "line 3: paper: 'matte' is not a paper");
  fails("[frame 1]\npaper = kodak-royal\n", "line 2: paper: before emulsion");
}

static void test_tone_is_kept_per_frame_and_only_written_when_moved(void) {
  static const char* const MOVED =
    "emulsion = generic-bw\n\n[frame 2]\ntone = 20 -5 0 100\n\n"
    "[frame 3]\ncmyd = 0 0 0 2\ntone = 0 1 0 0\nrotate = 90\n";
  ft_tone tone;
  CHECK(parse(MOVED, &e) == 0);
  tone = ft_get_print_tone(&pf, 2);
  CHECK(tone.blacks == 20 &&
        tone.shadows == -5 &&
        tone.highlights == 0 &&
        tone.whites == 100);
  CHECK(ft_is_tone_zero(ft_get_print_tone(&pf, 9)));
  ft_format_print_file(&pf, buf, sizeof buf);
  CHECK(strcmp(buf, MOVED) == 0);
  CHECK(ft_set_print_tone(&pf, 2, (ft_tone){0, 0, 0, 0}, &e) == 0);
  CHECK(ft_set_print_tone(&pf, 3, (ft_tone){0, 0, 0, 0}, &e) == 0);
  ft_format_print_file(&pf, buf, sizeof buf);
  CHECK(strcmp(buf,
               "emulsion = generic-bw\n\n"
               "[frame 3]\ncmyd = 0 0 0 2\nrotate = 90\n") == 0);
  CHECK(ft_set_print_tone(&pf, 3, (ft_tone){101, 0, 0, 0}, &e) == -1);
  CHECK(strcmp(e.message, "tone: blacks 101 is out of range (-100..100)") == 0);
  fails("emulsion = generic-bw\n[frame 2]\ntone = 1 2 3\n",
        "line 3: tone: '1 2 3' is not four whole numbers (blacks shadows "
        "highlights whites, -100..100)");
  fails("emulsion = generic-bw\n[frame 2]\ntone = 1 0 0 0\ntone = 1 0 0 0\n",
        "line 4: tone: set twice");
}

int main(void) {
  test_tone_is_kept_per_frame_and_only_written_when_moved();
  test_parse_sorts_frames_and_writes_byte_stable_canonical_text();
  test_a_short_buffer_gets_the_full_length_and_cut_text();
  test_a_file_without_frames_is_one_line();
  test_setting_clicks_adds_sorts_drops_and_checks_sections();
  test_source_line_is_the_section_line_or_0_when_set();
  test_any_frame_number_is_kept_and_written_back();
  test_rotate_has_its_own_line_and_keeps_its_section();
  test_rotate_0_is_never_written();
  test_every_parse_error_names_its_line();
  test_more_frames_than_a_job_holds_is_an_error();
  test_a_name_is_written_first_and_must_be_file_safe();
  test_paper_comes_after_the_emulsion_and_must_suit_it();
  test_a_frames_own_paper_leaves_the_other_frames_alone();
  return TEST_DONE();
}
