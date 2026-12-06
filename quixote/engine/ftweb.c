/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ftweb.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ft_calib.h"
#include "ft_companding.h"
#include "ft_develop.h"
#include "ft_dmax.h"
#include "ft_dmax_cal.h"
#include "ft_dmax_text.h"
#include "ft_dng.h"
#include "ft_dng_stream.h"
#include "ft_edgeband.h"
#include "ft_emulsion.h"
#include "ft_endian.h"
#include "ft_flatfield.h"
#include "ft_focus.h"
#include "ft_focus_search.h"
#include "ft_focus_text.h"
#include "ft_focusmap.h"
#include "ft_geom.h"
#include "ft_holder.h"
#include "ft_holder_code.h"
#include "ft_icc.h"
#include "ft_job.h"
#include "ft_jpeg.h"
#include "ft_microcode.h"
#include "ft_noise_model.h"
#include "ft_nr_backend.h"
#include "ft_nr_stream.h"
#include "ft_output.h"
#include "ft_paper.h"
#include "ft_plan.h"
#include "ft_pm.h"
#include "ft_preview.h"
#include "ft_print.h"
#include "ft_print_file.h"
#include "ft_resize.h"
#include "ft_sha256.h"
#include "ft_share.h"
#include "ft_share_cut.h"
#include "ft_share_job.h"
#include "ft_share_print.h"
#include "ft_sharpness.h"
#include "ft_stream_detect.h"
#include "ft_version.h"
#include "qx_dust_model.h"
#include "qx_dust_plan.h"
#include "qx_fields.h"
#include "qx_job_text.h"
#include "qx_keymap.h"
#include "qx_library.h"
#include "qx_library_view.h"
#include "qx_out.h"
#include "qx_plan.h"
#include "qx_queue.h"
#include "qx_scan.h"
#include "qx_scan_record.h"
#include "qx_spool.h"
#include "qx_texts.h"
#include "qx_view.h"
#include "qx_words.h"

#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ != __ORDER_LITTLE_ENDIAN__
#error "the page and the .cal take the engine's bytes as little-endian"
#endif

#define SWEEP_CROPS_MAX 16

#define FRAME_MIN_ALONG_MM 3.0
#define FRAME_MIN_ACROSS_MM (FT_FOCUS_BAND_MIN_WIDTH_MM + 1.0)
#define TOUCH_TOLERANCE_MM 1e-6

#define MM_PER_INCH 25.4
#define DNG_SAMPLE_FULL_SCALE 65535.0f
#define DNG_DATE_TIME_BYTES sizeof "YYYY:MM:DD HH:MM:SS"
#define RAW_BYTES_PER_PIXEL 6
#define PLANNER_DEFAULT_PPI 2000
#define PAGE_PLANS_EVERY_FRAME_AT_STRIP_PPI true
#define WHOLE_WINDOW_FRAME 0
#define TAKEN_FRAME_INDEX 0
#define MATCH_MIN_AREA_FRACTION 0.5
#define MIN_CUT_SIDE_PIXELS 8
#define SAME_WINDOW_MM 6e-4

typedef struct {
  long pixels_per_line, first_pixel, bin;
  float *dark_line, *white_line;
  ft_faulty_pixels faulty;
} flat_field;

typedef struct {
  long dng_rows;
  int dng_columns, box_columns, add_dng_rows_to_boxes;
  int* box_column_of;
  int* dng_columns_per_box;
  ft_image image;
  double* row_sums;
  int box_row;
  long dng_rows_summed, dng_rows_in;
} box_average;

typedef struct {
  int frame;
  int rgb_row_offset_lines;
  flat_field flat;
  long first_row, row_count;
  int first_column, column_count;
  long raw_lines_seen;
  long rows_printed;
  float *flat_line, *line_ring, *row;
  unsigned char* row_bytes;
  ft_emulsion emulsion_as_begun;
  ft_finish_parameters finish_as_begun;
  const ft_emulsion* emulsion;
  ft_recipe recipe;
  ft_print_render* print_render;
  ft_jpeg_stream* jpeg_stream;
  char text[FT_SHARE_TEXT_BYTES];
  int thumb_width, thumb_height;
  double* thumb_row_sums;
  long thumb_frame_rows_summed;
  int* frame_columns_per_thumb_column;
  float* thumb_row_average;
  unsigned char* thumb_row_bytes;
  ft_jpeg_stream* thumb_jpeg_stream;
  unsigned char* thumb_file;
  size_t thumb_file_length, thumb_file_capacity;
  int has_noise_profile;
  double noise_profile[6];
  ft_look_detail noise_reduction;
  ft_nr_stream noise_stream;
  void* noise_stream_memory;
  box_average* balance_boxes;
  double render_ppi;
  int render_thumb_long_edge;
} frame_jpeg;

typedef struct balance_key {
  const ft_emulsion* emulsion;
  uint32_t film_base_generation;
} balance_key;

static const balance_key NO_BALANCE = {NULL, 0};

typedef enum look_copy {
  COPY_AS_SCANNED,
  COPY_DUST_REMOVED,
  COPY_COUNT
} look_copy;

typedef struct {
  int frame;
  bool is_a_lone_dng;
  uint16_t dng_orientation;
  long dng_rows_read;
  int dng_columns, look_width, look_height;
  box_average copy[COPY_COUNT];
  box_average balance_boxes;
  balance_key balance_measured_for;
  ft_print_roll balance_roll;
  ft_print_frame balance_frame;
  ft_image resized[COPY_COUNT];
  int resized_long_edge[COPY_COUNT];
} editor_look;

typedef struct {
  int frame;
  ft_flatfield flatfield;
  void* flatfield_core;
  void* flatfield_ring;
  ft_dng_stream dng;
  long first_row, first_column, row_count, column_count;
  long aligned_rows_out, rows_out;
  ft_sha256_state digest_of_bytes_out;
  uint64_t bytes_out;
} frame_dng;

static void dng_free(frame_dng* d);
static void look_free(editor_look* l);

typedef struct {
  int frame;
  ft_image image;
  ft_image dust_removed;
  ft_image noise_reduced;
  ft_look_detail noise_reduced_for;
  ft_image stats_proxy;
  balance_key balance_measured_for;
  ft_print_roll balance_roll;
  ft_print_frame balance_frame;
} preview_frame;

typedef struct strip_focus {
  int frame_number;
  double band_middle_along_mm;
  int32_t scale_bucket;
  int64_t focus_offset_steps;
  double in_focus_score;
} strip_focus;

typedef struct {
  ft_image balance_image;
  uint16_t* dng_samples;
  uint32_t dng_ppi;
} strip_proxy;

typedef enum { NO_STREAM, STREAM_OPEN, STREAM_ENDED } stream_state;

struct ftw {
  ft_lens lens;
  ft_dmax_table measured_dmax;
  ft_job base_job;
  int has_base_job;
  ft_job planned_job;
  int has_planned_job;
  ft_print_file print_file;
  int has_print;
  ft_emulsion paper_emulsion;
  ft_finish_parameters print_finish;
  int preview_frame_count;
  preview_frame preview_frames[FT_MAX_FRAMES_PER_STRIP];
  flat_field live_bar_flat;
  stream_state stream;
  int stream_pixels_per_line;
  int detector_frames_taken;
  ft_axes stream_axes;
  flat_field stream_flat;
  int stream_has_noise_profile;
  double stream_noise_profile[6];
  float* last_two_flat_lines;
  long stream_raw_lines_in;
  float* stream_rows;
  long stream_row_count, stream_row_capacity;
  ft_stream_detector stream_detector;
  int has_grid_frame;
  long strip_balance_rows;
  balance_key strip_balance_measured_for;
  uint32_t film_base_generation;
  ft_print_roll strip_roll;
  ft_print_frame strip_frame;
  strip_proxy proxy;
  int64_t sweep_offsets_ascending[SWEEP_CROPS_MAX];
  double sweep_sharpness[SWEEP_CROPS_MAX];
  int sweep_count;
  ft_focusmap focus_map;
  char focus_map_holder[FT_FOCUSMAP_HOLDER_MAX];
  strip_focus strip_focus_frames[FT_MAX_FRAMES_PER_STRIP];
  int strip_focus_count;
  ft_edge_scan edge_scan;
  int is_edge_scanning;
  char edge_holder[FT_FOCUSMAP_HOLDER_MAX];
  int32_t edge_bucket;
  flat_field edge_flat;
  uint32_t edge_blocks_told;
  ft_axes edge_preview_axes;
  int has_edge_preview_axes;
  frame_jpeg* frame_jpegs[FT_MAX_FRAMES_PER_STRIP];
  ft_output* jpeg_output;
  frame_dng* frame_dngs[FT_MAX_FRAMES_PER_STRIP];
  frame_jpeg* render;
  struct {
    int frame;
    ft_look_detail detail;
  } frame_details[FT_MAX_FRAMES_PER_STRIP];
  int frame_detail_count;
  editor_look* look;
  ft_sha256_state file_digest;
  uint64_t file_digest_bytes;
  int is_digesting;
  qx_out out;
  char* fields_json;
  char text[FT_SHARE_TEXT_BYTES];
  char err[sizeof(((ft_err*)0)->message)];
};

static const char* const* const TYPES = ft_frame_type_words;

static void flat_free(flat_field* f);
static void stream_free(ftw* w);
static void proxy_free(strip_proxy* p);
static void jpeg_free(frame_jpeg* j);
static void box_free(box_average* b);
static int recut_stream_frame(ftw* w, int frame, ft_err* e);
static void replan_with_the_plans_sizes(ftw* w);
static void keep_only_the_base(ft_job* j);
static int recut_edited(ftw* w, int frame, ft_err* e);
static void drop_preview_frame(ftw* w, int frame);
static int refuse_open_preview(ftw* w);
static int has_cal_noise_profile(const unsigned short* cal, size_t lines,
                                 long px, double profile[6]);
static ft_look_detail frame_detail_or_share_default(const ftw* w, int frame);

static int fail(ftw* w, const char* msg) {
  snprintf(w->err, sizeof w->err, "%s", msg);
  return -1;
}

static int fail_e(ftw* w, const ft_err* e) { return fail(w, e->message); }

static int out_room(ftw* w, size_t more) {
  return qx_out_reserve_more(&w->out, more, NULL);
}

#ifdef __GNUC__
__attribute__((format(printf, 2, 3)))
#endif
static int outf(ftw* w, const char* fmt, ...) {
  ft_err error = {""};
  va_list ap;
  int32_t status;
  va_start(ap, fmt);
  status = qx_out_append_vprintf(&w->out, fmt, ap, &error);
  va_end(ap);
  return status == 0 ? 0 : fail_e(w, &error);
}

static int out_copy_little_endian_host_bytes(ftw* w, const void* bytes,
                                             size_t length) {
  ft_err error = {""};
  qx_out_clear(&w->out);
  return qx_out_append_bytes(&w->out, bytes, length, &error) == 0
           ? 0
           : fail_e(w, &error);
}

static const uint16_t* u16_samples_of_little_endian_bytes(
  const unsigned char* bytes) {
  return (const uint16_t*)(const void*)bytes;
}

static size_t count_or_zero(int count) { return count > 0 ? (size_t)count : 0; }

static int out_json_string(ftw* w, const char* s) {
  ft_err error = {""};
  return qx_out_append_json_string(&w->out, s, &error) == 0 ? 0
                                                            : fail_e(w, &error);
}

ftw* ftw_new(void) {
  ftw* w = calloc(1, sizeof *w);
  if(w) w->lens = ft_lens_default;
  return w;
}

static void preview_frame_free(preview_frame* p) {
  ft_free_image(&p->image);
  ft_free_image(&p->dust_removed);
  ft_free_image(&p->noise_reduced);
  ft_free_image(&p->stats_proxy);
}

static void preview_free(ftw* w) {
  int i;
  for(i = 0; i < w->preview_frame_count; i++)
    preview_frame_free(&w->preview_frames[i]);
  w->preview_frame_count = 0;
}

void ftw_free(ftw* w) {
  int i;
  if(!w) return;
  preview_free(w);
  stream_free(w);
  ft_free_edge_scan(&w->edge_scan);
  flat_free(&w->edge_flat);
  flat_free(&w->live_bar_flat);
  for(i = 0; i < FT_MAX_FRAMES_PER_STRIP; i++) jpeg_free(w->frame_jpegs[i]);
  for(i = 0; i < FT_MAX_FRAMES_PER_STRIP; i++) dng_free(w->frame_dngs[i]);
  jpeg_free(w->render);
  look_free(w->look);
  proxy_free(&w->proxy);
  ft_free_output(w->jpeg_output);
  qx_out_free(&w->out);
  free(w->fields_json);
  free(w);
}

const char* ftw_error(const ftw* w) { return w->err; }

const unsigned char* ftw_out(const ftw* w) { return w->out.bytes; }

size_t ftw_out_len(const ftw* w) { return w->out.length; }

const char* ftw_text(const ftw* w) { return w->text; }

void* ftw_alloc(size_t n) { return malloc(n ? n : 1); }

void ftw_release(void* p) { free(p); }

int ftw_version(ftw* w) {
  qx_out_clear(&w->out);
  return outf(w, "%s", FT_VERSION);
}

int ftw_emulsions(ftw* w) {
  static const char* MODE[3] = {"negative", "slide", "bw"};
  const ft_emulsion* em;
  int i, rc;
  qx_out_clear(&w->out);
  rc = outf(w, "[");
  for(i = 0; !rc && (em = ft_get_emulsion_at(i)) != NULL; i++) {
    rc = outf(w, "%s{\"id\":", i ? "," : "");
    rc = rc ? rc : out_json_string(w, em->id);
    rc = rc ? rc : outf(w, ",\"name\":");
    rc = rc ? rc : out_json_string(w, em->display_name);
    rc = rc ? rc
            : outf(w, ",\"mode\":\"%s\",\"papers\":%s}", MODE[em->mode],
                   em->print == &ft_print_module_finish ? "true" : "false");
  }
  return rc ? rc : outf(w, "]");
}

int ftw_papers(ftw* w) {
  static const char* MODE[3] = {"negative", "slide", "bw"};
  const ft_paper* paper;
  int i, mode, rc, first;
  qx_out_clear(&w->out);
  rc = outf(w, "[");
  for(i = 0; !rc && (paper = ft_get_paper_at(i)) != NULL; i++) {
    rc = outf(w, "%s{\"id\":", i ? "," : "");
    rc = rc ? rc : out_json_string(w, paper->id);
    rc = rc ? rc : outf(w, ",\"name\":");
    rc = rc ? rc : out_json_string(w, paper->display_name);
    rc = rc ? rc : outf(w, ",\"modes\":[");
    for(mode = 0, first = 1; !rc && mode < 3; mode++) {
      if(!(paper->film_mode_bits & FT_PAPER_FILM_MODE_BIT(mode))) continue;
      rc = outf(w, "%s\"%s\"", first ? "" : ",", MODE[mode]);
      first = 0;
    }
    rc = rc ? rc : outf(w, "]}");
  }
  return rc ? rc : outf(w, "]");
}

int ftw_resolutions(ftw* w, const double* ppi, int n) {
  const ft_optics_limits optics_limits = {FT_CURVE_TRUSTED_MIN_SCALE_PPI,
                                          FT_SCALE_MAX_PPI, &w->lens,
                                          &w->measured_dmax};
  int i, rc;
  uint32_t bins[6];
  for(i = 0; i < n; i++)
    if(!ft_find_bins_for_ppi(ppi[i], bins)) {
      snprintf(w->err, sizeof w->err, "%g ppi: out of the optics' range",
               ppi[i]);
      return -1;
    }
  qx_out_clear(&w->out);
  rc = outf(w, "[");
  for(i = 0; i < n && !rc; i++) {
    double in = FT_SHARE_FULL_FRAME_LONG_MM / 25.4,
           mp = ppi[i] *
                in *
                ppi[i] *
                in *
                24.0 /
                FT_SHARE_FULL_FRAME_LONG_MM /
                1e6;
    double dmax;
    const ft_dmax_measure* source = NULL;
    rc =
      outf(w, "%s{\"ppi\":%g,\"mp\":%.1f,\"px\":%.0f,\"dmax\":", i ? "," : "",
           ppi[i], mp, ppi[i] * in);
    if(rc) break;
    if(ft_estimate_dmax(&optics_limits, ppi[i], &dmax, &source) == false) {
      rc = outf(w, "null}");
      continue;
    }
    rc = outf(w, "%.1f,\"dmax_scale\":%g,\"dmax_taken\":", dmax,
              source->optical_scale_ppi);
    rc = rc ? rc : out_json_string(w, source->taken_text_or_empty);
    rc = rc ? rc : outf(w, "}");
  }
  return rc ? rc : outf(w, "]");
}

int ftw_holders(ftw* w) {
  const ft_holder* h;
  int i, rc;
  qx_out_clear(&w->out);
  rc = outf(w, "[");
  for(i = 0; !rc && (h = ft_get_holder_at(i)) != NULL; i++) {
    rc = outf(w, "%s{\"name\":", i ? "," : "");
    rc = rc ? rc : out_json_string(w, h->type_id);
    rc = rc ? rc : outf(w, ",\"label\":");
    rc = rc ? rc : out_json_string(w, h->page_description);
    rc = rc ? rc : outf(w, ",\"frames\":%u}", h->fallback_grid_frame_count);
  }
  return rc ? rc : outf(w, "]");
}

int ftw_holder_decide(ftw* w, const char* choice, const char* code) {
  ft_holder_code_outcome outcome = FT_HOLDER_CODE_NOT_TRIED;
  uint16_t value = 0;
  ft_holder_decision d;
  int rc;
  if(code[0] && !ft_parse_holder_code(code, &outcome, &value))
    return fail(w, "holder_code: 4 hex digits, none or unclear");
  ft_decide_holder(choice, outcome, value, &d);
  qx_out_clear(&w->out);
  rc = outf(w, "{\"type\":");
  rc = rc ? rc
       : d.type_or_empty_until_picked[0]
         ? out_json_string(w, d.type_or_empty_until_picked)
         : outf(w, "null");
  rc = rc ? rc : outf(w, ",\"code\":");
  rc = rc ? rc : d.code[0] ? out_json_string(w, d.code) : outf(w, "null");
  rc = rc ? rc : outf(w, ",\"note\":");
  rc = rc ? rc : out_json_string(w, d.note);
  return rc ? rc : outf(w, "}");
}

int ftw_lens(ftw* w, const char* text, size_t n) {
  ft_err e;
  return ft_parse_lens(&w->lens, text, n, &e) ? fail_e(w, &e) : 0;
}

static double meta_number_or_minus1(const char* t, size_t n, const char* key);
static long meta_whole_number_or_minus1(const char* t, size_t n,
                                        const char* key);

int ftw_dmax_load(ftw* w, const char* text, size_t n) {
  ft_err e;
  return ft_parse_dmax_table(&w->measured_dmax, text, n, &e) ? fail_e(w, &e)
                                                             : 0;
}

int ftw_dmax_measure(ftw* w, const unsigned char* cal, size_t cal_n,
                     const char* meta, size_t meta_n, const char* taken,
                     size_t taken_n) {
  long px = meta_whole_number_or_minus1(meta, meta_n, "px"),
       bin = meta_whole_number_or_minus1(meta, meta_n, "bin");
  double ppi = meta_number_or_minus1(meta, meta_n, "ppi");
  ft_dmax_measure m;
  ft_err e;
  size_t i, line_bytes = (size_t)(px > 0 ? px : 0) * RAW_BYTES_PER_PIXEL;
  static char text[4096];
  size_t len;
  if(px < 1 || bin < 1 || !(ppi > 0) || cal_n == 0 || cal_n % line_bytes)
    return fail(w, "dmax: the .txt's px, ppi and bin do not fit the .cal");
  if(taken_n == 0 || taken_n >= sizeof m.taken_text_or_empty)
    return fail(w, "dmax: taken must be one word");
  for(i = 0; i < taken_n; i++)
    if(taken[i] <= ' ' || taken[i] == 0x7f)
      return fail(w, "dmax: taken must be one word");
  if(ft_measure_dmax(u16_samples_of_little_endian_bytes(cal),
                     (uint32_t)(cal_n / line_bytes), (uint32_t)px, ppi * bin,
                     &m, &e))
    return fail_e(w, &e);
  memcpy(m.taken_text_or_empty, taken, taken_n);
  m.taken_text_or_empty[taken_n] = 0;
  ft_put_dmax_measure(&w->measured_dmax, &m);
  len = ft_format_dmax_table(&w->measured_dmax, text, sizeof text);
  if(len >= sizeof text) return fail(w, "dmax: the table does not fit");
  qx_out_clear(&w->out);
  return outf(w, "%s", text);
}

static int job_parse(ftw* w, const char* text, size_t n, ft_job* to) {
  static ft_job j;
  ft_err e;
  if(ft_parse_job(&j, text, n, &e)) return fail_e(w, &e);
  *to = j;
  return 0;
}

int ftw_job_load(ftw* w, const char* text, size_t n) {
  if(job_parse(w, text, n, &w->base_job)) return -1;
  keep_only_the_base(&w->base_job);
  w->film_base_generation++;
  stream_free(w);
  w->has_base_job = 1;
  w->has_planned_job = 0;
  return 0;
}

int ftw_plan_load(ftw* w, const char* text, size_t n) {
  if(job_parse(w, text, n, &w->planned_job)) return -1;
  w->has_planned_job = 1;
  return 0;
}

static const ft_job* planned_else_base_job(const ftw* w) {
  return w->has_planned_job ? &w->planned_job
         : w->has_base_job  ? &w->base_job
                            : NULL;
}

static double meta_number_or_minus1(const char* t, size_t n, const char* key) {
  size_t at = 0, kl = strlen(key);
  double v = -1;
  while(t && at < n) {
    const char *s = t + at, *nl = memchr(s, '\n', n - at);
    size_t len = nl ? (size_t)(nl - s) : n - at;
    if(len > kl + 1 &&
       len < kl + 24 &&
       memcmp(s, key, kl) == 0 &&
       s[kl] == '=') {
      char b[24];
      memcpy(b, s + kl + 1, len - kl - 1);
      b[len - kl - 1] = 0;
      v = strtod(b, NULL);
    }
    at += len + 1;
  }
  return v;
}

static long meta_whole_number_or_minus1(const char* t, size_t n,
                                        const char* key) {
  return (long)meta_number_or_minus1(t, n, key);
}

static long preview_x(const char* t, size_t n) {
  return meta_whole_number_or_minus1(t, n, "x");
}

static void preview_axes_of(const char* preview_txt, size_t n, ft_axes* ax) {
  long x = preview_x(preview_txt, n);
  ft_get_preview_axes(ft_find_preview("standard"),
                      x >= 0 ? x : FT_PREVIEW_FIRST_PIXEL, ax);
}

static double round_to_job_text_grid_mm(double mm) {
  return round(mm * 1000) / 1000;
}

static void preview_box_to_holder_mm(const ft_axes* ax, const double* box,
                                     ft_job_frame* f) {
  double along = round_to_job_text_grid_mm(ax->line_0_centre_along_mm +
                                           box[0] * ax->mm_per_line);
  double across = round_to_job_text_grid_mm(ax->pixel_0_centre_across_mm +
                                            box[1] * ax->mm_per_pixel);
  f->along_start_mm = along;
  f->across_start_mm = across;
  f->along_length_mm =
    round_to_job_text_grid_mm(along + box[2] * ax->mm_per_line) - along;
  f->across_width_mm =
    round_to_job_text_grid_mm(across + box[3] * ax->mm_per_pixel) - across;
}

static double preview_along_to_holder_mm(const ft_axes* ax, double x) {
  return ax->line_0_centre_along_mm + x * ax->mm_per_line;
}

static int find_frame_slot_or_minus1(const ft_job* j, int frame) {
  int i;
  for(i = 0; i < (int)j->frame_count && (int)j->frames[i].number != frame; i++);
  return i < (int)j->frame_count ? i : -1;
}

static void sort_frames_into_strip_order(ft_job* j) {
  uint32_t i;
  for(i = 1; i < j->frame_count; i++) {
    ft_job_frame f = j->frames[i];
    uint32_t k = i;
    while(k > 0 && (j->frames[k - 1].along_start_mm > f.along_start_mm ||
                    (j->frames[k - 1].along_start_mm == f.along_start_mm &&
                     j->frames[k - 1].number > f.number))) {
      j->frames[k] = j->frames[k - 1];
      k--;
    }
    j->frames[k] = f;
  }
}

static bool ranges_overlap(double a0, double a1, double b0, double b1) {
  double low = a0 > b0 ? a0 : b0;
  double high = a1 < b1 ? a1 : b1;
  return high - low > TOUCH_TOLERANCE_MM;
}

static bool frames_overlap(const ft_job_frame* a, const ft_job_frame* b) {
  return ranges_overlap(
           a->along_start_mm, a->along_start_mm + a->along_length_mm,
           b->along_start_mm, b->along_start_mm + b->along_length_mm) &&
         ranges_overlap(
           a->across_start_mm, a->across_start_mm + a->across_width_mm,
           b->across_start_mm, b->across_start_mm + b->across_width_mm);
}

static double overlap_area_mm2(const ft_job_frame* a, const ft_job_frame* b) {
  double along_low = a->along_start_mm > b->along_start_mm ? a->along_start_mm
                                                           : b->along_start_mm;
  double along_high = a->along_start_mm + a->along_length_mm <
                          b->along_start_mm + b->along_length_mm
                        ? a->along_start_mm + a->along_length_mm
                        : b->along_start_mm + b->along_length_mm;
  double across_low = a->across_start_mm > b->across_start_mm
                        ? a->across_start_mm
                        : b->across_start_mm;
  double across_high = a->across_start_mm + a->across_width_mm <
                           b->across_start_mm + b->across_width_mm
                         ? a->across_start_mm + a->across_width_mm
                         : b->across_start_mm + b->across_width_mm;
  if(along_high - along_low <= 0 || across_high - across_low <= 0) return 0;
  return (along_high - along_low) * (across_high - across_low);
}

static double median_sorting_in_place(double* values, int n) {
  int i;
  for(i = 1; i < n; i++) {
    double v = values[i];
    int k = i;
    while(k > 0 && values[k - 1] > v) {
      values[k] = values[k - 1];
      k--;
    }
    values[k] = v;
  }
  return n % 2 == 1 ? values[n / 2] : 0.5 * (values[n / 2 - 1] + values[n / 2]);
}

