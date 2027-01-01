/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qx_print.h"

#include <stdlib.h>
#include <string.h>

#include "ft_emulsion.h"
#include "ft_paper.h"
#include "ft_resize.h"

#define RGBA_BYTES_PER_PIXEL 4
#define RGB_SAMPLES_PER_PIXEL 3
#define OPAQUE_ALPHA 255
#define NR_STRENGTH_MOST 16

static int32_t fail_without_a_print(ft_err* error_or_null) {
  return ft_fail(error_or_null, "no strip.print");
}

static int32_t append_text(qx_out* reply, const char* text,
                           ft_err* error_or_null) {
  return qx_out_append_bytes(reply, text, strlen(text), error_or_null);
}

void qx_print_free(qx_print* print) {
  ft_free_output(print->srgb_or_null);
  print->srgb_or_null = NULL;
}

int32_t qx_print_load(qx_print* print, const char* text, size_t length,
                      ft_err* error_or_null) {
  static ft_print_file parsed;
  if(ft_parse_print_file(text, length, &parsed, error_or_null)) return -1;
  print->file = parsed;
  print->has_file = true;
  return 0;
}

int32_t qx_print_new(qx_print* print, const char* emulsion_id,
                     ft_err* error_or_null) {
  if(ft_find_emulsion(emulsion_id) == NULL)
    return ft_fail(error_or_null, "not an emulsion");
  ft_init_print_file(&print->file, emulsion_id);
  print->has_file = true;
  return 0;
}

static void keep_start_paper_if_it_prints(ft_print_file* file,
                                          const char* paper_id) {
  if(ft_set_print_paper(file, paper_id, NULL))
    ft_set_print_paper(file, "", NULL);
}

static void keep_frame_paper_if_it_prints(ft_print_file* file, int32_t frame,
                                          const char* paper_id) {
  if(ft_set_print_frame_paper(file, frame, paper_id, NULL))
    ft_set_print_frame_paper(file, frame, "", NULL);
}

int32_t qx_print_change_emulsion(qx_print* print, const char* emulsion_id,
                                 qx_out* reply, ft_err* error_or_null) {
  static ft_print_file changed;
  const ft_emulsion* emulsion = ft_find_emulsion(emulsion_id);
  int32_t dropped = 0;
  if(print->has_file == false) return fail_without_a_print(error_or_null);
  if(emulsion == NULL) return ft_fail(error_or_null, "not an emulsion");
  ft_init_print_file(&changed, emulsion->id);
  keep_start_paper_if_it_prints(&changed, print->file.paper_id_or_empty);
  for(uint32_t i = 0; i < print->file.frame_count; i++) {
    const ft_print_file_frame* frame = &print->file.frames[i];
    if(ft_check_print_clicks(emulsion, frame->clicks, NULL) ||
       ft_set_print_clicks(&changed, frame->frame_number, frame->clicks, NULL))
      dropped++;
    ft_set_print_tone(&changed, frame->frame_number, frame->tone, NULL);
    ft_set_print_rotation(&changed, frame->frame_number,
                          frame->clockwise_rotation_degrees, NULL);
    ft_set_print_name(&changed, frame->frame_number, frame->file_name_or_empty,
                      NULL);
    keep_frame_paper_if_it_prints(
      &changed, frame->frame_number,
      ft_get_print_frame_paper(&print->file, frame->frame_number));
  }
  print->file = changed;
  qx_out_clear(reply);
  return append_text(reply, emulsion->id, error_or_null) ? -1 : dropped;
}

int32_t qx_print_set_paper(qx_print* print, const char* paper_id, qx_out* reply,
                           ft_err* error_or_null) {
  if(print->has_file == false) return fail_without_a_print(error_or_null);
  if(ft_set_print_paper(&print->file, paper_id, error_or_null)) return -1;
  qx_out_clear(reply);
  return append_text(reply, print->file.paper_id_or_empty, error_or_null);
}

int32_t qx_print_set_frame_paper(qx_print* print, int32_t frame,
                                 const char* paper_id, ft_err* error_or_null) {
  if(print->has_file == false) return fail_without_a_print(error_or_null);
  return ft_set_print_frame_paper(&print->file, frame, paper_id, error_or_null);
}

const char* qx_print_paper_of_or_null(const qx_print* print, int32_t frame,
                                      ft_err* error_or_null) {
  if(print->has_file == false) {
    fail_without_a_print(error_or_null);
    return NULL;
  }
  return ft_get_print_frame_paper(&print->file, frame);
}

