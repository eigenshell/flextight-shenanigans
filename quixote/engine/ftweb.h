/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FTWEB_H
#define FTWEB_H
#include <stddef.h>

typedef struct ftw ftw;

ftw* ftw_new(void);
void ftw_free(ftw* w);
const char* ftw_error(const ftw* w);
const unsigned char* ftw_out(const ftw* w);
size_t ftw_out_len(const ftw* w);
void ftw_out_release(ftw* w);
const char* ftw_text(const ftw* w);

int ftw_version(ftw* w);

int ftw_emulsions(ftw* w);
int ftw_papers(ftw* w);

int ftw_resolutions(ftw* w, const double* ppi, int n,
                    const char* holder_or_null, size_t holder_bytes);
int ftw_holders(ftw* w);
int ftw_holders_load(ftw* w, const char* holders_json, size_t bytes);

int ftw_lens(ftw* w, const char* focus_txt, size_t focus_txt_bytes);
int ftw_motor_positions_import(ftw* w, const char* motor_positions_file,
                               size_t file_bytes);
int ftw_motor_positions_export(ftw* w, const char* focus_txt,
                               size_t focus_txt_bytes, const char* focusmap,
                               size_t focusmap_bytes, const char* scanner_id,
                               size_t scanner_id_bytes);
int ftw_dmax_load(ftw* w, const char* text, size_t n);
int ftw_dmax_measure(ftw* w, const unsigned char* cal, size_t cal_n,
                     const char* meta, size_t meta_n, const char* taken,
                     size_t taken_n);
int ftw_dmax_fresh(ftw* w, const unsigned char* cal, size_t cal_n,
                   const char* part_head, size_t part_head_n, double preview_px,
                   const char* taken, size_t taken_n, const char* strip);
int ftw_white_check(ftw* w, const unsigned char* cal, size_t cal_n,
                    const char* part_head, size_t part_head_n);

int ftw_job_load(ftw* w, const char* base_job_text, size_t text_bytes);
int ftw_plan_load(ftw* w, const char* planned_job_text, size_t text_bytes);
int ftw_plan(ftw* w, const double* target_pixels_by_frame,
             const int* has_probe_by_frame_or_null, int frame_count);
int ftw_job_text(ftw* w);
int ftw_job_json(ftw* w, const char* preview_txt_or_null,
                 size_t preview_txt_bytes);
int ftw_frame_box(ftw* w, int frame, const double* preview_box_x_y_w_h,
                  const char* preview_txt_or_null, size_t preview_txt_bytes);
int ftw_frames_set(ftw* w, const char* job_text, size_t job_text_bytes);
int ftw_frame_add(ftw* w, const double* preview_box_x_y_w_h,
                  const char* preview_txt_or_null, size_t preview_txt_bytes);
int ftw_frame_split(ftw* w, int frame, double at, const char* preview_txt,
                    size_t n);
int ftw_frame_merge(ftw* w, int frame, const char* preview_txt, size_t n);
int ftw_frames_redetect(ftw* w, const char* old_text, size_t n,
                        const char* preview_txt, size_t m);

int ftw_print_load(ftw* w, const char* text, size_t n);
int ftw_print_new(ftw* w, const char* emulsion);
int ftw_print_emulsion(ftw* w, const char* emulsion);
int ftw_print_paper(ftw* w, const char* paper);
int ftw_print_frame_paper(ftw* w, int frame, const char* paper);
int ftw_print_paper_of(ftw* w, int frame);
int ftw_print_film(ftw* w);
int ftw_print_get(ftw* w, int frame, int* cmyd);
int ftw_print_clicks(ftw* w, int frame, int c, int m, int y, int d);
int ftw_print_get_tone(ftw* w, int frame, int* tone);
int ftw_print_set_tone(ftw* w, int frame, int blacks, int shadows,
                       int highlights, int whites);
int ftw_print_rotate(ftw* w, int frame, int clockwise_degrees);
int ftw_print_rotation(ftw* w, int frame);
int ftw_print_set_name(ftw* w, int frame, const char* name);
int ftw_print_text(ftw* w);
int ftw_print_state(ftw* w);

int ftw_preview_print(ftw* w, int frame, int long_edge_px, int* width_px,
                      int* height_px);
int ftw_preview_px(void);
int ftw_preview_frame(ftw* w, int frame);
int ftw_preview_dust(ftw* w, int frame, const unsigned char* rgb16_rows_or_null,
                     size_t rows_bytes);
int ftw_preview_dusted(ftw* w, int frame);
int ftw_live_begin(ftw* w, const unsigned short* cal, size_t cal_bytes,
                   int pixels_per_line);
int ftw_live_rows(ftw* w, const unsigned short* raw, size_t raw_samples,
                  int pixels_per_line);