static void clear_frame_plan_fields(ft_job_frame* f) {
  f->share_group_or_0 = 0;
  f->share_long_side_pixels_or_0 = 0;
}

static void keep_only_the_base(ft_job* j) {
  uint32_t index;
  j->share_long_side_pixels_or_0 = 0;
  for(index = 0; index < j->frame_count; index++) {
    clear_frame_plan_fields(&j->frames[index]);
  }
}

static void copy_base_job_in_strip_order(const ftw* w, ft_job* j) {
  *j = w->base_job;
  sort_frames_into_strip_order(j);
}

typedef enum frame_fit { FIT_OK, FIT_TOO_SMALL, FIT_OVERLAP } frame_fit;

static int check_frame_fits(ftw* w, const ft_job* j, int slot, int skip_slot_a,
                            int skip_slot_b,
                            int number_or_minus1_for_new_frame) {
  const ft_job_frame* f = &j->frames[slot];
  char where[32], message[140];
  frame_fit fit = FIT_OK;
  int i, other = -1;
  if(number_or_minus1_for_new_frame > 0) {
    snprintf(where, sizeof where, "frame %d", number_or_minus1_for_new_frame);
  } else {
    snprintf(where, sizeof where, "the new frame");
  }
  if(!(f->along_length_mm >= FRAME_MIN_ALONG_MM) ||
     !(f->across_width_mm >= FRAME_MIN_ACROSS_MM)) {
    fit = FIT_TOO_SMALL;
  }
  for(i = 0; fit == FIT_OK && i < (int)j->frame_count; i++) {
    if(i == slot || i == skip_slot_a || i == skip_slot_b) continue;
    if(frames_overlap(f, &j->frames[i])) {
      fit = FIT_OVERLAP;
      other = i;
    }
  }
  switch(fit) {
    case FIT_OK:
      return 0;
    case FIT_TOO_SMALL:
      snprintf(message, sizeof message,
               "%s: %.1f x %.1f mm is under the minimum (%.0f x %.0f mm)",
               where, f->along_length_mm, f->across_width_mm,
               FRAME_MIN_ALONG_MM, FRAME_MIN_ACROSS_MM);
      return fail(w, message);
    case FIT_OVERLAP:
      snprintf(message, sizeof message, "%s: it overlaps frame %d", where,
               (int)j->frames[other].number);
      return fail(w, message);
  }
  return 0;
}

static bool frame_edit_fields_same(const ft_job_frame* a,
                                   const ft_job_frame* b) {
  return a->type == b->type &&
         a->is_included == b->is_included &&
         a->along_start_mm == b->along_start_mm &&
         a->across_start_mm == b->across_start_mm &&
         a->along_length_mm == b->along_length_mm &&
         a->across_width_mm == b->across_width_mm;
}

static void give_nearest_frames_ppi_and_bin(const ftw* w, ft_job_frame* f) {
  double at = f->along_start_mm + f->along_length_mm / 2, best = HUGE_VAL;
  int i, nearest = -1;
  for(i = 0; i < (int)w->base_job.frame_count; i++) {
    const ft_job_frame* other = &w->base_job.frames[i];
    double centre = other->along_start_mm + other->along_length_mm / 2;
    double distance = fabs(centre - at);
    if(distance < best) {
      best = distance;
      nearest = i;
    }
  }
  if(nearest >= 0) {
    f->output_ppi = w->base_job.frames[nearest].output_ppi;
    f->bin_or_0_fastest = w->base_job.frames[nearest].bin_or_0_fastest;
  } else {
    f->output_ppi = PLANNER_DEFAULT_PPI;
    f->bin_or_0_fastest = 0;
  }
}

static int out_job_text_as_json_string(ftw* w, const char* text) {
  int rc = outf(w, "\"");
  for(; *text && rc == 0; text++) {
    switch(*text) {
      case '"':
      case '\\':
        rc = outf(w, "\\%c", *text);
        break;
      case '\n':
        rc = outf(w, "\\n");
        break;
      default:
        rc = outf(w, "%c", *text);
        break;
    }
  }
  return rc ? rc : outf(w, "\"");
}

static int out_edit_result(ftw* w, const int* numbers, int count,
                           const char* extra_keys_each_with_comma) {
  size_t length = ft_format_job(&w->base_job, NULL, 0);
  char* text;
  int i, rc;
  if(length == FT_JOB_FIELD_OUT_OF_RANGE)
    return fail(w, "the job is out of range");
  text = malloc(length + 1);
  if(!text) return fail(w, "out of memory");
  ft_format_job(&w->base_job, text, length + 1);
  qx_out_clear(&w->out);
  rc = outf(w, "{\"n\":[");
  for(i = 0; !rc && i < count; i++) {
    rc = outf(w, "%s%d", i ? "," : "", numbers[i]);
  }
  rc = rc ? rc : outf(w, "],%s\"text\":", extra_keys_each_with_comma);
  rc = rc ? rc : out_job_text_as_json_string(w, text);
  rc = rc ? rc : outf(w, "}");
  free(text);
  return rc ? -1 : 0;
}

static int op_out(ftw* w, const int* numbers, int count) {
  return out_edit_result(w, numbers, count, "");
}

static int frame_json(ftw* w, const ft_job_frame* f, const ft_job* plan_or_null,
                      const ft_axes* preview_axes, int first) {
  const ft_job_frame* planned_frame = NULL;
  double px = 0, dof = 0;
  int g;
  for(g = 0; plan_or_null && g < (int)plan_or_null->frame_count; g++)
    if(plan_or_null->frames[g].number == f->number)
      planned_frame = &plan_or_null->frames[g];
  if(planned_frame &&
     planned_frame->is_included &&
     plan_or_null->share_long_side_pixels_or_0 > 0)
    px = ft_get_frame_share_pixels(plan_or_null, planned_frame);
  if(px > 0)
    dof = ft_estimate_depth_of_field95_steps(
      &w->lens, planned_frame->output_ppi * ft_get_frame_bin(planned_frame),
      ft_get_frame_bin(planned_frame));
  return outf(w,
              "%s{\"n\":%d,\"type\":\"%s\",\"low\":%s,"
              "\"x\":%.1f,\"y\":%.1f,\"w\":%.1f,\"h\":%.1f,"
              "\"px\":%g,\"ppi\":%g,\"group\":%d,\"done\":%s,"
              "\"dof\":%.0f}",
              first ? "" : ",", f->number,
              (unsigned)f->type < FT_FRAME_TYPE_COUNT ? TYPES[f->type] : "full",
              f->is_detection_unsure ? "true" : "false",
              (f->along_start_mm - preview_axes->line_0_centre_along_mm) /
                preview_axes->mm_per_line,
              (f->across_start_mm - preview_axes->pixel_0_centre_across_mm) /
                preview_axes->mm_per_pixel,
              f->along_length_mm / preview_axes->mm_per_line,
              f->across_width_mm / preview_axes->mm_per_pixel, px,
              px > 0 ? planned_frame->output_ppi : 0,
              px > 0 ? planned_frame->share_group_or_0 : 0,
              px > 0 && planned_frame->was_scanned ? "true" : "false",
              isfinite(dof) ? dof : 0);
}

int ftw_job_json(ftw* w, const char* preview_txt, size_t n) {
  const ft_job *j = &w->base_job,
               *p = w->has_planned_job ? &w->planned_job : NULL;
  const ft_preview* pm = ft_find_preview("standard");
  long x = preview_x(preview_txt, n);
  int i, g, rc, groups[FT_MAX_FRAMES_PER_STRIP], ng = 0;
  ft_axes ax;
  if(!w->has_base_job) return fail(w, "no strip.job");
  ft_get_preview_axes(pm, x >= 0 ? x : FT_PREVIEW_FIRST_PIXEL, &ax);
  for(i = 0; p && p->share_long_side_pixels_or_0 > 0 && i < (int)p->frame_count;
      i++) {
    if(!p->frames[i].is_included) continue;
    for(g = 0; g < ng && groups[g] != p->frames[i].share_group_or_0; g++);
    if(g == ng) groups[ng++] = p->frames[i].share_group_or_0;
  }
  qx_out_clear(&w->out);
  rc = outf(w, "{\"film\":\"%s\",\"holder\":",
            j->film == FT_FILM_SLIDE ? "slide" : "neg");
  rc = rc ? rc : out_json_string(w, j->holder_type);
  rc = rc ? rc : outf(w, ",\"windows\":%d,\"frames\":[", ng);
  for(i = 0; !rc && i < (int)j->frame_count; i++)
    rc = frame_json(w, &j->frames[i], p, &ax, i == 0);
  return rc ? rc : outf(w, "]}");
}

int ftw_frame_box(ftw* w, int frame, const double* box, const char* preview_txt,
                  size_t n) {
  static ft_job j;
  long x = preview_x(preview_txt, n);
  ft_axes ax;
  ft_err e;
  size_t len;
  int i;
  if(!w->has_base_job) return fail(w, "no strip.job");
  for(i = 0; i < (int)w->base_job.frame_count &&
             (int)w->base_job.frames[i].number != frame;
      i++);
  if(i == (int)w->base_job.frame_count) {
    snprintf(w->err, sizeof w->err, "frame %d is not in the job", frame);
    return -1;
  }
  ft_get_preview_axes(ft_find_preview("standard"),
                      x >= 0 ? x : FT_PREVIEW_FIRST_PIXEL, &ax);
  copy_base_job_in_strip_order(w, &j);
  i = find_frame_slot_or_minus1(&j, frame);
  j.frames[i].along_start_mm =
    ax.line_0_centre_along_mm + box[0] * ax.mm_per_line;
  j.frames[i].across_start_mm =
    ax.pixel_0_centre_across_mm + box[1] * ax.mm_per_pixel;
  j.frames[i].along_length_mm = box[2] * ax.mm_per_line;
  j.frames[i].across_width_mm = box[3] * ax.mm_per_pixel;
  j.frames[i].was_scanned = false;
  sort_frames_into_strip_order(&j);
  if(ft_validate_job(&j, &w->lens, &e)) return fail_e(w, &e);
  w->base_job = j;
  replan_with_the_plans_sizes(w);
  if(recut_stream_frame(w, frame, &e)) return fail_e(w, &e);
  len = ft_format_job(&j, NULL, 0);
  qx_out_clear(&w->out);
  if(out_room(w, len)) return fail(w, "out of memory");
  ft_format_job(&j, (char*)w->out.bytes, len + 1);
  qx_out_set_length(&w->out, len);
  return 0;
}

int ftw_frames_set(ftw* w, const char* text, size_t n) {
  static ft_job before, snapshot, j;
  static int changed[FT_MAX_FRAMES_PER_STRIP];
  ft_err e;
  int i, k, count = 0;
  if(!w->has_base_job) return fail(w, "no strip.job");
  if(refuse_open_preview(w)) return -1;
  if(ft_parse_job(&snapshot, text, n, &e)) return fail_e(w, &e);
  before = w->base_job;
  copy_base_job_in_strip_order(w, &j);
  j.frame_count = snapshot.frame_count;
  keep_only_the_base(&snapshot);
  for(i = 0; i < (int)snapshot.frame_count; i++)
    j.frames[i] = snapshot.frames[i];
  if(snapshot.next_frame_number > j.next_frame_number)
    j.next_frame_number = snapshot.next_frame_number;
  sort_frames_into_strip_order(&j);
  if(ft_validate_job(&j, &w->lens, &e)) return fail_e(w, &e);
  w->base_job = j;
  replan_with_the_plans_sizes(w);
  for(i = 0; i < (int)j.frame_count; i++) {
    int at = find_frame_slot_or_minus1(&before, (int)j.frames[i].number);
    if(at < 0 || !frame_edit_fields_same(&before.frames[at], &j.frames[i])) {
      changed[count++] = (int)j.frames[i].number;
    }
  }
  for(k = 0; k < (int)before.frame_count; k++) {
    if(find_frame_slot_or_minus1(&j, (int)before.frames[k].number) < 0) {
      drop_preview_frame(w, (int)before.frames[k].number);
    }
  }
  for(i = 0; i < count; i++) {
    if(recut_edited(w, changed[i], &e)) return fail_e(w, &e);
  }
  return op_out(w, changed, count);
}

int ftw_frame_add(ftw* w, const double* box, const char* preview_txt,
                  size_t n) {
  static ft_job j;
  ft_job_frame added;
  ft_axes ax;
  ft_err e;
  int made;
  if(!w->has_base_job) return fail(w, "no strip.job");
  if(refuse_open_preview(w)) return -1;
  if(w->base_job.frame_count >= FT_MAX_FRAMES_PER_STRIP) {
    return fail(w, "no room for another frame (64 at most)");
  }
  preview_axes_of(preview_txt, n, &ax);
  memset(&added, 0, sizeof added);
  preview_box_to_holder_mm(&ax, box, &added);
  added.type = FT_FRAME_USER_EDITED;
  added.is_included = true;
  added.tilt_degrees = 0;
  added.is_detection_unsure = false;
  give_nearest_frames_ppi_and_bin(w, &added);
  made = (int)w->base_job.next_frame_number;
  added.number = (uint32_t)made;
  copy_base_job_in_strip_order(w, &j);
  j.frames[j.frame_count++] = added;
  sort_frames_into_strip_order(&j);
  if(check_frame_fits(w, &j, find_frame_slot_or_minus1(&j, made), -1, -1, -1))
    return -1;
  if(ft_validate_job(&j, &w->lens, &e)) return fail_e(w, &e);
  j.next_frame_number++;
  w->base_job = j;
  replan_with_the_plans_sizes(w);
  if(recut_edited(w, made, &e)) return fail_e(w, &e);
  return op_out(w, &made, 1);
}

int ftw_frame_split(ftw* w, int frame, double at, const char* preview_txt,
                    size_t n) {
  static ft_job j;
  ft_axes ax;
  ft_err e;
  double start_mm, at_mm, end_mm;
  int i, made, numbers[2];
  if(!w->has_base_job) return fail(w, "no strip.job");
  if(refuse_open_preview(w)) return -1;
  i = find_frame_slot_or_minus1(&w->base_job, frame);
  if(i < 0) {
    char message[64];
    snprintf(message, sizeof message, "frame %d is not in the job", frame);
    return fail(w, message);
  }
  if(w->base_job.frame_count >= FT_MAX_FRAMES_PER_STRIP) {
    return fail(w, "no room for another frame (64 at most)");
  }
  preview_axes_of(preview_txt, n, &ax);
  start_mm = round_to_job_text_grid_mm(w->base_job.frames[i].along_start_mm);
  at_mm = round_to_job_text_grid_mm(preview_along_to_holder_mm(&ax, at));
  end_mm = round_to_job_text_grid_mm(w->base_job.frames[i].along_start_mm +
                                     w->base_job.frames[i].along_length_mm);
  if(!(at_mm - start_mm >= FRAME_MIN_ALONG_MM) ||
     !(end_mm - at_mm >= FRAME_MIN_ALONG_MM)) {
    char message[96];
    snprintf(message, sizeof message,
             "frame %d: the split leaves a part under %.0f mm along", frame,
             FRAME_MIN_ALONG_MM);
    return fail(w, message);
  }
  copy_base_job_in_strip_order(w, &j);
  i = find_frame_slot_or_minus1(&j, frame);
  made = (int)j.next_frame_number;
  {
    ft_job_frame right_part = j.frames[i];
    right_part.number = (uint32_t)made;
    right_part.along_start_mm = at_mm;
    right_part.along_length_mm = end_mm - at_mm;
    right_part.type = FT_FRAME_USER_EDITED;
    right_part.is_detection_unsure = false;
    right_part.is_included = true;
    right_part.was_scanned = false;
    j.frames[i].along_start_mm = start_mm;
    j.frames[i].along_length_mm = at_mm - start_mm;
    j.frames[i].type = FT_FRAME_USER_EDITED;
    j.frames[i].is_detection_unsure = false;
    j.frames[i].is_included = true;
    j.frames[i].was_scanned = false;
    j.frames[j.frame_count++] = right_part;
  }
  sort_frames_into_strip_order(&j);
  if(check_frame_fits(w, &j, find_frame_slot_or_minus1(&j, frame), -1, -1,
                      frame))
    return -1;
  if(check_frame_fits(w, &j, find_frame_slot_or_minus1(&j, made), -1, -1, made))
    return -1;
  if(ft_validate_job(&j, &w->lens, &e)) return fail_e(w, &e);
  j.next_frame_number++;
  w->base_job = j;
  replan_with_the_plans_sizes(w);
  if(recut_edited(w, frame, &e) || recut_edited(w, made, &e)) {
    return fail_e(w, &e);
  }
  numbers[0] = frame;
  numbers[1] = made;
  return op_out(w, numbers, 2);
}

int ftw_frame_merge(ftw* w, int frame, const char* unused_preview_txt,
                    size_t unused_preview_txt_length) {
  static ft_job j;
  ft_err e;
  int i, next, made, retired, k;
  (void)unused_preview_txt;
  (void)unused_preview_txt_length;
  if(!w->has_base_job) return fail(w, "no strip.job");
  if(refuse_open_preview(w)) return -1;
  i = find_frame_slot_or_minus1(&w->base_job, frame);
  if(i < 0) {
    char message[64];
    snprintf(message, sizeof message, "frame %d is not in the job", frame);
    return fail(w, message);
  }
  copy_base_job_in_strip_order(w, &j);
  i = find_frame_slot_or_minus1(&j, frame);
  next = i + 1;
  if(next >= (int)j.frame_count) {
    char message[96];
    snprintf(message, sizeof message,
             "frame %d is the last frame in strip order: nothing to merge it "
             "with",
             frame);
    return fail(w, message);
  }
  made = (int)j.frames[i].number < (int)j.frames[next].number
           ? (int)j.frames[i].number
           : (int)j.frames[next].number;
  retired = made == (int)j.frames[i].number ? (int)j.frames[next].number
                                            : (int)j.frames[i].number;
  {
    ft_job_frame unioned = j.frames[i];
    const ft_job_frame* other = &j.frames[next];
    double start = j.frames[i].along_start_mm;
    double end = start + j.frames[i].along_length_mm;
    double across = j.frames[i].across_start_mm;
    double across_end = across + j.frames[i].across_width_mm;
    if(other->along_start_mm < start) start = other->along_start_mm;
    if(other->along_start_mm + other->along_length_mm > end) {
      end = other->along_start_mm + other->along_length_mm;
    }
    if(other->across_start_mm < across) across = other->across_start_mm;
    if(other->across_start_mm + other->across_width_mm > across_end) {
      across_end = other->across_start_mm + other->across_width_mm;
    }
    start = round_to_job_text_grid_mm(start);
    end = round_to_job_text_grid_mm(end);
    across = round_to_job_text_grid_mm(across);
    across_end = round_to_job_text_grid_mm(across_end);
    unioned.number = (uint32_t)made;
    unioned.along_start_mm = start;
    unioned.along_length_mm = end - start;
    unioned.across_start_mm = across;
    unioned.across_width_mm = across_end - across;
    unioned.type = FT_FRAME_USER_EDITED;
    unioned.is_detection_unsure = false;
    unioned.is_included = true;
    unioned.was_scanned = false;
    for(k = next; k + 1 < (int)j.frame_count; k++) {
      j.frames[k] = j.frames[k + 1];
    }
    j.frame_count--;
    for(k = i; k + 1 < (int)j.frame_count; k++) j.frames[k] = j.frames[k + 1];
    j.frame_count--;
    j.frames[j.frame_count++] = unioned;
  }
  sort_frames_into_strip_order(&j);
  if(check_frame_fits(w, &j, find_frame_slot_or_minus1(&j, made), -1, -1, made))
    return -1;
  if(ft_validate_job(&j, &w->lens, &e)) return fail_e(w, &e);
  w->base_job = j;
  replan_with_the_plans_sizes(w);
  if(recut_edited(w, made, &e)) return fail_e(w, &e);
  drop_preview_frame(w, retired);
  return op_out(w, &made, 1);
}

int ftw_frames_redetect(ftw* w, const char* old_text, size_t n,
                        const char* unused_preview_txt,
                        size_t unused_preview_txt_length) {
  static ft_job old, j;
  static ft_job_frame detected[FT_MAX_FRAMES_PER_STRIP],
    user[FT_MAX_FRAMES_PER_STRIP];
  static ft_job_frame installed[FT_MAX_FRAMES_PER_STRIP];
  static double along_shift[FT_MAX_FRAMES_PER_STRIP],
    across_shift[FT_MAX_FRAMES_PER_STRIP];
  static int numbers[FT_MAX_FRAMES_PER_STRIP];
  ft_err e;
  const ft_holder* h;
  int i, k, detected_count = 0, user_count = 0, installed_count = 0;
  int shifts = 0, next_number, has_shift = 0;
  double median_along = 0, median_across = 0;
  char shift[80];
  (void)unused_preview_txt;
  (void)unused_preview_txt_length;
  if(!w->has_base_job) return fail(w, "no strip.job");
  if(refuse_open_preview(w)) return -1;
  if(ft_parse_job(&old, old_text, n, &e)) return fail_e(w, &e);
  h = ft_find_holder(w->base_job.holder_type);
  if(!h) return fail(w, "unknown holder");
  for(i = 0; i < (int)old.frame_count; i++) {
    if(old.frames[i].type == FT_FRAME_USER_EDITED) {
      user[user_count++] = old.frames[i];
    } else {
      detected[detected_count++] = old.frames[i];
    }
  }
  next_number = (int)old.next_frame_number > (int)w->base_job.next_frame_number
                  ? (int)old.next_frame_number
                  : (int)w->base_job.next_frame_number;
  for(i = 0; i < (int)w->base_job.frame_count; i++) {
    ft_job_frame f = w->base_job.frames[i];
    double best = 0;
    int at = -1;
    for(k = 0; k < detected_count; k++) {
      double area;
      if((int)detected[k].number == TAKEN_FRAME_INDEX) continue;
      area = overlap_area_mm2(&f, &detected[k]);
      if(area > best) {
        best = area;
        at = k;
      }
    }
    if(at >= 0 &&
       best > MATCH_MIN_AREA_FRACTION * f.along_length_mm * f.across_width_mm) {
      f.number = detected[at].number;
      along_shift[shifts] = f.along_start_mm - detected[at].along_start_mm;
      across_shift[shifts] = f.across_start_mm - detected[at].across_start_mm;
      shifts++;
      detected[at].number = TAKEN_FRAME_INDEX;
    } else {
      f.number = (uint32_t)next_number++;
    }
    installed[installed_count++] = f;
  }
  if(shifts > 0) {
    median_along = median_sorting_in_place(along_shift, shifts);
    median_across = median_sorting_in_place(across_shift, shifts);
    has_shift = 1;
  }
  for(i = 0; i < user_count; i++) {
    ft_job_frame f = user[i];
    if(has_shift) {
      f.along_start_mm += median_along;
      f.across_start_mm += median_across;
      if(f.along_start_mm < 0) f.along_start_mm = 0;
      if(f.across_start_mm < 0) f.across_start_mm = 0;
      if(f.along_start_mm + f.along_length_mm > h->crop_along_max_mm) {
        f.along_start_mm = h->crop_along_max_mm - f.along_length_mm;
      }
      if(f.across_start_mm + f.across_width_mm > h->crop_across_max_mm) {
        f.across_start_mm = h->crop_across_max_mm - f.across_width_mm;
      }
    }
    clear_frame_plan_fields(&f);
    numbers[i] = (int)f.number;
    user[i] = f;
  }
  for(i = 0; i < installed_count;) {
    int drop = 0;
    for(k = 0; k < user_count && drop == 0; k++) {
      drop = frames_overlap(&installed[i], &user[k]);
    }
    if(drop) {
      for(k = i; k + 1 < installed_count; k++) installed[k] = installed[k + 1];
      installed_count--;
    } else {
      i++;
    }
  }
  if(installed_count + user_count > FT_MAX_FRAMES_PER_STRIP) {
    return fail(w, "re-detect: more than 64 frames");
  }
  for(i = 0; i < user_count; i++) installed[installed_count++] = user[i];
  copy_base_job_in_strip_order(w, &j);
  j.frame_count = (uint32_t)installed_count;
  for(i = 0; i < installed_count; i++) j.frames[i] = installed[i];
  j.next_frame_number = (uint32_t)next_number;
  sort_frames_into_strip_order(&j);
  for(i = 0; i < user_count; i++) {
    if(check_frame_fits(w, &j, find_frame_slot_or_minus1(&j, numbers[i]), -1,
                        -1, numbers[i])) {
      return -1;
    }
  }
  if(ft_validate_job(&j, &w->lens, &e)) return fail_e(w, &e);
  w->base_job = j;
  replan_with_the_plans_sizes(w);
  for(k = w->preview_frame_count - 1; k >= 0; k--) {
    if(find_frame_slot_or_minus1(&j, (int)w->preview_frames[k].frame) < 0)
      drop_preview_frame(w, (int)w->preview_frames[k].frame);
  }
  for(i = 0; i < installed_count; i++) {
    if(recut_edited(w, (int)j.frames[i].number, &e)) return fail_e(w, &e);
  }
  if(has_shift) {
    snprintf(shift, sizeof shift, "\"shift\":[%.4f,%.4f],", median_along,
             median_across);
  } else {
    snprintf(shift, sizeof shift, "\"shift\":null,");
  }
  return out_edit_result(w, numbers, user_count, shift);
}

static int plan_with_speed_or_dmax(ftw* w, const double* px, const int* peek,
                                   const int32_t* speed_over_dmax_or_null,
                                   int n) {
  static ft_job j;
  const ft_holder* h;
  ft_err e;
  int ng, i;
  if(!w->has_base_job) return fail(w, "no strip.job");
  if(n != (int)w->base_job.frame_count)
    return fail(w, "plan: one size per frame of the job");
  j = w->base_job;
  for(i = 0; i < n; i++) {
    j.frames[i].has_focus_peek_before_window = peek && peek[i] != 0;
    j.frames[i].prefers_speed_over_dmax =
      speed_over_dmax_or_null && speed_over_dmax_or_null[i] != 0;
  }
  h = ft_find_holder(j.holder_type);
  if(!h) return fail(w, "plan: unknown holder");
  ng = ft_plan_share_sizes(&j, px, j.every_frame_at_strip_ppi, &w->lens,
                           h->crop_along_max_mm, &e);
  if(ng < 0 || ft_validate_job(&j, &w->lens, &e)) return fail_e(w, &e);
  w->planned_job = j;
  w->has_planned_job = 1;
  return ng;
}