int32_t qx_print_film_json(const qx_print* print, qx_out* reply,
                           ft_err* error_or_null) {
  if(print->has_file == false) return fail_without_a_print(error_or_null);
  qx_out_clear(reply);
  if(append_text(reply, "{\"emulsion\":", error_or_null) ||
     qx_out_append_json_string(reply, print->file.emulsion, error_or_null) ||
     append_text(reply, ",\"paper\":", error_or_null) ||
     qx_out_append_json_string(reply, print->file.paper_id_or_empty,
                               error_or_null) ||
     append_text(reply, "}", error_or_null))
    return -1;
  return 0;
}

int32_t qx_print_clicks_of(const qx_print* print, int32_t frame,
                           ft_cmyd* clicks, ft_err* error_or_null) {
  if(print->has_file == false) return fail_without_a_print(error_or_null);
  *clicks = ft_get_print_clicks(&print->file, frame);
  return 0;
}

int32_t qx_print_set_clicks(qx_print* print, int32_t frame, ft_cmyd clicks,
                            ft_err* error_or_null) {
  if(print->has_file == false) return fail_without_a_print(error_or_null);
  if(ft_check_print_clicks(ft_find_emulsion(print->file.emulsion), clicks,
                           error_or_null) ||
     ft_set_print_clicks(&print->file, frame, clicks, error_or_null))
    return -1;
  return 0;
}

int32_t qx_print_tone_of(const qx_print* print, int32_t frame, ft_tone* tone,
                         ft_err* error_or_null) {
  if(print->has_file == false) return fail_without_a_print(error_or_null);
  *tone = ft_get_print_tone(&print->file, frame);
  return 0;
}

int32_t qx_print_set_tone(qx_print* print, int32_t frame, ft_tone tone,
                          ft_err* error_or_null) {
  if(print->has_file == false) return fail_without_a_print(error_or_null);
  return ft_set_print_tone(&print->file, frame, tone, error_or_null);
}

int32_t qx_print_set_rotation(qx_print* print, int32_t frame,
                              int32_t clockwise_degrees,
                              ft_err* error_or_null) {
  if(print->has_file == false) return fail_without_a_print(error_or_null);
  return ft_set_print_rotation(&print->file, frame, clockwise_degrees,
                               error_or_null);
}

int32_t qx_print_rotation_of(const qx_print* print, int32_t frame,
                             ft_err* error_or_null) {
  if(print->has_file == false) return fail_without_a_print(error_or_null);
  return ft_get_print_clockwise_degrees(&print->file, frame);
}

int32_t qx_print_set_name(qx_print* print, int32_t frame, const char* name,
                          ft_err* error_or_null) {
  if(print->has_file == false) return fail_without_a_print(error_or_null);
  return ft_set_print_name(&print->file, frame, name, error_or_null);
}

int32_t qx_print_text(const qx_print* print, qx_out* reply,
                      ft_err* error_or_null) {
  size_t length;
  if(print->has_file == false) return fail_without_a_print(error_or_null);
  length = ft_format_print_file(&print->file, NULL, 0);
  qx_out_clear(reply);
  if(qx_out_reserve_more(reply, length, NULL))
    return ft_fail(error_or_null, "out of memory");
  ft_format_print_file(&print->file, (char*)reply->bytes, length + 1);
  qx_out_set_length(reply, length);
  return 0;
}

int32_t qx_print_state_json(const qx_print* print, qx_out* reply,
                            ft_err* error_or_null) {
  int32_t status;
  if(print->has_file == false) return fail_without_a_print(error_or_null);
  qx_out_clear(reply);
  status = append_text(reply, "[", error_or_null);
  for(uint32_t index = 0; status == 0 && index < print->file.frame_count;
      index++) {
    const ft_print_file_frame* frame = &print->file.frames[index];
    status = qx_out_append_format(
      reply, error_or_null,
      "%s{\"n\":%d,\"cmyd\":[%d,%d,%d,%d],\"tone\":[%d,%d,%d,%d],\"rot\":%d,"
      "\"name\":",
      index ? "," : "", (int)frame->frame_number, (int)frame->clicks.cyan,
      (int)frame->clicks.magenta, (int)frame->clicks.yellow,
      (int)frame->clicks.density, (int)frame->tone.blacks,
      (int)frame->tone.shadows, (int)frame->tone.highlights,
      (int)frame->tone.whites, (int)frame->clockwise_rotation_degrees);
    if(status == 0)
      status = qx_out_append_json_string(reply, frame->file_name_or_empty,
                                         error_or_null);
    if(status == 0) status = append_text(reply, ",\"paper\":", error_or_null);
    if(status == 0)
      status = qx_out_append_json_string(
        reply, ft_get_print_frame_paper(&print->file, frame->frame_number),
        error_or_null);
    if(status == 0) status = append_text(reply, "}", error_or_null);
  }
  if(status == 0) status = append_text(reply, "]", error_or_null);
  return status ? -1 : (int32_t)print->file.frame_count;
}

