/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ft_paper.h"

#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define NEG FT_PAPER_FILM_MODE_BIT(FT_RENDER_NEGATIVE)
#define SLIDE FT_PAPER_FILM_MODE_BIT(FT_RENDER_SLIDE)
#define BW FT_PAPER_FILM_MODE_BIT(FT_RENDER_BW)
#define PI 3.14159265358979323846

static const ft_paper PAPERS[] = {
  {.id = "kodak-endura",
   .display_name = "Kodak Endura Premier",
   .film_mode_bits = NEG,
   .change_to_stock_finish = {.contrast_factor = 1,
                              .channel_contrast_factor = {1, 1, 0.97f},
                              .shadow_hardness_factor = 1,
                              .highlight_hardness_factor = 1,
                              .paper_black_density = 2.3f,
                              .paper_white_density = 0,
                              .cast_shift = {0, 0, 0},
                              .saturation_factor = 1,
                              .bands = {{0.983f, 0.6f},
                                        {0.997f, 0.1f},
                                        {0.975f, 0.3f},
                                        {0.991f, -0.6f},
                                        {0.983f, 0},
                                        {1.022f, -0.2f},
                                        {0.948f, 1.5f},
                                        {0.965f, 0}},
                              .shadow_tint = {215, 0.008f},
                              .highlight_tint = {80, 0.006f},
                              .bw_paper_tone = {0, 0}}},
  {.id = "kodak-portra-endura",
   .display_name = "Kodak Portra Endura",
   .film_mode_bits = NEG,
   .change_to_stock_finish = {.contrast_factor = 0.88f,
                              .channel_contrast_factor = {1, 1, 1},
                              .shadow_hardness_factor = 0.85f,
                              .highlight_hardness_factor = 0.9f,
                              .paper_black_density = 2.18f,
                              .paper_white_density = 0,
                              .cast_shift = {0, 0, 0},
                              .saturation_factor = 1,
                              .bands = {{1.067f, -1.7f},
                                        {1.083f, 1.7f},
                                        {1.103f, -1},
                                        {0.953f, 2.1f},
                                        {1.248f, 0},
                                        {1.09f, 1},
                                        {1.048f, -0.3f},
                                        {1.176f, 0}},
                              .shadow_tint = {0, 0},
                              .highlight_tint = {75, 0.008f},
                              .bw_paper_tone = {0, 0}}},
  {.id = "kodak-royal",
   .display_name = "Kodak Royal",
   .film_mode_bits = NEG,
   .change_to_stock_finish = {.contrast_factor = 1.1f,
                              .channel_contrast_factor = {1, 1, 1},
                              .shadow_hardness_factor = 1.05f,
                              .highlight_hardness_factor = 1,
                              .paper_black_density = 2.3f,
                              .paper_white_density = 0,
                              .cast_shift = {0.006f, 0.002f, -0.008f},
                              .saturation_factor = 1,
                              .bands = {{0.959f, -3.2f},
                                        {0.954f, 1.3f},
                                        {0.949f, -0.1f},
                                        {0.954f, 1.1f},
                                        {1.015f, 0},
                                        {1.131f, 1.2f},
                                        {1.023f, -0.1f},
                                        {1.053f, -1.9f}},
                              .shadow_tint = {0, 0},
                              .highlight_tint = {85, 0.01f},
                              .bw_paper_tone = {0, 0}}},
  {.id = "kodak-ektacolor",
   .display_name = "Kodak Ektacolor (1980s)",
   .film_mode_bits = NEG,
   .change_to_stock_finish = {.contrast_factor = 0.98f,
                              .channel_contrast_factor = {1, 1, 1},
                              .shadow_hardness_factor = 0.9f,
                              .highlight_hardness_factor = 0.85f,
                              .paper_black_density = 1.88f,
                              .paper_white_density = 0,
                              .cast_shift = {0.012f, 0.004f, -0.01f},
                              .saturation_factor = 1,
                              .bands = {{0.957f, 0.3f},
                                        {0.952f, -2},
                                        {0.953f, 1.9f},
                                        {1.03f, 1.3f},
                                        {1.242f, 0},
                                        {1.304f, 4.6f},
                                        {1.079f, -4.9f},
                                        {1.19f, -2.2f}},
                              .shadow_tint = {300, 0.006f},
                              .highlight_tint = {70, 0.014f},
                              .bw_paper_tone = {0, 0}}},
  {.id = "fuji-crystal-archive",
   .display_name = "Fuji Crystal Archive",
   .film_mode_bits = NEG,
   .change_to_stock_finish = {.contrast_factor = 1.05f,
                              .channel_contrast_factor = {1, 1, 1},
                              .shadow_hardness_factor = 1.05f,
                              .highlight_hardness_factor = 1,
                              .paper_black_density = 2.38f,
                              .paper_white_density = 0,
                              .cast_shift = {0, 0, 0},
                              .saturation_factor = 1,
                              .bands = {{0.973f, -0.8f},
                                        {0.97f, 1.9f},
                                        {1.002f, -2.8f},
                                        {1.115f, 5.4f},
                                        {0.918f, 0},
                                        {1.128f, 7.4f},
                                        {0.865f, -3.3f},
                                        {0.889f, 0.1f}},
                              .shadow_tint = {235, 0.006f},
                              .highlight_tint = {345, 0.006f},
                              .bw_paper_tone = {0, 0}}},
  {.id = "fuji-crystal-archive-supreme",
   .display_name = "Fuji Crystal Archive Supreme",
   .film_mode_bits = NEG,
   .change_to_stock_finish = {.contrast_factor = 1.08f,
                              .channel_contrast_factor = {1, 1, 1},
                              .shadow_hardness_factor = 1.1f,
                              .highlight_hardness_factor = 1,
                              .paper_black_density = 2.38f,
                              .paper_white_density = 0,
                              .cast_shift = {0, 0, 0},
                              .saturation_factor = 1,
                              .bands = {{1.123f, -3},
                                        {0.941f, 4},
                                        {1.08f, -4},
                                        {1.182f, 5.2f},
                                        {0.888f, 0},
                                        {1.35f, 3.1f},
                                        {0.832f, -0.1f},
                                        {0.972f, 0.7f}},
                              .shadow_tint = {0, 0},
                              .highlight_tint = {0, 0},
                              .bw_paper_tone = {0, 0}}},
  {.id = "ilfochrome",
   .display_name = "Ilfochrome Classic",
   .film_mode_bits = SLIDE,
   .change_to_stock_finish = {.contrast_factor = 1.25f,
                              .channel_contrast_factor = {1, 1, 1},
                              .shadow_hardness_factor = 1.2f,
                              .highlight_hardness_factor = 1.05f,
                              .paper_black_density = 2.6f,
                              .paper_white_density = 0,
                              .cast_shift = {0, 0, 0},
                              .saturation_factor = 1,
                              .bands = {{1.321f, 8},
                                        {0.806f, 0},
                                        {1.35f, -0.7f},
                                        {0.91f, -4.8f},
                                        {1.209f, 2.9f},
                                        {0.97f, -8},
                                        {0.938f, 8},
                                        {1.011f, 0.6f}},
                              .shadow_tint = {280, 0.008f},
                              .highlight_tint = {0, 0},
                              .bw_paper_tone = {0, 0}}},
  {.id = "ilfochrome-masked",
   .display_name = "Ilfochrome Classic, contrast-masked",
   .film_mode_bits = SLIDE,
   .change_to_stock_finish = {.contrast_factor = 1.05f,
                              .channel_contrast_factor = {1, 1, 1},
                              .shadow_hardness_factor = 1.05f,
                              .highlight_hardness_factor = 1,
                              .paper_black_density = 2.48f,
                              .paper_white_density = 0,
                              .cast_shift = {0, 0, 0},
                              .saturation_factor = 1,
                              .bands = {{0.89f, 2.7f},
                                        {0.978f, 0},
                                        {1.02f, -0.3f},
                                        {0.977f, -1},
                                        {0.881f, -0.2f},
                                        {1.317f, -0.2f},
                                        {0.779f, 0.8f},
                                        {0.954f, 0.8f}},
                              .shadow_tint = {280, 0.006f},
                              .highlight_tint = {0, 0},
                              .bw_paper_tone = {0, 0}}},
  {.id = "fuji-type-r",
   .display_name = "Fuji Type R",
   .film_mode_bits = SLIDE,
   .change_to_stock_finish = {.contrast_factor = 1.15f,
                              .channel_contrast_factor = {1, 1, 1},
                              .shadow_hardness_factor = 1.1f,
                              .highlight_hardness_factor = 1,
                              .paper_black_density = 2.38f,
                              .paper_white_density = 0,
                              .cast_shift = {0, 0, 0},
                              .saturation_factor = 1,
                              .bands = {{1.118f, 1.3f},
                                        {0.788f, 0},
                                        {1.252f, 0.3f},
                                        {0.785f, -2.2f},
                                        {1.13f, 2.3f},
                                        {0.894f, -7.4f},
                                        {0.956f, 4.8f},
                                        {0.99f, -0.2f}},
                              .shadow_tint = {0, 0},
                              .highlight_tint = {75, 0.008f},
                              .bw_paper_tone = {0, 0}}},
  {.id = "ilford-fb-grade-2",
   .display_name = "Ilford MG FB Classic, grade 2",
   .film_mode_bits = BW,
   .change_to_stock_finish =
     {.contrast_factor = 0.88f,
      .channel_contrast_factor = {1, 1, 1},
      .shadow_hardness_factor =
        0.95f,
      .highlight_hardness_factor = 0.95f,
      .paper_black_density = 2.3f,
      .paper_white_density = 0,
      .cast_shift = {0, 0, 0},
      .saturation_factor = 1,
      .bands = {{1, 0}, {1, 0}, {1, 0}, {1, 0}, {1, 0}, {1, 0}, {1, 0}, {1, 0}},
      .shadow_tint = {0, 0},
      .highlight_tint = {0, 0},
      .bw_paper_tone = {0, 0}}},
  {.id = "ilford-fb-grade-3",
   .display_name = "Ilford MG FB Classic, grade 3",
   .film_mode_bits = BW,
   .change_to_stock_finish =
     {.contrast_factor = 1.05f,
      .channel_contrast_factor = {1, 1, 1},
      .shadow_hardness_factor =
        1.05f,
      .highlight_hardness_factor = 1,
      .paper_black_density = 2.38f,
      .paper_white_density = 0,
      .cast_shift = {0, 0, 0},
      .saturation_factor = 1,
      .bands = {{1, 0}, {1, 0}, {1, 0}, {1, 0}, {1, 0}, {1, 0}, {1, 0}, {1, 0}},
      .shadow_tint = {0, 0},
      .highlight_tint = {0, 0},
      .bw_paper_tone = {0, 0}}},
  {.id = "ilford-fb-grade-4",
   .display_name = "Ilford MG FB Classic, grade 4",
   .film_mode_bits = BW,
   .change_to_stock_finish =
     {.contrast_factor = 1.3f,
      .channel_contrast_factor = {1, 1, 1},
      .shadow_hardness_factor =
        1.2f,
      .highlight_hardness_factor = 1,
      .paper_black_density = 2.38f,
      .paper_white_density = 0,
      .cast_shift = {0, 0, 0},
      .saturation_factor = 1,
      .bands = {{1, 0}, {1, 0}, {1, 0}, {1, 0}, {1, 0}, {1, 0}, {1, 0}, {1, 0}},
      .shadow_tint = {0, 0},
      .highlight_tint = {0, 0},
      .bw_paper_tone = {0, 0}}},
  {.id = "ilford-fb-warmtone",
   .display_name = "Ilford MG FB Warmtone",
   .film_mode_bits = BW,
   .change_to_stock_finish =
     {.contrast_factor = 1,
      .channel_contrast_factor = {1, 1, 1},
      .shadow_hardness_factor =
        1,
      .highlight_hardness_factor = 0.95f,
      .paper_black_density = 2.23f,
      .paper_white_density = 0,
      .cast_shift = {0, 0, 0},
      .saturation_factor = 1,
      .bands = {{1, 0}, {1, 0}, {1, 0}, {1, 0}, {1, 0}, {1, 0}, {1, 0}, {1, 0}},
      .shadow_tint = {0, 0},
      .highlight_tint = {0, 0},
      .bw_paper_tone = {70, 0.035f}}},
  {.id = "ilford-fb-selenium",
   .display_name = "Ilford MG FB, selenium-toned",
   .film_mode_bits = BW,
   .change_to_stock_finish =
     {.contrast_factor = 1.1f,
      .channel_contrast_factor = {1, 1, 1},
      .shadow_hardness_factor =
        1.15f,
      .highlight_hardness_factor = 1,
      .paper_black_density = 2.6f,
      .paper_white_density = 0,
      .cast_shift = {0, 0, 0},
      .saturation_factor = 1,
      .bands = {{1, 0}, {1, 0}, {1, 0}, {1, 0}, {1, 0}, {1, 0}, {1, 0}, {1, 0}},
      .shadow_tint = {0, 0},
      .highlight_tint = {0, 0},
      .bw_paper_tone = {320, 0.022f}}},
  {.id = "adox-mcc-110",
   .display_name = "Adox MCC 110",
   .film_mode_bits = BW,
   .change_to_stock_finish =
     {.contrast_factor = 1.08f,
      .channel_contrast_factor = {1, 1, 1},
      .shadow_hardness_factor =
        1.25f,
      .highlight_hardness_factor = 1,
      .paper_black_density = 2.6f,
      .paper_white_density = 0,
      .cast_shift = {0, 0, 0},
      .saturation_factor = 1,
      .bands = {{1, 0}, {1, 0}, {1, 0}, {1, 0}, {1, 0}, {1, 0}, {1, 0}, {1, 0}},
      .shadow_tint = {0, 0},
      .highlight_tint = {0, 0},
      .bw_paper_tone = {60, 0.012f}}},
};
#define PAPER_COUNT (sizeof PAPERS / sizeof PAPERS[0])