int ftw_plan(ftw* w, const double* px, const int* peek, int n) {
  return plan_with_speed_or_dmax(w, px, peek, NULL, n);
}

static void replan_with_the_plans_sizes(ftw* w) {
  static double px[FT_MAX_FRAMES_PER_STRIP];
  static int peek[FT_MAX_FRAMES_PER_STRIP];
  static int32_t speed_over_dmax[FT_MAX_FRAMES_PER_STRIP];
  char error_before[sizeof w->err];
  const ft_job* plan = &w->planned_job;
  bool is_any_planned = false;
  int i, at;
  if(!w->has_planned_job) return;
  for(i = 0; i < (int)w->base_job.frame_count; i++) {
    const ft_job_frame* f = NULL;
    at = find_frame_slot_or_minus1(plan, (int)w->base_job.frames[i].number);
    if(at >= 0) f = &plan->frames[at];
    px[i] = f != NULL &&
                f->is_included &&
                f->share_group_or_0 > 0 &&
                plan->share_long_side_pixels_or_0 > 0
              ? ft_get_frame_share_pixels(plan, f)
              : 0;
    peek[i] = f != NULL && f->has_focus_peek_before_window;
    speed_over_dmax[i] = f != NULL && f->prefers_speed_over_dmax;
    is_any_planned = is_any_planned || px[i] > 0;
  }
  memcpy(error_before, w->err, sizeof error_before);
  if(!is_any_planned ||
     plan_with_speed_or_dmax(w, px, peek, speed_over_dmax,
                             (int)w->base_job.frame_count) < 0) {
    w->has_planned_job = 0;
  }
  memcpy(w->err, error_before, sizeof error_before);
}

int ftw_job_text(ftw* w) {
  const ft_job* j = planned_else_base_job(w);
  size_t n;
  if(!j) return fail(w, "no strip.job");
  n = ft_format_job(j, NULL, 0);
  qx_out_clear(&w->out);
  if(out_room(w, n)) return fail(w, "out of memory");
  ft_format_job(j, (char*)w->out.bytes, n + 1);
  qx_out_set_length(&w->out, n);
  return 0;
}

int ftw_print_load(ftw* w, const char* text, size_t n) {
  static ft_print_file pf;
  ft_err e;
  if(ft_parse_print_file(text, n, &pf, &e)) return fail_e(w, &e);
  w->print_file = pf;
  w->has_print = 1;
  return 0;
}

int ftw_print_new(ftw* w, const char* emulsion) {
  if(!ft_find_emulsion(emulsion)) return fail(w, "not an emulsion");
  ft_init_print_file(&w->print_file, emulsion);
  w->has_print = 1;
  return 0;
}

static void keep_paper_if_it_prints(ft_print_file* print, const char* paper,
                                    ft_err* e) {
  if(paper[0]) ft_set_print_paper(print, paper, e);
}

int ftw_print_emulsion(ftw* w, const char* emulsion) {
  static ft_print_file pf;
  const ft_emulsion* em = ft_find_emulsion(emulsion);
  ft_err e;
  int i, dropped = 0;
  if(!w->has_print) return fail(w, "no strip.print");
  if(!em) return fail(w, "not an emulsion");
  ft_init_print_file(&pf, em->id);
  for(i = 0; i < (int)w->print_file.frame_count; i++) {
    if(ft_check_print_clicks(em, w->print_file.frames[i].clicks, &e) ||
       ft_set_print_clicks(&pf, w->print_file.frames[i].frame_number,
                           w->print_file.frames[i].clicks, &e))
      dropped++;
    ft_set_print_rotation(&pf, w->print_file.frames[i].frame_number,
                          w->print_file.frames[i].clockwise_rotation_degrees,
                          &e);
    ft_set_print_name(&pf, w->print_file.frames[i].frame_number,
                      w->print_file.frames[i].file_name_or_empty, &e);
  }
  keep_paper_if_it_prints(&pf, w->print_file.paper_id_or_empty, &e);
  w->print_file = pf;
  qx_out_clear(&w->out);
  return outf(w, "%s", em->id) ? -1 : dropped;
}

int ftw_print_paper(ftw* w, const char* paper) {
  ft_err e;
  if(!w->has_print) return fail(w, "no strip.print");
  if(ft_set_print_paper(&w->print_file, paper, &e)) return fail_e(w, &e);
  qx_out_clear(&w->out);
  return outf(w, "%s", w->print_file.paper_id_or_empty) ? -1 : 0;
}

int ftw_print_film(ftw* w) {
  int rc;
  if(!w->has_print) return fail(w, "no strip.print");
  qx_out_clear(&w->out);
  rc = outf(w, "{\"emulsion\":");
  rc = rc ? rc : out_json_string(w, w->print_file.emulsion);
  rc = rc ? rc : outf(w, ",\"paper\":");
  rc = rc ? rc : out_json_string(w, w->print_file.paper_id_or_empty);
  return rc ? rc : outf(w, "}");
}

int ftw_print_get(ftw* w, int frame, int* cmyd) {
  ft_cmyd k;
  if(!w->has_print) return fail(w, "no strip.print");
  k = ft_get_print_clicks(&w->print_file, frame);
  cmyd[0] = k.cyan;
  cmyd[1] = k.magenta;
  cmyd[2] = k.yellow;
  cmyd[3] = k.density;
  return 0;
}

int ftw_print_clicks(ftw* w, int frame, int c, int m, int y, int d) {
  ft_cmyd k;
  ft_err e;
  k.cyan = c;
  k.magenta = m;
  k.yellow = y;
  k.density = d;
  if(!w->has_print) return fail(w, "no strip.print");
  if(ft_check_print_clicks(ft_find_emulsion(w->print_file.emulsion), k, &e) ||
     ft_set_print_clicks(&w->print_file, frame, k, &e))
    return fail_e(w, &e);
  return 0;
}

int ftw_print_rotate(ftw* w, int frame, int deg) {
  ft_err e;
  if(!w->has_print) return fail(w, "no strip.print");
  if(ft_set_print_rotation(&w->print_file, frame, deg, &e))
    return fail_e(w, &e);
  return 0;
}

int ftw_print_set_name(ftw* w, int frame, const char* name) {
  ft_err e;
  if(!w->has_print) return fail(w, "no strip.print");
  if(ft_set_print_name(&w->print_file, frame, name, &e)) return fail_e(w, &e);
  return 0;
}

int ftw_print_rotation(ftw* w, int frame) {
  if(!w->has_print) return fail(w, "no strip.print");
  return ft_get_print_clockwise_degrees(&w->print_file, frame);
}

int ftw_print_text(ftw* w) {
  size_t n;
  if(!w->has_print) return fail(w, "no strip.print");
  n = ft_format_print_file(&w->print_file, NULL, 0);
  qx_out_clear(&w->out);
  if(out_room(w, n)) return fail(w, "out of memory");
  ft_format_print_file(&w->print_file, (char*)w->out.bytes, n + 1);
  qx_out_set_length(&w->out, n);
  return 0;
}

int ftw_print_state(ftw* w) {
  int index, rc;
  if(!w->has_print) return fail(w, "no strip.print");
  qx_out_clear(&w->out);
  rc = outf(w, "[");
  for(index = 0; rc == 0 && index < (int)w->print_file.frame_count; index++) {
    const ft_print_file_frame* frame = &w->print_file.frames[index];
    rc =
      outf(w, "%s{\"n\":%d,\"cmyd\":[%d,%d,%d,%d],\"rot\":%d,\"name\":",
           index ? "," : "", (int)frame->frame_number, (int)frame->clicks.cyan,
           (int)frame->clicks.magenta, (int)frame->clicks.yellow,
           (int)frame->clicks.density, (int)frame->clockwise_rotation_degrees);
    rc = rc ? rc : out_json_string(w, frame->file_name_or_empty);
    rc = rc ? rc : outf(w, "}");
  }
  rc = rc ? rc : outf(w, "]");
  return rc ? -1 : (int)w->print_file.frame_count;
}

static const ft_emulsion* choose_print_emulsion(ftw* w) {
  const ft_emulsion* em;
  const ft_paper* paper = NULL;
  ft_err e;
  if(!w->has_print) {
    fail(w, "no strip.print");
    return NULL;
  }
  em = ft_find_emulsion(w->print_file.emulsion);
  if(!em) {
    fail(w, "not an emulsion");
    return NULL;
  }
  if(w->print_file.paper_id_or_empty[0] &&
     !(paper = ft_find_paper(w->print_file.paper_id_or_empty))) {
    fail(w, "not a paper");
    return NULL;
  }
  if(ft_get_paper_emulsion(em, paper, &w->paper_emulsion, &w->print_finish,
                           &e)) {
    fail_e(w, &e);
    return NULL;
  }
  return &w->paper_emulsion;
}

static void spread_rgb_at_row_end_to_rgba(unsigned char* row_rgba,
                                          size_t width) {
  size_t i;
  for(i = 0; i < width; i++) {
    const unsigned char* s = row_rgba + width + i * 3;
    unsigned char t0 = s[0], t1 = s[1], t2 = s[2];
    row_rgba[i * 4] = t0;
    row_rgba[i * 4 + 1] = t1;
    row_rgba[i * 4 + 2] = t2;
    row_rgba[i * 4 + 3] = 255;
  }
}

static int compile_jpeg_output_once(ftw* w) {
  ft_err e;
  if(w->jpeg_output) return 0;
  w->jpeg_output = ft_new_output();
  if(!w->jpeg_output) return fail(w, "out of memory");
  if(ft_compile_output(FT_SPACE_SRGB, FT_GAMUT_SOFT, w->jpeg_output, &e)) {
    ft_free_output(w->jpeg_output);
    w->jpeg_output = NULL;
    return fail_e(w, &e);
  }
  return 0;
}

static int out_print_rgba(ftw* w, const ft_emulsion* em,
                          const ft_print_roll* roll,
                          const ft_print_frame* frame, ft_cmyd clicks,
                          const ft_image* transmittance, int turn_degrees,
                          int* width_out, int* height_out) {
  ft_print_render* pr;
  ft_print_auto a;
  ft_recipe r;
  ft_err e;
  float* px = NULL;
  size_t npx;
  int y, rw, rh;
  if(compile_jpeg_output_once(w)) return -1;
  if(ft_make_print_recipe(em, roll, frame, clicks, &r, &a, NULL, &e))
    return fail_e(w, &e);
  pr = ft_new_print_render();
  if(!pr) return fail(w, "out of memory");
  if(ft_compile_print(em, &r, pr, &e)) {
    ft_free_print_render(pr);
    return fail_e(w, &e);
  }
  npx = (size_t)transmittance->width * transmittance->height;
  px = malloc(npx * 3 * sizeof *px);
  qx_out_clear(&w->out);
  if(!px || out_room(w, npx * 4)) {
    ft_free_print_render(pr);
    free(px);
    return fail(w, "out of memory");
  }
  ft_apply_print(pr, transmittance->pixels, px, npx);
  ft_free_print_render(pr);
  rw = transmittance->width;
  rh = transmittance->height;
  if(turn_degrees) {
    ft_image ia, ib;
    ft_init_image(&ia);
    ft_init_image(&ib);
    ia.width = rw;
    ia.height = rh;
    ia.pixels = px;
    if(ft_rotate_image(&ia, turn_degrees, &ib, &e)) {
      free(px);
      return fail_e(w, &e);
    }
    free(px);
    px = ib.pixels;
    rw = ib.width;
    rh = ib.height;
  }
  for(y = 0; y < rh; y++) {
    float* row = px + (size_t)y * rw * 3;
    unsigned char* o = w->out.bytes + (size_t)y * rw * 4;
    ft_apply_output(w->jpeg_output, row, row, (size_t)rw);
    unsigned char* rgb_at_row_end = o + (size_t)rw;
    ft_quantise_output8(row, rgb_at_row_end, (size_t)rw, (size_t)y * rw);
    spread_rgb_at_row_end_to_rgba(o, (size_t)rw);
  }
  free(px);
  qx_out_set_length(&w->out, npx * 4);
  *width_out = rw;
  *height_out = rh;
  return 0;
}

static int resize_to_long_edge_never_up(ftw* w, const ft_image* src,
                                        int long_edge, ft_image* dst) {
  ft_err e;
  void* scratch;
  uint32_t dw, dh;
  uint32_t big = src->width > src->height ? src->width : src->height;
  double s = (double)long_edge / big;
  ft_init_image(dst);
  ft_get_resized_size(src->width, src->height, s > 1 ? 1 : s, &dw, &dh);
  scratch =
    malloc(ft_get_resize_scratch_bytes(src->width, src->height, dw, dh));
  if(!scratch ||
     ft_allocate_image(dst, dw, dh, &e) ||
     ft_resize(src->pixels, src->width, src->height, dst->pixels, dw, dh,
               scratch, &e)) {
    free(scratch);
    ft_free_image(dst);
    return scratch ? fail_e(w, &e) : fail(w, "out of memory");
  }
  free(scratch);
  return 0;
}

typedef enum cut_result {
  CUT_FAILED = -1,
  CUT_OFF_PREVIEW = 0,
  CUT_MADE = 1
} cut_result;

static cut_result cut_preview_frame(const float* aligned_rows, int line_count,
                                    int pixels_per_line, const ft_axes* axes,
                                    const ft_job_frame* f, preview_frame* cut,
                                    ft_err* e) {
  ft_develop_options co;
  long l0 = (long)((f->along_start_mm - axes->line_0_centre_along_mm) /
                     axes->mm_per_line +
                   0.5),
       l1 = (long)((f->along_start_mm +
                    f->along_length_mm -
                    axes->line_0_centre_along_mm) /
                     axes->mm_per_line +
                   0.5),
       c0 = (long)((f->across_start_mm - axes->pixel_0_centre_across_mm) /
                     axes->mm_per_pixel +
                   0.5),
       c1 = (long)((f->across_start_mm +
                    f->across_width_mm -
                    axes->pixel_0_centre_across_mm) /
                     axes->mm_per_pixel +
                   0.5);
  if(l0 < 0) l0 = 0;
  if(c0 < 0) c0 = 0;
  if(l1 > line_count) l1 = line_count;
  if(c1 > pixels_per_line) c1 = pixels_per_line;
  if(l1 - l0 < MIN_CUT_SIDE_PIXELS || c1 - c0 < MIN_CUT_SIDE_PIXELS)
    return CUT_OFF_PREVIEW;
  memset(&co, 0, sizeof co);
  co.crop_across_start_px = (int)c0;
  co.crop_along_start_line = (int)l0;
  co.crop_across_width_px = (int)(c1 - c0);
  co.crop_along_height_lines = (int)(l1 - l0);
  ft_init_image(&cut->image);
  ft_init_image(&cut->dust_removed);
  ft_init_image(&cut->noise_reduced);
  ft_init_image(&cut->stats_proxy);
  if(ft_crop_and_orient(aligned_rows, line_count, pixels_per_line, &co,
                        &cut->image, e) ||
     ft_make_share_proxy(&cut->image, &cut->stats_proxy, e)) {
    ft_free_image(&cut->image);
    ft_free_image(&cut->stats_proxy);
    return CUT_FAILED;
  }
  cut->frame = f->number;
  cut->balance_measured_for = NO_BALANCE;
  return CUT_MADE;
}

static int measure_frame_balance(ftw* w, const ft_job* j_or_null,
                                 const ft_emulsion* em, const ft_image* proxy,
                                 ft_print_roll* roll, ft_print_frame* pf) {
  const ft_image* one[1];
  float base[3];
  ft_err e;
  if(j_or_null &&
     (j_or_null->film == FT_FILM_SLIDE) != (em->mode == FT_RENDER_SLIDE))
    return fail(w, j_or_null->film == FT_FILM_SLIDE
                     ? "the strip is slide film; the emulsion prints "
                       "negatives"
                     : "the strip is negative film; the emulsion prints "
                       "slides");
  one[0] = proxy;
  if(ft_choose_share_base(
       j_or_null ? j_or_null->base_or_slide_black_density : NULL,
       j_or_null ? j_or_null->has_film_base : 0, one, 1, em->mode, base, NULL,
       &e) ||
     ft_measure_share_balance(em, base, proxy, roll, pf, &e))
    return fail_e(w, &e);
  return 0;
}

static balance_key find_balance_key(const ftw* w) {
  balance_key key = {ft_find_emulsion(w->print_file.emulsion),
                     w->film_base_generation};
  return key;
}

static bool is_same_balance(balance_key a, balance_key b) {
  return a.emulsion != NULL &&
         a.emulsion == b.emulsion &&
         a.film_base_generation == b.film_base_generation;
}

static int measure_preview_frame_balance_once(ftw* w, const ft_emulsion* em,
                                              int i) {
  preview_frame* p = &w->preview_frames[i];
  balance_key key = find_balance_key(w);
  if(is_same_balance(p->balance_measured_for, key)) return 0;
  p->balance_measured_for = NO_BALANCE;
  if(measure_frame_balance(w, &w->base_job, em, &p->stats_proxy,
                           &p->balance_roll, &p->balance_frame))
    return -1;
  p->balance_measured_for = key;
  return 0;
}

static const ft_image* choose_preview_pixels(ftw* w, preview_frame* p) {
  const ft_image* src = p->dust_removed.pixels ? &p->dust_removed : &p->image;
  ft_look_detail d = frame_detail_or_share_default(w, p->frame);
  size_t count = (size_t)src->width * src->height * 3, scratch_bytes;
  ft_image reduced;
  void* scratch;
  if(!w->stream_has_noise_profile || !(d.nr_sensor_sigmas > 0)) return src;
  if(p->noise_reduced.pixels &&
     p->noise_reduced_for.nr_sensor_sigmas == d.nr_sensor_sigmas &&
     p->noise_reduced_for.nr_chroma_times_sensor == d.nr_chroma_times_sensor)
    return &p->noise_reduced;
  ft_free_image(&p->noise_reduced);
  scratch_bytes = ft_get_noise_reduction_scratch_bytes(src->width, src->height);
  scratch = scratch_bytes ? malloc(scratch_bytes) : NULL;
  reduced = *src;
  reduced.pixels = malloc(count * sizeof *reduced.pixels);
  if(!reduced.pixels || (scratch_bytes && !scratch)) {
    free(scratch);
    ft_free_image(&reduced);
    fail(w, "out of memory");
    return NULL;
  }
  memcpy(reduced.pixels, src->pixels, count * sizeof *reduced.pixels);
  ft_reduce_sensor_noise(
    reduced.pixels, src->width, src->height, w->stream_noise_profile,
    d.nr_sensor_sigmas, d.nr_sensor_sigmas * d.nr_chroma_times_sensor, scratch);
  free(scratch);
  p->noise_reduced = reduced;
  p->noise_reduced_for = d;
  return &p->noise_reduced;
}

int ftw_preview_print(ftw* w, int frame, int long_edge, int* pw, int* ph) {
  const ft_emulsion* em;
  const ft_image* src;
  ft_image d;
  int i, rc;
  for(i = 0; i < w->preview_frame_count && w->preview_frames[i].frame != frame;
      i++);
  if(i == w->preview_frame_count)
    return fail(w, "no such frame in the preview");
  if(long_edge < 16) return fail(w, "display: too small");
  if(!(em = choose_print_emulsion(w)) ||
     measure_preview_frame_balance_once(w, em, i) ||
     !(src = choose_preview_pixels(w, &w->preview_frames[i])) ||
     resize_to_long_edge_never_up(w, src, long_edge, &d))
    return -1;
  rc = out_print_rgba(w, em, &w->preview_frames[i].balance_roll,
                      &w->preview_frames[i].balance_frame,
                      ft_get_print_clicks(&w->print_file, frame), &d,
                      ft_get_print_clockwise_degrees(&w->print_file, frame), pw,
                      ph);
  ft_free_image(&d);
  return rc;
}

int ftw_preview_px(void) { return FT_PREVIEW_PIXEL_COUNT; }

static int find_preview_slot_or_fail(ftw* w, int frame) {
  int i;
  for(i = 0; i < w->preview_frame_count && w->preview_frames[i].frame != frame;
      i++);
  if(i == w->preview_frame_count)
    return fail(w, "no such frame in the preview");
  return i;
}

int ftw_preview_frame(ftw* w, int frame) {
  int i = find_preview_slot_or_fail(w, frame);
  const ft_image* im;
  size_t k, n;
  if(i < 0) return -1;
  im = &w->preview_frames[i].image;
  n = (size_t)im->width * im->height * 3;
  qx_out_clear(&w->out);
  if(out_room(w, 2 * n)) return fail(w, "out of memory");
  for(k = 0; k < n; k++)
    ft_write_little_endian16(w->out.bytes + 2 * k,
                             ft_quantise_dng_sample(im->pixels[k]));
  qx_out_set_length(&w->out, 2 * n);
  snprintf(w->text, sizeof w->text, "columns=%u\nrows=%u\n",
           (unsigned)im->width, (unsigned)im->height);
  return 0;
}

int ftw_preview_dust(ftw* w, int frame, const unsigned char* rows, size_t n) {
  int i = find_preview_slot_or_fail(w, frame);
  preview_frame* p;
  size_t k, count;
  if(i < 0) return -1;
  p = &w->preview_frames[i];
  ft_free_image(&p->dust_removed);
  ft_free_image(&p->noise_reduced);
  if(!rows) return 0;
  count = (size_t)p->image.width * p->image.height * 3;
  if(n != 2 * count) return fail(w, "dust: not the frame's rows");
  p->dust_removed = p->image;
  p->dust_removed.pixels = malloc(count * sizeof *p->dust_removed.pixels);
  if(!p->dust_removed.pixels) return fail(w, "out of memory");
  for(k = 0; k < count; k++) {
    uint16_t v = ft_read_little_endian16(rows + 2 * k);
    float own = p->image.pixels[k];
    p->dust_removed.pixels[k] =
      v == ft_quantise_dng_sample(own) ? own : (float)v / DNG_SAMPLE_FULL_SCALE;
  }
  return 0;
}

int ftw_preview_dusted(ftw* w, int frame) {
  int i = find_preview_slot_or_fail(w, frame);
  if(i < 0) return -1;
  return w->preview_frames[i].dust_removed.pixels ? 1 : 0;
}

static void read_flat_meta(flat_field* f, const char* meta, size_t meta_n) {
  f->pixels_per_line = meta_whole_number_or_minus1(meta, meta_n, "px");
  f->first_pixel = meta_whole_number_or_minus1(meta, meta_n, "x");
  f->bin = meta_whole_number_or_minus1(meta, meta_n, "bin");
}

static void flat_free(flat_field* f) {
  free(f->dark_line);
  free(f->white_line);
  f->dark_line = f->white_line = NULL;
}

static int flat_begin(ftw* w, flat_field* f, const unsigned short* cal,
                      size_t lines, const char* faul, size_t faul_n) {
  ft_err e;
  f->faulty.count_per_channel[0] = f->faulty.count_per_channel[1] =
    f->faulty.count_per_channel[2] = 0;
  f->dark_line = malloc((size_t)f->pixels_per_line * 3 * sizeof *f->dark_line);
  f->white_line =
    malloc((size_t)f->pixels_per_line * 3 * sizeof *f->white_line);
  if(!f->dark_line || !f->white_line) {
    flat_free(f);
    return fail(w, "out of memory");
  }
  if(ft_split_calibration(cal, (uint32_t)lines, (uint32_t)f->pixels_per_line,
                          f->dark_line, f->white_line, &e)) {
    flat_free(f);
    return fail_e(w, &e);
  }
  if(faul && f->first_pixel >= 0)
    ft_parse_faulty_pixels(faul, faul_n, &f->faulty);
  return 0;
}

static int flatten_lines(flat_field* f, const unsigned short* raw, size_t lines,
                         float* transmittance_out) {
  ft_apply_flat_field(raw, (uint32_t)lines, (uint32_t)f->pixels_per_line,
                      f->dark_line, f->white_line, transmittance_out);
  if(!lines || !(f->faulty.count_per_channel[0] +
                 f->faulty.count_per_channel[1] +
                 f->faulty.count_per_channel[2]))
    return 0;
  return ft_repair_faulty_pixels(transmittance_out, (uint32_t)lines,
                                 (uint32_t)f->pixels_per_line, &f->faulty,
                                 (int32_t)f->first_pixel, (uint32_t)f->bin)
           ? -1
           : 0;
}

int ftw_live_begin(ftw* w, const unsigned short* cal, size_t cal_n, int px) {
  size_t line_bytes = px > 0 ? (size_t)px * RAW_BYTES_PER_PIXEL : 0;
  flat_free(&w->live_bar_flat);
  if(!cal || !line_bytes || cal_n % line_bytes || !(cal_n / line_bytes))
    return fail(w, "live: no calibration of whole lines");
  w->live_bar_flat.pixels_per_line = px;
  return flat_begin(w, &w->live_bar_flat, cal, cal_n / line_bytes, NULL, 0);
}

int ftw_live_rows(ftw* w, const unsigned short* raw, size_t n, int px) {
  size_t i, lines = px > 0 ? n / ((size_t)px * 3) : 0;
  unsigned char* o;
  float* t;
  if(px <= 0 || n % ((size_t)px * 3) || !lines) {
    snprintf(w->err, sizeof w->err, "live: not whole lines of %d px", px);
    return -1;
  }
  if(!w->live_bar_flat.dark_line || w->live_bar_flat.pixels_per_line != px)
    return fail(w, "live: no calibration for these lines");
  t = malloc(n * sizeof *t);
  qx_out_clear(&w->out);
  if(!t || out_room(w, lines * (size_t)px * 4)) {
    free(t);
    return fail(w, "out of memory");
  }
  flatten_lines(&w->live_bar_flat, raw, lines, t);
  o = w->out.bytes;
  for(i = 0; i < n; i++) {
    *o++ = (unsigned char)(pow(t[i], 1 / 2.2) * 255 + 0.5);
    if(i % 3 == 2) *o++ = 255;
  }
  free(t);
  qx_out_set_length(&w->out, lines * (size_t)px * 4);
  return (int)lines;
}

#define BALANCE_OVER_PROXY (-1L)

static void proxy_free(strip_proxy* p) {
  ft_free_image(&p->balance_image);
  free(p->dng_samples);
  p->dng_samples = NULL;
  p->dng_ppi = 0;
}