int ftw_strip_print(ftw* w, int long_edge_along_px, int* width_across_px,
                    int* height_along_px);
int ftw_preview_dng(ftw* w, const char* description_or_null,
                    size_t description_bytes,
                    const char* exif_date_time_or_null,
                    size_t exif_date_time_bytes);
int ftw_preview_load(ftw* w, const unsigned char* dng, size_t dng_bytes);
int ftw_stream_begin(ftw* w, const unsigned short* cal, size_t cal_bytes,
                     const char* faul_or_null, size_t faul_bytes,
                     const char* preview_txt, size_t preview_txt_bytes,
                     const char* holder_or_null, size_t holder_bytes,
                     int is_slide, int first_frame_number);
int ftw_stream_feed(ftw* w, const unsigned short* raw, size_t raw_bytes);
int ftw_stream_end(ftw* w);
int ftw_stream_windows(ftw* w, const char* job_text, size_t job_text_bytes);
int ftw_jpeg_begin(ftw* w, int frame, const unsigned short* cal,
                   size_t cal_bytes, const char* faul_or_null,
                   size_t faul_bytes, const char* window_txt,
                   size_t window_txt_bytes, int thumb_long_edge_px_or_0);
int ftw_jpeg_lines(ftw* w, int handle, const unsigned short* raw,
                   size_t raw_bytes);
int ftw_jpeg_end(ftw* w, int handle);
int ftw_jpeg_abort(ftw* w, int handle);
int ftw_dng_begin(ftw* w, int frame_or_0_for_the_window,
                  const unsigned short* cal, size_t cal_bytes,
                  const char* faul_or_null, size_t faul_bytes,
                  const char* window_txt, size_t window_txt_bytes,
                  const char* description_or_null, size_t description_bytes,
                  const char* exif_date_time_or_null,
                  size_t exif_date_time_bytes);
int ftw_dng_lines(ftw* w, int handle, const unsigned short* raw,
                  size_t raw_bytes);
int ftw_dng_end(ftw* w, int handle);
int ftw_dng_abort(ftw* w, int handle);

int ftw_dng_head_bytes(void);
int ftw_render_begin(ftw* w, int frame, const unsigned char* head,
                     size_t head_bytes, size_t file_bytes,
                     int thumb_long_edge_px_or_0);
int ftw_render_measure(ftw* w, const unsigned char* dng_rows,
                       size_t rows_bytes);
int ftw_render_rows(ftw* w, const unsigned char* dng_rows, size_t rows_bytes);
int ftw_render_end(ftw* w);
int ftw_render_abort(ftw* w);
int ftw_detail(ftw* w, int frame, double nr_sensor, double nr_chroma);
int ftw_look_begin(ftw* w, int frame, const unsigned char* head,
                   size_t head_bytes, size_t file_bytes, int long_edge_px);
int ftw_look_lone_dng(ftw* w, const unsigned char* head, size_t head_bytes,
                      size_t file_bytes, int long_edge_px);
int ftw_look_rows(ftw* w, int is_cleaned_copy,
                  const unsigned char* dng_rows_or_null, size_t rows_bytes);
int ftw_look_scanned_dng_rows(ftw* w);
int ftw_look_print(ftw* w, int is_cleaned_copy, int long_edge_px, int* width_px,
                   int* height_px);
int ftw_look_print_base(ftw* w, int long_edge_px, int* width_px,
                        int* height_px);
int ftw_look_end(ftw* w);
int ftw_sha256_begin(ftw* w);
int ftw_sha256_update(ftw* w, const unsigned char* bytes, size_t n);
int ftw_sha256_end(ftw* w);

int ftw_single_pass(ftw* w, int is_on);
int ftw_tasks(ftw* w, const char* strip);

int ftw_frame_estimate(ftw* w, const char* planned_job_text, size_t text_bytes,
                       int frame_number, const char* strip);
int ftw_scan_keys(ftw* w, const int* frames, int n, double px,
                  const char* header, size_t header_n);
int ftw_probe_reset(ftw* w);
int ftw_probe_add(ftw* w, double offset, const unsigned short* raw,
                  size_t raw_bytes, const unsigned short* cal, size_t cal_bytes,
                  const char* faul_or_null, size_t faul_bytes,
                  const char* crop_txt, size_t crop_txt_bytes);
int ftw_probe_point(ftw* w, double offset, double sharpness);

int ftw_focus_sweep_begin(ftw* w, const char* focus_txt_or_empty,
                          size_t focus_txt_bytes,
                          const char* connected_scanner_id_or_empty);
int ftw_focus_sweep_preview_begin(ftw* w, const unsigned short* cal,
                                  size_t cal_bytes, const char* faul_or_null,
                                  size_t faul_bytes, const char* preview_txt,
                                  size_t preview_txt_bytes, int slide);
