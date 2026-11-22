/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ft_paper.h"

#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define NEG FT_PAPER_PRINTS(FT_RENDER_NEGATIVE)
#define SLIDE FT_PAPER_PRINTS(FT_RENDER_SLIDE)
#define BW FT_PAPER_PRINTS(FT_RENDER_BW)
#define PI 3.14159265358979323846

/* The papers. Tone (contrast, hardness, black, cast, tints, b&w tone):
 * the papers' common character. Colour (bands): measured, the change
 * each paper made to the stocks it was tried on (OKLab, against the
 * neutral print, pooled over those strips), limited to x 0.75 .. 1.35
 * chroma and 8 degrees (skin 4) per band. */
static const ft_paper PAPERS[] = {
  {.id = "kodak-endura",
   .name = "Kodak Endura Premier",
   .films = NEG,
   .change = {.contrast = 1,
              .channel_contrast = {1, 1, 0.97f},
              .shadow_hardness = 1,
              .highlight_hardness = 1,
              .paper_black = 2.3f,
              .paper_white = 0,
              .cast = {0, 0, 0},
              .saturation = 1,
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
              .paper_tone = {0, 0}}},
  {.id = "kodak-portra-endura",
   .name = "Kodak Portra Endura",
   .films = NEG,
   .change = {.contrast = 0.88f,
              .channel_contrast = {1, 1, 1},
              .shadow_hardness = 0.85f,
              .highlight_hardness = 0.9f,
              .paper_black = 2.18f,
              .paper_white = 0,
              .cast = {0, 0, 0},
              .saturation = 1,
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
              .paper_tone = {0, 0}}},
  {.id = "kodak-royal",
   .name = "Kodak Royal",
   .films = NEG,
   .change = {.contrast = 1.1f,
              .channel_contrast = {1, 1, 1},
              .shadow_hardness = 1.05f,
              .highlight_hardness = 1,
              .paper_black = 2.3f,
              .paper_white = 0,
              .cast = {0.006f, 0.002f, -0.008f},
              .saturation = 1,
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
              .paper_tone = {0, 0}}},
  {.id = "kodak-ektacolor",
   .name = "Kodak Ektacolor (1980s)",
   .films = NEG,
   .change = {.contrast = 0.98f,
              .channel_contrast = {1, 1, 1},
              .shadow_hardness = 0.9f,
              .highlight_hardness = 0.85f,
              .paper_black = 1.88f,
              .paper_white = 0,
              .cast = {0.012f, 0.004f, -0.01f},
              .saturation = 1,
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
              .paper_tone = {0, 0}}},
  {.id = "fuji-crystal-archive",
   .name = "Fuji Crystal Archive",
   .films = NEG,
   .change = {.contrast = 1.05f,
              .channel_contrast = {1, 1, 1},
              .shadow_hardness = 1.05f,
              .highlight_hardness = 1,
              .paper_black = 2.38f,
              .paper_white = 0,
              .cast = {0, 0, 0},
              .saturation = 1,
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
              .paper_tone = {0, 0}}},
  {.id = "fuji-crystal-archive-supreme",
   .name = "Fuji Crystal Archive Supreme",
   .films = NEG,
   .change = {.contrast = 1.08f,
              .channel_contrast = {1, 1, 1},
              .shadow_hardness = 1.1f,
              .highlight_hardness = 1,
              .paper_black = 2.38f,
              .paper_white = 0,
              .cast = {0, 0, 0},
              .saturation = 1,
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
              .paper_tone = {0, 0}}},
  {.id = "ilfochrome",
   .name = "Ilfochrome Classic",
   .films = SLIDE,
   .change = {.contrast = 1.25f,
              .channel_contrast = {1, 1, 1},
              .shadow_hardness = 1.2f,
              .highlight_hardness = 1.05f,
              .paper_black = 2.6f,
              .paper_white = 0,
              .cast = {0, 0, 0},
              .saturation = 1,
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
              .paper_tone = {0, 0}}},
  {.id = "ilfochrome-masked",
   .name = "Ilfochrome Classic, contrast-masked",
   .films = SLIDE,
   .change = {.contrast = 1.05f,
              .channel_contrast = {1, 1, 1},
              .shadow_hardness = 1.05f,
              .highlight_hardness = 1,
              .paper_black = 2.48f,
              .paper_white = 0,
              .cast = {0, 0, 0},
              .saturation = 1,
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
              .paper_tone = {0, 0}}},
  {.id = "fuji-type-r",
   .name = "Fuji Type R",
   .films = SLIDE,
   .change = {.contrast = 1.15f,
              .channel_contrast = {1, 1, 1},
              .shadow_hardness = 1.1f,
              .highlight_hardness = 1,
              .paper_black = 2.38f,
              .paper_white = 0,
              .cast = {0, 0, 0},
              .saturation = 1,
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
              .paper_tone = {0, 0}}},
  {.id = "ilford-fb-grade-2",
   .name = "Ilford MG FB Classic, grade 2",
   .films = BW,
   .change =
     {.contrast = 0.88f,
      .channel_contrast = {1, 1, 1},
      .shadow_hardness = 0.95f,
      .highlight_hardness = 0.95f,
      .paper_black = 2.3f,
      .paper_white = 0,
      .cast = {0, 0, 0},
      .saturation = 1,
      .bands = {{1, 0}, {1, 0}, {1, 0}, {1, 0}, {1, 0}, {1, 0}, {1, 0}, {1, 0}},
      .shadow_tint = {0, 0},
      .highlight_tint = {0, 0},
      .paper_tone = {0, 0}}},
  {.id = "ilford-fb-grade-3",
   .name = "Ilford MG FB Classic, grade 3",
   .films = BW,
   .change =
     {.contrast = 1.05f,
      .channel_contrast = {1, 1, 1},
      .shadow_hardness = 1.05f,
      .highlight_hardness = 1,
      .paper_black = 2.38f,
      .paper_white = 0,
      .cast = {0, 0, 0},
      .saturation = 1,
      .bands = {{1, 0}, {1, 0}, {1, 0}, {1, 0}, {1, 0}, {1, 0}, {1, 0}, {1, 0}},
      .shadow_tint = {0, 0},
      .highlight_tint = {0, 0},
      .paper_tone = {0, 0}}},
  {.id = "ilford-fb-grade-4",
   .name = "Ilford MG FB Classic, grade 4",
   .films = BW,
   .change =
     {.contrast = 1.3f,
      .channel_contrast = {1, 1, 1},
      .shadow_hardness = 1.2f,
      .highlight_hardness = 1,
      .paper_black = 2.38f,
      .paper_white = 0,
      .cast = {0, 0, 0},
      .saturation = 1,
      .bands = {{1, 0}, {1, 0}, {1, 0}, {1, 0}, {1, 0}, {1, 0}, {1, 0}, {1, 0}},
      .shadow_tint = {0, 0},
      .highlight_tint = {0, 0},
      .paper_tone = {0, 0}}},
  {.id = "ilford-fb-warmtone",
   .name = "Ilford MG FB Warmtone",
   .films = BW,
   .change =
     {.contrast = 1,
      .channel_contrast = {1, 1, 1},
      .shadow_hardness = 1,
      .highlight_hardness = 0.95f,
      .paper_black = 2.23f,
      .paper_white = 0,
      .cast = {0, 0, 0},
      .saturation = 1,
      .bands = {{1, 0}, {1, 0}, {1, 0}, {1, 0}, {1, 0}, {1, 0}, {1, 0}, {1, 0}},
      .shadow_tint = {0, 0},
      .highlight_tint = {0, 0},
      .paper_tone = {70, 0.035f}}},
  {.id = "ilford-fb-selenium",
   .name = "Ilford MG FB, selenium-toned",
   .films = BW,
   .change =
     {.contrast = 1.1f,
      .channel_contrast = {1, 1, 1},
      .shadow_hardness = 1.15f,
      .highlight_hardness = 1,
      .paper_black = 2.6f,
      .paper_white = 0,
      .cast = {0, 0, 0},
      .saturation = 1,
      .bands = {{1, 0}, {1, 0}, {1, 0}, {1, 0}, {1, 0}, {1, 0}, {1, 0}, {1, 0}},
      .shadow_tint = {0, 0},
      .highlight_tint = {0, 0},
      .paper_tone = {320, 0.022f}}},
  {.id = "adox-mcc-110",
   .name = "Adox MCC 110",
   .films = BW,
   .change =
     {.contrast = 1.08f,
      .channel_contrast = {1, 1, 1},
      .shadow_hardness = 1.25f,
      .highlight_hardness = 1,
      .paper_black = 2.6f,
      .paper_white = 0,
      .cast = {0, 0, 0},
      .saturation = 1,
      .bands = {{1, 0}, {1, 0}, {1, 0}, {1, 0}, {1, 0}, {1, 0}, {1, 0}, {1, 0}},
      .shadow_tint = {0, 0},
      .highlight_tint = {0, 0},
      .paper_tone = {60, 0.012f}}},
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
  if((paper->films & FT_PAPER_PRINTS(emulsion->mode)) == 0) {
    return ft_fail(error, "%s prints %s; %s is %s", paper->name,
                   name_films(paper->films), emulsion->id,
                   name_film(emulsion->mode));
  }
  return 0;
}