int32_t qx_print_from_scan_record(qx_print* print,
                                  const qx_scan_record_print* record,
                                  ft_err* error_or_null) {
  if(qx_print_new(print, record->stock, error_or_null)) return -1;
  if(record->paper_or_null_for_stock_print != NULL &&
     ft_set_print_paper(&print->file, record->paper_or_null_for_stock_print,
                        error_or_null))
    return -1;
  for(size_t i = 0; i < record->frame_count; i++) {
    const qx_scan_record_print_frame* frame = &record->frames[i];
    if(frame->has_clicks) {
      ft_cmyd clicks = {frame->cmyd_clicks[0], frame->cmyd_clicks[1],
                        frame->cmyd_clicks[2], frame->cmyd_clicks[3]};
      if(qx_print_set_clicks(print, frame->frame_number, clicks, error_or_null))
        return -1;
    }
    ft_tone tone = {frame->tone[0], frame->tone[1], frame->tone[2],
                    frame->tone[3]};
    if(ft_is_tone_zero(tone) == false &&
       qx_print_set_tone(print, frame->frame_number, tone, error_or_null))
      return -1;
    if(frame->has_rotate &&
       qx_print_set_rotation(print, frame->frame_number, frame->rotate_degrees,
                             error_or_null))
      return -1;
    if(frame->name != NULL && qx_print_set_name(print, frame->frame_number,
                                                frame->name, error_or_null))
      return -1;
    if(frame->paper_or_null_when_missing != NULL &&
       qx_print_set_frame_paper(print, frame->frame_number,
                                frame->paper_or_null_when_missing,
                                error_or_null))
      return -1;
  }
  return 0;
}

static bool is_a_detail_strength(double strength) {
  return strength >= 0 && strength <= NR_STRENGTH_MOST;
}

static void forget_the_oldest_detail(qx_print* print) {
  memmove(print->frame_details, print->frame_details + 1,
          (FT_MAX_FRAMES_PER_STRIP - 1) * sizeof print->frame_details[0]);
  print->frame_detail_count--;
}

int32_t qx_print_set_detail(qx_print* print, int32_t frame,
                            double nr_sensor_sigmas,
                            double nr_chroma_times_sensor,
                            ft_err* error_or_null) {
  ft_look_detail detail = ft_default_look_detail;
  int32_t i;
  if(is_a_detail_strength(nr_sensor_sigmas) == false ||
     is_a_detail_strength(nr_chroma_times_sensor) == false)
    return ft_fail(error_or_null, "detail: a strength from 0 to 16");
  detail.nr_sensor_sigmas = nr_sensor_sigmas;
  detail.nr_chroma_times_sensor = nr_chroma_times_sensor;
  for(i = 0;
      i < print->frame_detail_count && print->frame_details[i].frame != frame;
      i++);
  if(i == print->frame_detail_count) {
    if(print->frame_detail_count == FT_MAX_FRAMES_PER_STRIP)
      forget_the_oldest_detail(print);
    i = print->frame_detail_count++;
  }
  print->frame_details[i].frame = frame;
  print->frame_details[i].detail = detail;
  return 0;
}

static ft_look_detail detail_of_frame_or_share_default(const qx_print* print,
                                                       int32_t frame) {
  for(int32_t i = 0; i < print->frame_detail_count; i++)
    if(print->frame_details[i].frame == frame)
      return print->frame_details[i].detail;
  return ft_default_look_detail;
}

const ft_emulsion* qx_print_stock_or_null(const qx_print* print) {
  return ft_find_emulsion(print->file.emulsion);
}

int32_t qx_print_clockwise_degrees(const qx_print* print, int32_t frame) {
  if(frame == QX_PRINT_WHOLE_WINDOW_FRAME || print->has_file == false) return 0;
  return ft_get_print_clockwise_degrees(&print->file, frame);
}

