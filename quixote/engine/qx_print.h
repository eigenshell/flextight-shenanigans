/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_PRINT_H
#define QX_PRINT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ft.h"
#include "ft_frame_print.h"
#include "ft_image.h"
#include "ft_job.h"
#include "ft_output.h"
#include "ft_pm.h"
#include "ft_print.h"
#include "ft_print_file.h"
#include "qx_frame_print.h"
#include "qx_out.h"
#include "qx_scan_record.h"

#define QX_PRINT_WHOLE_WINDOW_FRAME 0
#define QX_PRINT_SMALLEST_LONG_EDGE 16

typedef struct qx_print_frame_detail {
  int32_t frame;
  ft_look_detail detail;
} qx_print_frame_detail;

typedef struct qx_print {
  ft_print_file file;
  bool has_file;
  ft_emulsion stock_on_paper;
  ft_finish_parameters paper_finish;
  qx_print_frame_detail frame_details[FT_MAX_FRAMES_PER_STRIP];
  int32_t frame_detail_count;
  ft_output* srgb_or_null;
} qx_print;

void qx_print_free(qx_print* print);

int32_t qx_print_load(qx_print* print, const char* text, size_t length,
                      ft_err* error_or_null);

int32_t qx_print_new(qx_print* print, const char* emulsion_id,
                     ft_err* error_or_null);

int32_t qx_print_change_emulsion(qx_print* print, const char* emulsion_id,
                                 qx_out* reply, ft_err* error_or_null);

int32_t qx_print_set_paper(qx_print* print, const char* paper_id, qx_out* reply,
                           ft_err* error_or_null);

int32_t qx_print_set_frame_paper(qx_print* print, int32_t frame,
                                 const char* paper_id, ft_err* error_or_null);

const char* qx_print_paper_of_or_null(const qx_print* print, int32_t frame,
                                      ft_err* error_or_null);

int32_t qx_print_film_json(const qx_print* print, qx_out* reply,
                           ft_err* error_or_null);

int32_t qx_print_clicks_of(const qx_print* print, int32_t frame,
                           ft_cmyd* clicks, ft_err* error_or_null);

int32_t qx_print_set_clicks(qx_print* print, int32_t frame, ft_cmyd clicks,
                            ft_err* error_or_null);

int32_t qx_print_tone_of(const qx_print* print, int32_t frame, ft_tone* tone,
                         ft_err* error_or_null);

int32_t qx_print_set_tone(qx_print* print, int32_t frame, ft_tone tone,
                          ft_err* error_or_null);

int32_t qx_print_set_rotation(qx_print* print, int32_t frame,
                              int32_t clockwise_degrees, ft_err* error_or_null);

int32_t qx_print_rotation_of(const qx_print* print, int32_t frame,
                             ft_err* error_or_null);

int32_t qx_print_set_name(qx_print* print, int32_t frame, const char* name,
                          ft_err* error_or_null);

int32_t qx_print_text(const qx_print* print, qx_out* reply,
                      ft_err* error_or_null);

int32_t qx_print_state_json(const qx_print* print, qx_out* reply,
                            ft_err* error_or_null);

int32_t qx_print_from_scan_record(qx_print* print,
                                  const qx_scan_record_print* record,
                                  ft_err* error_or_null);

int32_t qx_print_set_detail(qx_print* print, int32_t frame,
                            double nr_sensor_sigmas,
                            double nr_chroma_times_sensor,
                            ft_err* error_or_null);

const ft_emulsion* qx_print_stock_or_null(const qx_print* print);

int32_t qx_print_clockwise_degrees(const qx_print* print, int32_t frame);

int32_t qx_print_make_frame_print(qx_print* print, int32_t frame,
                                  qx_frame_print* frame_print,
                                  ft_err* error_or_null);

int32_t qx_print_make_whole_strip_print(qx_print* print,
                                        int32_t frame_whose_paper,
                                        qx_frame_print* frame_print,
                                        ft_err* error_or_null);

const ft_output* qx_print_srgb_or_null(qx_print* print, ft_err* error_or_null);

int32_t qx_print_measure_balance(const ft_job* job_or_null,
                                 const ft_emulsion* emulsion,
                                 const ft_image* proxy, ft_print_roll* roll,
                                 ft_print_frame* balance_frame,
                                 ft_err* error_or_null);

int32_t qx_print_shrink_to_long_edge(const ft_image* source, int32_t long_edge,
                                     ft_image* shrunk, ft_err* error_or_null);

int32_t qx_print_rgba(qx_print* print, qx_frame_print* frame_print,
                      const ft_image* transmittance,
                      int32_t clockwise_turn_degrees, qx_out* reply,
                      int32_t* width, int32_t* height, ft_err* error_or_null);

#endif