int ftw_focus_sweep_preview_feed(ftw* w, const unsigned short* raw,
                                 size_t raw_bytes);
int ftw_focus_sweep_preview_end(ftw* w);
int ftw_focus_sweep_next(ftw* w);
int ftw_focus_sweep_add(ftw* w, double offset, const unsigned short* raw,
                        size_t raw_bytes, const unsigned short* cal,
                        size_t cal_bytes, const char* faul_or_null,
                        size_t faul_bytes, const char* crop_txt,
                        size_t crop_txt_bytes);

int ftw_probe_judge(ftw* w, double ppi, int bin, double centre, double width,
                    double reference, int lean);
int ftw_region_sharpness(ftw* w, const unsigned short* band_lines_raw,
                         size_t band_lines_bytes, const unsigned short* cal,
                         size_t cal_bytes, const char* faul_or_null,
                         size_t faul_bytes, const char* window_txt,
                         size_t window_txt_bytes, int first_pixel,
                         int pixel_count);
int ftw_focus_strip_load(ftw* w, const char* strip_focus_or_null,
                         size_t strip_focus_bytes);
int ftw_focus_strip_put(ftw* w, int frame, double band_mm, int bucket,
                        double offset, double top);
int ftw_film_shift(ftw* w, int frame, int scan_lines_per_line_given,
                   const unsigned short* first_lines_raw,
                   size_t first_lines_bytes, const unsigned short* cal,
                   size_t cal_bytes, const char* faul_or_null,
                   size_t faul_bytes, const char* window_txt,
                   size_t window_txt_bytes);
int ftw_film_shift_forget(ftw* w);

int ftw_focusmap_load(ftw* w, const char* focusmap_txt_or_null,
                      size_t focusmap_txt_bytes);
int ftw_focusmap_unknown(ftw* w);
int ftw_focusmap_use(ftw* w, const char* holder);
int ftw_focusmap_peak(ftw* w, int bucket, double offset, int crops, double miss,
                      double width, double top, int date_yyyymmdd);
int ftw_focusmap_found(ftw* w, const char* task, size_t task_n, int date);

int ftw_edge_begin(ftw* w, int bucket, const unsigned short* cal,
                   size_t cal_bytes, const char* window_txt,
                   size_t window_txt_bytes, double first_line_along_mm,
                   const char* preview_txt_or_null, size_t preview_txt_bytes);
int ftw_edge_lines(ftw* w, const unsigned short* raw, size_t raw_bytes);
int ftw_edge_end(ftw* w);
int ftw_edge_join(ftw* w, int is_new_strip);
int ftw_edge_join_strip(ftw* w, const char* strip, size_t strip_n);

int ftw_focus_calibration(ftw* w, double ppi, int bin);

void* ftw_alloc(size_t n);
void ftw_release(void* p);

int ftw_decode_table(ftw* w, const char* encoding);
int ftw_dark_offsets(ftw* w, const unsigned char* cal, size_t cal_bytes,
                     int samples_per_line);

int ftw_dark_collect(ftw* w, const unsigned short* cal, size_t cal_bytes,
                     const char* part_head, size_t part_head_bytes,
                     const char* faul_or_null, size_t faul_bytes, int boot,
                     int task);
int ftw_dark_fold(ftw* w, const unsigned char* history_or_null,
                  size_t history_bytes, const char* faulty_txt,
                  size_t faulty_txt_bytes, const char* scanner_id_or_empty);
int ftw_dark_forget(ftw* w, int count);
int ftw_faulty_state(ftw* w, const unsigned char* history_or_null,
                     size_t history_bytes, const char* faulty_txt,
                     size_t faulty_txt_bytes, const char* scanner_id_or_empty);
int ftw_faulty_change(ftw* w, const char* faulty_txt, size_t faulty_txt_bytes,
                      const char* scanner_id_or_empty, int action,
                      int ccd_pixel, int channel_bits);

int ftw_microcode_check(ftw* w, const unsigned char* image, size_t n);

int ftw_scan_state(ftw* w, const char* text, size_t n);
int ftw_scan_check(ftw* w, const char* text, size_t n);

int ftw_job_is_structural(ftw* w, const char* text, size_t n);
int ftw_job_changed(ftw* w, const char* was, size_t was_n, const char* now,
                    size_t now_n);
int ftw_job_with_probes(ftw* w, const char* text, size_t n, const int* probes,
                        int count, int default_probe);

int ftw_dust_open(ftw* w, const unsigned char* dust_bin, size_t n);
int ftw_dust_begin(ftw* w, int columns, int rows, double ppi,
                   int is_check_before_the_gpu_opens);