static int make_strip_proxy(ftw* w, strip_proxy* p) {
  ft_image strip;
  ft_err e;
  size_t count, i;
  double ppi;
  ft_init_image(&strip);
  strip.width = (uint32_t)w->stream_pixels_per_line;
  strip.height = (uint32_t)w->stream_row_count;
  strip.pixels = w->stream_rows;
  memset(p, 0, sizeof *p);
  ft_init_image(&p->balance_image);
  if(ft_make_share_proxy(&strip, &p->balance_image, &e)) return fail_e(w, &e);
  count = (size_t)p->balance_image.width * p->balance_image.height * 3;
  p->dng_samples = malloc(count * sizeof *p->dng_samples);
  if(!p->dng_samples) {
    proxy_free(p);
    return fail(w, "out of memory");
  }
  for(i = 0; i < count; i++) {
    p->dng_samples[i] = ft_quantise_dng_sample(p->balance_image.pixels[i]);
    p->balance_image.pixels[i] =
      (float)p->dng_samples[i] / DNG_SAMPLE_FULL_SCALE;
  }
  ppi = MM_PER_INCH /
        w->stream_axes.mm_per_line *
        p->balance_image.height /
        (double)w->stream_row_count;
  p->dng_ppi = ppi < 1 ? 1 : (uint32_t)lround(ppi);
  p->balance_image.output_ppi_or_0 = p->dng_ppi;
  return 0;
}

static int keep_new_strip_proxy(ftw* w) {
  strip_proxy made;
  if(make_strip_proxy(w, &made)) return -1;
  proxy_free(&w->proxy);
  w->proxy = made;
  w->strip_balance_measured_for = NO_BALANCE;
  return 0;
}

static int need_strip_proxy(ftw* w, const char* why) {
  if(w->proxy.balance_image.pixels) return 0;
  if(w->stream != NO_STREAM && w->stream_row_count >= 1)
    return keep_new_strip_proxy(w);
  return fail(w, why);
}

static int measure_strip_balance(ftw* w, const ft_emulsion* em) {
  const ft_job* j = &w->base_job;
  const ft_image* one[1];
  strip_proxy rows;
  const strip_proxy* source = &w->proxy;
  long over =
    w->proxy.balance_image.pixels ? BALANCE_OVER_PROXY : w->stream_row_count;
  float base[3];
  ft_err e;
  int rc;
  if(w->strip_balance_rows == over &&
     is_same_balance(w->strip_balance_measured_for, find_balance_key(w)))
    return 0;
  if((j->film == FT_FILM_SLIDE) != (em->mode == FT_RENDER_SLIDE))
    return fail(w, j->film == FT_FILM_SLIDE
                     ? "the strip is slide film; the emulsion prints "
                       "negatives"
                     : "the strip is negative film; the emulsion prints "
                       "slides");
  if(over != BALANCE_OVER_PROXY) {
    if(make_strip_proxy(w, &rows)) return -1;
    source = &rows;
  }
  one[0] = &source->balance_image;
  rc = ft_choose_share_base(j->base_or_slide_black_density, j->has_film_base,
                            one, 1, em->mode, base, NULL, &e) ||
       ft_measure_share_balance(em, base, &source->balance_image,
                                &w->strip_roll, &w->strip_frame, &e);
  if(source == &rows) proxy_free(&rows);
  if(rc) return fail_e(w, &e);
  w->strip_balance_rows = over;
  w->strip_balance_measured_for = find_balance_key(w);
  return 0;
}

int ftw_strip_print(ftw* w, int long_edge, int* pw, int* ph) {
  static const ft_cmyd none;
  const ft_emulsion* em;
  ft_image strip, d;
  int rc;
  if(w->stream == NO_STREAM || w->stream_row_count < 1)
    return fail(w, "strip: no preview rows");
  if(long_edge < 16) return fail(w, "display: too small");
  if(!(em = choose_print_emulsion(w)) || measure_strip_balance(w, em))
    return -1;
  ft_init_image(&strip);
  strip.width = (uint32_t)w->stream_pixels_per_line;
  strip.height = (uint32_t)w->stream_row_count;
  strip.pixels = w->stream_rows;
  if(resize_to_long_edge_never_up(w, &strip, long_edge, &d)) return -1;
  rc =
    out_print_rgba(w, em, &w->strip_roll, &w->strip_frame, none, &d, 0, pw, ph);
  ft_free_image(&d);
  return rc ? rc : (int)w->stream_row_count;
}

static void jpeg_free(frame_jpeg* j) {
  if(!j) return;
  flat_free(&j->flat);
  free(j->flat_line);
  free(j->line_ring);
  free(j->row);
  free(j->row_bytes);
  ft_free_print_render(j->print_render);
  ft_free_jpeg_stream(j->jpeg_stream);
  free(j->thumb_row_sums);
  free(j->frame_columns_per_thumb_column);
  free(j->thumb_row_average);
  free(j->thumb_row_bytes);
  ft_free_jpeg_stream(j->thumb_jpeg_stream);
  free(j->thumb_file);
  free(j->noise_stream_memory);
  if(j->balance_boxes) box_free(j->balance_boxes);
  free(j->balance_boxes);
  free(j);
}

static int has_cal_noise_profile(const unsigned short* cal, size_t lines,
                                 long px, double profile[6]) {
  ft_err e;
  return ft_measure_noise_profile((const uint16_t*)cal, (uint32_t)lines,
                                  (uint32_t)px, profile, &e) != FT_NOISE_NONE;
}

static int32_t jpeg_sink_to_out(void* context, const uint8_t* bytes,
                                size_t length) {
  ftw* w = context;
  if(out_room(w, length)) return -1;
  memcpy(w->out.bytes + w->out.length, bytes, length);
  qx_out_set_length(&w->out, w->out.length + length);
  return 0;
}

static int32_t thumb_sink_to_file(void* context, const uint8_t* bytes,
                                  size_t length) {
  frame_jpeg* j = context;
  if(j->thumb_file_length + length > j->thumb_file_capacity) {
    size_t capacity = j->thumb_file_capacity ? j->thumb_file_capacity : 16384;
    unsigned char* grown;
    while(capacity < j->thumb_file_length + length) capacity *= 2;
    grown = realloc(j->thumb_file, capacity);
    if(!grown) return -1;
    j->thumb_file = grown;
    j->thumb_file_capacity = capacity;
  }
  memcpy(j->thumb_file + j->thumb_file_length, bytes, length);
  j->thumb_file_length += length;
  return 0;
}

static int64_t thumb_column_of(const frame_jpeg* j, int64_t frame_column) {
  return frame_column * j->thumb_width / j->column_count;
}

static int thumb_begin(ftw* w, frame_jpeg* j, int long_edge,
                       const ft_jpeg_settings* frame_settings) {
  ft_jpeg_settings set = *frame_settings;
  uint32_t width = (uint32_t)j->column_count, height = (uint32_t)j->row_count;
  long long_side =
    j->column_count > j->row_count ? (long)j->column_count : j->row_count;
  ft_err e;
  int c;
  if(long_edge < long_side)
    ft_get_resized_size((uint32_t)j->column_count, (uint32_t)j->row_count,
                        (double)long_edge / long_side, &width, &height);
  j->thumb_width = (int)width;
  j->thumb_height = (int)height;
  j->thumb_row_sums = calloc((size_t)width * 3, sizeof *j->thumb_row_sums);
  j->frame_columns_per_thumb_column =
    calloc(width, sizeof *j->frame_columns_per_thumb_column);
  j->thumb_row_average =
    malloc((size_t)width * 3 * sizeof *j->thumb_row_average);
  j->thumb_row_bytes = malloc((size_t)width * 3);
  if(!j->thumb_row_sums ||
     !j->frame_columns_per_thumb_column ||
     !j->thumb_row_average ||
     !j->thumb_row_bytes)
    return fail(w, "out of memory");
  for(c = 0; c < j->column_count; c++)
    j->frame_columns_per_thumb_column[thumb_column_of(j, c)]++;
  set.comment = NULL;
  set.ppi = frame_settings->ppi * j->thumb_width / j->column_count;
  if(ft_begin_jpeg_stream(width, height, &set, thumb_sink_to_file, j,
                          &j->thumb_jpeg_stream, &e))
    return fail_e(w, &e);
  return 0;
}

static int thumb_add(ftw* w, frame_jpeg* j, long frame_row) {
  long thumb_row = (long)((int64_t)frame_row * j->thumb_height / j->row_count);
  long next_frame_row_thumb_row =
    (long)((int64_t)(frame_row + 1) * j->thumb_height / j->row_count);
  size_t n = (size_t)j->thumb_width * 3, c, k;
  ft_err e;
  for(c = 0; c < (size_t)j->column_count; c++) {
    size_t column = (size_t)thumb_column_of(j, (int64_t)c);
    for(k = 0; k < 3; k++)
      j->thumb_row_sums[column * 3 + k] += j->row[c * 3 + k];
  }
  j->thumb_frame_rows_summed++;
  if(frame_row + 1 < j->row_count && next_frame_row_thumb_row == thumb_row)
    return 0;
  for(c = 0; c < n; c++) {
    double count = (double)j->thumb_frame_rows_summed *
                   j->frame_columns_per_thumb_column[c / 3];
    j->thumb_row_average[c] = (float)(j->thumb_row_sums[c] / count);
    j->thumb_row_sums[c] = 0;
  }
  j->thumb_frame_rows_summed = 0;
  ft_apply_output(w->jpeg_output, j->thumb_row_average, j->thumb_row_average,
                  (size_t)j->thumb_width);
  ft_quantise_output8(j->thumb_row_average, j->thumb_row_bytes,
                      (size_t)j->thumb_width,
                      (size_t)thumb_row * (size_t)j->thumb_width);
  if(ft_push_jpeg_rows(j->thumb_jpeg_stream, j->thumb_row_bytes, 1, &e))
    return fail_e(w, &e);
  return 0;
}

static const int EXIF_ORIENTATION_MATRICES[9][4] = {
  {1, 0, 0, 1}, {1, 0, 0, 1},  {-1, 0, 0, 1},  {-1, 0, 0, -1}, {1, 0, 0, -1},
  {0, 1, 1, 0}, {0, -1, 1, 0}, {0, -1, -1, 0}, {0, 1, -1, 0}};

static uint32_t exif_orientation_after_turn(uint16_t stored, int degrees) {
  static const int TURNS_CLOCKWISE[4][4] = {
    {1, 0, 0, 1}, {0, -1, 1, 0}, {-1, 0, 0, -1}, {0, 1, -1, 0}};
  const int* t = TURNS_CLOCKWISE[((degrees / 90) % 4 + 4) % 4];
  const int* s =
    EXIF_ORIENTATION_MATRICES[stored >= 1 && stored <= 8 ? stored : 1];
  int turned[4] = {t[0] * s[0] + t[1] * s[2], t[0] * s[1] + t[1] * s[3],
                   t[2] * s[0] + t[3] * s[2], t[2] * s[1] + t[3] * s[3]};
  uint32_t orientation;
  for(orientation = 1; orientation <= 8; orientation++)
    if(memcmp(EXIF_ORIENTATION_MATRICES[orientation], turned, sizeof turned) ==
       0)
      return orientation;
  return 1;
}

static uint32_t exif_orientation_for_turn(int degrees) {
  return exif_orientation_after_turn(
    FT_DNG_STREAM_ORIENTATION_ROWS_ARE_SCAN_LINES, degrees);
}

static int add_defects_to_faulty_pixels(flat_field* f, const ft_defects* d) {
  uint32_t i, c;
  for(i = 0; d && i < d->count; i++) {
    for(c = 0; c < 3; c++) {
      if(!(d->channel_bits[i] & (1u << c))) continue;
      if(f->faulty.count_per_channel[c] == FT_FAULTY_PIXELS_PER_CHANNEL_MAX)
        return -1;
      f->faulty.ccd_pixels[c][f->faulty.count_per_channel[c]++] =
        d->ccd_pixel[i];
    }
  }
  return 0;
}

static ft_look_detail frame_detail_or_share_default(const ftw* w, int frame) {
  int i;
  for(i = 0; i < w->frame_detail_count; i++)
    if(w->frame_details[i].frame == frame) return w->frame_details[i].detail;
  return ft_share_detail;
}

static int is_noise_reduction_on(const frame_jpeg* j) {
  return j->has_noise_profile && j->noise_reduction.nr_sensor_sigmas > 0;
}

int ftw_detail(ftw* w, int frame, double nr_sensor, double nr_chroma) {
  ft_look_detail d = ft_share_detail;
  int i;
  if(!(nr_sensor >= 0 && nr_sensor <= 16 && nr_chroma >= 0 && nr_chroma <= 16))
    return fail(w, "detail: a strength from 0 to 16");
  d.nr_sensor_sigmas = nr_sensor;
  d.nr_chroma_times_sensor = nr_chroma;
  for(i = 0; i < w->frame_detail_count && w->frame_details[i].frame != frame;
      i++);
  if(i == w->frame_detail_count) {
    if(w->frame_detail_count == FT_MAX_FRAMES_PER_STRIP) {
      memmove(w->frame_details, w->frame_details + 1,
              (FT_MAX_FRAMES_PER_STRIP - 1) * sizeof w->frame_details[0]);
      w->frame_detail_count--;
    }
    i = w->frame_detail_count++;
  }
  w->frame_details[i].frame = frame;
  w->frame_details[i].detail = d;
  return 0;
}

static int open_frame_jpeg(ftw* w, frame_jpeg* j, const ft_emulsion* em,
                           const ft_print_roll* roll, const ft_print_frame* fr,
                           double ppi, int thumb_long_edge) {
  static const ft_look_detail no_detail;
  ft_jpeg_settings set;
  ft_print_auto automatic;
  ft_cmyd clicks;
  unsigned char* icc;
  ft_err e;
  int rot, len, rc = 0;
  j->emulsion_as_begun = *em;
  if(em->print_parameters == &w->print_finish) {
    j->finish_as_begun = w->print_finish;
    j->emulsion_as_begun.print_parameters = &j->finish_as_begun;
  }
  j->emulsion = &j->emulsion_as_begun;
  j->noise_reduction = frame_detail_or_share_default(w, j->frame);
  j->row = malloc((size_t)j->column_count * 3 * sizeof *j->row);
  j->row_bytes = malloc((size_t)j->column_count * 3);
  icc = malloc(FT_ICC_MAX_BYTES);
  if(!j->row || !j->row_bytes || !icc) {
    free(icc);
    return fail(w, "out of memory");
  }
  clicks = ft_get_print_clicks(&w->print_file, j->frame);
  rot = ft_get_print_clockwise_degrees(&w->print_file, j->frame);
  if(ft_make_print_recipe(em, roll, fr, clicks, &j->recipe, &automatic, NULL,
                          &e))
    rc = fail_e(w, &e);
  if(!rc) {
    len = ft_format_share_print_text(
      j->text, sizeof j->text, em, j->frame, clicks, &automatic, &j->recipe,
      is_noise_reduction_on(j) ? &j->noise_reduction : &no_detail);
    if(rot && len >= 0 && len < (int)sizeof j->text)
      len += snprintf(j->text + len, sizeof j->text - (size_t)len,
                      "rotate=%d\n", rot);
    if(len < 0 || len >= (int)sizeof j->text)
      rc = fail(w, "print text too long");
  }
  if(!rc) {
    ft_init_jpeg_settings(&set);
    set.ppi = ppi;
    set.icc_profile = icc;
    set.icc_profile_length =
      ft_build_icc_profile(FT_SPACE_SRGB, icc, FT_ICC_MAX_BYTES);
    set.comment = j->text;
    set.orientation = exif_orientation_for_turn(rot);
    qx_out_clear(&w->out);
    if(ft_begin_jpeg_stream((uint32_t)j->column_count, (uint32_t)j->row_count,
                            &set, jpeg_sink_to_out, w, &j->jpeg_stream, &e))
      rc = fail_e(w, &e);
  }
  if(!rc && thumb_long_edge > 0) rc = thumb_begin(w, j, thumb_long_edge, &set);
  free(icc);
  return rc;
}

int ftw_jpeg_begin(ftw* w, int frame, const unsigned short* cal, size_t cal_n,
                   const char* faul, size_t faul_n, const char* meta,
                   size_t meta_n, const char* defects, size_t defects_n,
                   int thumb_long_edge) {
  static ft_share_metadata m;
  static ft_defects dfx;
  const ft_emulsion* em;
  int64_t box[FT_SHARE_BOX_COUNT];
  frame_jpeg* j;
  ft_err e;
  int slot, pv, rc;
  size_t row;

  if(!(em = choose_print_emulsion(w))) return -1;
  if(thumb_long_edge < 0) return fail(w, "jpeg: a thumb's long edge is >= 0");
  for(pv = 0;
      pv < w->preview_frame_count && w->preview_frames[pv].frame != frame;
      pv++);
  if(pv == w->preview_frame_count)
    return fail(w, "jpeg: the frame is not in the preview (its balance)");
  if(measure_preview_frame_balance_once(w, em, pv)) return -1;
  if(ft_parse_share_metadata(meta, meta_n, &m, &e)) return fail_e(w, &e);
  if(defects && ft_parse_defects(defects, defects_n, &dfx, &e))
    return fail_e(w, &e);
  if(ft_locate_share_frame(&m, (uint32_t)frame, box, &e)) return fail_e(w, &e);
  row = (size_t)m.pixels_per_line * RAW_BYTES_PER_PIXEL;
  if(!cal || cal_n % row || !(cal_n / row))
    return fail(w, "jpeg: no calibration of whole lines");
  for(slot = 0; slot < FT_MAX_FRAMES_PER_STRIP; slot++) {
    if(w->frame_jpegs[slot] && w->frame_jpegs[slot]->frame == frame)
      return fail(w, "jpeg: that frame is open already");
  }
  for(slot = 0; slot < FT_MAX_FRAMES_PER_STRIP && w->frame_jpegs[slot]; slot++);
  if(slot == FT_MAX_FRAMES_PER_STRIP)
    return fail(w, "jpeg: too many frames open");
  if(compile_jpeg_output_once(w)) return -1;
  j = calloc(1, sizeof *j);
  if(!j) return fail(w, "out of memory");
  j->frame = frame;
  j->flat.pixels_per_line = m.pixels_per_line;
  j->flat.first_pixel = (long)m.first_output_pixel_across;
  j->flat.bin = m.bin;
  j->rgb_row_offset_lines = FT_CCD_ROW_SPACING_LINES_AT_BIN_1 / m.bin;
  j->first_row = (long)box[FT_SHARE_BOX_FIRST_ALIGNED_ROW];
  j->row_count = (long)box[FT_SHARE_BOX_ROWS];
  j->first_column = (int)box[FT_SHARE_BOX_FIRST_COLUMN];
  j->column_count = (int)box[FT_SHARE_BOX_COLUMNS];
  j->flat_line =
    malloc((size_t)j->flat.pixels_per_line * 3 * sizeof *j->flat_line);
  j->line_ring = malloc((size_t)(2 * j->rgb_row_offset_lines + 1) *
                        j->column_count *
                        3 *
                        sizeof *j->line_ring);
  if(!j->flat_line || !j->line_ring) {
    jpeg_free(j);
    return fail(w, "out of memory");
  }
  rc = flat_begin(w, &j->flat, cal, cal_n / row, faul, faul ? faul_n : 0);
  if(!rc && add_defects_to_faulty_pixels(&j->flat, defects ? &dfx : NULL))
    rc = fail(w, "jpeg: too many faulty pixels in a channel");
  j->has_noise_profile = has_cal_noise_profile(
    cal, cal_n / row, (long)m.pixels_per_line, j->noise_profile);
  if(!rc)
    rc = open_frame_jpeg(w, j, em, &w->preview_frames[pv].balance_roll,
                         &w->preview_frames[pv].balance_frame, m.ppi,
                         thumb_long_edge);
  if(rc) {
    jpeg_free(j);
    return -1;
  }
  w->frame_jpegs[slot] = j;
  return slot + 1;
}

static frame_jpeg* jpeg_at(ftw* w, int handle) {
  if(handle < 1 ||
     handle > FT_MAX_FRAMES_PER_STRIP ||
     !w->frame_jpegs[handle - 1]) {
    fail(w, "jpeg: no such handle");
    return NULL;
  }
  return w->frame_jpegs[handle - 1];
}

static int print_row_into_jpeg(ftw* w, frame_jpeg* j) {
  ft_err e;
  if(!j->print_render) {
    j->print_render = ft_new_print_render();
    if(!j->print_render) return fail(w, "out of memory");
    if(ft_compile_print(j->emulsion, &j->recipe, j->print_render, &e))
      return fail_e(w, &e);
  }
  ft_apply_print(j->print_render, j->row, j->row, (size_t)j->column_count);
  if(j->thumb_jpeg_stream && thumb_add(w, j, j->rows_printed)) return -1;
  ft_apply_output(w->jpeg_output, j->row, j->row, (size_t)j->column_count);
  ft_quantise_output8(j->row, j->row_bytes, (size_t)j->column_count,
                      (size_t)j->rows_printed * (size_t)j->column_count);
  if(ft_push_jpeg_rows(j->jpeg_stream, j->row_bytes, 1, &e))
    return fail_e(w, &e);
  j->rows_printed++;
  if(j->rows_printed == j->row_count) {
    ft_free_print_render(j->print_render);
    j->print_render = NULL;
  }
  return 0;
}

typedef struct noise_reduced_row_target {
  ftw* w;
  frame_jpeg* j;
  int is_failed;
} noise_reduced_row_target;

static int32_t print_reduced(void* context, const float* row) {
  noise_reduced_row_target* t = context;
  memcpy(t->j->row, row, (size_t)t->j->column_count * 3 * sizeof *t->j->row);
  if(print_row_into_jpeg(t->w, t->j) == 0) return 0;
  t->is_failed = 1;
  return -1;
}

static int reduce_then_print_row(ftw* w, frame_jpeg* j) {
  noise_reduced_row_target t = {w, j, 0};
  if(!is_noise_reduction_on(j)) return print_row_into_jpeg(w, j);
  if(!j->noise_stream_memory) {
    j->noise_stream_memory =
      malloc(ft_get_nr_stream_bytes((uint32_t)j->column_count));
    if(!j->noise_stream_memory) return fail(w, "out of memory");
    ft_begin_nr_stream(&j->noise_stream, (uint32_t)j->column_count,
                       (uint32_t)j->row_count, j->noise_profile,
                       j->noise_reduction.nr_sensor_sigmas,
                       j->noise_reduction.nr_sensor_sigmas *
                         j->noise_reduction.nr_chroma_times_sensor,
                       j->noise_stream_memory);
  }
  if(ft_push_nr_stream_row(&j->noise_stream, j->row, print_reduced, &t))
    return t.is_failed ? -1 : fail(w, "noise reduction: a row past the frame");
  if(j->rows_printed == j->row_count) {
    free(j->noise_stream_memory);
    j->noise_stream_memory = NULL;
  }
  return 0;
}

static int print_aligned_row(ftw* w, frame_jpeg* j, long aligned_row) {
  size_t s = (size_t)(2 * j->rgb_row_offset_lines + 1),
         n = (size_t)j->column_count * 3, c;
  const float* red =
    j->line_ring +
    (size_t)((aligned_row + 2 * j->rgb_row_offset_lines) % (long)s) * n;
  const float* green =
    j->line_ring +
    (size_t)((aligned_row + j->rgb_row_offset_lines) % (long)s) * n;
  const float* blue = j->line_ring + (size_t)(aligned_row % (long)s) * n;
  for(c = 0; c < n; c += 3) {
    j->row[c] = red[c];
    j->row[c + 1] = green[c + 1];
    j->row[c + 2] = blue[c + 2];
  }
  return reduce_then_print_row(w, j);
}

int ftw_jpeg_lines(ftw* w, int handle, const unsigned short* raw, size_t n) {
  frame_jpeg* j = jpeg_at(w, handle);
  size_t row, lines, i;
  if(!j) return -1;
  row = (size_t)j->flat.pixels_per_line * 3;
  if(n % (row * 2)) return fail(w, "jpeg: not whole lines");
  lines = n / (row * 2);
  qx_out_clear(&w->out);
  for(i = 0; i < lines && j->rows_printed < j->row_count; i++) {
    long l = j->raw_lines_seen++, a = l - 2 * j->rgb_row_offset_lines;
    if(l < j->first_row) continue;
    if(flatten_lines(&j->flat, raw + i * row, 1, j->flat_line))
      return fail(w, "out of memory");
    memcpy(j->line_ring + (size_t)(l % (2 * j->rgb_row_offset_lines + 1)) *
                            j->column_count *
                            3,
           j->flat_line + (size_t)j->first_column * 3,
           (size_t)j->column_count * 3 * sizeof *j->flat_line);
    if(a >= j->first_row && print_aligned_row(w, j, a)) return -1;
  }
  return (int)(j->row_count - j->rows_printed);
}

static int finish_jpeg_and_thumb(ftw* w, frame_jpeg* j) {
  ft_err e;
  size_t jpeg_bytes = 0;
  int rc = 0;
  qx_out_clear(&w->out);
  if(ft_end_jpeg_stream(j->jpeg_stream, &e)) {
    rc = fail_e(w, &e);
  } else if(j->thumb_jpeg_stream &&
            ft_end_jpeg_stream(j->thumb_jpeg_stream, &e)) {
    rc = fail_e(w, &e);
  } else {
    jpeg_bytes = w->out.length;
    if(j->thumb_file_length && out_room(w, j->thumb_file_length)) {
      rc = fail(w, "out of memory");
    } else if(j->thumb_file_length) {
      memcpy(w->out.bytes + w->out.length, j->thumb_file, j->thumb_file_length);
      qx_out_set_length(&w->out, w->out.length + j->thumb_file_length);
    }
    snprintf(w->text, sizeof w->text, "%s", j->text);
  }
  return rc ? rc : (int)jpeg_bytes;
}

int ftw_jpeg_end(ftw* w, int handle) {
  frame_jpeg* j = jpeg_at(w, handle);
  int rc;
  if(!j) return -1;
  rc = finish_jpeg_and_thumb(w, j);
  jpeg_free(j);
  w->frame_jpegs[handle - 1] = NULL;
  return rc;
}

int ftw_jpeg_abort(ftw* w, int handle) {
  frame_jpeg* j = jpeg_at(w, handle);
  if(!j) return -1;
  jpeg_free(j);
  w->frame_jpegs[handle - 1] = NULL;
  return 0;
}

static void dng_free(frame_dng* d) {
  if(!d) return;
  free(d->flatfield_core);
  free(d->flatfield_ring);
  free(d);
}

