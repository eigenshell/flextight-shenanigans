/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <string.h>

#include "ft_emulsion.h"
#include "ft_paper.h"
#include "ft_pm.h"
#include "test/ftest.h"

static ft_print_render* pr;
static int n;

static void fill_grey_ramp_negative_on_orange_mask(ft_image* im, double scale) {
  static const double GAMMA[3] = {0.55, 0.62, 0.70};
  static const double MASK[3] = {0.25, 0.6, 0.9};
  int x, y, c;
  for(y = 0; y < (int)im->height; y++)
    for(x = 0; x < (int)im->width; x++)
      for(c = 0; c < 3; c++) {
        double ex = scale * pow(10, -2 + 2.0 * x / (im->width - 1));
        im->pixels[3 * (y * im->width + x) + c] =
          (float)pow(10, -(MASK[c] + GAMMA[c] * log10(ex / 0.002)));
      }
}

static int id_ok(const char* s) {
  if(!*s) return 0;
  for(; *s; s++)
    if(!((*s >= 'a' && *s <= 'z') || (*s >= '0' && *s <= '9') || *s == '-'))
      return 0;
  return 1;
}

static void test_the_generic_emulsions_are_in_the_table(void) {
  const ft_emulsion *em, *g;
  CHECK(FT_EMULSION_REV >= 1);
  for(n = 0; ft_get_emulsion_at(n); n++);
  CHECK(n >= 3);
  CHECK(ft_get_emulsion_at(-1) == NULL && ft_get_emulsion_at(n) == NULL);
  g = ft_find_emulsion("generic-neg");
  CHECK(g && g->mode == FT_RENDER_NEGATIVE);
  CHECK(strcmp(g->display_name, "Generic colour negative") == 0);
  CHECK(strcmp(g->film->name, "stock") == 0 &&
        strcmp(g->balance->name, "frontier") == 0 &&
        strcmp(g->print->name, "classic") == 0 &&
        strcmp(g->output->name, "classic") == 0);
  em = ft_find_emulsion("generic-slide");
  CHECK(em && em->mode == FT_RENDER_SLIDE);
  em = ft_find_emulsion("generic-bw");
  CHECK(em && em->mode == FT_RENDER_BW);
  CHECK(ft_find_emulsion("portra400") == NULL);
  CHECK(ft_find_emulsion("") == NULL);
}

static void test_every_emulsion_has_a_unique_id_a_name_and_prints_a_roll(void) {
  static const float MASK[3] = {0.25f, 0.6f, 0.9f};
  static const float BLACK[3] = {3.0f, 3.0f, 3.0f};
  const ft_emulsion* em;
  ft_image im[3];
  const ft_image* ptr[3];
  ft_err e;
  int i, j;
  for(i = 0; i < 3; i++) {
    ft_init_image(&im[i]);
    CHECK(ft_allocate_image(&im[i], 200, 60, &e) == 0);
    fill_grey_ramp_negative_on_orange_mask(&im[i], i == 1 ? 0.3 : 1);
    ptr[i] = &im[i];
  }
  for(i = 0; i < n; i++) {
    ft_print_frame fr[3];
    ft_print_roll roll;
    ft_recipe r;
    float px[3] = {0.1f, 0.05f, 0.02f};
    em = ft_get_emulsion_at(i);
    CHECK(id_ok(em->id) && em->display_name && em->display_name[0]);
    for(j = 0; j < i; j++)
      CHECK(strcmp(ft_get_emulsion_at(j)->id, em->id) != 0);
    CHECK(em->film && em->balance && em->print && em->output);
    CHECK(ft_measure_print_roll(em, em->mode == FT_RENDER_SLIDE ? BLACK : MASK,
                                ptr, 3, fr, &roll, &e) == 0);
    CHECK(ft_make_print_recipe(em, &roll, &fr[1], (ft_cmyd){0, 0, 0, 1}, &r,
                               NULL, NULL, &e) == 0);
    CHECK(ft_compile_print(em, &r, (ft_tone){0, 0, 0, 0}, pr, &e) == 0);
    ft_apply_print(pr, px, px, 1);
    for(j = 0; j < 3; j++) CHECK(px[j] >= 0 && px[j] <= 1);
  }
  for(i = 0; i < 3; i++) ft_free_image(&im[i]);
}