int ftw_dust_rows(ftw* w, int handle, const unsigned char* rgb16_rows,
                  size_t n);
int ftw_dust_end(ftw* w, int handle);
int ftw_orient_open(ftw* w, const unsigned char* orient_bin, size_t n);
int ftw_orient_open_stand_in(ftw* w, const unsigned char* orient_bin, size_t n);
int ftw_orient_preview(ftw* w, const int* frames, int count);

int ftw_keymaps(ftw* w);

int ftw_library_state(ftw* w, const char* text, size_t n);
int ftw_library_new(ftw* w);

int ftw_view(ftw* w, const double* numbers, int count);

int ftw_dng_text(ftw* w, const char* words, size_t n, const int* clock,
                 int count);
int ftw_day(ftw* w, const int* clock, int count);
int ftw_edge_said(ftw* w, const char* what, size_t what_n, const char* result,
                  size_t n);
int ftw_calibration_said(ftw* w, const char* result, size_t n, int is_edge);
int ftw_redetect_said(ftw* w, const char* result, size_t n);
int ftw_focusmap_boot(ftw* w, const char* text, size_t n, const char* status,
                      size_t status_n);
int ftw_holder_decide_end(ftw* w, const char* choice, size_t choice_n,
                          const char* end, size_t n);

int ftw_microcode_status(ftw* w, const char* status, size_t n);
int ftw_microcode_sent(ftw* w, int http_status, const char* answer, size_t n);
int ftw_microcode_picked(ftw* w, const unsigned char* image, size_t n,
                         const char* name);
int ftw_spool_ends_whole(ftw* w, const unsigned char* tail, size_t n);
int ftw_text_fields(ftw* w);
const char* ftw_fields(const ftw* w);

int ftw_library_view_words(ftw* w, const char* text, size_t n);
int ftw_library_view_look(ftw* w, const char* text, size_t n);
int ftw_library_view_tiles(ftw* w, const char* text, size_t n);
int ftw_library_view_cover(ftw* w, const char* text, size_t n);
int ftw_library_view_frame(ftw* w, const char* text, size_t n);
int ftw_library_view_editor(ftw* w, const char* text, size_t n);
int ftw_library_view_fit(ftw* w, const char* text, size_t n);
int ftw_library_view_canvas(ftw* w, const char* text, size_t n);
int ftw_library_view_merge(ftw* w, const char* text, size_t n);
int ftw_library_view_name(ftw* w, const char* text, size_t n);

int ftw_plan_frames(ftw* w, const char* text, size_t n);
int ftw_plan_dofs(ftw* w, const char* preview_txt, size_t n);
int ftw_plan_task(ftw* w, const char* text, size_t n);
int ftw_probe_band(ftw* w, double ppi, double bin, double window_x,
                   double window_y, double crop_x, double crop_y, double crop_w,
                   double crop_h);
int ftw_probe_replay(ftw* w, const char* text, size_t n);
int ftw_probe_check(ftw* w, double band_score, const char* found,
                    size_t found_n);
int ftw_probe_step(ftw* w, const char* text, size_t n);
int ftw_probe_answer(ftw* w, double ppi, double bin, double centre,
                     double width, double reference, int lean, double dof,
                     const char* what, size_t what_n);
int ftw_frame_names(ftw* w, const char* prefix, size_t prefix_bytes,
                    double frame);
int ftw_split_cut(ftw* w, double x, double width, double cut, double tap_frame,
                  double tap_x, double frame);

int ftw_scan_new(ftw* w, const char* args, size_t n);
int ftw_scan_change(ftw* w, const char* frames, size_t frames_n,
                    const char* change, size_t change_n);
int ftw_scan_decode(ftw* w, const char* frames, size_t n);
int ftw_scan_out(ftw* w, const char* args, size_t n);
int ftw_print_from(ftw* w, const char* scan, size_t n);
int ftw_print_open(ftw* w, const char* scan, size_t n);

int ftw_queue(ftw* w, const char* call, size_t call_n, const char* text,
              size_t n);
int ftw_writer(ftw* w, const char* call, size_t call_n, const char* text,
               size_t n);
int ftw_scan_rules(ftw* w, const char* call, size_t call_n, const char* text,
                   size_t n);

int ftw_window(ftw* w, const char* call, size_t call_n, const char* text,
               size_t n);
int ftw_thumb_long_side_px(void);

int ftw_library_rules(ftw* w, const char* call, size_t call_n, const char* text,
                      size_t n);
int ftw_print_rules(ftw* w, const char* call, size_t call_n, const char* text,
                    size_t n);

int ftw_log_read(ftw* w, const unsigned char* bytes, size_t n);
int ftw_log_index(ftw* w, const unsigned char* bytes, size_t n);

#endif