static int copy_dng_description_and_date(
  ftw* w, const char* description, size_t description_n, const char* date_time,
  size_t date_time_n, char text[FT_DNG_STREAM_DESCRIPTION_MAX],
  char stamp[DNG_DATE_TIME_BYTES]) {
  if(description_n >= FT_DNG_STREAM_DESCRIPTION_MAX)
    return fail(w, "dng: description too long");
  if(date_time_n != 0 && date_time_n != DNG_DATE_TIME_BYTES - 1)
    return fail(w, "dng: the date is YYYY:MM:DD HH:MM:SS");
  if(description_n) memcpy(text, description, description_n);
  text[description_n] = 0;
  if(date_time_n) memcpy(stamp, date_time, date_time_n);
  stamp[date_time_n] = 0;
  return 0;
}

static uint16_t dng_orientation_as_print(ftw* w, int frame) {
  if(frame == WHOLE_WINDOW_FRAME || !w->has_print)
    return FT_DNG_STREAM_ORIENTATION_ROWS_ARE_SCAN_LINES;
  return (uint16_t)exif_orientation_for_turn(
    ft_get_print_clockwise_degrees(&w->print_file, frame));
}

int ftw_dng_begin(ftw* w, int frame, const unsigned short* cal, size_t cal_n,
                  const char* faul, size_t faul_n, const char* meta,
                  size_t meta_n, const char* description, size_t description_n,
                  const char* date_time, size_t date_time_n) {
  static ft_share_metadata m;
  char text[FT_DNG_STREAM_DESCRIPTION_MAX], stamp[DNG_DATE_TIME_BYTES];
  const unsigned char* cb = (const unsigned char*)(const void*)cal;
  ft_dng_stream_info info;
  double profile[6];
  int64_t box[FT_SHARE_BOX_COUNT];
  long px, x, bin, ppi, lines;
  size_t row, core_n, ring_n, at, hl;
  frame_dng* d;
  ft_err e;
  int slot, rc = 0;

  if(copy_dng_description_and_date(w, description, description_n, date_time,
                                   date_time_n, text, stamp))
    return -1;
  if(frame == WHOLE_WINDOW_FRAME) {
    px = meta_whole_number_or_minus1(meta, meta_n, "px");
    x = meta_whole_number_or_minus1(meta, meta_n, "x");
    bin = meta_whole_number_or_minus1(meta, meta_n, "bin");
    ppi = meta_whole_number_or_minus1(meta, meta_n, "ppi");
    lines = meta_whole_number_or_minus1(meta, meta_n, "lines");
    if(px < 1 || x < 0 || bin < 1 || ppi < 1 || lines < 1)
      return fail(w, "dng: the window's px, x, bin, ppi and lines");
    box[FT_SHARE_BOX_FIRST_ALIGNED_ROW] = 0;
    box[FT_SHARE_BOX_FIRST_COLUMN] = 0;
    box[FT_SHARE_BOX_ROWS] =
      lines - 2 * (FT_CCD_ROW_SPACING_LINES_AT_BIN_1 / bin);
    box[FT_SHARE_BOX_COLUMNS] = px;
    if(box[FT_SHARE_BOX_ROWS] < 1)
      return fail(w, "dng: no rows after the realign");
  } else {
    if(ft_parse_share_metadata(meta, meta_n, &m, &e)) return fail_e(w, &e);
    if(ft_locate_share_frame(&m, (uint32_t)frame, box, &e))
      return fail_e(w, &e);
    px = m.pixels_per_line;
    x = (long)m.first_output_pixel_across;
    bin = m.bin;
    ppi = lround(m.ppi);
  }
  for(slot = 0; slot < FT_MAX_FRAMES_PER_STRIP; slot++) {
    if(w->frame_dngs[slot] && w->frame_dngs[slot]->frame == frame)
      return fail(w, "dng: that frame is open already");
  }
  for(slot = 0; slot < FT_MAX_FRAMES_PER_STRIP && w->frame_dngs[slot]; slot++);
  if(slot == FT_MAX_FRAMES_PER_STRIP)
    return fail(w, "dng: too many frames open");
  row = (size_t)px * RAW_BYTES_PER_PIXEL;
  if(!cal || cal_n % row || !(cal_n / row))
    return fail(w, "dng: no calibration of whole lines");
  core_n = ft_flatfield_core_bytes((uint32_t)px, (uint32_t)bin);
  ring_n = ft_flatfield_ring_bytes((uint32_t)px, (uint32_t)bin);
  if(!core_n || !ring_n) return fail(w, "dng: the window's px or bin");
  d = calloc(1, sizeof *d);
  if(!d) return fail(w, "out of memory");
  d->frame = frame;
  d->first_row = (long)box[FT_SHARE_BOX_FIRST_ALIGNED_ROW];
  d->first_column = (long)box[FT_SHARE_BOX_FIRST_COLUMN];
  d->row_count = (long)box[FT_SHARE_BOX_ROWS];
  d->column_count = (long)box[FT_SHARE_BOX_COLUMNS];
  d->flatfield_core = malloc(core_n);
  d->flatfield_ring = malloc(ring_n);
  if(!d->flatfield_core || !d->flatfield_ring) rc = fail(w, "out of memory");
  if(!rc && ft_flatfield_init(&d->flatfield, d->flatfield_core, core_n,
                              d->flatfield_ring, ring_n, (uint32_t)px,
                              (uint32_t)bin, (int32_t)x, &e))
    rc = fail_e(w, &e);
  if(!rc && faul)
    ft_flatfield_faulty_pixels(&d->flatfield, (const uint8_t*)faul,
                               (uint32_t)faul_n);
  for(at = 0; !rc && at < cal_n; at += row) {
    if(ft_flatfield_calibration_line(&d->flatfield, cb + at, (uint32_t)row, &e))
      rc = fail_e(w, &e);
  }
  if(!rc && ft_flatfield_calibration_done(&d->flatfield, &e))
    rc = fail_e(w, &e);
  if(!rc) {
    info.width = (uint32_t)d->column_count;
    info.height = (uint32_t)d->row_count;
    info.ppi = (uint32_t)ppi;
    info.description_or_empty = text;
    info.date_time_exif_or_empty = stamp;
    info.orientation = dng_orientation_as_print(w, frame);
    info.noise_profile_or_null =
      has_cal_noise_profile(cal, cal_n / row, px, profile) ? profile : NULL;
    if(ft_dng_stream_init(&d->dng, &info, &e)) rc = fail_e(w, &e);
  }
  if(!rc) {
    hl = ft_dng_stream_header_length(&d->dng);
    qx_out_clear(&w->out);
    if(out_room(w, hl)) {
      rc = fail(w, "out of memory");
    } else {
      ft_dng_stream_read_header(&d->dng, 0, w->out.bytes, (uint32_t)hl);
      qx_out_set_length(&w->out, hl);
      ft_sha256_begin(&d->digest_of_bytes_out);
      ft_sha256_add(&d->digest_of_bytes_out, w->out.bytes, hl);
      d->bytes_out = hl;
    }
  }
  if(rc) {
    dng_free(d);
    return -1;
  }
  snprintf(w->text, sizeof w->text, "box=%ld %ld %ld %ld\nppi=%ld\n",
           d->first_row, d->first_column, d->row_count, d->column_count, ppi);
  w->frame_dngs[slot] = d;
  return slot + 1;
}

static frame_dng* dng_at(ftw* w, int handle) {
  if(handle < 1 ||
     handle > FT_MAX_FRAMES_PER_STRIP ||
     !w->frame_dngs[handle - 1]) {
    fail(w, "dng: no such handle");
    return NULL;
  }
  return w->frame_dngs[handle - 1];
}

int ftw_dng_lines(ftw* w, int handle, const unsigned short* raw, size_t n) {
  frame_dng* d = dng_at(w, handle);
  const unsigned char* rb = (const unsigned char*)(const void*)raw;
  size_t row, lines, i, bytes;
  ft_err e;
  if(!d) return -1;
  row = (size_t)d->flatfield.values_per_line * 2;
  if(n % row) return fail(w, "dng: not whole lines");
  lines = n / row;
  bytes = (size_t)d->column_count * FT_DNG_STREAM_PIXEL_BYTES;
  qx_out_clear(&w->out);
  for(i = 0; i < lines && d->rows_out < d->row_count; i++) {
    int32_t rows_ready =
      ft_flatfield_image_line(&d->flatfield, rb + i * row, (uint32_t)row, &e);
    long a;
    if(rows_ready < 0) return fail_e(w, &e);
    if(rows_ready == 0) continue;
    a = d->aligned_rows_out++;
    if(a < d->first_row) continue;
    if(out_room(w, bytes)) return fail(w, "out of memory");
    ft_dng_stream_read_row(
      d->flatfield.corrected_line + (size_t)d->first_column * 3, 0,
      w->out.bytes + w->out.length, (uint32_t)bytes);
    ft_sha256_add(&d->digest_of_bytes_out, w->out.bytes + w->out.length, bytes);
    d->bytes_out += bytes;
    qx_out_set_length(&w->out, w->out.length + bytes);
    d->rows_out++;
  }
  return (int)(d->row_count - d->rows_out);
}

int ftw_dng_end(ftw* w, int handle) {
  frame_dng* d = dng_at(w, handle);
  uint8_t digest[FT_SHA256_DIGEST_BYTES];
  char hex[FT_SHA256_HEX_BYTES];
  int rc = 0;
  if(!d) return -1;
  qx_out_clear(&w->out);
  if(d->rows_out < d->row_count) {
    snprintf(w->err, sizeof w->err, "dng: %ld of %ld rows", d->rows_out,
             d->row_count);
    rc = -1;
  } else {
    ft_sha256_end(&d->digest_of_bytes_out, digest);
    ft_sha256_hex(digest, hex);
    rc = outf(w,
              "{\"sha256\":\"%s\",\"bytes\":%llu,\"columns\":%ld,"
              "\"rows\":%ld}",
              hex, (unsigned long long)d->bytes_out, d->column_count,
              d->row_count);
  }
  dng_free(d);
  w->frame_dngs[handle - 1] = NULL;
  return rc;
}

int ftw_dng_abort(ftw* w, int handle) {
  frame_dng* d = dng_at(w, handle);
  if(!d) return -1;
  dng_free(d);
  w->frame_dngs[handle - 1] = NULL;
  return 0;
}

static void box_init(box_average* b) {
  memset(b, 0, sizeof *b);
  ft_init_image(&b->image);
}

static void box_reset(box_average* b) {
  ft_free_image(&b->image);
  ft_init_image(&b->image);
  free(b->row_sums);
  b->row_sums = NULL;
  b->box_row = 0;
  b->dng_rows_summed = b->dng_rows_in = 0;
}

static void box_free(box_average* b) {
  box_reset(b);
  free(b->box_column_of);
  free(b->dng_columns_per_box);
  box_init(b);
}

static int box_begin(box_average* b, long dng_rows, int dng_columns,
                     int box_columns, int box_rows) {
  int x;
  box_init(b);
  b->dng_rows = dng_rows;
  b->dng_columns = dng_columns;
  b->box_columns = box_columns;
  b->add_dng_rows_to_boxes = box_rows;
  b->box_column_of = malloc((size_t)dng_columns * sizeof *b->box_column_of);
  b->dng_columns_per_box =
    calloc((size_t)box_columns, sizeof *b->dng_columns_per_box);
  if(!b->box_column_of || !b->dng_columns_per_box) {
    box_free(b);
    return -1;
  }
  for(x = 0; x < dng_columns; x++) {
    b->box_column_of[x] = (int)((int64_t)x * box_columns / dng_columns);
    b->dng_columns_per_box[b->box_column_of[x]]++;
  }
  return 0;
}

static void put_box_row_average(box_average* b) {
  float* o = b->image.pixels + (size_t)b->box_row * b->box_columns * 3;
  double* t = b->row_sums;
  int x, k;
  for(x = 0; x < b->box_columns; x++)
    for(k = 0; k < 3; k++)
      o[x * 3 + k] = (float)(t[x * 3 + k] / ((double)b->dng_rows_summed *
                                             b->dng_columns_per_box[x]));
  memset(t, 0, (size_t)b->box_columns * 3 * sizeof *t);
  b->dng_rows_summed = 0;
}

static int add_dng_rows_to_boxes(box_average* b, const unsigned char* rows,
                                 size_t count) {
  size_t row_bytes = (size_t)b->dng_columns * FT_DNG_STREAM_PIXEL_BYTES, i;
  ft_err e;
  int x, k;
  if(!b->image.pixels) {
    b->row_sums = calloc((size_t)b->box_columns * 3, sizeof *b->row_sums);
    if(!b->row_sums ||
       ft_allocate_image(&b->image, (uint32_t)b->box_columns,
                         (uint32_t)b->add_dng_rows_to_boxes, &e))
      return -1;
  }
  for(i = 0; i < count && b->dng_rows_in < b->dng_rows; i++) {
    const unsigned char* r = rows + i * row_bytes;
    int at =
      (int)((int64_t)b->dng_rows_in * b->add_dng_rows_to_boxes / b->dng_rows);
    if(b->dng_rows_summed && at != b->box_row) put_box_row_average(b);
    b->box_row = at;
    for(x = 0; x < b->dng_columns; x++) {
      double* t = b->row_sums + (size_t)b->box_column_of[x] * 3;
      for(k = 0; k < 3; k++)
        t[k] += ft_read_little_endian16(r + 2 * ((size_t)x * 3 + k)) /
                (double)DNG_SAMPLE_FULL_SCALE;
    }
    b->dng_rows_summed++;
    if(++b->dng_rows_in == b->dng_rows) put_box_row_average(b);
  }
  return 0;
}

#define DNG_HEAD_BYTES_THE_HEADER_FITS_IN 262144

int ftw_dng_head_bytes(void) { return DNG_HEAD_BYTES_THE_HEADER_FITS_IN; }

int ftw_render_begin(ftw* w, int frame, const unsigned char* head,
                     size_t head_n, size_t file_n, int thumb_long_edge) {
  const ft_emulsion* em;
  ft_dng_header h;
  frame_jpeg* j;
  ft_err e;
  uint32_t pw, ph;
  ftw_render_abort(w);
  if(!(em = choose_print_emulsion(w))) return -1;
  if(thumb_long_edge < 0) return fail(w, "render: a thumb's long edge is >= 0");
  if(!head) return fail(w, "render: no DNG header");
  if(ft_parse_dng_header(head, head_n, file_n, &h, &e)) return fail_e(w, &e);
  if(h.row_bytes != h.columns * FT_DNG_STREAM_PIXEL_BYTES)
    return fail(w, "render: not 16-bit RGB rows");
  if(compile_jpeg_output_once(w)) return -1;
  j = calloc(1, sizeof *j);
  if(!j) return fail(w, "out of memory");
  j->frame = frame;
  j->row_count = (long)h.rows;
  j->column_count = (int)h.columns;
  j->has_noise_profile = h.has_noise_profile;
  memcpy(j->noise_profile, h.noise_profile_slope_offset_rgb,
         sizeof j->noise_profile);
  j->render_ppi = h.ppi;
  j->render_thumb_long_edge = thumb_long_edge;
  ft_get_print_proxy_size(h.columns, h.rows, &pw, &ph);
  j->balance_boxes = malloc(sizeof *j->balance_boxes);
  if(!j->balance_boxes || box_begin(j->balance_boxes, j->row_count,
                                    j->column_count, (int)pw, (int)ph)) {
    free(j->balance_boxes);
    j->balance_boxes = NULL;
    jpeg_free(j);
    return fail(w, "out of memory");
  }
  w->render = j;
  qx_out_clear(&w->out);
  snprintf(w->text, sizeof w->text,
           "rows=%u\ncolumns=%u\ndata=%llu\nrow_bytes=%u\n", (unsigned)h.rows,
           (unsigned)h.columns, (unsigned long long)h.data_offset,
           (unsigned)h.row_bytes);
  return 0;
}

int ftw_render_measure(ftw* w, const unsigned char* rows, size_t n) {
  frame_jpeg* j = w->render;
  const ft_emulsion* em;
  ft_print_roll roll;
  ft_print_frame pf;
  size_t row_bytes;
  if(!j) return fail(w, "render: none begun");
  if(!j->balance_boxes) return fail(w, "render: measured already");
  row_bytes = (size_t)j->column_count * FT_DNG_STREAM_PIXEL_BYTES;
  if(n % row_bytes || (n && !rows)) return fail(w, "render: not whole rows");
  qx_out_clear(&w->out);
  if(add_dng_rows_to_boxes(j->balance_boxes, rows, n / row_bytes))
    return fail(w, "out of memory");
  if(j->balance_boxes->dng_rows_in < j->row_count)
    return (int)(j->row_count - j->balance_boxes->dng_rows_in);
  if(!(em = choose_print_emulsion(w)) ||
     measure_frame_balance(w, &w->base_job, em, &j->balance_boxes->image, &roll,
                           &pf))
    return -1;
  box_free(j->balance_boxes);
  free(j->balance_boxes);
  j->balance_boxes = NULL;
  return open_frame_jpeg(w, j, em, &roll, &pf, j->render_ppi,
                         j->render_thumb_long_edge);
}

int ftw_render_rows(ftw* w, const unsigned char* rows, size_t n) {
  frame_jpeg* j = w->render;
  size_t row_bytes, count, i, c;
  if(!j) return fail(w, "render: none begun");
  if(!j->jpeg_stream) return fail(w, "render: its rows measured first");
  row_bytes = (size_t)j->column_count * FT_DNG_STREAM_PIXEL_BYTES;
  if(n % row_bytes || (n && !rows)) return fail(w, "render: not whole rows");
  count = n / row_bytes;
  qx_out_clear(&w->out);
  for(i = 0; i < count && j->rows_printed < j->row_count; i++) {
    const unsigned char* row = rows + i * row_bytes;
    for(c = 0; c < (size_t)j->column_count * 3; c++)
      j->row[c] =
        (float)ft_read_little_endian16(row + 2 * c) / DNG_SAMPLE_FULL_SCALE;
    if(reduce_then_print_row(w, j)) return -1;
  }
  return (int)(j->row_count - j->rows_printed);
}

int ftw_render_end(ftw* w) {
  frame_jpeg* j = w->render;
  int rc;
  if(!j) return fail(w, "render: none begun");
  if(!j->jpeg_stream) return fail(w, "render: its rows measured first");
  rc = finish_jpeg_and_thumb(w, j);
  jpeg_free(j);
  w->render = NULL;
  return rc;
}

int ftw_render_abort(ftw* w) {
  jpeg_free(w->render);
  w->render = NULL;
  return 0;
}

static void look_free(editor_look* l) {
  int c;
  if(!l) return;
  for(c = 0; c < COPY_COUNT; c++) {
    box_free(&l->copy[c]);
    ft_free_image(&l->resized[c]);
  }
  box_free(&l->balance_boxes);
  free(l);
}

static long count_rows_read_one_in(long dng_rows, long row_step) {
  return (dng_rows + row_step - 1) / row_step;
}

static int read_look_dng_header(ftw* w, const unsigned char* head,
                                size_t head_n, size_t file_n, int long_edge,
                                ft_dng_header* h) {
  ft_err e;
  if(long_edge < 16) return fail(w, "look: too small");
  if(!head) return fail(w, "look: no DNG header");
  if(ft_parse_dng_header(head, head_n, file_n, h, &e)) return fail_e(w, &e);
  if(h->row_bytes != h->columns * FT_DNG_STREAM_PIXEL_BYTES)
    return fail(w, "look: not 16-bit RGB rows");
  return 0;
}

static int begin_look(ftw* w, int frame, const ft_dng_header* h, int long_edge,
                      bool is_at_a_dust_ppi_even_when_it_fits) {
  editor_look* l;
  uint32_t dw, dh, pw, ph, big;
  double scale, look_ppi = 0;
  long row_step;
  big = h->columns > h->rows ? h->columns : h->rows;
  scale = (double)long_edge / big;
  if((scale < 1 || is_at_a_dust_ppi_even_when_it_fits) && h->ppi > 0) {
    look_ppi =
      qx_dust_measured_ppi_for_a_look(h->ppi, h->ppi * (scale < 1 ? scale : 1));
    scale = look_ppi / h->ppi;
  }
  if(scale >= 1) {
    scale = 1;
    look_ppi = h->ppi;
  }
  ft_get_resized_size(h->columns, h->rows, scale, &dw, &dh);
  ft_get_print_proxy_size(h->columns, h->rows, &pw, &ph);
  row_step = (long)h->rows / (long)dh;
  if(row_step < 1) row_step = 1;
  l = calloc(1, sizeof *l);
  if(!l) return fail(w, "out of memory");
  l->frame = frame;
  l->dng_orientation = FT_DNG_STREAM_ORIENTATION_ROWS_ARE_SCAN_LINES;
  l->dng_rows_read = count_rows_read_one_in((long)h->rows, row_step);
  l->dng_columns = (int)h->columns;
  l->look_width = (int)dw;
  l->look_height = (int)dh;
  ft_init_image(&l->resized[COPY_AS_SCANNED]);
  ft_init_image(&l->resized[COPY_DUST_REMOVED]);
  if(box_begin(&l->copy[COPY_AS_SCANNED], l->dng_rows_read, l->dng_columns,
               l->look_width, l->look_height) ||
     box_begin(&l->copy[COPY_DUST_REMOVED], l->look_height, l->look_width,
               l->look_width, l->look_height) ||
     box_begin(&l->balance_boxes, l->dng_rows_read, l->dng_columns, (int)pw,
               (int)ph)) {
    look_free(l);
    return fail(w, "out of memory");
  }
  w->look = l;
  snprintf(w->text, sizeof w->text,
           "rows=%u\ncolumns=%u\ndata=%llu\nrow_bytes=%u\nrow_step=%ld\n"
           "width=%d\nheight=%d\nlook_ppi=%g\n",
           (unsigned)h->rows, (unsigned)h->columns,
           (unsigned long long)h->data_offset, (unsigned)h->row_bytes, row_step,
           l->look_width, l->look_height, look_ppi);
  return 0;
}

int ftw_look_begin(ftw* w, int frame, const unsigned char* head, size_t head_n,
                   size_t file_n, int long_edge) {
  ft_dng_header h;
  ftw_look_end(w);
  if(!choose_print_emulsion(w) ||
     read_look_dng_header(w, head, head_n, file_n, long_edge, &h))
    return -1;
  return begin_look(w, frame, &h, long_edge, false);
}

static bool find_dng_word(const char* description, const char* key, char* value,
                          size_t value_bytes) {
  size_t key_length = strlen(key);
  const char* at = description;
  while(*at) {
    size_t length = strcspn(at, " ");
    if(length > key_length &&
       at[key_length] == '=' &&
       strncmp(at, key, key_length) == 0 &&
       length - key_length - 1 < value_bytes) {
      memcpy(value, at + key_length + 1, length - key_length - 1);
      value[length - key_length - 1] = 0;
      return true;
    }
    at += length;
    at += strspn(at, " ");
  }
  return false;
}

static int out_dng_word_or_null(ftw* w, const char* key, const char* value,
                                bool is_there) {
  int rc = outf(w, ",\"%s\":", key);
  if(rc) return rc;
  return is_there ? out_json_string(w, value) : outf(w, "null");
}

int ftw_look_lone_dng(ftw* w, const unsigned char* head, size_t head_n,
                      size_t file_n, int long_edge) {
  ft_dng_header h;
  char frame_word[16], stock[FT_DNG_DESCRIPTION_BYTES],
    scan[FT_DNG_DESCRIPTION_BYTES];
  long frame = 0;
  bool has_stock, has_scan;
  ftw_look_end(w);
  if(read_look_dng_header(w, head, head_n, file_n, long_edge, &h)) return -1;
  if(find_dng_word(h.description, "frame", frame_word, sizeof frame_word))
    frame = strtol(frame_word, NULL, 10);
  if(frame < 1 || frame > INT32_MAX) frame = 1;
  has_stock = find_dng_word(h.description, "emulsion", stock, sizeof stock) &&
              ft_find_emulsion(stock) != NULL;
  has_scan = find_dng_word(h.description, "scan", scan, sizeof scan);
  if(begin_look(w, (int)frame, &h, long_edge, true)) return -1;
  w->look->is_a_lone_dng = true;
  w->look->dng_orientation = h.orientation;
  qx_out_clear(&w->out);
  if(outf(w, "{\"frame\":%ld", frame) ||
     out_dng_word_or_null(w, "stock", stock, has_stock) ||
     out_dng_word_or_null(w, "scan", scan, has_scan) ||
     outf(w, "}")) {
    ftw_look_end(w);
    return -1;
  }
  return 0;
}

int ftw_look_rows(ftw* w, int cleaned, const unsigned char* rows, size_t n) {
  editor_look* l = w->look;
  look_copy c = cleaned ? COPY_DUST_REMOVED : COPY_AS_SCANNED;
  box_average* b;
  size_t row_bytes, count;
  if(!l) return fail(w, "look: none begun");
  b = &l->copy[c];
  ft_free_image(&l->resized[c]);
  ft_init_image(&l->resized[c]);
  l->resized_long_edge[c] = 0;
  if(!rows && !n) {
    box_reset(b);
    if(c == COPY_AS_SCANNED) {
      box_reset(&l->balance_boxes);
      l->balance_measured_for = NO_BALANCE;
    }
    return (int)b->dng_rows;
  }
  row_bytes = (size_t)b->dng_columns * FT_DNG_STREAM_PIXEL_BYTES;
  if(n % row_bytes || !rows) return fail(w, "look: not whole rows");
  count = n / row_bytes;
  if(add_dng_rows_to_boxes(b, rows, count) ||
     (c == COPY_AS_SCANNED &&
      add_dng_rows_to_boxes(&l->balance_boxes, rows, count)))
    return fail(w, "out of memory");
  return (int)(b->dng_rows - b->dng_rows_in);
}

int ftw_look_scanned_dng_rows(ftw* w) {
  editor_look* l = w->look;
  const ft_image* im;
  size_t k, n;
  if(!l) return fail(w, "look: none begun");
  if(l->copy[COPY_AS_SCANNED].dng_rows_in < l->dng_rows_read)
    return fail(w, "look: the rows still to come");
  im = &l->copy[COPY_AS_SCANNED].image;
  n = (size_t)im->width * im->height * 3;
  qx_out_clear(&w->out);
  if(out_room(w, 2 * n)) return fail(w, "out of memory");
  for(k = 0; k < n; k++)
    ft_write_little_endian16(w->out.bytes + 2 * k,
                             ft_quantise_dng_sample(im->pixels[k]));
  qx_out_set_length(&w->out, 2 * n);
  snprintf(w->text, sizeof w->text, "columns=%u\nrows=%u\n",
           (unsigned)im->width, (unsigned)im->height);
  return 0;
}