static void test_generic_negative_prints_its_aim_density_as_18_percent_grey(
  void) {
  const ft_emulsion* g = ft_find_emulsion("generic-neg");
  const ft_frontier_parameters* p = g->balance_parameters;
  const ft_stock_film_parameters* s = g->film_parameters;
  ft_recipe r;
  float t[3], o[3];
  int i;
  ft_init_recipe(&r, FT_RENDER_NEGATIVE);
  for(i = 0; i < 3; i++) {
    r.highlight_above_base_density[i] = s->green_range_density;
    t[i] = (float)pow(10, -p->aim_print_density);
  }
  ft_render_pixel_directly(&r, t, o);
  CHECK_NEAR(o[1], 0.18, 0.01);
}

static void fill_scene_with_coloured_highlight(ft_image* im,
                                               const double base[3],
                                               const double highlight[3]) {
  for(uint32_t y = 0; y < im->height; y++) {
    for(uint32_t x = 0; x < im->width; x++) {
      double share = (double)x / (im->width - 1);
      for(uint32_t c = 0; c < 3; c++) {
        im->pixels[3 * ((size_t)y * im->width + x) + c] =
          (float)pow(10, -(base[c] + share * highlight[c]));
      }
    }
  }
}

static void test_ektar_prints_every_scene_with_the_same_colour_balance(void) {
  static const double BASE[3] = {0.26, 0.64, 0.80};
  static const float BASE_DENSITY[3] = {0.26f, 0.64f, 0.80f};
  static const double HIGHLIGHTS[2][3] = {{0.81, 1.07, 1.20},
                                          {1.00, 1.15, 1.07}};
  const ft_emulsion* ektar = ft_find_emulsion("kodak-ektar-100");
  ft_recipe recipes[2];
  ft_err e;
  for(uint32_t scene = 0; scene < 2; scene++) {
    ft_image im;
    const ft_image* one[1] = {&im};
    ft_print_frame frame;
    ft_print_roll roll;
    ft_init_image(&im);
    CHECK(ft_allocate_image(&im, 200, 60, &e) == 0);
    fill_scene_with_coloured_highlight(&im, BASE, HIGHLIGHTS[scene]);
    CHECK(ft_measure_print_roll(ektar, BASE_DENSITY, one, 1, &frame, &roll,
                                &e) == 0);
    CHECK(ft_make_print_recipe(ektar, &roll, &frame, (ft_cmyd){0, 0, 0, 0},
                               &recipes[scene], NULL, NULL, &e) == 0);
    ft_free_image(&im);
  }
  for(uint32_t c = 0; c < 3; c++) {
    CHECK_NEAR(recipes[0].highlight_above_base_density[c],
               recipes[1].highlight_above_base_density[c], 1e-6);
    CHECK_NEAR(recipes[0].filtration_cc[c], recipes[1].filtration_cc[c], 0.01);
  }
}

static void check_bands_within(const ft_finish_parameters* finish,
                               float min_chroma, float max_chroma,
                               float max_turn, float max_skin_turn) {
  for(int band = 0; band < FT_FINISH_BANDS; band++) {
    float turn = fabsf(finish->bands[band].hue_turn_degrees);
    float limit = band == FT_FINISH_BAND_SKIN ? max_skin_turn : max_turn;
    CHECK(finish->bands[band].chroma_factor >= min_chroma &&
          finish->bands[band].chroma_factor <= max_chroma);
    CHECK(turn <= limit);
  }
}

static void test_stock_bands_stay_within_the_fit_limits(void) {
  const ft_emulsion* em;
  for(uint32_t i = 0; (em = ft_get_emulsion_at(i)) != NULL; i++) {
    if(em->print != &ft_print_module_finish) continue;
    check_bands_within(em->print_parameters, 0.7f, 1.45f, 10, 5);
  }
}

static void test_paper_bands_stay_within_the_fit_limits(void) {
  const ft_paper* paper;
  for(uint32_t i = 0; (paper = ft_get_paper_at(i)) != NULL; i++) {
    check_bands_within(&paper->change_to_stock_finish, 0.75f, 1.35f, 8, 4);
  }
}

static uint64_t hash_bytes(uint64_t hash, const void* bytes, size_t length) {
  const unsigned char* byte = bytes;
  for(size_t index = 0; index < length; index++) {
    hash ^= byte[index];
    hash *= 1099511628211ull;
  }
  return hash;
}

static uint64_t hash_text(uint64_t hash, const char* text) {
  return hash_bytes(hash, text ? text : "", text ? strlen(text) + 1 : 1);
}

