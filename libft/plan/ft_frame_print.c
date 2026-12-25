/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ft_frame_print.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ft_emulsion.h"
#include "ft_pm.h"
#include "ft_render_auto.h"
#include "ft_resize.h"
#include "ft_text.h"

#define FLOAT_TEXT_BYTES 32

const ft_look_detail ft_default_look_detail = {.nr_sensor_sigmas = 1,
                                               .nr_chroma_times_sensor = 2,
                                               .nr_grain_sigmas = 0,
                                               .sharpen_amount = 0};

const char* ft_format_shortest_round_trip_float(float value, char* text,
                                                size_t capacity) {
  for(int precision = 6; precision < 9; precision++) {
    snprintf(text, capacity, "%.*g", precision, (double)value);
    if(strtof(text, NULL) == value) return text;
  }
  snprintf(text, capacity, "%.9g", (double)value);
  return text;
}

int32_t ft_make_print_proxy(const ft_image* cut, ft_image* proxy,
                            ft_err* error) {
  uint32_t proxy_width;
  uint32_t proxy_height;
  ft_get_print_proxy_size(cut->width, cut->height, &proxy_width, &proxy_height);
  void* scratch = malloc(ft_get_resize_scratch_bytes(
    cut->width, cut->height, proxy_width, proxy_height));
  if(scratch == NULL) return ft_fail(error, "out of memory");
  if(ft_allocate_image(proxy, proxy_width, proxy_height, error) != 0 ||
     ft_resize(cut->pixels, cut->width, cut->height, proxy->pixels, proxy_width,
               proxy_height, scratch, error) != 0) {
    free(scratch);
    ft_free_image(proxy);
    return -1;
  }
  free(scratch);
  return 0;
}

static void append_triple(ft_text_buffer* buffer, const char* name,
                          const float values[3]) {
  char texts[3][FLOAT_TEXT_BYTES];
  ft_append_format(
    buffer, "%s=%s %s %s\n", name,
    ft_format_shortest_round_trip_float(values[0], texts[0], FLOAT_TEXT_BYTES),
    ft_format_shortest_round_trip_float(values[1], texts[1], FLOAT_TEXT_BYTES),
    ft_format_shortest_round_trip_float(values[2], texts[2], FLOAT_TEXT_BYTES));
}

static void append_float(ft_text_buffer* buffer, const char* name,
                         float value) {
  char text[FLOAT_TEXT_BYTES];
  ft_append_format(
    buffer, "%s=%s\n", name,
    ft_format_shortest_round_trip_float(value, text, FLOAT_TEXT_BYTES));
}

static const char* get_film_word(ft_render_mode mode) {
  switch(mode) {
    case FT_RENDER_BW:
      return "bw";
    case FT_RENDER_SLIDE:
      return "slide";
    case FT_RENDER_NEGATIVE:
      return "neg";
  }
  return "neg";
}

int32_t ft_format_frame_print_text(char* text, size_t capacity,
                                   const ft_emulsion* emulsion,
                                   int32_t frame_number, ft_cmyd clicks,
                                   ft_tone tone, const ft_print_auto* automatic,
                                   const ft_recipe* recipe,
                                   const ft_look_detail* detail) {
  ft_text_buffer buffer = {.text = text, .capacity = capacity, .length = 0};
  ft_append_format(&buffer, "emulsion=%s\n", emulsion->id);
  if(emulsion->paper != NULL)
    ft_append_format(&buffer, "paper=%s\n", emulsion->paper);
  ft_append_format(&buffer, "science=%d\n", FT_EMULSION_REV);
  ft_append_format(&buffer, "chain=%s %s %s %s\n", emulsion->film->name,
                   emulsion->balance->name, emulsion->print->name,
                   emulsion->output->name);
  if(frame_number >= 0)
    ft_append_format(&buffer, "frame=%d\n", (int)frame_number);
  ft_append_format(&buffer, "cmyd=%d %d %d %d\n", (int)clicks.cyan,
                   (int)clicks.magenta, (int)clicks.yellow,
                   (int)clicks.density);
  if(ft_is_tone_zero(tone) == false) {
    ft_append_format(&buffer, "tone=%d %d %d %d\n", (int)tone.blacks,
                     (int)tone.shadows, (int)tone.highlights, (int)tone.whites);
  }
  append_float(&buffer, "auto_exposure", automatic->exposure_stops);
  append_triple(&buffer, "auto_tint", automatic->tint_cc);
  ft_append_format(&buffer, "film=%s\n", get_film_word(recipe->mode));
  append_triple(&buffer, "base", recipe->base_or_slide_black_density);
  append_triple(&buffer, "range", recipe->highlight_above_base_density);
  append_float(&buffer, "exposure", recipe->print_exposure_stops);
  append_triple(&buffer, "tint", recipe->filtration_cc);
  append_float(&buffer, "grade", recipe->paper_grade);
  append_float(&buffer, "paper_black", recipe->paper_black_density);
  append_float(&buffer, "paper_white", recipe->paper_white_density);
  ft_append_format(&buffer,
                   "nr_sensor=%g\nnr_chroma=%g\nnr_grain=%g\nsharpen=%g\n",
                   detail->nr_sensor_sigmas, detail->nr_chroma_times_sensor,
                   detail->nr_grain_sigmas, detail->sharpen_amount);
  ft_append_format(&buffer, "space=srgb\ngamut=soft\n");
  return (int32_t)buffer.length;
}

int32_t ft_measure_frame_balance(const ft_emulsion* emulsion,
                                 const float base[3], const ft_image* proxy,
                                 ft_print_roll* roll, ft_print_frame* frame,
                                 ft_err* error) {
  const ft_image* one[1] = {proxy};
  return ft_measure_print_roll(emulsion, base, one, 1, frame, roll, error);
}

int32_t ft_choose_print_base(const double* known, uint32_t known_count,
                             const ft_image* const* proxies,
                             uint32_t proxy_count, ft_render_mode mode,
                             float base[3], bool* was_estimated,
                             ft_err* error) {
  if(known_count > FT_MAX_FRAMES_PER_STRIP) {
    return ft_fail(error, "print: %u film bases (at most %d)",
                   (unsigned)known_count, FT_MAX_FRAMES_PER_STRIP);
  }
  if(was_estimated != NULL) *was_estimated = known_count == 0;
  if(known_count == 0) {
    return ft_estimate_base_from_frames(proxies, proxy_count, mode, base,
                                        error);
  }
  for(uint32_t channel = 0; channel < 3; channel++) {
    double values[FT_MAX_FRAMES_PER_STRIP];
    for(uint32_t index = 0; index < known_count; index++) {
      values[index] = known[index * 3 + channel];
    }
    base[channel] = (float)ft_sort_and_get_print_median(values, known_count);
  }
  return 0;
}