static int look_print(ftw* w, look_copy c, bool base_clicks, int long_edge,
                      int* pw, int* ph) {
  editor_look* l = w->look;
  const ft_cmyd no_clicks = {0, 0, 0, 0};
  const ft_emulsion* em;
  if(!l) return fail(w, "look: none begun");
  if(l->copy[c].dng_rows_in < l->copy[c].dng_rows)
    return fail(w, c == COPY_DUST_REMOVED
                     ? "look: the cleaned rows still to come"
                     : "look: the rows still to come");
  if(l->balance_boxes.dng_rows_in < l->balance_boxes.dng_rows)
    return fail(w, "look: the rows as scanned still to come (its balance)");
  if(long_edge < 16) return fail(w, "display: too small");
  if(!(em = choose_print_emulsion(w))) return -1;
  if(is_same_balance(l->balance_measured_for, find_balance_key(w)) == false) {
    l->balance_measured_for = NO_BALANCE;
    if(measure_frame_balance(w, l->is_a_lone_dng ? NULL : &w->base_job, em,
                             &l->balance_boxes.image, &l->balance_roll,
                             &l->balance_frame))
      return -1;
    l->balance_measured_for = find_balance_key(w);
  }
  if(l->resized_long_edge[c] != long_edge) {
    ft_free_image(&l->resized[c]);
    l->resized_long_edge[c] = 0;
    if(resize_to_long_edge_never_up(w, &l->copy[c].image, long_edge,
                                    &l->resized[c]))
      return -1;
    l->resized_long_edge[c] = long_edge;
  }
  snprintf(w->text, sizeof w->text, "orientation=%u\n",
           (unsigned)exif_orientation_after_turn(
             l->dng_orientation,
             ft_get_print_clockwise_degrees(&w->print_file, l->frame)));
  return out_print_rgba(
    w, em, &l->balance_roll, &l->balance_frame,
    base_clicks ? no_clicks : ft_get_print_clicks(&w->print_file, l->frame),
    &l->resized[c], 0, pw, ph);
}

int ftw_look_print(ftw* w, int cleaned, int long_edge, int* pw, int* ph) {
  return look_print(w, cleaned ? COPY_DUST_REMOVED : COPY_AS_SCANNED, false,
                    long_edge, pw, ph);
}

int ftw_look_print_base(ftw* w, int long_edge, int* pw, int* ph) {
  return look_print(w, COPY_AS_SCANNED, true, long_edge, pw, ph);
}

int ftw_look_end(ftw* w) {
  look_free(w->look);
  w->look = NULL;
  return 0;
}

int ftw_sha256_begin(ftw* w) {
  ft_sha256_begin(&w->file_digest);
  w->file_digest_bytes = 0;
  w->is_digesting = 1;
  return 0;
}

int ftw_sha256_update(ftw* w, const unsigned char* bytes, size_t n) {
  if(!w->is_digesting) return fail(w, "sha256: none begun");
  if(n && !bytes) return fail(w, "sha256: no bytes");
  ft_sha256_add(&w->file_digest, bytes, n);
  w->file_digest_bytes += n;
  return 0;
}

int ftw_sha256_end(ftw* w) {
  uint8_t digest[FT_SHA256_DIGEST_BYTES];
  char hex[FT_SHA256_HEX_BYTES];
  if(!w->is_digesting) return fail(w, "sha256: none begun");
  w->is_digesting = 0;
  ft_sha256_end(&w->file_digest, digest);
  ft_sha256_hex(digest, hex);
  qx_out_clear(&w->out);
  return outf(w, "{\"sha256\":\"%s\",\"bytes\":%llu}", hex,
              (unsigned long long)w->file_digest_bytes);
}

int ftw_strip_proxy(ftw* w, const char* description, size_t description_n,
                    const char* date_time, size_t date_time_n) {
  char text[FT_DNG_STREAM_DESCRIPTION_MAX], stamp[DNG_DATE_TIME_BYTES];
  ft_dng_stream dng;
  ft_dng_stream_info info;
  const strip_proxy* p = &w->proxy;
  size_t header, row, total;
  uint32_t y;
  ft_err e;
  if(copy_dng_description_and_date(w, description, description_n, date_time,
                                   date_time_n, text, stamp) ||
     need_strip_proxy(w, "proxy: no strip preview rows"))
    return -1;
  info.width = p->balance_image.width;
  info.height = p->balance_image.height;
  info.ppi = p->dng_ppi;
  info.description_or_empty = text;
  info.date_time_exif_or_empty = stamp;
  info.orientation = FT_DNG_STREAM_ORIENTATION_ROWS_ARE_SCAN_LINES;
  info.noise_profile_or_null = NULL;
  if(ft_dng_stream_init(&dng, &info, &e)) return fail_e(w, &e);
  header = ft_dng_stream_header_length(&dng);
  row = (size_t)p->balance_image.width * FT_DNG_STREAM_PIXEL_BYTES;
  total = header + row * p->balance_image.height;
  qx_out_clear(&w->out);
  if(out_room(w, total)) return fail(w, "out of memory");
  ft_dng_stream_read_header(&dng, 0, w->out.bytes, (uint32_t)header);
  for(y = 0; y < p->balance_image.height; y++)
    ft_dng_stream_read_row(
      p->dng_samples + (size_t)y * p->balance_image.width * 3, 0,
      w->out.bytes + header + (size_t)y * row, (uint32_t)row);
  qx_out_set_length(&w->out, total);
  snprintf(w->text, sizeof w->text, "proxy=%u %u\nppi=%u\n",
           (unsigned)p->balance_image.width, (unsigned)p->balance_image.height,
           (unsigned)p->dng_ppi);
  return 0;
}

int ftw_proxy_load(ftw* w, const unsigned char* dng, size_t n) {
  strip_proxy loaded;
  ft_err e;
  size_t count, i;
  memset(&loaded, 0, sizeof loaded);
  ft_init_image(&loaded.balance_image);
  if(!dng) return fail(w, "proxy: no file");
  if(ft_parse_dng(dng, n, &loaded.balance_image, &e)) return fail_e(w, &e);
  if(loaded.balance_image.width > FT_PRINT_STATS_PROXY_LONG_SIDE_PIXELS ||
     loaded.balance_image.height > FT_PRINT_STATS_PROXY_LONG_SIDE_PIXELS) {
    snprintf(w->err, sizeof w->err,
             "proxy: not a strip proxy (%ux%u px: over %d on a side)",
             (unsigned)loaded.balance_image.width,
             (unsigned)loaded.balance_image.height,
             FT_PRINT_STATS_PROXY_LONG_SIDE_PIXELS);
    ft_free_image(&loaded.balance_image);
    return -1;
  }
  count = (size_t)loaded.balance_image.width * loaded.balance_image.height * 3;
  loaded.dng_samples = malloc(count * sizeof *loaded.dng_samples);
  if(!loaded.dng_samples) {
    proxy_free(&loaded);
    return fail(w, "out of memory");
  }
  for(i = 0; i < count; i++)
    loaded.dng_samples[i] =
      ft_quantise_dng_sample(loaded.balance_image.pixels[i]);
  loaded.dng_ppi = loaded.balance_image.output_ppi_or_0 < 1
                     ? 1
                     : (uint32_t)lround(loaded.balance_image.output_ppi_or_0);
  proxy_free(&w->proxy);
  w->proxy = loaded;
  w->strip_balance_measured_for = NO_BALANCE;
  return 0;
}

static void stream_free(ftw* w) {
  flat_free(&w->stream_flat);
  free(w->last_two_flat_lines);
  free(w->stream_rows);
  ft_free_stream_detector(&w->stream_detector);
  w->last_two_flat_lines = w->stream_rows = NULL;
  w->stream = NO_STREAM;
  w->detector_frames_taken = 0;
  w->stream_row_count = w->stream_row_capacity = w->stream_raw_lines_in =
    w->strip_balance_rows = 0;
}

int ftw_stream_begin(ftw* w, const unsigned short* cal, size_t cal_n,
                     const char* faul, size_t faul_n, const char* meta,
                     size_t meta_n, int slide) {
  const ft_preview* pm = ft_find_preview("standard");
  const ft_holder* h = ft_find_holder("24x217");
  flat_field* f = &w->stream_flat;
  ft_film film = slide ? FT_FILM_SLIDE : FT_FILM_NEGATIVE;
  ft_err e;
  long px;

  stream_free(w);
  preview_free(w);
  proxy_free(&w->proxy);
  w->strip_balance_measured_for = NO_BALANCE;
  read_flat_meta(f, meta, meta_n);
  px = f->pixels_per_line;
  if(px < 1 || px > 20000 || f->first_pixel < 0 || f->bin != pm->bin)
    return fail(w, "stream: not a standard preview (px, x, bin=12)");
  if(!cal) return fail(w, "stream: no calibration yet");
  w->last_two_flat_lines =
    malloc((size_t)px * 6 * sizeof *w->last_two_flat_lines);
  if(!w->last_two_flat_lines) {
    stream_free(w);
    return fail(w, "out of memory");
  }
  if(flat_begin(w, f, cal, cal_n / ((size_t)px * RAW_BYTES_PER_PIXEL), faul,
                faul_n)) {
    stream_free(w);
    return -1;
  }
  w->stream_has_noise_profile =
    has_cal_noise_profile(cal, cal_n / ((size_t)px * RAW_BYTES_PER_PIXEL), px,
                          w->stream_noise_profile);
  ft_get_preview_axes(pm, f->first_pixel, &w->stream_axes);
  if(ft_init_stream_detector(&w->stream_detector, &w->stream_axes, (int)px,
                             film, h, &e)) {
    stream_free(w);
    return fail_e(w, &e);
  }
  w->stream_pixels_per_line = (int)px;
  w->stream = STREAM_OPEN;
  w->has_grid_frame = 0;
  w->detector_frames_taken = 0;
  memset(&w->base_job, 0, sizeof w->base_job);
  w->film_base_generation++;
  snprintf(w->base_job.holder_type, sizeof w->base_job.holder_type, "%s",
           h->type_id);
  w->base_job.film = film;
  w->base_job.focus_mode = FT_FOCUS_SHIFTED_FROM_MEASURED;
  w->base_job.every_frame_at_strip_ppi = PAGE_PLANS_EVERY_FRAME_AT_STRIP_PPI;
  w->base_job.next_frame_number = 1;
  w->has_base_job = 1;
  w->has_planned_job = 0;
  return 0;
}

static int seal_detector_frame(ftw* w, const ft_stream_frame* f, ft_err* e) {
  static ft_layout L;
  static ft_job j;
  const ft_holder* h = ft_find_holder("24x217");
  int has_base;
  memset(&L, 0, sizeof L);
  has_base = ft_get_stream_base(&w->stream_detector, L.base_transmittance);
  L.frame_count = 1;
  L.frames[0].index = f->index;
  L.frames[0].type = f->type;
  L.frames[0].along_start_mm = f->along_start_mm;
  L.frames[0].along_end_mm = f->along_end_mm;
  L.frames[0].across_start_mm = f->across_start_mm;
  L.frames[0].across_end_mm = f->across_end_mm;
  L.frames[0].is_detection_unsure = f->is_from_grid;
  ft_convert_layout_to_job(&L, h, w->base_job.film, PLANNER_DEFAULT_PPI, &j);
  if(w->base_job.frame_count == FT_MAX_FRAMES_PER_STRIP ||
     w->preview_frame_count == FT_MAX_FRAMES_PER_STRIP)
    return ft_fail(e, "stream: too many frames");
  if(w->base_job.frame_count == 0) {
    if(f->index + 1 > w->base_job.next_frame_number)
      w->base_job.next_frame_number = f->index + 1;
    j.frames[0].number = f->index;
  } else {
    j.frames[0].number = w->base_job.next_frame_number++;
  }
  if(w->base_job.frame_count == 0 && has_base) {
    memcpy(w->base_job.base_or_slide_black_density,
           j.base_or_slide_black_density, sizeof j.base_or_slide_black_density);
    w->base_job.has_film_base = 1;
    w->film_base_generation++;
  }
  w->base_job.frames[w->base_job.frame_count++] = j.frames[0];
  w->has_grid_frame |= f->is_from_grid;
  if(cut_preview_frame(w->stream_rows, (int)w->stream_row_count,
                       w->stream_pixels_per_line, &w->stream_axes, &j.frames[0],
                       &w->preview_frames[w->preview_frame_count], e) < 0)
    return -1;
  if((int)w->preview_frames[w->preview_frame_count].frame == (int)f->index)
    w->preview_frame_count++;
  return 0;
}

static int out_frames_sealed_since(ftw* w, int from) {
  int i, rc = 0;
  qx_out_clear(&w->out);
  rc = outf(w, "{\"lines\":%ld,\"grid\":%s,\"frames\":[", w->stream_row_count,
            w->has_grid_frame ? "true" : "false");
  for(i = from; !rc && i < (int)w->base_job.frame_count; i++)
    rc =
      frame_json(w, &w->base_job.frames[i], NULL, &w->stream_axes, i == from);
  rc = rc ? rc : outf(w, "]}");
  return rc ? -1 : (int)w->base_job.frame_count - from;
}

static int refuse_unless_stream_open(ftw* w) {
  switch(w->stream) {
    case NO_STREAM:
      return fail(w, "stream: not begun");
    case STREAM_ENDED:
      return fail(w, "stream: already ended");
    case STREAM_OPEN:
      break;
  }
  return 0;
}

int ftw_stream_feed(ftw* w, const unsigned short* raw, size_t n) {
  size_t row = (size_t)w->stream_pixels_per_line * 3, lines, i;
  int from = w->base_job.frame_count;
  float* ff;
  ft_err e;
  if(refuse_unless_stream_open(w)) return -1;
  if(n % (row * 2)) return fail(w, "stream: not whole lines");
  lines = n / (row * 2);
  if(w->stream_row_count + (long)lines > w->stream_row_capacity) {
    long cap = w->stream_row_capacity ? w->stream_row_capacity : 1024;
    float* nt;
    while(cap < w->stream_row_count + (long)lines) cap *= 2;
    nt = realloc(w->stream_rows, (size_t)cap * row * sizeof *nt);
    if(!nt) return fail(w, "out of memory");
    w->stream_rows = nt;
    w->stream_row_capacity = cap;
  }
  ff = malloc((lines ? lines : 1) * row * sizeof *ff);
  if(!ff) return fail(w, "out of memory");
  if(flatten_lines(&w->stream_flat, raw, lines, ff)) {
    free(ff);
    return fail(w, "out of memory");
  }
  for(i = 0; i < lines; i++) {
    const float* r = ff + i * row;
    if(w->stream_raw_lines_in >= 2) {
      float* o = w->stream_rows + (size_t)w->stream_row_count * row;
      const float *g = w->last_two_flat_lines +
                       ((w->stream_raw_lines_in - 1) % 2) * row,
                  *b = w->last_two_flat_lines +
                       ((w->stream_raw_lines_in - 2) % 2) * row;
      size_t c;
      for(c = 0; c < row; c += 3) {
        o[c] = r[c];
        o[c + 1] = g[c + 1];
        o[c + 2] = b[c + 2];
      }
      w->stream_row_count++;
      ft_detect_stream_line(&w->stream_detector, o);
      while(w->detector_frames_taken < (int)w->stream_detector.frame_count) {
        if(seal_detector_frame(
             w, &w->stream_detector.frames[w->detector_frames_taken], &e)) {
          free(ff);
          return fail_e(w, &e);
        }
        w->detector_frames_taken++;
      }
    }
    memcpy(w->last_two_flat_lines + (w->stream_raw_lines_in % 2) * row, r,
           row * sizeof *r);
    w->stream_raw_lines_in++;
  }
  free(ff);
  return out_frames_sealed_since(w, from);
}

int ftw_stream_end(ftw* w) {
  int from = w->base_job.frame_count;
  ft_err e;
  if(refuse_unless_stream_open(w)) return -1;
  ft_end_stream_detection(&w->stream_detector);
  while(w->detector_frames_taken < (int)w->stream_detector.frame_count) {
    if(seal_detector_frame(
         w, &w->stream_detector.frames[w->detector_frames_taken], &e)) {
      return fail_e(w, &e);
    }
    w->detector_frames_taken++;
  }
  w->stream = STREAM_ENDED;
  if(w->stream_row_count >= 1 && keep_new_strip_proxy(w)) return -1;
  return out_frames_sealed_since(w, from);
}

static int recut_stream_frame(ftw* w, int frame, ft_err* e) {
  int i, k;
  for(i = 0; i < (int)w->base_job.frame_count &&
             (int)w->base_job.frames[i].number != frame;
      i++);
  for(k = 0; k < w->preview_frame_count && w->preview_frames[k].frame != frame;
      k++);
  if(w->stream == NO_STREAM || i == (int)w->base_job.frame_count) return 0;
  if(k < w->preview_frame_count) {
    preview_frame_free(&w->preview_frames[k]);
  } else if(w->preview_frame_count < FT_MAX_FRAMES_PER_STRIP) {
    k = w->preview_frame_count;
  } else {
    return 0;
  }
  if(cut_preview_frame(w->stream_rows, (int)w->stream_row_count,
                       w->stream_pixels_per_line, &w->stream_axes,
                       &w->base_job.frames[i], &w->preview_frames[k], e) < 0)
    return -1;
  if(k == w->preview_frame_count && w->preview_frames[k].frame == frame)
    w->preview_frame_count++;
  else if(w->preview_frames[k].frame != frame) {
    for(; k + 1 < w->preview_frame_count; k++)
      w->preview_frames[k] = w->preview_frames[k + 1];
    w->preview_frame_count--;
  }
  return 0;
}

static int recut_edited(ftw* w, int frame, ft_err* e) {
  if(w->stream == NO_STREAM) return 0;
  return recut_stream_frame(w, frame, e);
}

static void drop_preview_frame(ftw* w, int frame) {
  int k;
  for(k = 0; k < w->preview_frame_count && w->preview_frames[k].frame != frame;
      k++);
  if(k == w->preview_frame_count) return;
  preview_frame_free(&w->preview_frames[k]);
  for(; k + 1 < w->preview_frame_count; k++)
    w->preview_frames[k] = w->preview_frames[k + 1];
  w->preview_frame_count--;
}

static int refuse_open_preview(ftw* w) {
  if(w->stream == STREAM_OPEN) return fail(w, "the preview is still coming");
  return 0;
}

int ftw_stream_windows(ftw* w, const char* text, size_t n) {
  static ft_job j;
  ft_err e;
  int i, k, got = 0;
  if(!w->has_base_job) return fail(w, "no strip.job");
  if(ft_parse_job(&j, text, n, &e)) return fail_e(w, &e);
  for(i = 0; i < (int)j.frame_count; i++)
    for(k = 0; k < (int)w->base_job.frame_count; k++) {
      ft_job_frame* f = &w->base_job.frames[k];
      if(f->number != j.frames[i].number) continue;
      if(fabs(f->along_start_mm - j.frames[i].along_start_mm) >
           SAME_WINDOW_MM ||
         fabs(f->across_start_mm - j.frames[i].across_start_mm) >
           SAME_WINDOW_MM ||
         fabs(f->along_length_mm - j.frames[i].along_length_mm) >
           SAME_WINDOW_MM ||
         fabs(f->across_width_mm - j.frames[i].across_width_mm) >
           SAME_WINDOW_MM) {
        f->along_start_mm = j.frames[i].along_start_mm;
        f->across_start_mm = j.frames[i].across_start_mm;
        f->along_length_mm = j.frames[i].along_length_mm;
        f->across_width_mm = j.frames[i].across_width_mm;
        if(recut_stream_frame(w, f->number, &e)) return fail_e(w, &e);
        got++;
      }
    }
  if(got > 0) replan_with_the_plans_sizes(w);
  return got;
}

#define UM_PER_MM 1000.0
#define FOCUS_BAND_MAX_MM 1.0
#define SAME_BAND_PLACE_MM (FOCUS_BAND_MAX_MM / 4)
#define SEARCH_REACH_STEPS 4
#define CROP_PX_MAX 20000
#define CROP_BIN_MAX 12
#define REGION_MIN_LINES_AND_COLUMNS 8
#define FNV1A32_OFFSET_BASIS 2166136261u
#define FNV1A32_PRIME 16777619u
#define LEDGER_STATS_BYTES_WITH_NUL 160
#define WINDOW_SHARE_KEYS_BYTES_WITH_NUL 8192

static int32_t mm_to_queue_um(double mm) {
  return (int32_t)lround(mm * UM_PER_MM);
}

static int64_t round_offset_half_away_from_zero(double x) {
  return (int64_t)round(x);
}

static int64_t search_reach_steps(long step) {
  int64_t reach = SEARCH_REACH_STEPS * (int64_t)step;
  return reach > FT_TANDEM_BRACKET_MAX_FROM_CURVE_STEPS
           ? reach
           : FT_TANDEM_BRACKET_MAX_FROM_CURVE_STEPS;
}

static int share_keys_text(const ft_job* j, int group_or_0, const int* frames,
                           int n, double share_px, char* text,
                           size_t capacity) {
  int32_t length = ft_format_share_metadata(text, capacity, j, group_or_0,
                                            frames, n, share_px);
  return (size_t)length < capacity ? (int)length : -1;
}

#define FOCUS_BAND_SCORED_LINES 64
#define FOCUS_BAND_EDGE_LINES 2

static double focus_band_height_mm(double ppi, int bin) {
  double lines = FOCUS_BAND_SCORED_LINES +
                 FT_CCD_ROW_SPACING_LINES_AT_BIN_1 / (bin > 0 ? bin : 1) +
                 FOCUS_BAND_EDGE_LINES;
  double mm = lines * 25.4 / ppi;
  return ppi > 0 && mm < FOCUS_BAND_MAX_MM ? mm : FOCUS_BAND_MAX_MM;
}

static int find_focus_crop(const ftw* w, const ft_job* j, int g,
                           const ft_crop_request* q, double crop[4], int* frame,
                           double* band_mm) {
  double a = q->x_mm + FT_FOCUS_BAND_REACH_MARGIN_MM,
         b = q->x_mm + q->w_mm - FT_FOCUS_BAND_REACH_MARGIN_MM;
  int i;
  for(i = 0; i < (int)j->frame_count; i++) {
    const ft_job_frame* f = &j->frames[i];
    double low, high, middle = f->along_start_mm + f->along_length_mm / 2,
                      score;
    if(!f->is_included || f->share_group_or_0 != g) continue;
    low = f->across_start_mm > a ? f->across_start_mm : a;
    high = f->across_start_mm + f->across_width_mm < b
             ? f->across_start_mm + f->across_width_mm
             : b;
    if(!(high - low >= FT_FOCUS_BAND_MIN_WIDTH_MM)) continue;
    if(w->stream_rows != NULL && w->stream_row_count > 0) {
      double textured = ft_find_focus_band(
        w->stream_rows, (int)w->stream_row_count, w->stream_pixels_per_line,
        &w->stream_axes, f, &score);
      if(score > 0) middle = textured;
    }
    double height = focus_band_height_mm(q->ppi, q->bin_or_0_fastest);
    crop[0] = low;
    crop[1] = middle - height / 2;
    crop[2] = high - low;
    crop[3] = height;
    *frame = (int)f->number;
    *band_mm = middle;
    return 0;
  }
  return -1;
}

typedef enum focus_source { SOURCE_OFFSET, SOURCE_SEARCH } focus_source;

static const char* SOURCES[] = {"offset", "search"};

typedef struct window_focus {
  focus_source source;
  int n;
  int64_t offsets[2];
  int64_t offset;
  int64_t base;
  ft_focusmap_base_source base_source;
  double width;
  double reference;
  double typical;
  int lean;
  int is_skipped;
  int has_band;
  double crop[4];
  int frame;
  double band_mm;
} window_focus;

static int64_t deviation_from_current_base(const ftw* w, const strip_focus* r) {
  int64_t base;
  ft_get_focusmap_base(&w->focus_map, w->focus_map_holder, r->scale_bucket,
                       &base);
  return r->focus_offset_steps - base;
}

static int64_t strip_deviation(const ftw* w, double band_mm, int* lean_out) {
  int nearest = -1, second = -1;
  *lean_out = 1;
  for(int i = 0; i < w->strip_focus_count; i++) {
    double d = fabs(w->strip_focus_frames[i].band_middle_along_mm - band_mm);
    if(nearest < 0 ||
       d <
         fabs(w->strip_focus_frames[nearest].band_middle_along_mm - band_mm)) {
      second = nearest;
      nearest = i;
    } else if(second < 0 ||
              d < fabs(w->strip_focus_frames[second].band_middle_along_mm -
                       band_mm)) {
      second = i;
    }
  }
  if(nearest < 0) return 0;
  int64_t deviation =
    deviation_from_current_base(w, &w->strip_focus_frames[nearest]);
  if(second >= 0 && w->strip_focus_frames[second].band_middle_along_mm !=
                      w->strip_focus_frames[nearest].band_middle_along_mm) {
    double slope = (double)(deviation - deviation_from_current_base(
                                          w, &w->strip_focus_frames[second])) /
                   (w->strip_focus_frames[nearest].band_middle_along_mm -
                    w->strip_focus_frames[second].band_middle_along_mm);
    double ahead =
      slope * (band_mm - w->strip_focus_frames[nearest].band_middle_along_mm);
    *lean_out = ahead < 0 ? -1 : 1;
  }
  return deviation;
}

static double strip_reference_score(const ftw* w, int frame, int32_t bucket,
                                    double band_mm) {
  for(int i = 0; i < w->strip_focus_count; i++) {
    const strip_focus* r = &w->strip_focus_frames[i];
    if(r->frame_number == frame &&
       r->scale_bucket == bucket &&
       fabs(r->band_middle_along_mm - band_mm) < SAME_BAND_PLACE_MM &&
       r->in_focus_score > 0) {
      return r->in_focus_score;
    }
  }
  return 0;
}