static uint64_t hash_finish(uint64_t hash, const ft_finish_parameters* f) {
  hash = hash_bytes(hash, &f->contrast_factor, sizeof f->contrast_factor);
  hash = hash_bytes(hash, f->channel_contrast_factor,
                    sizeof f->channel_contrast_factor);
  hash = hash_bytes(hash, &f->shadow_hardness_factor,
                    sizeof f->shadow_hardness_factor);
  hash = hash_bytes(hash, &f->highlight_hardness_factor,
                    sizeof f->highlight_hardness_factor);
  hash =
    hash_bytes(hash, &f->paper_black_density, sizeof f->paper_black_density);
  hash =
    hash_bytes(hash, &f->paper_white_density, sizeof f->paper_white_density);
  hash = hash_bytes(hash, f->cast_shift, sizeof f->cast_shift);
  hash = hash_bytes(hash, &f->saturation_factor, sizeof f->saturation_factor);
  hash = hash_bytes(hash, f->bands, sizeof f->bands);
  hash = hash_bytes(hash, &f->shadow_tint, sizeof f->shadow_tint);
  hash = hash_bytes(hash, &f->highlight_tint, sizeof f->highlight_tint);
  return hash_bytes(hash, &f->bw_paper_tone, sizeof f->bw_paper_tone);
}

static uint64_t hash_emulsion(uint64_t hash, const ft_emulsion* em) {
  hash = hash_text(hash, em->id);
  hash = hash_text(hash, em->display_name);
  hash = hash_bytes(hash, &em->mode, sizeof em->mode);
  hash = hash_text(hash, em->film->name);
  hash = hash_text(hash, em->balance->name);
  hash = hash_text(hash, em->print->name);
  hash = hash_text(hash, em->output->name);
  if(em->film == &ft_film_module_stock) {
    const ft_stock_film_parameters* s = em->film_parameters;
    hash =
      hash_bytes(hash, &s->green_range_density, sizeof s->green_range_density);
    hash = hash_bytes(hash, &s->has_fixed_ratio, sizeof s->has_fixed_ratio);
    hash =
      hash_bytes(hash, s->range_ratio_to_green, sizeof s->range_ratio_to_green);
  }
  if(em->balance == &ft_balance_module_frontier) {
    const ft_frontier_parameters* p = em->balance_parameters;
    hash = hash_bytes(hash, &p->aim_print_density, sizeof(double));
    hash = hash_bytes(hash, &p->density_correction_share, sizeof(double));
    hash = hash_bytes(hash, &p->colour_correction_share, sizeof(double));
    hash = hash_bytes(hash, &p->max_colour_correction_density, sizeof(double));
    hash = hash_bytes(hash, &p->max_channel_deviation_density, sizeof(double));
    hash = hash_bytes(hash, p->short_roll_aim_colour,
                      sizeof p->short_roll_aim_colour);
    hash = hash_bytes(hash, &p->min_frames_for_roll_colour,
                      sizeof p->min_frames_for_roll_colour);
  }
  if(em->print == &ft_print_module_finish) {
    hash = hash_finish(hash, em->print_parameters);
  }
  return hash;
}

static void test_changing_an_emulsion_or_a_paper_needs_a_new_rev(void) {
  uint64_t hash = 1469598103934665603ull;
  const ft_emulsion* em;
  const ft_paper* paper;
  for(uint32_t i = 0; (em = ft_get_emulsion_at(i)) != NULL; i++) {
    hash = hash_emulsion(hash, em);
  }
  for(uint32_t i = 0; (paper = ft_get_paper_at(i)) != NULL; i++) {
    hash = hash_text(hash, paper->id);
    hash = hash_text(hash, paper->display_name);
    hash =
      hash_bytes(hash, &paper->film_mode_bits, sizeof paper->film_mode_bits);
    hash = hash_finish(hash, &paper->change_to_stock_finish);
  }
  if(hash != 0x3cbaa2c92415da7full) {
    fprintf(stderr, "tables hash %016llx\n", (unsigned long long)hash);
  }
  CHECK(FT_EMULSION_REV == 4 && hash == 0x3cbaa2c92415da7full);
}

int main(void) {
  pr = ft_new_print_render();
  CHECK(pr != NULL);
  test_the_generic_emulsions_are_in_the_table();
  test_every_emulsion_has_a_unique_id_a_name_and_prints_a_roll();
  test_generic_negative_prints_its_aim_density_as_18_percent_grey();
  test_ektar_prints_every_scene_with_the_same_colour_balance();
  test_stock_bands_stay_within_the_fit_limits();
  test_paper_bands_stay_within_the_fit_limits();
  test_changing_an_emulsion_or_a_paper_needs_a_new_rev();
  ft_free_print_render(pr);
  return TEST_DONE();
}