/* two tints added as OKLab a, b vectors */
static ft_finish_tint add_tints(ft_finish_tint first, ft_finish_tint second) {
  double first_radians = first.hue_degrees * PI / 180;
  double second_radians = second.hue_degrees * PI / 180;
  double a =
    first.amount * cos(first_radians) + second.amount * cos(second_radians);
  double b =
    first.amount * sin(first_radians) + second.amount * sin(second_radians);
  ft_finish_tint sum = {0, 0};
  /* sqrt rather than hypot: the browser build's libm (test/purity.sh) */
  double amount = sqrt(a * a + b * b);
  if(amount == 0) return sum;
  double degrees = atan2(b, a) * 180 / PI;
  if(degrees < 0) degrees += 360;
  sum.hue_degrees = (float)degrees;
  sum.amount = (float)amount;
  return sum;
}

void ft_change_finish(const ft_finish_parameters* stock,
                      const ft_finish_parameters* change,
                      ft_finish_parameters* out) {
  ft_finish_parameters result = *stock;
  result.contrast = stock->contrast * change->contrast;
  for(uint32_t channel = 0; channel < 3; channel++) {
    result.channel_contrast[channel] =
      stock->channel_contrast[channel] * change->channel_contrast[channel];
    result.cast[channel] = stock->cast[channel] + change->cast[channel];
  }
  result.shadow_hardness = stock->shadow_hardness * change->shadow_hardness;
  result.highlight_hardness =
    stock->highlight_hardness * change->highlight_hardness;
  if(change->paper_black > 0) result.paper_black = change->paper_black;
  result.saturation = stock->saturation * change->saturation;
  for(uint32_t band = 0; band < FT_FINISH_BANDS; band++) {
    result.bands[band].chroma =
      stock->bands[band].chroma * change->bands[band].chroma;
    result.bands[band].hue_degrees =
      stock->bands[band].hue_degrees + change->bands[band].hue_degrees;
  }
  result.shadow_tint = add_tints(stock->shadow_tint, change->shadow_tint);
  result.highlight_tint =
    add_tints(stock->highlight_tint, change->highlight_tint);
  if(change->paper_tone.amount != 0) result.paper_tone = change->paper_tone;
  *out = result;
}

int32_t ft_get_paper_emulsion(const ft_emulsion* emulsion,
                              const ft_paper* paper, ft_emulsion* out,
                              ft_finish_parameters* finish, ft_err* error) {
  *out = *emulsion;
  if(paper == NULL) return 0;
  if(ft_check_paper(paper, emulsion, error) != 0) return -1;
  const ft_finish_parameters* stock = emulsion->print_parameters;
  if(stock == NULL) stock = &ft_finish_neutral;
  ft_change_finish(stock, &paper->change, finish);
  out->print_parameters = finish;
  out->paper = paper->id;
  return 0;
}
