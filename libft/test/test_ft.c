/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdint.h>
#include <string.h>

#include "ft.h"
#include "ft_image.h"
#include "ft_label.h"
#include "test/ftest.h"

static void test_free_image_is_safe_without_pixels_and_twice(void) {
  ft_image image;
  ft_init_image(&image);
  ft_free_image(&image);
  CHECK(image.pixels == NULL);
  CHECK(ft_allocate_image(&image, 2, 2, NULL) == 0);
  ft_free_image(&image);
  ft_free_image(&image);
  CHECK(image.pixels == NULL);
}

static void test_init_image_has_no_pixels_and_linear_srgb_colour(void) {
  ft_image image;
  ft_init_image(&image);
  CHECK(image.pixels == NULL && image.width == 0 && image.height == 0);
  CHECK(image.film_or_minus_1 == -1);
  CHECK_NEAR(image.xyz_to_rgb[0], 3.2404542, 1e-12);
  CHECK_NEAR(image.xyz_to_rgb[8], 1.0572252, 1e-12);
}

static void test_allocate_image_refuses_a_0_size_and_starts_at_0(void) {
  ft_image image;
  ft_init_image(&image);
  CHECK(ft_allocate_image(&image, 0, 2, NULL) == -1);
  CHECK(ft_allocate_image(&image, 2, 0, NULL) == -1);
  CHECK(ft_allocate_image(&image, 2, 1, NULL) == 0);
  for(uint32_t index = 0; index < 2 * 1 * 3; index++) {
    CHECK(image.pixels[index] == 0.0f);
  }
  ft_free_image(&image);
}

static void test_rotate_image_refuses_an_angle_but_0_90_180_or_270(void) {
  ft_image image;
  ft_image rotated;
  ft_err error;
  ft_init_image(&image);
  CHECK(ft_allocate_image(&image, 2, 1, NULL) == 0);
  CHECK(ft_rotate_image(&image, 45, &rotated, &error) == -1);
  CHECK(ft_rotate_image(&image, 360, &rotated, &error) == -1);
  CHECK(ft_rotate_image(&image, 0, &rotated, &error) == 0);
  CHECK(rotated.width == 2 && rotated.height == 1);
  ft_free_image(&rotated);
  ft_free_image(&image);
}

static void test_hash_label_is_fnv1a_32_of_the_labels_bytes(void) {
  CHECK(ft_hash_label("", 0) == 0x811C9DC5u);
  CHECK(ft_hash_label("a", 1) == 0xE40C292Cu);
  CHECK(ft_hash_label("foobar", 6) == 0xBF9CF968u);
  CHECK(ft_hash_label("foobarbaz", 6) == 0xBF9CF968u);
  CHECK(ft_hash_label("2026-11-26_001", 14) !=
        ft_hash_label("2026-11-26_002", 14));
}

static void test_fail_may_wrap_the_message_already_in_the_error(void) {
  ft_err error;
  ft_fail(&error, "disk full");
  CHECK(ft_fail(&error, "strip.dng: %s", error.message) == -1);
  CHECK(strcmp(error.message, "strip.dng: disk full") == 0);
}

int main(void) {
  test_free_image_is_safe_without_pixels_and_twice();
  test_init_image_has_no_pixels_and_linear_srgb_colour();
  test_allocate_image_refuses_a_0_size_and_starts_at_0();
  test_rotate_image_refuses_an_angle_but_0_90_180_or_270();
  test_hash_label_is_fnv1a_32_of_the_labels_bytes();
  test_fail_may_wrap_the_message_already_in_the_error();
  ft_err e;
  CHECK(ft_fail(&e, "line %d: %s", 7, "bad") == -1);
  CHECK(strcmp(e.message, "line 7: bad") == 0);
  CHECK(ft_fail(NULL, "ignored") == -1);
  return TEST_DONE();
}
