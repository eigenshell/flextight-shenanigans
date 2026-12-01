/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdlib.h>
#include <string.h>

#include "qx_text.h"
#include "test/ftest.h"

static int32_t write_words(const void* context, ft_text_buffer* buffer,
                           ft_err* error) {
  (void)error;
  ft_append_text(buffer, context);
  return 0;
}

static int32_t write_nothing(const void* context, ft_text_buffer* buffer,
                             ft_err* error) {
  (void)context;
  (void)buffer;
  (void)error;
  return 0;
}

static int32_t refuse(const void* context, ft_text_buffer* buffer,
                      ft_err* error) {
  (void)context;
  (void)buffer;
  return ft_fail(error, "refused");
}

static int32_t write_longer_each_pass(const void* context,
                                      ft_text_buffer* buffer, ft_err* error) {
  (void)error;
  int32_t* passes = (int32_t*)context;
  for(int32_t i = 0; i <= *passes; i++) ft_append_text(buffer, "x");
  (*passes)++;
  return 0;
}

static void test_the_text_is_what_was_written_and_ends_in_nul(void) {
  ft_err error = {""};
  char* text = qx_write_into_new_text(write_words, "frame 1", &error);
  CHECK(text != NULL && strcmp(text, "frame 1") == 0);
  free(text);
}

static void test_nothing_written_is_an_empty_text(void) {
  char* text = qx_write_into_new_text(write_nothing, NULL, NULL);
  CHECK(text != NULL && text[0] == '\0');
  free(text);
}

static void test_a_refused_write_is_null_with_its_reason(void) {
  ft_err error = {""};
  CHECK(qx_write_into_new_text(refuse, NULL, &error) == NULL);
  CHECK(strcmp(error.message, "refused") == 0);
}

static void test_a_text_that_changes_between_the_passes_is_refused(void) {
  ft_err error = {""};
  int32_t passes = 0;
  CHECK(qx_write_into_new_text(write_longer_each_pass, &passes, &error) ==
        NULL);
  CHECK(strcmp(error.message, "a text changed while it was written") == 0);
}

int main(void) {
  test_the_text_is_what_was_written_and_ends_in_nul();
  test_nothing_written_is_an_empty_text();
  test_a_refused_write_is_null_with_its_reason();
  test_a_text_that_changes_between_the_passes_is_refused();
  return TEST_DONE();
}