static void plan_focus(const ftw* w, const ft_job* j, int g,
                       const ft_crop_request* q, long step, int32_t bucket,
                       double scale, bool is_peek, window_focus* f) {
  memset(f, 0, sizeof *f);
  f->has_band =
    find_focus_crop(w, j, g, q, f->crop, &f->frame, &f->band_mm) == 0;
  f->base_source =
    ft_get_focusmap_base(&w->focus_map, w->focus_map_holder, bucket, &f->base);
  f->offset =
    f->base + (f->has_band ? strip_deviation(w, f->band_mm, &f->lean) : 0);
  f->source = SOURCE_OFFSET;
  if(!is_peek || !f->has_band) return;
  double dof95 =
    ft_estimate_depth_of_field95_steps(&w->lens, scale, q->bin_or_0_fastest);
  if(ft_can_skip_focus_crops(&w->focus_map, w->focus_map_holder, dof95)) {
    f->is_skipped = 1;
    return;
  }
  f->width = ft_get_focusmap_width(&w->focus_map, w->focus_map_holder, bucket);
  f->typical =
    ft_get_focusmap_typical(&w->focus_map, w->focus_map_holder, bucket);
  f->reference = strip_reference_score(w, f->frame, bucket, f->band_mm);
  ft_focus_search search;
  ft_begin_focus_search(&search, dof95, step, f->offset, f->width, f->reference,
                        f->lean, search_reach_steps(step));
  f->n = (int)ft_get_first_focus_crops(&search, f->offsets);
  f->source = SOURCE_SEARCH;
}

static int group_has_peek(const ft_job* j, int g) {
  int i;
  for(i = 0; i < (int)j->frame_count; i++) {
    if(j->frames[i].is_included &&
       j->frames[i].share_group_or_0 == g &&
       j->frames[i].has_focus_peek_before_window)
      return 1;
  }
  return 0;
}

static int out_group_task(ftw* w, const ft_job* j, const ft_holder* h, int g,
                          const char* strip, int first) {
  static char keys[WINDOW_SHARE_KEYS_BYTES_WITH_NUL];
  ft_crop_request q;
  int32_t window[4];
  window_focus f;
  double share = j->share_long_side_pixels_or_0, scale;
  int32_t bucket;
  char name[64], numbers[96];
  size_t length;
  uint32_t hash = FNV1A32_OFFSET_BASIS;
  long ppi, ppi_max, step;
  int i, n = 0, rc, is_sweep, has_share = 0;

  if(ft_make_share_request(j, h, g, &q) != 0)
    return fail(w, "tasks: a group without a frame");
  ppi = lround(q.ppi);
  ppi_max = (long)(FT_SCALE_MAX_PPI / q.bin_or_0_fastest);
  if(ppi > ppi_max) ppi = ppi_max;
  window[0] = mm_to_queue_um(q.x_mm);
  window[1] = mm_to_queue_um(q.y_mm);
  window[2] = mm_to_queue_um(q.w_mm);
  window[3] = mm_to_queue_um(q.h_mm);
  snprintf(numbers, sizeof numbers, "%ld,%ld,%ld,%ld,%ld,%d", (long)window[0],
           (long)window[1], (long)window[2], (long)window[3], ppi,
           q.bin_or_0_fastest);
  for(i = 0; numbers[i] != 0; i++) {
    hash ^= (unsigned char)numbers[i];
    hash *= FNV1A32_PRIME;
  }
  length = (size_t)snprintf(name, sizeof name, "w");
  for(i = 0; i < (int)j->frame_count; i++) {
    const ft_job_frame* f = &j->frames[i];
    if(!f->is_included || f->share_group_or_0 != g) continue;
    if(has_share == 0) share = ft_get_frame_share_pixels(j, f);
    has_share = 1;
    if(length + 8 >= sizeof name)
      return fail(w, "tasks: too many frames in a window");
    length += (size_t)snprintf(name + length, sizeof name - length, "%s%02u",
                               length > 1 ? "." : "", (unsigned)f->number);
  }
  if(length + 11 >= sizeof name)
    return fail(w, "tasks: too many frames in a window");
  snprintf(name + length, sizeof name - length, "_h%08lx", (unsigned long)hash);
  if(share_keys_text(j, g, NULL, 0, share, keys, sizeof keys) < 0) {
    return fail(w, "tasks: the share keys are too long");
  }

  scale = q.ppi * q.bin_or_0_fastest;
  step = ft_get_share_focus_step(&w->lens, scale, q.bin_or_0_fastest);
  bucket = ft_get_focusmap_bucket((double)ppi, q.bin_or_0_fastest);
  plan_focus(w, j, g, &q, step, bucket, scale, group_has_peek(j, g), &f);
  is_sweep = f.source == SOURCE_SEARCH;

  rc = outf(w, "%s{", first ? "" : ",");
  rc = rc ? rc : outf(w, "\"task\":{\"strip\":");
  rc = rc ? rc : out_json_string(w, strip);
  rc = rc ? rc : outf(w, ",\"kind\":\"share\",\"name\":\"%s\",", name);
  rc = rc ? rc
          : outf(w,
                 "\"window\":{\"x\":%ld,\"y\":%ld,\"w\":%ld,\"h\":%ld,"
                 "\"ppi\":%ld,\"bin\":%d},",
                 (long)window[0], (long)window[1], (long)window[2],
                 (long)window[3], ppi, q.bin_or_0_fastest);
  if(is_sweep) {
    rc = rc ? rc : outf(w, "\"focus\":{\"sweep\":[");
    for(i = 0; i < f.n && rc == 0; i++) {
      rc = outf(w, "%s%lld", i ? "," : "", (long long)f.offsets[i]);
    }
    rc = rc ? rc
            : outf(w,
                   "],\"crop\":{\"x\":%ld,\"y\":%ld,\"w\":%ld,"
                   "\"h\":%ld}},",
                   (long)mm_to_queue_um(f.crop[0]),
                   (long)mm_to_queue_um(f.crop[1]),
                   (long)mm_to_queue_um(f.crop[2]),
                   (long)mm_to_queue_um(f.crop[3]));
  } else {
    rc = rc ? rc : outf(w, "\"focus\":{\"offset\":%lld},", (long long)f.offset);
  }
  rc = rc ? rc : outf(w, "\"frames\":[");
  for(i = 0, n = 0; i < (int)j->frame_count && rc == 0; i++) {
    const ft_job_frame* f = &j->frames[i];
    if(!f->is_included || f->share_group_or_0 != g) continue;
    rc = outf(w, "%s%u", n ? "," : "", (unsigned)f->number);
    n++;
  }
  rc = rc ? rc : outf(w, "],\"then\":\"wait\"},");
  rc = rc ? rc : outf(w, "\"name\":\"%s\",\"keys\":", name);
  rc = rc ? rc : out_json_string(w, keys);
  rc = rc ? rc
          : outf(w,
                 ",\"scale\":%g,\"step\":%ld,\"n\":%d,\"source\":\"%s\","
                 "\"bucket\":%ld,\"scan\":%lld,\"base\":%lld,"
                 "\"base_source\":%d,\"skipped\":%d",
                 scale, step, f.n, SOURCES[f.source], (long)bucket,
                 (long long)f.offset, (long long)f.base, (int)f.base_source,
                 f.is_skipped);
  if(f.has_band) {
    rc = rc ? rc : outf(w, ",\"frame\":%d,\"band\":%.3f", f.frame, f.band_mm);
  }
  if(is_sweep) {
    rc = rc ? rc
            : outf(w,
                   ",\"width\":%.3f,\"reference\":%.6f,\"typical\":%.6f,"
                   "\"lean\":%d",
                   f.width, f.reference, f.typical, f.lean);
  }
  return rc ? rc : outf(w, "}");
}

int ftw_tasks(ftw* w, const char* strip) {
  const ft_job* j = w->has_planned_job ? &w->planned_job : NULL;
  const ft_holder* h;
  int g, groups = 0, count = 0, rc, i;
  if(j == NULL) return fail(w, "tasks: no plan");
  if(w->focus_map_holder[0] == 0) {
    return fail(w, "tasks: no holder picked (the focus map needs it)");
  }
  h = ft_find_holder(j->holder_type);
  if(h == NULL) return fail(w, "tasks: unknown holder");
  for(i = 0; i < (int)j->frame_count; i++) {
    if(j->frames[i].is_included && j->frames[i].share_group_or_0 > groups) {
      groups = j->frames[i].share_group_or_0;
    }
  }
  qx_out_clear(&w->out);
  rc = outf(w, "[");
  for(g = 1; g <= groups && rc == 0; g++) {
    if(ft_get_group_todo(j, g) == 0) continue;
    rc = out_group_task(w, j, h, g, strip, count == 0);
    count++;
  }
  rc = rc ? rc : outf(w, "]");
  return rc ? -1 : count;
}

int ftw_share_keys(ftw* w, const int* frames, int n, double px) {
  static char keys[WINDOW_SHARE_KEYS_BYTES_WITH_NUL];
  const ft_job* j = planned_else_base_job(w);
  int length;
  if(j == NULL) return fail(w, "no strip.job");
  if(n < 1 || !(px > 0)) return fail(w, "keys: frames and a px");
  length = share_keys_text(j, 0, frames, n, px, keys, sizeof keys);
  if(length < 0) return fail(w, "keys: too long");
  qx_out_clear(&w->out);
  return outf(w, "%s", keys);
}

int ftw_sweep_reset(ftw* w) {
  w->sweep_count = 0;
  return 0;
}

int ftw_sweep_point(ftw* w, double offset, double sharpness) {
  int64_t o;
  int k;
  if(!isfinite(offset) || offset != floor(offset)) {
    return fail(w, "sweep: an offset is a whole number");
  }
  o = (int64_t)offset;
  if(w->sweep_count == SWEEP_CROPS_MAX) return fail(w, "sweep: too many crops");
  for(k = 0; k < w->sweep_count; k++) {
    if(w->sweep_offsets_ascending[k] == o)
      return fail(w, "sweep: an offset twice");
  }
  for(k = w->sweep_count; k > 0 && w->sweep_offsets_ascending[k - 1] > o; k--) {
    w->sweep_offsets_ascending[k] = w->sweep_offsets_ascending[k - 1];
    w->sweep_sharpness[k] = w->sweep_sharpness[k - 1];
  }
  w->sweep_offsets_ascending[k] = o;
  w->sweep_sharpness[k] = sharpness;
  w->sweep_count++;
  qx_out_clear(&w->out);
  return isfinite(sharpness) ? outf(w, "{\"sharp\":%.6f}", sharpness)
                             : outf(w, "{\"sharp\":null}");
}

static int score_columns(ftw* w, const unsigned short* raw, size_t raw_n,
                         const unsigned short* cal, size_t cal_n,
                         const char* faul, size_t faul_n, const char* meta,
                         size_t meta_n, long first_column, long column_count,
                         size_t min_lines, double* score) {
  flat_field f = {0};
  float *t = NULL, *columns = NULL, *dark_pairs = NULL, *white_pairs = NULL;
  ft_err e;
  int rc = -1;
  read_flat_meta(&f, meta, meta_n);
  if(f.pixels_per_line < 1 ||
     f.pixels_per_line > CROP_PX_MAX ||
     f.bin < 1 ||
     f.bin > CROP_BIN_MAX) {
    return fail(w, "the scan's .txt has no px or bin");
  }
  if(raw == NULL || cal == NULL) return fail(w, "no scan or no calibration");
  size_t lines = raw_n / ((size_t)f.pixels_per_line * RAW_BYTES_PER_PIXEL);
  size_t cal_lines = cal_n / ((size_t)f.pixels_per_line * RAW_BYTES_PER_PIXEL);
  if(cal_lines < 1 || lines < min_lines || lines < 1) {
    return fail(w, "too few lines");
  }
  if(first_column < 0 ||
     column_count < 1 ||
     first_column + column_count > f.pixels_per_line) {
    return fail(w, "columns outside the scan");
  }
  t = malloc(lines * (size_t)f.pixels_per_line * 3 * sizeof *t);
  dark_pairs = malloc((size_t)f.pixels_per_line * sizeof *dark_pairs);
  white_pairs = malloc((size_t)f.pixels_per_line * sizeof *white_pairs);
  if(t == NULL || dark_pairs == NULL || white_pairs == NULL) {
    fail(w, "out of memory");
    goto out;
  }
  if(flat_begin(w, &f, cal, cal_lines, faul, faul_n)) goto out;
  if(flatten_lines(&f, raw, lines, t)) {
    fail(w, "out of memory");
    goto out;
  }
  columns = t;
  if(first_column > 0 || column_count < f.pixels_per_line) {
    columns = malloc(lines * (size_t)column_count * 3 * sizeof *columns);
    if(columns == NULL) {
      fail(w, "out of memory");
      goto out;
    }
    for(size_t line = 0; line < lines; line++) {
      memcpy(columns + line * (size_t)column_count * 3,
             t + (line * (size_t)f.pixels_per_line + (size_t)first_column) * 3,
             (size_t)column_count * 3 * sizeof *columns);
    }
  }
  lines =
    ft_align_rgb_rows(columns, (uint32_t)lines, (uint32_t)column_count,
                      (uint32_t)(FT_CCD_ROW_SPACING_LINES_AT_BIN_1 / f.bin));
  if(ft_measure_neighbour_difference_noise(
       cal, (uint32_t)cal_lines, (uint32_t)f.pixels_per_line, 1, f.dark_line,
       f.white_line, dark_pairs, white_pairs, &e) != 0) {
    fail_e(w, &e);
    goto out;
  }
  *score = ft_measure_grain_sharpness(
    columns, (uint32_t)lines, (uint32_t)column_count, dark_pairs + first_column,
    white_pairs + first_column, NULL);
  rc = 0;
out:
  if(columns != t) free(columns);
  flat_free(&f);
  free(t);
  free(dark_pairs);
  free(white_pairs);
  return rc;
}

int ftw_sweep_add(ftw* w, double offset, const unsigned short* raw,
                  size_t raw_n, const unsigned short* cal, size_t cal_n,
                  const char* faul, size_t faul_n, const char* meta,
                  size_t meta_n) {
  flat_field f = {0};
  double sharpness;
  read_flat_meta(&f, meta, meta_n);
  if(score_columns(w, raw, raw_n, cal, cal_n, faul, faul_n, meta, meta_n, 0,
                   f.pixels_per_line, 1, &sharpness) != 0) {
    return -1;
  }
  return ftw_sweep_point(w, offset, sharpness);
}

static void format_ledger_stats(const ftw* w,
                                char stats[LEDGER_STATS_BYTES_WITH_NUL]) {
  size_t length =
    (size_t)snprintf(stats, LEDGER_STATS_BYTES_WITH_NUL, "sharp=");
  int k;
  for(k = 0; k < w->sweep_count; k++) {
    char one[48];
    int written =
      snprintf(one, sizeof one, "%s%lld:%.4f", k ? "," : "",
               (long long)w->sweep_offsets_ascending[k], w->sweep_sharpness[k]);
    if(written < 0 || length + (size_t)written >= LEDGER_STATS_BYTES_WITH_NUL)
      break;
    memcpy(stats + length, one, (size_t)written + 1);
    length += (size_t)written;
  }
}

static void replay_sweep_into_search(const ftw* w, double ppi, int bin,
                                     double centre, double width,
                                     double reference, int lean,
                                     ft_focus_search* search) {
  double scale = ppi * bin;
  long step = ft_get_share_focus_step(&w->lens, scale, bin);
  double dof95 = ft_estimate_depth_of_field95_steps(&w->lens, scale, bin);
  ft_begin_focus_search(search, dof95, step,
                        round_offset_half_away_from_zero(centre), width,
                        reference, lean, search_reach_steps(step));
  for(int k = 0; k < w->sweep_count; k++) {
    ft_add_focus_crop(search, w->sweep_offsets_ascending[k],
                      w->sweep_sharpness[k]);
  }
}

int ftw_search_decide(ftw* w, double ppi, int bin, double centre, double width,
                      double reference, double typical, int lean) {
  char stats[LEDGER_STATS_BYTES_WITH_NUL];
  ft_focus_search search;
  int rc;
  if(!(ppi > 0) ||
     bin < 1 ||
     !isfinite(centre) ||
     !(width >= 0) ||
     !(reference >= 0) ||
     !(typical >= 0)) {
    return fail(w, "search: ppi, bin, centre, width, reference, typical");
  }
  if(w->sweep_count > FT_SEARCH_CROPS_MAX)
    return fail(w, "search: too many crops");
  replay_sweep_into_search(w, ppi, bin, centre, width, reference, lean,
                           &search);
  ft_set_focus_typical(&search, typical);
  ft_search_decision d = ft_decide_focus_search(&search);
  double model = ft_get_focus_width_k(search.dof95_steps);
  format_ledger_stats(w, stats);
  qx_out_clear(&w->out);
  switch(d.outcome) {
    case FT_SEARCH_NEXT:
      rc = outf(w, "{\"next\":%lld,", (long long)d.next_crop_offset_steps);
      break;
    case FT_SEARCH_DONE:
      rc = outf(w, "{\"peak\":%.1f,\"top\":%.6f,\"width\":%.3f,\"crops\":%d,",
                d.focus_peak_steps, d.in_focus_score_estimate,
                d.bracketed_curve_k_or_0 > 0 && model > 0
                  ? d.bracketed_curve_k_or_0 / model
                  : 0.0,
                w->sweep_count);
      break;
    case FT_SEARCH_NONE:
    default:
      rc = outf(w, "{\"none\":");
      rc = rc ? rc : out_json_string(w, ft_describe_search_why(d.why_no_focus));
      rc = rc ? rc
              : outf(w, ",\"edge\":%d,",
                     d.why_no_focus == FT_SEARCH_WHY_REACH ? 1 : 0);
      break;
  }
  rc = rc ? rc
          : outf(w, "\"step\":%ld,\"stats\":", (long)search.crop_spacing_steps);
  rc = rc ? rc : out_json_string(w, stats);
  return rc ? rc : outf(w, "}");
}

int ftw_search_after(ftw* w, double ppi, int bin, double window_offset,
                     double window_score) {
  ft_focus_search search;
  double peak, k, top;
  if(!(ppi > 0) || bin < 1 || !isfinite(window_offset)) {
    return fail(w, "after: ppi, bin and the window's offset");
  }
  replay_sweep_into_search(w, ppi, bin, window_offset, 0, 0, 1, &search);
  qx_out_clear(&w->out);
  if(!ft_check_focus_after_scan(&search,
                                round_offset_half_away_from_zero(window_offset),
                                window_score, &peak, &k, &top)) {
    return outf(w, "{\"none\":1}");
  }
  double model = ft_get_focus_width_k(search.dof95_steps);
  double off = fabs(peak - window_offset);
  return outf(w,
              "{\"peak\":%.1f,\"top\":%.6f,\"width\":%.3f,\"off\":%.0f,"
              "\"dof\":%.1f,\"soft\":%d}",
              peak, top, model > 0 ? k / model : 0.0, off, search.dof95_steps,
              off > search.dof95_steps / 2 ? 1 : 0);
}

int ftw_focus_strip_load(ftw* w, const char* text, size_t n) {
  w->strip_focus_count = 0;
  size_t at = 0;
  while(
    text != NULL && at < n && w->strip_focus_count < FT_MAX_FRAMES_PER_STRIP) {
    size_t end = at;
    while(end < n && text[end] != '\n') end++;
    char line[160];
    size_t length = end - at < sizeof line - 1 ? end - at : sizeof line - 1;
    memcpy(line, text + at, length);
    line[length] = 0;
    at = end + 1;
    if(strncmp(line, "frame ", 6) != 0) continue;
    char* cursor = line + 6;
    char* next;
    long frame = strtol(cursor, &next, 10);
    if(next == cursor || frame < 1) continue;
    cursor = next;
    while(*cursor == ' ') cursor++;
    if(*cursor != '=') continue;
    cursor++;
    double values[4];
    int got = 0;
    for(; got < 4; got++) {
      values[got] = strtod(cursor, &next);
      if(next == cursor) break;
      cursor = next;
    }
    if(got != 4 || !isfinite(values[0])) continue;
    strip_focus* r = &w->strip_focus_frames[w->strip_focus_count++];
    r->frame_number = (int)frame;
    r->band_middle_along_mm = values[0];
    r->scale_bucket = (int32_t)values[1];
    r->focus_offset_steps = (int64_t)values[2];
    r->in_focus_score = values[3];
  }
  return w->strip_focus_count;
}

int ftw_focus_strip_put(ftw* w, int frame, double band_mm, int bucket,
                        double offset, double top) {
  int i, rc;
  if(frame < 1 ||
     !isfinite(band_mm) ||
     bucket < 1 ||
     !isfinite(offset) ||
     !(top >= 0)) {
    return fail(w, "strip focus: frame, band, bucket, offset, top");
  }
  for(i = 0; i < w->strip_focus_count &&
             w->strip_focus_frames[i].frame_number != frame;
      i++) {
  }
  if(i == w->strip_focus_count) {
    if(w->strip_focus_count == FT_MAX_FRAMES_PER_STRIP)
      return fail(w, "strip focus: full");
    w->strip_focus_count++;
  }
  strip_focus* r = &w->strip_focus_frames[i];
  r->frame_number = frame;
  r->band_middle_along_mm = band_mm;
  r->scale_bucket = bucket;
  r->focus_offset_steps = round_offset_half_away_from_zero(offset);
  r->in_focus_score = top;
  qx_out_clear(&w->out);
  rc = outf(w,
            "# focus per frame (spec 2026-11-25): band_mm bucket offset "
            "top\n");
  for(i = 0; i < w->strip_focus_count && rc == 0; i++) {
    rc = outf(w, "frame %d = %.3f %ld %lld %.6f\n",
              w->strip_focus_frames[i].frame_number,
              w->strip_focus_frames[i].band_middle_along_mm,
              (long)w->strip_focus_frames[i].scale_bucket,
              (long long)w->strip_focus_frames[i].focus_offset_steps,
              w->strip_focus_frames[i].in_focus_score);
  }
  return rc;
}

int ftw_focusmap_load(ftw* w, const char* text, size_t n) {
  ft_err e;
  if(text == NULL || n == 0) {
    ft_clear_focusmap(&w->focus_map);
    return 0;
  }
  if(ft_parse_focusmap(&w->focus_map, text, n, &e) != FT_FOCUSMAP_OK) {
    return fail_e(w, &e);
  }
  return (int)w->focus_map.trust_count;
}

int ftw_focusmap_unknown(ftw* w) {
  const ft_focusmap* m = &w->focus_map;
  const char* previous_holder_in_sorted_records = NULL;
  int rc, count = 0;
  qx_out_clear(&w->out);
  rc = outf(w, "[");
  for(uint32_t at = 0; rc == 0 && at < m->trust_count; at++) {
    const char* id = m->trusts[at].holder;
    if(previous_holder_in_sorted_records != NULL &&
       strcmp(previous_holder_in_sorted_records, id) == 0)
      continue;
    previous_holder_in_sorted_records = id;
    if(ft_find_holder(id) != NULL) continue;
    rc = outf(w, "%s", count ? "," : "");
    rc = rc ? rc : out_json_string(w, id);
    count++;
  }
  rc = rc ? rc : outf(w, "]");
  return rc ? -1 : count;
}

int ftw_focusmap_use(ftw* w, const char* holder) {
  if(!ft_is_focusmap_holder(holder) || ft_find_holder(holder) == NULL) {
    return fail(w, "focus map: not a holder type");
  }
  memcpy(w->focus_map_holder, holder, strlen(holder) + 1);
  return 0;
}

int ftw_focusmap_peak(ftw* w, int bucket, double offset, int crops, double miss,
                      double width, double top, int date) {
  ft_focusmap_trust trust;
  char line[FT_FOCUSMAP_PEAKS_LINE_BYTES];
  if(w->focus_map_holder[0] == 0) return fail(w, "focus map: no holder picked");
  if(!isfinite(offset) ||
     !(miss >= 0) ||
     !(width >= 0) ||
     !(top >= 0) ||
     crops < 0) {
    return fail(w, "focus map: offset, crops, miss, width and top");
  }
  ft_focusmap_peak p;
  p.offset_from_curve_steps = round_offset_half_away_from_zero(offset);
  p.date_yyyymmdd = (uint32_t)date;
  p.crop_count = (uint32_t)crops;
  p.miss_from_prior_steps = (uint32_t)(miss + 0.5);
  p.measured_k_per_model_thousandths_or_0 = (uint32_t)(width * 1000 + 0.5);
  p.in_focus_score_millionths_or_0 = (uint32_t)(top * 1e6 + 0.5);
  switch(ft_record_focusmap_peak(&w->focus_map, w->focus_map_holder, bucket, &p,
                                 &trust)) {
    case FT_FOCUSMAP_OK:
      ft_format_focusmap_peaks(&trust, line);
      qx_out_clear(&w->out);
      return outf(w, "%s", line);
    case FT_FOCUSMAP_FULL:
      return fail(w, "focus map: full");
    case FT_FOCUSMAP_BAD:
      return fail(w, "focus map: a bad result (scale, offset, date, bounds)");
  }
  return -1;
}

int ftw_focus_calibration(ftw* w, double ppi, int bin) {
  int32_t bucket;
  double dof;
  int64_t median = 0;
  uint32_t results;
  int is_warned;
  if(!(ppi > 0) || bin < 1) return fail(w, "calibration: ppi and bin");
  bucket = ft_get_focusmap_bucket(ppi, bin);
  dof = ft_estimate_depth_of_field95_steps(&w->lens, bucket, 1);
  is_warned = ft_needs_focus_calibration(&w->focus_map, bucket, dof, &median);
  results = ft_get_focusmap_median(&w->focus_map, bucket, &median);
  qx_out_clear(&w->out);
  return outf(w,
              "{\"bucket\":%ld,\"results\":%u,\"median\":%lld,"
              "\"dof95\":%.1f,\"warn\":%d}",
              (long)bucket, (unsigned)results, (long long)median, dof,
              is_warned ? 1 : 0);
}

static const char* VERDICTS[] = {"none", "learning", "in", "out"};

static void edge_stop(ftw* w) {
  ft_free_edge_scan(&w->edge_scan);
  flat_free(&w->edge_flat);
  w->is_edge_scanning = 0;
}

