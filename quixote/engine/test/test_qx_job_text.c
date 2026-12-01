/* SPDX-License-Identifier: GPL-2.0-or-later */
/* qx_job_text: the review's reading of a job text (its undo's diff, its
 * re-detect's question, its peeks), as review.js read it. */
#include <stdlib.h>
#include <string.h>

#include "qx_job_text.h"
#include "test/ftest.h"

/* a job as libft writes it: three detected frames */
static const char JOB[] =
  "[strip]\nfilm = negative\nholder = 24x217\n"
  "\n[frame 1]\ntype = full\ninclude = yes\nppi = 0\n"
  "window = 1.000 2.000 36.000 24.000   # y0 x0 length width, mm\n"
  "\n[frame 2]\ntype = full\ninclude = yes\nppi = 0\n"
  "window = 1.000 40.000 36.000 24.000   # y0 x0 length width, mm\n"
  "peek = yes   # a focus peek before its window\n"
  "\n[frame 3]\ntype = full\ninclude = yes\nppi = 0\n"
  "window = 1.000 78.000 36.000 24.000   # y0 x0 length width, mm\n";

static bool structural(const char* text) {
  return qx_job_text_is_structural(text, strlen(text));
}

static void test_is_structural(void) {
  CHECK(structural(JOB) == false);
  CHECK(structural("") == false);
  /* a user frame, anywhere */
  CHECK(structural("[frame 1]\ntype = user\n"));
  CHECK(structural("[frame 1]\ntype = user # drawn\n"));
  CHECK(structural("[frame 1]\ntype = users\n") == false);
  CHECK(structural("[frame 1]\ntype = user_x\n") == false);
  /* a number retired: next_frame above the highest + 1 (the last one) */
  CHECK(structural("[frame 2]\nnext_frame = 4\n"));
  CHECK(structural("[frame 2]\nnext_frame = 3\n") == false);
  CHECK(structural("[frame 2]\nnext_frame = 9\nnext_frame = 3\n") == false);
  /* "[frame N]" read at the line's start, whatever follows */
  CHECK(structural("[frame 7] x\nnext_frame = 8\n") == false);
  CHECK(structural(" [frame 7]\nnext_frame = 8\n"));
}

/* the changed numbers of was -> now: want's JSON */
static int changed_is(const char* was, const char* now, const char* want) {
  char* got = qx_job_text_changed(was, strlen(was), now, strlen(now));
  int same = got != NULL && strcmp(got, want) == 0;
  if(same == 0) fprintf(stderr, "changed %s, want %s\n", got, want);
  free(got);
  return same;
}

/* JOB with one part replaced */
static char* job_with(const char* old, const char* new) {
  const char* at = strstr(JOB, old);
  CHECK(at != NULL);
  size_t before = (size_t)(at - JOB);
  char* text = malloc(sizeof JOB + strlen(new));
  memcpy(text, JOB, before);
  strcpy(text + before, new);
  strcat(text, at + strlen(old));
  return text;
}

static void test_changed(void) {
  CHECK(changed_is(JOB, JOB, "[]"));
  /* a crop on frame 2; its comment and white space are not the window */
  char* crop = job_with("1.000 40.000", "2.000 40.000");
  CHECK(changed_is(JOB, crop, "[2]"));
  char* spaced = job_with("1.000 40.000 36.000 24.000   #",
                          "1.000 40.000 36.000 24.000  #x ");
  CHECK(changed_is(JOB, spaced, "[]"));
  /* include, ppi and peek not compared (the page compared type and
   * window only) */
  char* quiet = job_with("[frame 3]\ntype = full\ninclude = yes\nppi = 0",
                         "[frame 3]\ntype = full\nppi = 300");
  CHECK(changed_is(JOB, quiet, "[]"));
  char* out = job_with("[frame 3]\ntype = full\ninclude = yes",
                       "[frame 3]\ntype = full\ninclude = no");
  CHECK(changed_is(JOB, out, "[]"));
  /* frames gone and new: the old text's first, then the new text's */
  CHECK(changed_is(JOB, "[frame 4]\n[frame 2]\n[frame 1]\ntype = full\n",
                   "[1,2,3,4]"));
  CHECK(
    changed_is("[frame 9]\n[frame 1]\n", "[frame 5]\n[frame 1]\n", "[9,5]"));
  /* a number written twice over (0042 is 42): one frame, its last lines */
  CHECK(changed_is("[frame 42]\ntype = a\n[frame 0042]\ntype = b\n",
                   "[frame 42]\ntype = b\n", "[]"));
  /* lines after another section are still the last frame's */
  CHECK(changed_is("[frame 1]\n[strip]\ntype = x\n", "[frame 1]\n", "[1]"));
  /* frame 0 is a frame without lines */
  CHECK(changed_is("[frame 0]\ntype = x\n", "[frame 0]\n", "[]"));
  CHECK(changed_is("[frame 0]\n", "", "[0]"));
  /* a "[frame N]" line with more on it is not a section */
  CHECK(changed_is("[frame 1] x\n", "", "[]"));
  free(crop);
  free(spaced);
  free(quiet);
  free(out);
}

static int peeks_are(const char* text, const int32_t* peeks, size_t count,
                     int32_t default_peek, const char* want) {
  char* got =
    qx_job_text_with_peeks(text, strlen(text), peeks, count, default_peek);
  int same = got != NULL && strcmp(got, want) == 0;
  if(same == 0) fprintf(stderr, "peeks:\n%s\nwant:\n%s\n", got, want);
  free(got);
  return same;
}

static void test_with_peeks(void) {
  static const char TEXT[] =
    "[strip]\nfilm = negative\n\n[frame 1]\ntype = full\n"
    "peek = yes   # a focus peek\n\n[frame 2]\ntype = full\n";
  /* the page's: frame 2 peeks, frame 1 not */
  static const int32_t PAGE[] = {1, 0, 2, 1};
  CHECK(peeks_are(TEXT, PAGE, 2, 0,
                  "[strip]\nfilm = negative\n\n[frame 1]\ntype = full\n"
                  "\n[frame 2]\npeek = yes\ntype = full\n"));
  /* none held: the default for every frame */
  CHECK(peeks_are(TEXT, NULL, 0, 1,
                  "[strip]\nfilm = negative\n\n[frame 1]\npeek = yes\n"
                  "type = full\n\n[frame 2]\npeek = yes\ntype = full\n"));
  CHECK(peeks_are(TEXT, NULL, 0, 0,
                  "[strip]\nfilm = negative\n\n[frame 1]\ntype = full\n"
                  "\n[frame 2]\ntype = full\n"));
  /* no \n at the end stays so; an empty text stays empty */
  CHECK(peeks_are("[frame 3]", NULL, 0, 1, "[frame 3]\npeek = yes"));
  CHECK(peeks_are("", NULL, 0, 1, ""));
  CHECK(peeks_are("peek = yes\n", NULL, 0, 1, ""));
}

int main(void) {
  test_is_structural();
  test_changed();
  test_with_peeks();
  return TEST_DONE();
}
