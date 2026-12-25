/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdbool.h>
#include <stdlib.h>

#include "ft_emulsion.h"
#include "ft_pm.h"
#include "qx_develop.h"

enum {
  CLASSIC_NEGATIVE,
  FINISH_WITH_COLOUR_STAGE,
  FINISH_WITHOUT_COLOUR_STAGE,
  BLACK_AND_WHITE,
  CLASSIC_NEGATIVE_WITH_TONE,
  BLACK_AND_WHITE_WITH_TONE
};

#define SATURATION_THAT_GIVES_A_FINISH_ITS_COLOUR_STAGE 1.3f

ft_print_render* ref_print_or_null_unless_of_kind(int32_t kind) {
  ft_print_render* print = ft_new_print_render();
  ft_print_tables tables;
  ft_recipe recipe;
  ft_err error;
  int32_t status = -1;
  bool is_black_and_white =
    kind == BLACK_AND_WHITE || kind == BLACK_AND_WHITE_WITH_TONE;
  bool has_tone =
    kind == CLASSIC_NEGATIVE_WITH_TONE || kind == BLACK_AND_WHITE_WITH_TONE;
  bool has_finish =
    kind == FINISH_WITH_COLOUR_STAGE || kind == FINISH_WITHOUT_COLOUR_STAGE;
  bool has_colour_stage =
    kind == FINISH_WITH_COLOUR_STAGE || kind == CLASSIC_NEGATIVE_WITH_TONE;
  const ft_tone tone =
    has_tone ? (ft_tone){60, 80, -70, 40} : (ft_tone){0, 0, 0, 0};
  ft_init_recipe(&recipe,
                 is_black_and_white ? FT_RENDER_BW : FT_RENDER_NEGATIVE);
  if(!print) return NULL;
  if(has_finish == false)
    status = ft_compile_print(
      ft_find_emulsion(is_black_and_white ? "generic-bw" : "generic-neg"),
      &recipe, tone, print, &error);
  if(has_finish) {
    ft_finish_parameters finish = ft_finish_neutral;
    if(kind == FINISH_WITH_COLOUR_STAGE)
      finish.saturation_factor =
        SATURATION_THAT_GIVES_A_FINISH_ITS_COLOUR_STAGE;
    ft_print_module_finish.set_recipe_paper(&finish, &recipe);
    status = ft_print_module_finish.compile(&finish, &recipe, print, &error);
  }
  ft_borrow_print_tables(print, &tables);
  if(status ||
     (has_finish || kind == CLASSIC_NEGATIVE_WITH_TONE) !=
       (tables.is_finish != 0) ||
     has_colour_stage != (tables.has_colour_stage != 0) ||
     is_black_and_white != (tables.is_black_and_white != 0)) {
    ft_free_print_render(print);
    return NULL;
  }
  return print;
}

ft_output* ref_srgb_soft_output(void) {
  ft_output* output = ft_new_output();
  ft_err error;
  if(output &&
     ft_compile_output(FT_SPACE_SRGB, FT_GAMUT_SOFT, output, &error)) {
    ft_free_output(output);
    return NULL;
  }
  return output;
}

qx_develop_frame* ref_frame(const ft_print_render* print,
                            const ft_output* output,
                            const ft_jpeg_block_tables* jpeg_tables,
                            uint32_t width, uint32_t height,
                            uint32_t thumb_width) {
  qx_develop_frame* frame = malloc(sizeof *frame);
  uint32_t* thumb_column_of_column =
    thumb_width ? malloc(width * sizeof(uint32_t)) : NULL;
  if(!frame || (thumb_width && !thumb_column_of_column)) return NULL;
  for(uint32_t column = 0; thumb_width && column < width; column++)
    thumb_column_of_column[column] = column * thumb_width / width;
  frame->print = print;
  frame->output = output;
  frame->jpeg_tables = jpeg_tables;
  frame->width = width;
  frame->height = height;
  frame->thumb_width_or_0_without_thumbnail = thumb_width;
  frame->thumb_column_of_each_frame_column = thumb_column_of_column;
  return frame;
}

void ref_rgb8_band_qx_develop_cpu_feeds_its_dct(
  const qx_develop_frame* frame, const float* rows, uint32_t row_count,
  uint32_t first_row, float* printed_row, uint8_t* bytes) {
  size_t row_values = (size_t)frame->width * 3;
  for(uint32_t y = 0; y < row_count; y++) {
    ft_apply_print(frame->print, rows + y * row_values, printed_row,
                   frame->width);
    ft_apply_output(frame->output, printed_row, printed_row, frame->width);
    ft_quantise_output8(printed_row, bytes + y * row_values, frame->width,
                        (size_t)(first_row + y) * frame->width);
  }
}