const ft_paper* ft_find_paper(const char* id) {
  for(size_t index = 0; index < PAPER_COUNT; index++) {
    if(strcmp(PAPERS[index].id, id) == 0) return &PAPERS[index];
  }
  return NULL;
}

const ft_paper* ft_get_paper_at(uint32_t index) {
  return index < PAPER_COUNT ? &PAPERS[index] : NULL;
}

static const char* name_film(ft_render_mode mode) {
  switch(mode) {
    case FT_RENDER_NEGATIVE:
      return "colour negative";
    case FT_RENDER_SLIDE:
      return "a slide film";
    case FT_RENDER_BW:
      return "black and white";
  }
  return "?";
}

static const char* name_films(uint32_t films) {
  if(films == NEG) return "colour negatives";
  if(films == SLIDE) return "slides";
  if(films == BW) return "black and white";
  return "several film types";
}

int32_t ft_check_paper(const ft_paper* paper, const ft_emulsion* emulsion,
                       ft_err* error) {
  if(emulsion == NULL) return ft_fail(error, "paper: no emulsion");
  if(emulsion->print != &ft_print_module_finish) {
    return ft_fail(error, "%s prints on its own only (no papers)",
                   emulsion->id);
  }
  if((paper->film_mode_bits & FT_PAPER_FILM_MODE_BIT(emulsion->mode)) == 0) {
    return ft_fail(error, "%s prints %s; %s is %s", paper->display_name,
                   name_films(paper->film_mode_bits), emulsion->id,
                   name_film(emulsion->mode));
  }
  return 0;
}