static const ft_emulsion* choose_stock_on_paper(qx_print* print, int32_t frame,
                                                ft_err* error_or_null) {
  const ft_emulsion* stock;
  const ft_paper* paper = NULL;
  const char* paper_id;
  if(print->has_file == false) {
    fail_without_a_print(error_or_null);
    return NULL;
  }
  stock = ft_find_emulsion(print->file.emulsion);
  if(stock == NULL) {
    ft_fail(error_or_null, "not an emulsion");
    return NULL;
  }
  paper_id = ft_get_print_frame_paper(&print->file, frame);
  if(paper_id[0] && (paper = ft_find_paper(paper_id)) == NULL) {
    ft_fail(error_or_null, "not a paper");
    return NULL;
  }
  if(ft_get_paper_emulsion(stock, paper, &print->stock_on_paper,
                           &print->paper_finish, error_or_null))
    return NULL;
  return &print->stock_on_paper;
}

int32_t qx_print_make_frame_print(qx_print* print, int32_t frame,
                                  qx_frame_print* frame_print,
                                  ft_err* error_or_null) {
  const ft_emulsion* emulsion =
    choose_stock_on_paper(print, frame, error_or_null);
  if(emulsion == NULL) return -1;
  qx_frame_print_init(frame_print, emulsion,
                      emulsion->print_parameters == &print->paper_finish
                        ? &print->paper_finish
                        : NULL,
                      ft_get_print_clicks(&print->file, frame),
                      ft_get_print_tone(&print->file, frame),
                      qx_print_clockwise_degrees(print, frame),
                      detail_of_frame_or_share_default(print, frame));
  return 0;
}

int32_t qx_print_make_whole_strip_print(qx_print* print,
                                        int32_t frame_whose_paper,
                                        qx_frame_print* frame_print,
                                        ft_err* error_or_null) {
  static const ft_cmyd no_clicks;
  static const ft_tone no_tone;
  if(qx_print_make_frame_print(print, frame_whose_paper, frame_print,
                               error_or_null))
    return -1;
  frame_print->detail =
    detail_of_frame_or_share_default(print, QX_PRINT_WHOLE_WINDOW_FRAME);
  frame_print->clicks = no_clicks;
  frame_print->tone = no_tone;
  frame_print->clockwise_degrees = 0;
  return 0;
}

const ft_output* qx_print_srgb_or_null(qx_print* print, ft_err* error_or_null) {
  if(print->srgb_or_null) return print->srgb_or_null;
  print->srgb_or_null = ft_new_output();
  if(print->srgb_or_null == NULL) {
    ft_fail(error_or_null, "out of memory");
    return NULL;
  }
  if(ft_compile_output(FT_SPACE_SRGB, FT_GAMUT_SOFT, print->srgb_or_null,
                       error_or_null)) {
    qx_print_free(print);
    return NULL;
  }
  return print->srgb_or_null;
}

static bool film_and_emulsion_disagree(const ft_job* job,
                                       const ft_emulsion* emulsion) {
  return (job->film == FT_FILM_SLIDE) != (emulsion->mode == FT_RENDER_SLIDE);
}

int32_t qx_print_measure_balance(const ft_job* job_or_null,
                                 const ft_emulsion* emulsion,
                                 const ft_image* proxy, ft_print_roll* roll,
                                 ft_print_frame* balance_frame,
                                 ft_err* error_or_null) {
  const ft_image* one[1] = {proxy};
  float base[3];
  if(job_or_null && film_and_emulsion_disagree(job_or_null, emulsion))
    return ft_fail(error_or_null,
                   job_or_null->film == FT_FILM_SLIDE
                     ? "the strip is slide film; the emulsion prints negatives"
                     : "the strip is negative film; the emulsion prints "
                       "slides");
  if(ft_choose_print_base(
       job_or_null ? job_or_null->base_or_slide_black_density : NULL,
       job_or_null ? job_or_null->has_film_base : 0, one, 1, emulsion->mode,
       base, NULL, error_or_null) ||
     ft_measure_frame_balance(emulsion, base, proxy, roll, balance_frame,
                              error_or_null))
    return -1;
  return 0;
}

int32_t qx_print_shrink_to_long_edge(const ft_image* source, int32_t long_edge,
                                     ft_image* shrunk, ft_err* error_or_null) {
  uint32_t width, height;
  uint32_t longest =
    source->width > source->height ? source->width : source->height;
  double scale = (double)long_edge / longest;
  void* scratch;
  ft_init_image(shrunk);
  ft_get_resized_size(source->width, source->height, scale > 1 ? 1 : scale,
                      &width, &height);
  scratch = malloc(
    ft_get_resize_scratch_bytes(source->width, source->height, width, height));
  if(scratch == NULL) return ft_fail(error_or_null, "out of memory");
  if(ft_allocate_image(shrunk, width, height, error_or_null) ||
     ft_resize(source->pixels, source->width, source->height, shrunk->pixels,
               width, height, scratch, error_or_null)) {
    free(scratch);
    ft_free_image(shrunk);
    return -1;
  }
  free(scratch);
  return 0;
}