int ftw_edge_begin(ftw* w, int bucket, const unsigned short* cal, size_t cal_n,
                   const char* meta, size_t meta_n, double along_mm,
                   const char* preview_txt, size_t preview_n) {
  long px = meta_whole_number_or_minus1(meta, meta_n, "px"),
       ppi = meta_whole_number_or_minus1(meta, meta_n, "ppi");
  const ft_focusmap_trust* trust;
  size_t cal_lines;
  ft_err e;
  edge_stop(w);
  if(w->focus_map_holder[0] == 0)
    return fail(w, "edge check: no holder picked");
  if(px < 8 || px > CROP_PX_MAX || ppi < 1) {
    return fail(w, "edge check: the window's .txt has no px or ppi");
  }
  if(cal == NULL) return fail(w, "edge check: no calibration");
  cal_lines = cal_n / ((size_t)px * RAW_BYTES_PER_PIXEL);
  if(cal_lines < 1) return fail(w, "edge check: no calibration lines");
  w->edge_flat.pixels_per_line = px;
  if(flat_begin(w, &w->edge_flat, cal, cal_lines, NULL, 0)) {
    edge_stop(w);
    return -1;
  }
  trust = ft_find_focusmap_trust(&w->focus_map, w->focus_map_holder, bucket);
  if(ft_begin_edge_scan(&w->edge_scan, (uint32_t)px, (double)ppi, along_mm,
                        trust != NULL ? &trust->edges : NULL, &e) != 0) {
    edge_stop(w);
    return fail_e(w, &e);
  }
  memcpy(w->edge_holder, w->focus_map_holder, sizeof w->edge_holder);
  w->edge_bucket = bucket;
  w->edge_blocks_told = 0;
  w->has_edge_preview_axes = preview_txt != NULL && preview_n > 0;
  if(w->has_edge_preview_axes)
    preview_axes_of(preview_txt, preview_n, &w->edge_preview_axes);
  w->is_edge_scanning = 1;
  return 0;
}

static int edge_out(ftw* w) {
  const ft_edgeband_history* h = &w->edge_scan.history_copy_at_start;
  double low, high;
  int rc, n = 0;
  qx_out_clear(&w->out);
  rc = outf(w, "{\"blocks\":[");
  for(; rc == 0 && w->edge_blocks_told < w->edge_scan.count;
      w->edge_blocks_told++, n++) {
    const ft_edge_block* b = &w->edge_scan.blocks[w->edge_blocks_told];
    double a = b->block * FT_EDGE_BLOCK_ALONG_MM,
           z = a + FT_EDGE_BLOCK_ALONG_MM;
    rc = outf(w, "%s{\"block\":%ld,\"mm\":[%g,%g],", n ? "," : "",
              (long)b->block, a, z);
    if(rc == 0 && w->has_edge_preview_axes) {
      rc = outf(w, "\"at\":[%.1f,%.1f],",
                (a - w->edge_preview_axes.line_0_centre_along_mm) /
                  w->edge_preview_axes.mm_per_line,
                (z - w->edge_preview_axes.line_0_centre_along_mm) /
                  w->edge_preview_axes.mm_per_line);
    }
    rc = rc ? rc : outf(w, "\"edges\":%u,\"spread\":", (unsigned)b->edges);
    if(isfinite(b->spread_um)) {
      rc = rc ? rc : outf(w, "%.2f", b->spread_um);
    } else {
      rc = rc ? rc : outf(w, "null");
    }
    rc = rc ? rc : outf(w, ",\"verdict\":\"%s\"}", VERDICTS[b->verdict]);
  }
  rc = rc ? rc : outf(w, "],");
  if(ft_get_edgeband_limits(h, &low, &high)) {
    rc = rc ? rc : outf(w, "\"low\":%.2f,\"high\":%.2f,", low, high);
  } else {
    rc = rc ? rc : outf(w, "\"low\":null,\"high\":null,");
  }
  return rc ? rc : outf(w, "\"strips\":%u}", (unsigned)h->strip_count);
}

int ftw_edge_lines(ftw* w, const unsigned short* raw, size_t n) {
  size_t line_bytes = (size_t)w->edge_scan.line_pixels * RAW_BYTES_PER_PIXEL,
         lines;
  float* t;
  if(!w->is_edge_scanning) return fail(w, "edge check: not begun");
  lines = n / line_bytes;
  if(raw == NULL || n % line_bytes != 0) {
    return fail(w, "edge check: not whole lines");
  }
  if(lines > 0) {
    t = malloc(lines * (size_t)w->edge_scan.line_pixels * 3 * sizeof *t);
    if(t == NULL) return fail(w, "out of memory");
    flatten_lines(&w->edge_flat, raw, lines, t);
    ft_add_edge_lines(&w->edge_scan, t, (uint32_t)lines);
    free(t);
  }
  return edge_out(w);
}

int ftw_edge_end(ftw* w) {
  if(!w->is_edge_scanning) return fail(w, "edge check: not begun");
  ft_end_edge_scan(&w->edge_scan);
  return edge_out(w);
}

int ftw_edge_join(ftw* w, int is_new_strip) {
  ft_focusmap_trust written;
  ft_edgeband_history history;
  const ft_focusmap_trust* trust;
  char line[FT_FOCUSMAP_LINE_BYTES];
  uint32_t joined;
  if(!w->is_edge_scanning) return fail(w, "edge check: not begun");
  trust = ft_find_focusmap_trust(&w->focus_map, w->edge_holder, w->edge_bucket);
  if(trust != NULL) {
    history = trust->edges;
  } else {
    memset(&history, 0, sizeof history);
  }
  joined = ft_join_edge_scan(&w->edge_scan, &history, is_new_strip != 0);
  qx_out_clear(&w->out);
  if(joined > 0) {
    if(ft_record_focusmap_edges(&w->focus_map, w->edge_holder, w->edge_bucket,
                                &history, &written) != FT_FOCUSMAP_OK) {
      edge_stop(w);
      return fail(w, "focus map: the edge history not kept (full)");
    }
    ft_format_focusmap_edges(&written, line);
    outf(w, "%s", line);
  }
  edge_stop(w);
  return (int)joined;
}

int ftw_region_sharpness(ftw* w, const unsigned short* band_lines_raw,
                         size_t band_lines_bytes, const unsigned short* cal,
                         size_t cal_n, const char* faul, size_t faul_n,
                         const char* meta, size_t meta_n, int x0, int nx) {
  double sharpness;
  if(nx < REGION_MIN_LINES_AND_COLUMNS)
    return fail(w, "region: outside the scan");
  if(score_columns(w, band_lines_raw, band_lines_bytes, cal, cal_n, faul,
                   faul_n, meta, meta_n, x0, nx, REGION_MIN_LINES_AND_COLUMNS,
                   &sharpness) != 0) {
    return -1;
  }
  qx_out_clear(&w->out);
  return isfinite(sharpness) ? outf(w, "{\"sharp\":%.6f}", sharpness)
                             : outf(w, "{\"sharp\":null}");
}

int ftw_decode_table(ftw* w, const char* encoding) {
  const uint16_t* table = ft_find_decode_table(encoding);
  int code;
  if(!table) return fail(w, "decode table: unknown encoding");
  qx_out_clear(&w->out);
  if(out_room(w, FT_COMPANDING_CODES * 2)) return fail(w, "out of memory");
  for(code = 0; code < FT_COMPANDING_CODES; code++) {
    ft_write_little_endian16(w->out.bytes + 2 * code, table[code]);
  }
  qx_out_set_length(&w->out, FT_COMPANDING_CODES * 2);
  return 0;
}

int ftw_dark_offsets(ftw* w, const unsigned char* cal, size_t n,
                     int samples_per_line) {
  ft_companding_dark dark;
  uint16_t offsets[FT_COMPANDING_RGB_CHANNELS];
  size_t line, at;
  int c;
  if(samples_per_line <= 0 || samples_per_line % FT_COMPANDING_RGB_CHANNELS)
    return fail(w, "dark offsets: bad samples per line");
  line = (size_t)samples_per_line * 2;
  ft_companding_dark_begin(&dark);
  for(at = 0; cal && at + line <= n; at += line)
    ft_companding_dark_take_line(&dark, cal + at, (uint32_t)samples_per_line);
  ft_companding_dark_offsets(&dark, offsets);
  qx_out_clear(&w->out);
  if(out_room(w, FT_COMPANDING_RGB_CHANNELS * 2))
    return fail(w, "out of memory");
  for(c = 0; c < FT_COMPANDING_RGB_CHANNELS; c++) {
    ft_write_little_endian16(w->out.bytes + 2 * c, offsets[c]);
  }
  qx_out_set_length(&w->out, FT_COMPANDING_RGB_CHANNELS * 2);
  return 0;
}

int ftw_microcode_check(ftw* w, const unsigned char* image, size_t n) {
  static const char* RESULTS[] = {"ok", "size", "unknown"};
  ft_microcode_match match = ft_check_microcode(image, n, ft_microcode_tested,
                                                ft_microcode_tested_count);
  qx_out_clear(&w->out);
  int rc = outf(w,
                "{\"result\":\"%s\",\"size\":%lu,\"sha256\":\"%s\","
                "\"entry\":",
                RESULTS[match.result], (unsigned long)n, match.sha256);
  if(rc == 0 && match.entry == NULL) rc = outf(w, "null");
  if(rc == 0 && match.entry != NULL) {
    rc = outf(
      w, "{\"sha256\":\"%s\",\"version\":", match.entry->file_sha256_lower_hex);
    rc = rc ? rc : out_json_string(w, match.entry->version);
    rc = rc ? rc : outf(w, ",\"models\":");
    rc = rc ? rc : out_json_string(w, match.entry->models_tested_on);
    rc = rc ? rc : outf(w, "}");
  }
  return rc ? rc : outf(w, "}");
}

static int out_take_owned_text(ftw* w, char* text) {
  if(text == NULL) return fail(w, "out of memory");
  qx_out_clear(&w->out);
  size_t length = strlen(text);
  if(out_room(w, length) != 0) {
    free(text);
    return fail(w, "out of memory");
  }
  memcpy(w->out.bytes, text, length + 1);
  qx_out_set_length(&w->out, length);
  free(text);
  return 0;
}

int ftw_scan_state(ftw* w, const char* text, size_t n) {
  return out_take_owned_text(w, qx_scan_state(text, n));
}

int ftw_scan_check(ftw* w, const char* text, size_t n) {
  return out_take_owned_text(w, qx_scan_check(text, n));
}

int ftw_job_is_structural(ftw* w, const char* text, size_t n) {
  (void)w;
  return qx_job_text_is_structural(text, n) ? 1 : 0;
}

int ftw_job_changed(ftw* w, const char* was, size_t was_n, const char* now,
                    size_t now_n) {
  return out_take_owned_text(w, qx_job_text_changed(was, was_n, now, now_n));
}

int ftw_job_with_peeks(ftw* w, const char* text, size_t n, const int* peeks,
                       int count, int default_peek) {
  size_t pairs = count_or_zero(count);
  return out_take_owned_text(
    w, qx_job_text_with_peeks(text, n, (const int32_t*)peeks, pairs,
                              default_peek));
}

int ftw_dust_model(ftw* w, const unsigned char* bytes, size_t n, int part) {
  qx_dust_model model;
  ft_err error;
  if(qx_dust_model_read(bytes, n, &model, &error) != 0)
    return fail_e(w, &error);
  int rc = 0;
  if(part == 0) {
    rc = out_take_owned_text(w, qx_dust_model_layout(&model));
  } else {
    size_t length = model.shader_float_count *
                    sizeof *model.malloced_shader_weights_and_biases;
    rc = out_copy_little_endian_host_bytes(
      w, model.malloced_shader_weights_and_biases, length);
  }
  qx_dust_model_free(&model);
  return rc;
}

int ftw_keymaps(ftw* w) { return out_take_owned_text(w, qx_keymap_json()); }

int ftw_library_state(ftw* w, const char* text, size_t n) {
  return out_take_owned_text(w, qx_library_state(text, n));
}

int ftw_library_new(ftw* w) {
  return out_take_owned_text(w, qx_library_new_text());
}

int ftw_view(ftw* w, const double* numbers, int count) {
  qx_view_input input;
  size_t given = count_or_zero(count);
  if(qx_view_input_read(numbers, given, &input) != 0)
    return fail(w, "the view takes 13 numbers");
  qx_view view = qx_view_make(&input);
  double numbers_out[QX_VIEW_NUMBERS];
  qx_view_write(&view, numbers_out);
  return out_copy_little_endian_host_bytes(w, numbers_out, sizeof numbers_out);
}

static char* copy_out_as_text(ftw* w) {
  char* text = malloc(w->out.length + 1);
  if(text == NULL) return NULL;
  if(w->out.length > 0) memcpy(text, w->out.bytes, w->out.length);
  text[w->out.length] = 0;
  return text;
}

static int texts_out(ftw* w, int32_t rc, char* text, const ft_err* error) {
  if(rc != 0) return fail_e(w, error);
  return out_take_owned_text(w, text);
}

int ftw_dng_text(ftw* w, const char* words, size_t n, const int* clock,
                 int count) {
  char* text = NULL;
  ft_err error;
  size_t fields = count_or_zero(count);
  int32_t rc =
    qx_texts_dng(words, n, (const int32_t*)clock, fields, &text, &error);
  return texts_out(w, rc, text, &error);
}

int ftw_day(ftw* w, const int* clock, int count) {
  ft_err error;
  size_t fields = count_or_zero(count);
  int32_t day = qx_texts_day((const int32_t*)clock, fields, &error);
  return day < 0 ? fail_e(w, &error) : day;
}

int ftw_edge_said(ftw* w, const char* what, size_t what_n, const char* result,
                  size_t n) {
  char* text = NULL;
  ft_err error;
  (void)what_n;
  int32_t rc = qx_texts_edge(what, result, n, &text, &error);
  return texts_out(w, rc, text, &error);
}

int ftw_calibration_said(ftw* w, const char* result, size_t n, int is_edge) {
  char* text = NULL;
  ft_err error;
  int32_t rc = qx_texts_calibration(result, n, is_edge != 0, &text, &error);
  return texts_out(w, rc, text, &error);
}

int ftw_redetect_said(ftw* w, const char* result, size_t n) {
  char* text = NULL;
  ft_err error;
  int32_t rc = qx_texts_redetect(result, n, &text, &error);
  return texts_out(w, rc, text, &error);
}

int ftw_focusmap_boot(ftw* w, const char* text, size_t n, const char* status,
                      size_t status_n) {
  char load_error[sizeof w->err];
  bool is_read = ftw_focusmap_load(w, text, n) >= 0;
  if(is_read == false) {
    memcpy(load_error, w->err, sizeof load_error);
    if(ftw_focusmap_load(w, NULL, 0) < 0) return -1;
  }
  if(ftw_focusmap_unknown(w) < 0) return -1;
  char* unknown = copy_out_as_text(w);
  if(unknown == NULL) return fail(w, "out of memory");
  char* warning = NULL;
  ft_err error;
  int32_t rc = qx_texts_focusmap_warning(is_read ? NULL : load_error, unknown,
                                         strlen(unknown), status, status_n,
                                         &warning, &error);
  free(unknown);
  return texts_out(w, rc, warning, &error);
}

int ftw_holder_decide_end(ftw* w, const char* choice, size_t choice_n,
                          const char* end, size_t n) {
  size_t start = 0;
  size_t length = 0;
  (void)choice_n;
  if(qx_texts_find_holder_code(end, n, &start, &length) == false) {
    qx_out_clear(&w->out);
    return outf(w, "null");
  }
  char* code = malloc(length + 1);
  if(code == NULL) return fail(w, "out of memory");
  memcpy(code, end + start, length);
  code[length] = 0;
  int rc = ftw_holder_decide(w, choice, code);
  free(code);
  return rc;
}

int ftw_resolution_buttons(ftw* w, const double* ppi, int n, const char* why,
                           size_t why_n) {
  (void)why_n;
  if(ftw_resolutions(w, ppi, n) != 0) return -1;
  char* list = copy_out_as_text(w);
  if(list == NULL) return fail(w, "out of memory");
  char* text = NULL;
  ft_err error;
  int32_t rc = qx_texts_resolutions(list, strlen(list), why, &text, &error);
  free(list);
  return texts_out(w, rc, text, &error);
}

int ftw_dust_plan(ftw* w, int columns, int rows, double ppi, const int* widths,
                  int count) {
  ft_err error;
  if(count == 0) {
    if(qx_dust_plan_check(columns, rows, ppi, &error) != 0)
      return fail_e(w, &error);
    qx_out_clear(&w->out);
    return 0;
  }
  if(count != QX_DUST_LEVELS) return fail(w, "dust: not the network's widths");
  uint32_t levels[QX_DUST_LEVELS];
  for(int k = 0; k < QX_DUST_LEVELS; k++) {
    if(widths[k] < 0) return fail(w, "dust: not the network's widths");
    levels[k] = (uint32_t)widths[k];
  }
  char* text = qx_dust_plan(columns, rows, ppi, levels, &error);
  if(text == NULL) return fail_e(w, &error);
  return out_take_owned_text(w, text);
}

int ftw_update_view(ftw* w, const char* status, size_t n, const char* running) {
  return out_take_owned_text(w, qx_words_update_view(status, n, running));
}

int ftw_microcode_status(ftw* w, const char* status, size_t n) {
  return out_take_owned_text(w, qx_words_microcode_status(status, n));
}

int ftw_microcode_sent(ftw* w, int http_status, const char* answer, size_t n) {
  return out_take_owned_text(w,
                             qx_words_microcode_sent(http_status, answer, n));
}

int ftw_microcode_picked(ftw* w, const unsigned char* image, size_t n,
                         const char* name) {
  ft_microcode_match match = ft_check_microcode(image, n, ft_microcode_tested,
                                                ft_microcode_tested_count);
  return out_take_owned_text(w, qx_words_microcode_picked(&match, n, name));
}

int ftw_spool_ends_whole(ftw* w, const unsigned char* tail, size_t n) {
  (void)w;
  return qx_spool_ends_whole(tail, n) ? 1 : 0;
}

int ftw_text_fields(ftw* w) {
  char* json = qx_fields_json(w->text);
  if(json == NULL) return fail(w, "out of memory");
  free(w->fields_json);
  w->fields_json = json;
  return 0;
}

const char* ftw_fields(const ftw* w) {
  return w->fields_json != NULL ? w->fields_json : "{}";
}

static int out_view(ftw* w, char* (*view)(const char*, size_t, ft_err*),
                    const char* text, size_t n) {
  ft_err error;
  char* said = view(text, n, &error);
  if(said == NULL) return fail_e(w, &error);
  return out_take_owned_text(w, said);
}

int ftw_library_view_words(ftw* w, const char* text, size_t n) {
  return out_view(w, qx_library_view_words, text, n);
}

int ftw_library_view_look(ftw* w, const char* text, size_t n) {
  return out_view(w, qx_library_view_look, text, n);
}

int ftw_library_view_tiles(ftw* w, const char* text, size_t n) {
  return out_view(w, qx_library_view_tiles, text, n);
}

int ftw_library_view_frame(ftw* w, const char* text, size_t n) {
  return out_view(w, qx_library_view_frame, text, n);
}

int ftw_library_view_editor(ftw* w, const char* text, size_t n) {
  return out_view(w, qx_library_view_editor, text, n);
}

int ftw_library_view_fit(ftw* w, const char* text, size_t n) {
  return out_view(w, qx_library_view_fit, text, n);
}

int ftw_library_view_canvas(ftw* w, const char* text, size_t n) {
  return out_view(w, qx_library_view_canvas, text, n);
}

int ftw_library_view_merge(ftw* w, const char* text, size_t n) {
  return out_view(w, qx_library_view_merge, text, n);
}

int ftw_library_view_name(ftw* w, const char* text, size_t n) {
  return out_view(w, qx_library_view_name, text, n);
}

static int plan_out(ftw* w, char* text, const ft_err* error) {
  return text == NULL ? fail_e(w, error) : out_take_owned_text(w, text);
}

int ftw_plan_frames(ftw* w, const char* text, size_t n) {
  static int32_t numbers[FT_MAX_FRAMES_PER_STRIP];
  qx_plan_sizes sizes;
  ft_err error;
  if(!w->has_base_job) return fail(w, "no strip.job");
  for(uint32_t i = 0; i < w->base_job.frame_count; i++)
    numbers[i] = (int32_t)w->base_job.frames[i].number;
  if(qx_plan_sizes_read(text, n, numbers, w->base_job.frame_count, &sizes,
                        &error) != 0)
    return fail_e(w, &error);
  int rc = 0;
  qx_out_clear(&w->out);
  if(sizes.is_empty == false) {
    rc = plan_with_speed_or_dmax(
      w, sizes.share_long_side_px_or_0_unplanned,
      sizes.count ? (const int*)sizes.focus_peek_before_window : NULL,
      sizes.count ? sizes.speed_over_dmax : NULL, (int)sizes.count);
    if(rc >= 0 && ftw_job_text(w) != 0) rc = -1;
  } else {
    w->has_planned_job = 0;
  }
  qx_plan_sizes_free(&sizes);
  return rc;
}

int ftw_plan_dofs(ftw* w, const char* preview_txt, size_t n) {
  ft_err error;
  if(ftw_job_json(w, preview_txt, n) != 0) return -1;
  return plan_out(
    w, qx_plan_dofs((const char*)w->out.bytes, w->out.length, &error), &error);
}

int ftw_plan_task(ftw* w, const char* text, size_t n) {
  ft_err error;
  return plan_out(w, qx_plan_task(text, n, &error), &error);
}

int ftw_search_band(ftw* w, double ppi, double bin, double window_x,
                    double window_y, double crop_x, double crop_y,
                    double crop_w, double crop_h) {
  const double numbers[8] = {ppi,    bin,    window_x, window_y,
                             crop_x, crop_y, crop_w,   crop_h};
  ft_err error;
  return plan_out(w, qx_plan_band(numbers, &error), &error);
}

static int replay_crops_keeping_first_refusal(ftw* w, const char* text,
                                              size_t n, double* best_out) {
  qx_plan_sharp sharp;
  ft_err error;
  char said[sizeof w->err];
  int rc = 0;
  if(qx_plan_sharp_read(text, n, &sharp, &error) != 0) return fail_e(w, &error);
  ftw_sweep_reset(w);
  for(size_t k = 0; k < sharp.count; k++) {
    if(ftw_sweep_point(w, sharp.offsets[k], sharp.scores[k]) != 0 && rc == 0) {
      memcpy(said, w->err, sizeof said);
      rc = -1;
    }
  }
  if(rc != 0) memcpy(w->err, said, sizeof said);
  *best_out = sharp.best;
  qx_plan_sharp_free(&sharp);
  return rc;
}

int ftw_sweep_replay(ftw* w, const char* text, size_t n) {
  double best;
  return replay_crops_keeping_first_refusal(w, text, n, &best);
}

int ftw_search_check(ftw* w, double ppi, double bin, double score,
                     const char* sharp, size_t sharp_n, const char* found,
                     size_t found_n, const char* what, size_t what_n) {
  static const char NONE[] = "{\"none\":1}";
  const char* after = NONE;
  size_t after_n = sizeof NONE - 1;
  double best;
  ft_err error;
  (void)what_n;
  if(replay_crops_keeping_first_refusal(w, sharp, sharp_n, &best) != 0)
    return -1;
  if(!isnan(score)) {
    if(ftw_search_after(w, ppi, qx_plan_js_to_int32(bin),
                        qx_plan_found_offset(found, found_n), score) != 0)
      return -1;
    after = (const char*)w->out.bytes;
    after_n = w->out.length;
  }
  return plan_out(w,
                  qx_plan_after(after, after_n, score, best, found, found_n,
                                what ? what : "", &error),
                  &error);
}

int ftw_search_answer(ftw* w, double ppi, double bin, double centre,
                      double width, double reference, double typical, int lean,
                      double dof, const char* what, size_t what_n) {
  ft_err error;
  (void)what_n;
  if(ftw_search_decide(w, ppi, qx_plan_js_to_int32(bin), centre, width,
                       reference, typical, lean) != 0)
    return -1;
  return plan_out(w,
                  qx_plan_answer((const char*)w->out.bytes, w->out.length, dof,
                                 ppi, bin, what ? what : "", &error),
                  &error);
}

int ftw_frame_names(ftw* w, double frame) {
  return out_take_owned_text(w, qx_plan_frame_names(frame));
}

int ftw_split_cut(ftw* w, double x, double width, double cut, double tap_frame,
                  double tap_x, double frame) {
  qx_out_clear(&w->out);
  return outf(w, "%.17g",
              qx_plan_split_cut(x, width, cut, tap_frame, tap_x, frame));
}

int ftw_scan_new(ftw* w, const char* args, size_t n) {
  ft_err error = {""};
  char* text = qx_scan_record_new(args, n, FT_VERSION, &error);
  return text == NULL ? fail_e(w, &error) : out_take_owned_text(w, text);
}

int ftw_scan_change(ftw* w, const char* frames, size_t frames_n,
                    const char* change, size_t change_n) {
  ft_err error = {""};
  char* text =
    qx_scan_record_change(frames, frames_n, change, change_n, &error);
  return text == NULL ? fail_e(w, &error) : out_take_owned_text(w, text);
}

int ftw_scan_decode(ftw* w, const char* frames, size_t n) {
  ft_err error = {""};
  char* text = qx_scan_record_decode(frames, n, &error);
  return text == NULL ? fail_e(w, &error) : out_take_owned_text(w, text);
}

int ftw_scan_out(ftw* w, const char* args, size_t n) {
  ft_err error = {""};
  char* text = qx_scan_record_out(args, n, &error);
  return text == NULL ? fail_e(w, &error) : out_take_owned_text(w, text);
}

int ftw_print_from(ftw* w, const char* scan, size_t n) {
  qx_scan_record_print print;
  ft_err error;
  if(qx_scan_record_print_read(scan, n, &print, &error) != 0)
    return fail_e(w, &error);
  int rc = ftw_print_new(w, print.stock);
  if(rc >= 0 && print.paper_or_null_for_stock_print != NULL)
    rc = ftw_print_paper(w, print.paper_or_null_for_stock_print);
  for(size_t i = 0; rc >= 0 && i < print.frame_count; i++) {
    const qx_scan_record_print_frame* f = &print.frames[i];
    if(f->has_clicks)
      rc = ftw_print_clicks(w, f->frame_number, f->cmyd_clicks[0],
                            f->cmyd_clicks[1], f->cmyd_clicks[2],
                            f->cmyd_clicks[3]);
    if(rc >= 0 && f->has_rotate)
      rc = ftw_print_rotate(w, f->frame_number, f->rotate_degrees);
    if(rc >= 0 && f->name != NULL)
      rc = ftw_print_set_name(w, f->frame_number, f->name);
  }
  qx_scan_record_print_free(&print);
  return rc < 0 ? -1 : 0;
}

int ftw_queue(ftw* w, const char* call, size_t call_n, const char* text,
              size_t n) {
  (void)call_n;
  ft_err error;
  char* said = qx_queue(call, text, n, &error);
  return said != NULL ? out_take_owned_text(w, said) : fail_e(w, &error);
}