static ft_finish_tint add_tints_as_oklab_vectors(ft_finish_tint first,
                                                 ft_finish_tint second) {
  double first_radians = first.target_hue_degrees * PI / 180;
  double second_radians = second.target_hue_degrees * PI / 180;
  double a = first.oklab_chroma_amount * cos(first_radians) +
             second.oklab_chroma_amount * cos(second_radians);
  double b = first.oklab_chroma_amount * sin(first_radians) +
             second.oklab_chroma_amount * sin(second_radians);
  ft_finish_tint sum = {0, 0};
  /* sqrt rather than hypot: the browser build's libm (test/purity.sh) */
  double amount = sqrt(a * a + b * b);
  if(amount == 0) return sum;
  double degrees = atan2(b, a) * 180 / PI;
  if(degrees < 0) degrees += 360;
  sum.target_hue_degrees = (float)degrees;
  sum.oklab_chroma_amount = (float)amount;
  return sum;
}

void ft_change_finish(const ft_finish_parameters* stock,
                      const ft_finish_parameters* paper_change,
                      ft_finish_parameters* out) {
  const ft_finish_parameters* change = paper_change;
  ft_finish_parameters result = *stock;
  result.contrast_factor = stock->contrast_factor * change->contrast_factor;
  for(uint32_t channel = 0; channel < 3; channel++) {
    result.channel_contrast_factor[channel] =
      stock->channel_contrast_factor[channel] *
      change->channel_contrast_factor[channel];
    result.cast_shift[channel] =
      stock->cast_shift[channel] + change->cast_shift[channel];
  }
  result.shadow_hardness_factor =
    stock->shadow_hardness_factor * change->shadow_hardness_factor;
  result.highlight_hardness_factor =
    stock->highlight_hardness_factor * change->highlight_hardness_factor;
  if(change->paper_black_density > 0) {
    result.paper_black_density = change->paper_black_density;
  }
  result.saturation_factor =
    stock->saturation_factor * change->saturation_factor;
  for(uint32_t band = 0; band < FT_FINISH_BANDS; band++) {
    result.bands[band].chroma_factor =
      stock->bands[band].chroma_factor * change->bands[band].chroma_factor;
    result.bands[band].hue_turn_degrees = stock->bands[band].hue_turn_degrees +
                                          change->bands[band].hue_turn_degrees;
  }
  result.shadow_tint =
    add_tints_as_oklab_vectors(stock->shadow_tint, change->shadow_tint);
  result.highlight_tint =
    add_tints_as_oklab_vectors(stock->highlight_tint, change->highlight_tint);
  if(change->bw_paper_tone.oklab_chroma_amount != 0) {
    result.bw_paper_tone = change->bw_paper_tone;
  }
  *out = result;
}

int32_t ft_get_paper_emulsion(const ft_emulsion* emulsion,
                              const ft_paper* paper_or_null, ft_emulsion* out,
                              ft_finish_parameters* finish_outliving_out,
                              ft_err* error) {
  const ft_paper* paper = paper_or_null;
  *out = *emulsion;
  if(paper == NULL) return 0;
  if(ft_check_paper(paper, emulsion, error) != 0) return -1;
  const ft_finish_parameters* stock = emulsion->print_parameters;
  if(stock == NULL) stock = &ft_finish_neutral;
  ft_change_finish(stock, &paper->change_to_stock_finish, finish_outliving_out);
  out->print_parameters = finish_outliving_out;
  out->paper = paper->id;
  return 0;
}