static void spread_rgb_at_row_end_to_rgba(uint8_t* row_rgba, size_t width) {
  for(size_t i = 0; i < width; i++) {
    const uint8_t* rgb = row_rgba + width + i * RGB_SAMPLES_PER_PIXEL;
    uint8_t red = rgb[0], green = rgb[1], blue = rgb[2];
    row_rgba[i * RGBA_BYTES_PER_PIXEL] = red;
    row_rgba[i * RGBA_BYTES_PER_PIXEL + 1] = green;
    row_rgba[i * RGBA_BYTES_PER_PIXEL + 2] = blue;
    row_rgba[i * RGBA_BYTES_PER_PIXEL + 3] = OPAQUE_ALPHA;
  }
}

static float* print_transmittance(const qx_frame_print* frame_print,
                                  const ft_emulsion* emulsion,
                                  const ft_image* transmittance,
                                  ft_err* error_or_null) {
  ft_print_render* render;
  ft_print_auto automatic;
  ft_recipe recipe;
  size_t pixel_count = (size_t)transmittance->width * transmittance->height;
  float* printed;
  if(ft_make_print_recipe(emulsion, &frame_print->balance_roll,
                          &frame_print->balance_frame, frame_print->clicks,
                          &recipe, &automatic, NULL, error_or_null))
    return NULL;
  render = ft_new_print_render();
  if(render == NULL) {
    ft_fail(error_or_null, "out of memory");
    return NULL;
  }
  if(ft_compile_print(emulsion, &recipe, frame_print->tone, render,
                      error_or_null)) {
    ft_free_print_render(render);
    return NULL;
  }
  printed = malloc(pixel_count * RGB_SAMPLES_PER_PIXEL * sizeof *printed);
  if(printed == NULL) {
    ft_free_print_render(render);
    ft_fail(error_or_null, "out of memory");
    return NULL;
  }
  ft_apply_print(render, transmittance->pixels, printed, pixel_count);
  ft_free_print_render(render);
  return printed;
}

int32_t qx_print_rgba(qx_print* print, qx_frame_print* frame_print,
                      const ft_image* transmittance,
                      int32_t clockwise_turn_degrees, qx_out* reply,
                      int32_t* width, int32_t* height, ft_err* error_or_null) {
  const ft_emulsion* emulsion = qx_frame_print_emulsion(frame_print);
  const ft_output* srgb = qx_print_srgb_or_null(print, error_or_null);
  size_t pixel_count = (size_t)transmittance->width * transmittance->height;
  ft_image printed;
  if(srgb == NULL) return -1;
  ft_init_image(&printed);
  printed.width = transmittance->width;
  printed.height = transmittance->height;
  qx_out_clear(reply);
  printed.pixels =
    print_transmittance(frame_print, emulsion, transmittance, error_or_null);
  if(printed.pixels == NULL) return -1;
  if(qx_out_reserve_more(reply, pixel_count * RGBA_BYTES_PER_PIXEL, NULL)) {
    ft_free_image(&printed);
    return ft_fail(error_or_null, "out of memory");
  }
  if(clockwise_turn_degrees) {
    ft_image turned;
    ft_init_image(&turned);
    if(ft_rotate_image(&printed, clockwise_turn_degrees, &turned,
                       error_or_null)) {
      ft_free_image(&printed);
      return -1;
    }
    ft_free_image(&printed);
    printed = turned;
  }
  for(uint32_t y = 0; y < printed.height; y++) {
    float* row =
      printed.pixels + (size_t)y * printed.width * RGB_SAMPLES_PER_PIXEL;
    uint8_t* rgba =
      reply->bytes + (size_t)y * printed.width * RGBA_BYTES_PER_PIXEL;
    uint8_t* rgb_at_row_end = rgba + (size_t)printed.width;
    ft_apply_output(srgb, row, row, (size_t)printed.width);
    ft_quantise_output8(row, rgb_at_row_end, (size_t)printed.width,
                        (size_t)y * printed.width);
    spread_rgb_at_row_end_to_rgba(rgba, (size_t)printed.width);
  }
  *width = (int32_t)printed.width;
  *height = (int32_t)printed.height;
  ft_free_image(&printed);
  qx_out_set_length(reply, pixel_count * RGBA_BYTES_PER_PIXEL);
  return 0;
}
