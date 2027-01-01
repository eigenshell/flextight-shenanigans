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
#include "ft_focus_probe.h"
#include "ft_focus_text.h"
#include "ft_focusmap.h"
#include "ft_frame_print.h"
#include "ft_geom.h"
#include "ft_holder.h"
#include "ft_holder_code.h"
#include "ft_icc.h"
#include "ft_job.h"
#include "ft_jpeg.h"
#include "ft_line_period.h"
#include "ft_microcode.h"
#include "ft_motor_positions.h"
#include "ft_noise_model.h"
#include "ft_nr_backend.h"
#include "ft_nr_stream.h"
#include "ft_output.h"
#include "ft_paper.h"
#include "ft_plan.h"
#include "ft_pm.h"
#include "ft_preview.h"
#include "ft_print.h"
#include "ft_resize.h"
#include "ft_scan_cut.h"
#include "ft_scan_plan.h"
#include "ft_scan_request.h"
#include "ft_sha256.h"
#include "ft_sharpness.h"
#include "ft_stream_detect.h"
#include "ft_version.h"
#include "ft_white_check.h"
#include "qx_box_average.h"
#include "qx_dark.h"
#include "qx_dust.h"
#include "qx_estimate.h"
#include "qx_exposure.h"
#include "qx_fields.h"
#include "qx_film_shift.h"
#include "qx_flat.h"
#include "qx_focus.h"
#include "qx_focus_sweep.h"
#include "qx_frame_print.h"
#include "qx_frames.h"
#include "qx_job_text.h"
#include "qx_json.h"
#include "qx_keymap.h"
#include "qx_library.h"
#include "qx_library_rules.h"
#include "qx_library_view.h"
#include "qx_log.h"
#include "qx_meta.h"
#include "qx_orient.h"
#include "qx_out.h"
#include "qx_output.h"
#include "qx_plan.h"
#include "qx_print.h"
#include "qx_print_rules.h"
#include "qx_queue.h"
#include "qx_scan.h"
#include "qx_scan_record.h"
#include "qx_scan_rules.h"
#include "qx_spool.h"
#include "qx_stream.h"
#include "qx_texts.h"
#include "qx_view.h"
#include "qx_window.h"
#include "qx_words.h"
#include "qx_writer.h"

#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ != __ORDER_LITTLE_ENDIAN__
#error "the page and the .cal take the engine's bytes as little-endian"
#endif

#define MM_PER_INCH 25.4
#define MOST_FIRST_FRAME_NUMBER 9999
#define DNG_SAMPLE_FULL_SCALE 65535.0f
#define RAW_BYTES_PER_PIXEL 6
#define MIN_CUT_SIDE_PIXELS 8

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
  qx_box_average copy[COPY_COUNT];
  qx_box_average balance_boxes;
  balance_key balance_measured_for;
  ft_print_roll balance_roll;
  ft_print_frame balance_frame;
  ft_image resized[COPY_COUNT];
  int resized_long_edge[COPY_COUNT];
} editor_look;

static void look_free(editor_look* l) {
  int c;
  if(!l) return;
  for(c = 0; c < COPY_COUNT; c++) {
    qx_box_average_free(&l->copy[c]);
    ft_free_image(&l->resized[c]);
  }
  qx_box_average_free(&l->balance_boxes);
  free(l);
}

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

#define EDGE_JOINED_STRIPS_KEPT 64
#define STRIP_NAME_BYTES_WITH_NUL 128

typedef struct edge_joined_strips {
  char names[EDGE_JOINED_STRIPS_KEPT][STRIP_NAME_BYTES_WITH_NUL];
  uint32_t count;
  uint32_t next_slot;
} edge_joined_strips;

#define DUST_FRAMES_AT_ONCE 4

struct ftw {
  ft_lens lens;
  ft_dmax_table measured_dmax;
  qx_frames frames;
  qx_print print;
  int preview_frame_count;
  preview_frame preview_frames[FT_MAX_FRAMES_PER_STRIP];
  qx_flat live_bar_flat;
  qx_stream stream;
  long strip_balance_rows;
  balance_key strip_balance_measured_for;
  ft_print_roll strip_roll;
  ft_print_frame strip_frame;
  ft_image strip_balance_image;
  qx_focus focus;
  qx_focus_sweep focus_sweep;
  edge_joined_strips edge_joined;
  qx_output output;
  editor_look* look;
  qx_dust_network dust_network;
  qx_dust* dust_cleaners[DUST_FRAMES_AT_ONCE];
  qx_orient_network orient_network;
  qx_dark_collector dark_lines_of_new_scans;
  qx_out out;
  char* fields_json;
  char text[FT_FRAME_PRINT_TEXT_BYTES];
  char err[sizeof(((ft_err*)0)->message)];
};

static void stream_free(ftw* w) {
  qx_stream_free(&w->stream);
  w->strip_balance_rows = 0;
}

static int recut_edited(ftw* w, int frame, ft_err* e);

static int fail(ftw* w, const char* msg) {
  snprintf(w->err, sizeof w->err, "%s", msg);
  return -1;
}

static int fail_e(ftw* w, const ft_err* e) { return fail(w, e->message); }

static int status_or_fail(ftw* w, int32_t status, const ft_err* error) {
  return status >= 0 ? (int)status : fail_e(w, error);
}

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

static void forget_which_frame_a_slot_holds(preview_frame* p) {
  p->frame = 0;
  p->balance_measured_for = NO_BALANCE;
}

static void empty_a_vacated_slot(preview_frame* p) {
  ft_init_image(&p->image);
  ft_init_image(&p->dust_removed);
  ft_init_image(&p->noise_reduced);
  ft_init_image(&p->stats_proxy);
  forget_which_frame_a_slot_holds(p);
}

static void remove_preview_slot_at(ftw* w, int k) {
  preview_frame_free(&w->preview_frames[k]);
  for(; k + 1 < w->preview_frame_count; k++)
    w->preview_frames[k] = w->preview_frames[k + 1];
  w->preview_frame_count--;
  empty_a_vacated_slot(&w->preview_frames[w->preview_frame_count]);
}

static void preview_free(ftw* w) {
  int i;
  for(i = 0; i < w->preview_frame_count; i++)
    preview_frame_free(&w->preview_frames[i]);
  w->preview_frame_count = 0;
}

void ftw_free(ftw* w) {
  if(!w) return;
  preview_free(w);
  stream_free(w);
  qx_focus_free(&w->focus);
  qx_focus_sweep_free(&w->focus_sweep);
  qx_flat_free(&w->live_bar_flat);
  qx_output_free(&w->output);
  look_free(w->look);
  ft_free_image(&w->strip_balance_image);
  qx_print_free(&w->print);
  for(int handle = 0; handle < DUST_FRAMES_AT_ONCE; handle++)
    qx_dust_free(w->dust_cleaners[handle]);
  qx_dust_network_close(&w->dust_network);
  qx_orient_network_close(&w->orient_network);
  qx_dark_forget_oldest(&w->dark_lines_of_new_scans, UINT32_MAX);
  qx_out_free(&w->out);
  free(w->fields_json);
  free(w);
}

const char* ftw_error(const ftw* w) { return w->err; }

const unsigned char* ftw_out(const ftw* w) { return w->out.bytes; }

size_t ftw_out_len(const ftw* w) { return w->out.length; }

void ftw_out_release(ftw* w) { qx_out_free(&w->out); }

const char* ftw_text(const ftw* w) { return w->text; }

void* ftw_alloc(size_t n) { return malloc(n ? n : 1); }

void ftw_release(void* p) { free(p); }

int ftw_version(ftw* w) {
  qx_out_clear(&w->out);
  return outf(w, "%s", FT_VERSION);
}

static const char* FILM_MODES[3] = {"negative", "slide", "bw"};

int ftw_emulsions(ftw* w) {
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
            : outf(w, ",\"mode\":\"%s\",\"papers\":%s}", FILM_MODES[em->mode],
                   em->print == &ft_print_module_finish ? "true" : "false");
  }
  return rc ? rc : outf(w, "]");
}

int ftw_papers(ftw* w) {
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
      rc = outf(w, "%s\"%s\"", first ? "" : ",", FILM_MODES[mode]);
      first = 0;
    }
    rc = rc ? rc : outf(w, "]}");
  }
  return rc ? rc : outf(w, "]");
}

static int resolutions_for(ftw* w, const double* ppi, int n,
                           const ft_holder* holder_or_null) {
  double ceiling_ppi = holder_or_null != NULL
                         ? ft_get_holder_scale_ceiling_ppi(holder_or_null)
                         : FT_SCALE_MAX_PPI;
  const ft_optics_limits optics_limits = {
    FT_CURVE_TRUSTED_MIN_SCALE_PPI, ceiling_ppi, &w->lens, &w->measured_dmax};
  int i, rc, shown = 0;
  uint32_t bins[6];
  for(i = 0; i < n; i++)
    if(!ft_find_bins_for_ppi(ppi[i], FT_SCALE_MAX_PPI, bins)) {
      snprintf(w->err, sizeof w->err, "%g ppi: out of the optics' range",
               ppi[i]);
      return -1;
    }
  qx_out_clear(&w->out);
  rc = outf(w, "[");
  for(i = 0; i < n && !rc; i++) {
    double full_frame_long_px = ppi[i] * FT_FULL_FRAME_LONG_MM / 25.4;
    double dmax;
    const ft_dmax_measure* source = NULL;
    if(holder_or_null != NULL &&
       !ft_can_holder_scan_ppi(holder_or_null, ppi[i]))
      continue;
    rc = outf(w, "%s{\"ppi\":%g,\"px\":%.0f,\"dmax\":", shown++ ? "," : "",
              ppi[i], full_frame_long_px);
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

int ftw_resolutions(ftw* w, const double* ppi, int n,
                    const char* holder_or_null, size_t holder_bytes) {
  const ft_holder* holder = NULL;
  if(holder_or_null != NULL && holder_bytes > 0) {
    char id[FT_HOLDER_ID_MAX];
    if(holder_bytes >= sizeof id) holder_bytes = sizeof id - 1;
    memcpy(id, holder_or_null, holder_bytes);
    id[holder_bytes] = '\0';
    holder = ft_find_holder(id);
    if(holder == NULL) {
      snprintf(w->err, sizeof w->err, "resolutions: no holder %s", id);
      return -1;
    }
  }
  return resolutions_for(w, ppi, n, holder);
}

int ftw_holders(ftw* w) {
  const char* id;
  int i, rc;
  qx_out_clear(&w->out);
  rc = outf(w, "[");
  for(i = 0; !rc && (id = ft_get_holder_id_at((uint32_t)i)) != NULL; i++) {
    const ft_holder* h = ft_find_holder(id);
    rc = outf(w, "%s{\"name\":", i ? "," : "");
    rc = rc ? rc : out_json_string(w, id);
    rc = rc ? rc : outf(w, ",\"label\":");
    rc = rc ? rc : out_json_string(w, h != NULL ? h->label : "");
    rc = rc ? rc : outf(w, "}");
  }
  return rc ? rc : outf(w, "]");
}

static char* holder_bytes_the_registry_points_into;

static const char* skip_json_white_space(const char* at, const char* end) {
  while(at < end && (*at == ' ' || *at == '\t' || *at == '\n' || *at == '\r'))
    at++;
  return at;
}

static const char* after_json_string(const char* at, const char* end) {
  for(at++; at < end; at++) {
    if(*at == '\\') {
      at++;
    } else if(*at == '"') {
      return at + 1;
    }
  }
  return end;
}

static const char* after_json_value(const char* at, const char* end) {
  int depth = 0;
  while(at < end) {
    if(*at == '"') {
      at = after_json_string(at, end);
      if(depth == 0) return at;
      continue;
    }
    if(*at == '{' || *at == '[') depth++;
    if(*at == '}' || *at == ']') {
      if(depth == 0) return at;
      if(--depth == 0) return at + 1;
    }
    if(*at == ',' && depth == 0) return at;
    at++;
  }
  return at;
}

#define HOLDER_KEY_SHOWN_MAX 40

typedef struct holder_file_spans {
  ft_holder_file files[FT_HOLDER_COUNT_MAX];
  char names[FT_HOLDER_COUNT_MAX][FT_HOLDER_ID_MAX + sizeof ".json"];
  const char* starts[FT_HOLDER_COUNT_MAX];
  size_t lengths[FT_HOLDER_COUNT_MAX];
  uint32_t count;
} holder_file_spans;

static int find_holder_file_spans(ftw* w, const qx_json* list, const char* text,
                                  size_t n, holder_file_spans* spans) {
  const char* end = text + n;
  const char* at = skip_json_white_space(text, end) + 1;
  spans->count = 0;
  for(const qx_json* member = list->first; member != NULL;
      member = member->next) {
    at = skip_json_white_space(at, end);
    at = skip_json_white_space(after_json_string(at, end), end) + 1;
    const char* value = skip_json_white_space(at, end);
    const char* value_end = after_json_value(value, end);
    at = skip_json_white_space(value_end, end);
    if(at < end && *at == ',') at++;
    if(member->type != QX_JSON_OBJECT && member->type != QX_JSON_STRING)
      return fail(w, "holders: a holder is neither its file nor a text");
    uint32_t index = spans->count;
    snprintf(spans->names[index], sizeof spans->names[index], "%s.json",
             member->key);
    if(member->key_length >= FT_HOLDER_ID_MAX ||
       strlen(member->key) != member->key_length ||
       !ft_is_holder_file_name(spans->names[index])) {
      snprintf(w->err, sizeof w->err, "holders: \"%.*s\" is not a holder id",
               HOLDER_KEY_SHOWN_MAX, member->key);
      return -1;
    }
    spans->count++;
    spans->starts[index] =
      member->type == QX_JSON_OBJECT ? value : member->string;
    spans->lengths[index] = member->type == QX_JSON_OBJECT
                              ? (size_t)(value_end - value)
                              : member->string_length;
  }
  at = skip_json_white_space(at, end);
  if(at < end && *at != '}') return fail(w, "holders: a holder named twice");
  return 0;
}

static int load_holder_file_spans(ftw* w, holder_file_spans* spans) {
  size_t total = 1;
  for(uint32_t index = 0; index < spans->count; index++)
    total += spans->lengths[index];
  char* bytes = malloc(total);
  if(bytes == NULL) return fail(w, "out of memory");
  size_t at = 0;
  for(uint32_t index = 0; index < spans->count; index++) {
    memcpy(bytes + at, spans->starts[index], spans->lengths[index]);
    spans->files[index].name = spans->names[index];
    spans->files[index].bytes = (const uint8_t*)bytes + at;
    spans->files[index].length = spans->lengths[index];
    at += spans->lengths[index];
  }
  if(ft_load_holders(spans->files, spans->count) != 0) {
    free(bytes);
    return fail(w, "holders: a holder named twice");
  }
  free(holder_bytes_the_registry_points_into);
  holder_bytes_the_registry_points_into = bytes;
  return 0;
}

int ftw_holders_load(ftw* w, const char* text, size_t n) {
  ft_err error = {""};
  qx_json* list = qx_json_parse(text, n, &error);
  if(list == NULL || list->type != QX_JSON_OBJECT) {
    qx_json_free(list);
    return fail(w, "holders: not the scan server's holder list");
  }
  if(list->count > FT_HOLDER_COUNT_MAX) {
    snprintf(w->err, sizeof w->err, "holders: %u holders, %d at most",
             (unsigned)list->count, FT_HOLDER_COUNT_MAX);
    qx_json_free(list);
    return -1;
  }
  static holder_file_spans spans;
  int rc = find_holder_file_spans(w, list, text, n, &spans);
  rc = rc ? rc : load_holder_file_spans(w, &spans);
  qx_json_free(list);
  return rc;
}

int ftw_lens(ftw* w, const char* text, size_t n) {
  ft_err e;
  if(n == 0) {
    w->lens = ft_lens_default;
    return 0;
  }
  return ft_parse_lens(&w->lens, text, n, &e) ? fail_e(w, &e) : 0;
}

int ftw_motor_positions_import(ftw* w, const char* text, size_t n) {
  ft_motor_positions_import import;
  ft_err e;
  char* focusmap = malloc(n + 1);
  if(focusmap == NULL) return fail(w, "motor positions import: out of memory");
  if(ft_import_motor_positions(text, n, &import, focusmap, n + 1, &e)) {
    free(focusmap);
    return fail_e(w, &e);
  }
  qx_out_clear(&w->out);
  int rc = outf(w, "{\"focus_txt\":");
  rc = rc ? rc : out_json_string(w, import.focus_txt);
  rc = rc ? rc : outf(w, ",\"scanner_id\":");
  rc = rc ? rc : out_json_string(w, import.scanner_id_or_empty);
  rc = rc ? rc : outf(w, ",\"focusmap\":");
  rc = rc                        ? rc
       : import.carries_focusmap ? out_json_string(w, focusmap)
                                 : outf(w, "null");
  free(focusmap);
  return rc ? rc : outf(w, "}");
}

int ftw_motor_positions_export(ftw* w, const char* focus_txt,
                               size_t focus_txt_bytes, const char* focusmap,
                               size_t focusmap_bytes, const char* scanner_id,
                               size_t scanner_id_bytes) {
  ft_motor_positions_export_input input = {focus_txt,  focus_txt_bytes,
                                           focusmap,   focusmap_bytes,
                                           scanner_id, scanner_id_bytes};
  size_t capacity =
    ft_motor_positions_export_capacity(focus_txt_bytes, focusmap_bytes);
  char* file = malloc(capacity);
  if(file == NULL) return fail(w, "motor positions export: out of memory");
  ft_motor_positions_export exported;
  ft_err e;
  if(ft_export_motor_positions(&input, file, capacity, &exported, &e)) {
    free(file);
    return fail_e(w, &e);
  }
  qx_out_clear(&w->out);
  int rc = outf(w, "{\"file\":");
  rc = rc ? rc : out_json_string(w, file);
  rc = rc ? rc : outf(w, ",\"scanner_id\":");
  rc = rc ? rc : out_json_string(w, exported.scanner_id_or_empty);
  free(file);
  return rc ? rc : outf(w, "}");
}

int ftw_dmax_load(ftw* w, const char* text, size_t n) {
  ft_err e;
  return ft_parse_dmax_table(&w->measured_dmax, text, n, &e) ? fail_e(w, &e)
                                                             : 0;
}

static bool is_cal_whole_lines_of_px_on_the_ccd(int64_t px, size_t cal_n) {
  if(px < 1 || px > FT_CCD_PIXELS_READ || cal_n == 0) return false;
  size_t line_bytes = (size_t)px * RAW_BYTES_PER_PIXEL;
  return cal_n % line_bytes == 0 && cal_n / line_bytes <= UINT32_MAX;
}

static bool is_scan_slowed(const char* part_head, size_t part_head_n) {
  return qx_meta_whole_number_or_minus1(part_head, part_head_n, "line_period") >
         FT_LINE_PERIOD_BYTE_STOCK;
}

static int out_dmax_table(ftw* w) {
  static char text[4096];
  size_t length = ft_format_dmax_table(&w->measured_dmax, text, sizeof text);
  if(length >= sizeof text) return fail(w, "dmax: the table does not fit");
  qx_out_clear(&w->out);
  return outf(w, "%s", text);
}

int ftw_dmax_measure(ftw* w, const unsigned char* cal, size_t cal_n,
                     const char* meta, size_t meta_n, const char* taken,
                     size_t taken_n) {
  int64_t px = qx_meta_whole_number_or_minus1(meta, meta_n, "px"),
          bin = qx_meta_whole_number_or_minus1(meta, meta_n, "bin");
  double ppi = qx_meta_number_or_minus1(meta, meta_n, "ppi");
  ft_dmax_measure m;
  ft_err e;
  size_t i;
  if(!is_cal_whole_lines_of_px_on_the_ccd(px, cal_n) || bin < 1 || !(ppi > 0))
    return fail(w, "dmax: the .txt's px, ppi and bin do not fit the .cal");
  if(is_scan_slowed(meta, meta_n))
    return fail(w, "dmax: a slowed scan is not measured");
  if(taken_n == 0 || taken_n >= sizeof m.taken_text_or_empty)
    return fail(w, "dmax: taken must be one word");
  for(i = 0; i < taken_n; i++)
    if(taken[i] <= ' ' || taken[i] == 0x7f)
      return fail(w, "dmax: taken must be one word");
  if(ft_measure_dmax(u16_samples_of_little_endian_bytes(cal),
                     (uint32_t)(cal_n / ((size_t)px * RAW_BYTES_PER_PIXEL)),
                     (uint32_t)px, ppi * (double)bin, &m, &e))
    return fail_e(w, &e);
  memcpy(m.taken_text_or_empty, taken, taken_n);
  m.taken_text_or_empty[taken_n] = 0;
  ft_put_dmax_measure(&w->measured_dmax, &m);
  return out_dmax_table(w);
}

static const char WHITE_CLIPPED_SAID[] =
  "White clipped, colours may be off. Scan this frame again with Fast.";

int ftw_white_check(ftw* w, const unsigned char* cal, size_t cal_n,
                    const char* part_head, size_t part_head_n) {
  qx_out_clear(&w->out);
  if(is_scan_slowed(part_head, part_head_n) == false) return outf(w, "%s", "");
  int64_t px = qx_meta_whole_number_or_minus1(part_head, part_head_n, "px");
  if(is_cal_whole_lines_of_px_on_the_ccd(px, cal_n) == false)
    return fail(w, "white check: the .txt's px does not fit the .cal");
  bool is_clipped = false;
  ft_err e;
  if(ft_check_white_clipped(
       u16_samples_of_little_endian_bytes(cal),
       (uint32_t)(cal_n / ((size_t)px * RAW_BYTES_PER_PIXEL)), (uint32_t)px,
       &is_clipped, &e))
    return fail_e(w, &e);
  return outf(w, "%s", is_clipped ? WHITE_CLIPPED_SAID : "");
}

static char* copy_of_out_text_or_null(const ftw* w) {
  char* copy = malloc(w->out.length + 1);
  if(copy == NULL) return NULL;
  if(w->out.length > 0) memcpy(copy, w->out.bytes, w->out.length);
  copy[w->out.length] = 0;
  return copy;
}

static bool learn_clipping_white(ftw* w, const unsigned char* cal, size_t cal_n,
                                 const char* head, size_t head_n,
                                 const char* strip) {
  int64_t px = qx_meta_whole_number_or_minus1(head, head_n, "px");
  int64_t bin = qx_meta_whole_number_or_minus1(head, head_n, "bin");
  int64_t byte = qx_meta_whole_number_or_minus1(head, head_n, "line_period");
  double ppi = qx_meta_number_or_minus1(head, head_n, "ppi");
  if(is_cal_whole_lines_of_px_on_the_ccd(px, cal_n) == false ||
     bin != 1 ||
     byte > UINT8_MAX ||
     !(ppi >= 1 && ppi <= FT_SCALE_MAX_PPI) ||
     strip[0] == '\0')
    return false;
  ft_line_period_setting setting = {(uint32_t)bin, (uint32_t)px};
  qx_slowed_white slowed = {
    strip,
    (uint32_t)lround(ppi),
    ft_get_line_period_stretch_x10000((uint8_t)byte, setting) /
      (double)FT_LINE_PERIOD_STRETCH_ONE_X10000,
    {0}};
  ft_err e;
  return ft_measure_brightest_white(
           u16_samples_of_little_endian_bytes(cal),
           (uint32_t)(cal_n / ((size_t)px * RAW_BYTES_PER_PIXEL)), (uint32_t)px,
           slowed.brightest_dn, &e) == 0 &&
         qx_learn_clipping_white(&w->measured_dmax, &w->lens, &slowed);
}

static int out_put_of_the_table_in_out(ftw* w) {
  char* table = copy_of_out_text_or_null(w);
  if(table == NULL) return fail(w, "out of memory");
  qx_out_clear(&w->out);
  int rc = outf(w, "{\"put\":");
  rc = rc ? rc : out_json_string(w, table);
  free(table);
  return rc ? rc : outf(w, ",\"why\":\"\"}");
}

int ftw_dmax_fresh(ftw* w, const unsigned char* cal, size_t cal_n,
                   const char* part_head, size_t part_head_n, double preview_px,
                   const char* taken, size_t taken_n, const char* strip) {
  if(is_scan_slowed(part_head, part_head_n)) {
    if(learn_clipping_white(w, cal, cal_n, part_head, part_head_n, strip))
      return out_dmax_table(w) ? -1 : out_put_of_the_table_in_out(w);
    qx_out_clear(&w->out);
    return outf(w, "{\"put\":null,\"why\":\"\"}");
  }
  char* header = qx_scan_rules_part_header(part_head, part_head_n, preview_px);
  if(header == NULL) return fail(w, "out of memory");
  int measured =
    ftw_dmax_measure(w, cal, cal_n, header, strlen(header), taken, taken_n);
  free(header);
  if(measured != 0) {
    char why[sizeof w->err];
    memcpy(why, w->err, sizeof why);
    qx_out_clear(&w->out);
    int rc = outf(w, "{\"put\":null,\"why\":");
    rc = rc ? rc : out_json_string(w, why);
    return rc ? rc : outf(w, "}");
  }
  return out_put_of_the_table_in_out(w);
}

int ftw_job_load(ftw* w, const char* text, size_t n) {
  ft_err error = {""};
  if(qx_frames_load(&w->frames, text, n, &error)) return fail_e(w, &error);
  stream_free(w);
  return 0;
}

int ftw_plan_load(ftw* w, const char* text, size_t n) {
  ft_err error = {""};
  return status_or_fail(w, qx_frames_load_plan(&w->frames, text, n, &error),
                        &error);
}

static int find_preview_slot_or_minus1(const ftw* w, int frame) {
  for(int i = 0; i < w->preview_frame_count; i++)
    if(w->preview_frames[i].frame == frame) return i;
  return -1;
}

static int find_preview_slot_or_fail(ftw* w, int frame) {
  int i = find_preview_slot_or_minus1(w, frame);
  if(i < 0) return fail(w, "no such frame in the preview");
  return i;
}

static void drop_preview_frame(ftw* w, int frame) {
  int k = find_preview_slot_or_minus1(w, frame);
  if(k < 0) return;
  remove_preview_slot_at(w, k);
}

static int refuse_open_preview(ftw* w) {
  if(w->stream.state == QX_STREAM_OPEN)
    return fail(w, "the preview is still coming");
  return 0;
}

static void drop_previews_not_in_the_job(ftw* w) {
  for(int k = w->preview_frame_count - 1; k >= 0; k--)
    if(qx_frames_find_slot_or_minus1(&w->frames.base,
                                     (int)w->preview_frames[k].frame) < 0)
      drop_preview_frame(w, (int)w->preview_frames[k].frame);
}

static int previews_follow_the_edit(ftw* w, int32_t status,
                                    const ft_err* edit_error,
                                    const qx_frames_edit* edit) {
  ft_err error = {""};
  if(status < 0) return fail_e(w, edit_error);
  for(int32_t i = 0; i < edit->dropped_count; i++)
    drop_preview_frame(w, edit->dropped[i]);
  if(edit->drops_every_preview_not_in_the_job) drop_previews_not_in_the_job(w);
  for(int32_t i = 0; i < edit->recut_count; i++)
    if(recut_edited(w, edit->recut[i], &error)) return fail_e(w, &error);
  return (int)status;
}

static int reply_with_the_edit(ftw* w, int32_t status, const ft_err* error,
                               const qx_frames_edit* edit) {
  ft_err reply_error = {""};
  if(previews_follow_the_edit(w, status, error, edit) < 0) return -1;
  return status_or_fail(
    w, qx_frames_edit_json(&w->frames, edit, &w->out, &reply_error),
    &reply_error);
}

int ftw_job_json(ftw* w, const char* preview_txt, size_t n) {
  ft_err error = {""};
  return status_or_fail(
    w,
    qx_frames_job_json(&w->frames, &w->lens, preview_txt, n, &w->out, &error),
    &error);
}

int ftw_frame_box(ftw* w, int frame, const double* box, const char* preview_txt,
                  size_t n) {
  static qx_frames_edit edit;
  ft_err error = {""};
  int32_t status = qx_frames_move_box(&w->frames, &w->lens, frame, box,
                                      preview_txt, n, &edit, &error);
  if(previews_follow_the_edit(w, status, &error, &edit) < 0) return -1;
  return status_or_fail(w, qx_frames_job_text(&w->frames.base, &w->out, &error),
                        &error);
}

int ftw_frames_set(ftw* w, const char* text, size_t n) {
  static qx_frames_edit edit;
  ft_err error = {""};
  if(refuse_open_preview(w)) return -1;
  return reply_with_the_edit(
    w, qx_frames_set(&w->frames, &w->lens, text, n, &edit, &error), &error,
    &edit);
}

int ftw_frame_add(ftw* w, const double* box, const char* preview_txt,
                  size_t n) {
  static qx_frames_edit edit;
  ft_err error = {""};
  if(refuse_open_preview(w)) return -1;
  return reply_with_the_edit(
    w, qx_frames_add(&w->frames, &w->lens, box, preview_txt, n, &edit, &error),
    &error, &edit);
}

int ftw_frame_split(ftw* w, int frame, double at, const char* preview_txt,
                    size_t n) {
  static qx_frames_edit edit;
  ft_err error = {""};
  if(refuse_open_preview(w)) return -1;
  return reply_with_the_edit(w,
                             qx_frames_split(&w->frames, &w->lens, frame, at,
                                             preview_txt, n, &edit, &error),
                             &error, &edit);
}

int ftw_frame_merge(ftw* w, int frame, const char* unused_preview_txt,
                    size_t unused_preview_txt_length) {
  static qx_frames_edit edit;
  ft_err error = {""};
  (void)unused_preview_txt;
  (void)unused_preview_txt_length;
  if(refuse_open_preview(w)) return -1;
  return reply_with_the_edit(
    w, qx_frames_merge(&w->frames, &w->lens, frame, &edit, &error), &error,
    &edit);
}

int ftw_frames_redetect(ftw* w, const char* old_text, size_t n,
                        const char* unused_preview_txt,
                        size_t unused_preview_txt_length) {
  static qx_frames_edit edit;
  ft_err error = {""};
  (void)unused_preview_txt;
  (void)unused_preview_txt_length;
  if(refuse_open_preview(w)) return -1;
  return reply_with_the_edit(
    w, qx_frames_redetect(&w->frames, &w->lens, old_text, n, &edit, &error),
    &error, &edit);
}

int ftw_plan(ftw* w, const double* px, const int* probe, int n) {
  ft_err error = {""};
  return status_or_fail(
    w, qx_frames_plan(&w->frames, &w->lens, px, probe, NULL, n, &error),
    &error);
}

int ftw_job_text(ftw* w) {
  const ft_job* j = qx_frames_plan_else_base_or_null(&w->frames);
  ft_err error = {""};
  if(!j) return fail(w, "no strip.job");
  return status_or_fail(w, qx_frames_job_text(j, &w->out, &error), &error);
}

int ftw_print_load(ftw* w, const char* text, size_t n) {
  ft_err error = {""};
  return status_or_fail(w, qx_print_load(&w->print, text, n, &error), &error);
}

int ftw_print_new(ftw* w, const char* emulsion) {
  ft_err error = {""};
  return status_or_fail(w, qx_print_new(&w->print, emulsion, &error), &error);
}

int ftw_print_emulsion(ftw* w, const char* emulsion) {
  ft_err error = {""};
  return status_or_fail(
    w, qx_print_change_emulsion(&w->print, emulsion, &w->out, &error), &error);
}

int ftw_print_paper(ftw* w, const char* paper) {
  ft_err error = {""};
  return status_or_fail(
    w, qx_print_set_paper(&w->print, paper, &w->out, &error), &error);
}

int ftw_print_frame_paper(ftw* w, int frame, const char* paper) {
  ft_err error = {""};
  return status_or_fail(
    w, qx_print_set_frame_paper(&w->print, frame, paper, &error), &error);
}

int ftw_print_paper_of(ftw* w, int frame) {
  ft_err error = {""};
  const char* paper = qx_print_paper_of_or_null(&w->print, frame, &error);
  if(paper == NULL) return fail_e(w, &error);
  qx_out_clear(&w->out);
  return status_or_fail(
    w, qx_out_append_bytes(&w->out, paper, strlen(paper), &error), &error);
}

int ftw_print_film(ftw* w) {
  ft_err error = {""};
  return status_or_fail(w, qx_print_film_json(&w->print, &w->out, &error),
                        &error);
}

int ftw_print_get(ftw* w, int frame, int* cmyd) {
  ft_err error = {""};
  ft_cmyd clicks;
  if(qx_print_clicks_of(&w->print, frame, &clicks, &error))
    return fail_e(w, &error);
  cmyd[0] = clicks.cyan;
  cmyd[1] = clicks.magenta;
  cmyd[2] = clicks.yellow;
  cmyd[3] = clicks.density;
  return 0;
}

int ftw_print_clicks(ftw* w, int frame, int c, int m, int y, int d) {
  ft_cmyd clicks = {c, m, y, d};
  ft_err error = {""};
  return status_or_fail(
    w, qx_print_set_clicks(&w->print, frame, clicks, &error), &error);
}

int ftw_print_get_tone(ftw* w, int frame, int* tone) {
  ft_err error = {""};
  ft_tone kept;
  if(qx_print_tone_of(&w->print, frame, &kept, &error))
    return fail_e(w, &error);
  tone[0] = kept.blacks;
  tone[1] = kept.shadows;
  tone[2] = kept.highlights;
  tone[3] = kept.whites;
  return 0;
}

int ftw_print_set_tone(ftw* w, int frame, int blacks, int shadows,
                       int highlights, int whites) {
  ft_tone tone = {blacks, shadows, highlights, whites};
  ft_err error = {""};
  return status_or_fail(w, qx_print_set_tone(&w->print, frame, tone, &error),
                        &error);
}

int ftw_print_rotate(ftw* w, int frame, int deg) {
  ft_err error = {""};
  return status_or_fail(w, qx_print_set_rotation(&w->print, frame, deg, &error),
                        &error);
}

int ftw_print_set_name(ftw* w, int frame, const char* name) {
  ft_err error = {""};
  return status_or_fail(w, qx_print_set_name(&w->print, frame, name, &error),
                        &error);
}

int ftw_print_rotation(ftw* w, int frame) {
  ft_err error = {""};
  return status_or_fail(w, qx_print_rotation_of(&w->print, frame, &error),
                        &error);
}

int ftw_print_text(ftw* w) {
  ft_err error = {""};
  return status_or_fail(w, qx_print_text(&w->print, &w->out, &error), &error);
}

int ftw_print_state(ftw* w) {
  ft_err error = {""};
  return status_or_fail(w, qx_print_state_json(&w->print, &w->out, &error),
                        &error);
}

static int frame_print_of(ftw* w, int frame, qx_frame_print* print) {
  ft_err error = {""};
  return status_or_fail(
    w, qx_print_make_frame_print(&w->print, frame, print, &error), &error);
}

static int out_print_rgba(ftw* w, qx_frame_print* print,
                          const ft_image* transmittance, int turn_degrees,
                          int* width_out, int* height_out) {
  ft_err error = {""};
  int32_t width, height;
  if(qx_print_rgba(&w->print, print, transmittance, turn_degrees, &w->out,
                   &width, &height, &error))
    return fail_e(w, &error);
  *width_out = width;
  *height_out = height;
  return 0;
}

static int resize_to_long_edge_never_up(ftw* w, const ft_image* src,
                                        int long_edge, ft_image* dst) {
  ft_err error = {""};
  return status_or_fail(
    w, qx_print_shrink_to_long_edge(src, long_edge, dst, &error), &error);
}

typedef enum cut_result {
  CUT_FAILED = -1,
  CUT_OFF_PREVIEW = 0,
  CUT_MADE = 1
} cut_result;

static long nearest_index_within(double mm, double index_0_centre_mm,
                                 double mm_per_index, int count) {
  double index = (mm - index_0_centre_mm) / mm_per_index + 0.5;
  if(isnan(index) || index <= 0) return 0;
  if(index >= (double)count) return count;
  return (long)index;
}

static cut_result cut_preview_frame(const float* aligned_rows, int line_count,
                                    int pixels_per_line, const ft_axes* axes,
                                    const ft_job_frame* f, preview_frame* cut,
                                    ft_err* e) {
  ft_develop_options co;
  long l0 =
         nearest_index_within(f->along_start_mm, axes->line_0_centre_along_mm,
                              axes->mm_per_line, line_count),
       l1 = nearest_index_within(f->along_start_mm + f->along_length_mm,
                                 axes->line_0_centre_along_mm,
                                 axes->mm_per_line, line_count),
       c0 = nearest_index_within(f->across_start_mm,
                                 axes->pixel_0_centre_across_mm,
                                 axes->mm_per_pixel, pixels_per_line),
       c1 = nearest_index_within(f->across_start_mm + f->across_width_mm,
                                 axes->pixel_0_centre_across_mm,
                                 axes->mm_per_pixel, pixels_per_line);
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
     ft_make_print_proxy(&cut->image, &cut->stats_proxy, e)) {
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
  ft_err error = {""};
  return status_or_fail(
    w, qx_print_measure_balance(j_or_null, em, proxy, roll, pf, &error),
    &error);
}

static balance_key find_balance_key(const ftw* w) {
  balance_key key = {qx_print_stock_or_null(&w->print),
                     w->frames.film_base_generation};
  return key;
}

static bool is_same_balance(balance_key a, balance_key b) {
  return a.emulsion != NULL &&
         a.emulsion == b.emulsion &&
         a.film_base_generation == b.film_base_generation;
}

static int balance_print_by_preview_frame(ftw* w, qx_frame_print* print,
                                          int i) {
  const ft_emulsion* em = qx_frame_print_emulsion(print);
  preview_frame* p = &w->preview_frames[i];
  balance_key key = find_balance_key(w);
  if(is_same_balance(p->balance_measured_for, key) == false) {
    p->balance_measured_for = NO_BALANCE;
    if(measure_frame_balance(w, &w->frames.base, em, &p->stats_proxy,
                             &p->balance_roll, &p->balance_frame))
      return -1;
    p->balance_measured_for = key;
  }
  qx_frame_print_set_balance(print, &p->balance_roll, &p->balance_frame);
  return 0;
}

static const ft_image* choose_preview_pixels(ftw* w, preview_frame* p,
                                             const ft_look_detail* detail) {
  const ft_image* src = p->dust_removed.pixels ? &p->dust_removed : &p->image;
  ft_look_detail d = *detail;
  size_t count = (size_t)src->width * src->height * 3, scratch_bytes;
  ft_image reduced;
  void* scratch;
  if(!w->stream.has_noise_profile || !(d.nr_sensor_sigmas > 0)) return src;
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
    reduced.pixels, src->width, src->height, w->stream.noise_profile,
    d.nr_sensor_sigmas, d.nr_sensor_sigmas * d.nr_chroma_times_sensor, scratch);
  free(scratch);
  p->noise_reduced = reduced;
  p->noise_reduced_for = d;
  return &p->noise_reduced;
}

static int out_preview_rgba(ftw* w, int frame, int long_edge,
                            bool is_turned_as_printed, int* pw, int* ph) {
  qx_frame_print print;
  const ft_image* src;
  ft_image d;
  int i = find_preview_slot_or_fail(w, frame);
  int rc;
  if(i < 0) return -1;
  if(long_edge < 16) return fail(w, "display: too small");
  if(frame_print_of(w, frame, &print) ||
     balance_print_by_preview_frame(w, &print, i) ||
     !(src = choose_preview_pixels(w, &w->preview_frames[i], &print.detail)) ||
     resize_to_long_edge_never_up(w, src, long_edge, &d))
    return -1;
  rc = out_print_rgba(
    w, &print, &d, is_turned_as_printed ? print.clockwise_degrees : 0, pw, ph);
  ft_free_image(&d);
  return rc;
}

int ftw_preview_print(ftw* w, int frame, int long_edge, int* pw, int* ph) {
  return out_preview_rgba(w, frame, long_edge, true, pw, ph);
}

int ftw_preview_px(void) { return FT_PREVIEW_PIXEL_COUNT; }

static int out_image_as_dng_samples(ftw* w, const ft_image* im) {
  size_t k, n = (size_t)im->width * im->height * 3;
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

int ftw_preview_frame(ftw* w, int frame) {
  int i = find_preview_slot_or_fail(w, frame);
  if(i < 0) return -1;
  return out_image_as_dng_samples(w, &w->preview_frames[i].image);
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

int ftw_live_begin(ftw* w, const unsigned short* cal, size_t cal_n, int px) {
  ft_err error = {""};
  qx_flat_free(&w->live_bar_flat);
  if(!cal || !is_cal_whole_lines_of_px_on_the_ccd(px, cal_n))
    return fail(w, "live: no calibration of whole lines");
  size_t line_bytes = (size_t)px * RAW_BYTES_PER_PIXEL;
  w->live_bar_flat.pixels_per_line = px;
  if(qx_flat_begin(&w->live_bar_flat, cal, cal_n / line_bytes, NULL, 0,
                   &error) != 0)
    return fail_e(w, &error);
  return 0;
}

int ftw_live_rows(ftw* w, const unsigned short* raw, size_t n, int px) {
  size_t i, lines = px > 0 ? n / ((size_t)px * 3) : 0;
  unsigned char* o;
  float* t;
  if(px <= 0 || px > FT_CCD_PIXELS_READ || n % ((size_t)px * 3) || !lines) {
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
  qx_flat_flatten_lines(&w->live_bar_flat, raw, lines, t);
  o = w->out.bytes;
  for(i = 0; i < n; i++) {
    *o++ = (unsigned char)(pow(t[i], 1 / 2.2) * 255 + 0.5);
    if(i % 3 == 2) *o++ = 255;
  }
  free(t);
  qx_out_set_length(&w->out, lines * (size_t)px * 4);
  return (int)lines;
}

#define BALANCE_OVER_THE_WHOLE_PREVIEW (-1L)

static ft_image borrow_stream_rows(const ftw* w) {
  ft_image strip;
  ft_init_image(&strip);
  strip.width = (uint32_t)w->stream.pixels_per_line;
  strip.height = (uint32_t)w->stream.row_count;
  strip.pixels = w->stream.rows;
  return strip;
}

static int make_strip_balance_image_rounded_as_a_strip_dng(
  ftw* w, const ft_image* strip, ft_image* made) {
  size_t count, i;
  ft_err e;
  ft_init_image(made);
  if(ft_make_print_proxy(strip, made, &e)) return fail_e(w, &e);
  count = (size_t)made->width * made->height * 3;
  for(i = 0; i < count; i++)
    made->pixels[i] =
      (float)ft_quantise_dng_sample(made->pixels[i]) / DNG_SAMPLE_FULL_SCALE;
  return 0;
}

static int keep_strip_balance_image(ftw* w, const ft_image* strip) {
  ft_image made;
  if(make_strip_balance_image_rounded_as_a_strip_dng(w, strip, &made))
    return -1;
  ft_free_image(&w->strip_balance_image);
  w->strip_balance_image = made;
  w->strip_balance_measured_for = NO_BALANCE;
  return 0;
}

static int measure_strip_balance(ftw* w, const ft_emulsion* em) {
  ft_image rows_so_far;
  const ft_image* source = &w->strip_balance_image;
  long over = w->strip_balance_image.pixels ? BALANCE_OVER_THE_WHOLE_PREVIEW
                                            : w->stream.row_count;
  int rc;
  if(w->strip_balance_rows == over &&
     is_same_balance(w->strip_balance_measured_for, find_balance_key(w)))
    return 0;
  ft_init_image(&rows_so_far);
  if(over != BALANCE_OVER_THE_WHOLE_PREVIEW) {
    ft_image strip = borrow_stream_rows(w);
    if(make_strip_balance_image_rounded_as_a_strip_dng(w, &strip, &rows_so_far))
      return -1;
    source = &rows_so_far;
  }
  rc = measure_frame_balance(w, &w->frames.base, em, source, &w->strip_roll,
                             &w->strip_frame);
  ft_free_image(&rows_so_far);
  if(rc) return -1;
  w->strip_balance_rows = over;
  w->strip_balance_measured_for = find_balance_key(w);
  return 0;
}

int ftw_strip_print_on_paper_of(ftw* w, int frame, int long_edge, int* pw,
                                int* ph) {
  qx_frame_print print;
  ft_err error = {""};
  ft_image strip, d;
  int rc;
  if(w->stream.state == QX_STREAM_NONE || w->stream.row_count < 1)
    return fail(w, "strip: no preview rows");
  if(long_edge < 16) return fail(w, "display: too small");
  if(status_or_fail(
       w, qx_print_make_whole_strip_print(&w->print, frame, &print, &error),
       &error) ||
     measure_strip_balance(w, qx_frame_print_emulsion(&print)))
    return -1;
  strip = borrow_stream_rows(w);
  if(resize_to_long_edge_never_up(w, &strip, long_edge, &d)) return -1;
  qx_frame_print_set_balance(&print, &w->strip_roll, &w->strip_frame);
  rc = out_print_rgba(w, &print, &d, 0, pw, ph);
  ft_free_image(&d);
  return rc ? rc : (int)w->stream.row_count;
}

int ftw_strip_print(ftw* w, int long_edge, int* pw, int* ph) {
  return ftw_strip_print_on_paper_of(w, QX_PRINT_WHOLE_WINDOW_FRAME, long_edge,
                                     pw, ph);
}

int ftw_detail(ftw* w, int frame, double nr_sensor, double nr_chroma) {
  ft_err error = {""};
  return status_or_fail(
    w, qx_print_set_detail(&w->print, frame, nr_sensor, nr_chroma, &error),
    &error);
}

int ftw_jpeg_begin(ftw* w, int frame, const unsigned short* cal, size_t cal_n,
                   const char* faul, size_t faul_n, const char* meta,
                   size_t meta_n, int thumb_long_edge) {
  qx_output_window window = {
    cal, cal_n, faul, faul_n, meta, meta_n, w->lens.ccd_centre_pixel};
  qx_frame_print print;
  const ft_output* srgb;
  ft_err error = {""};
  int pv;
  if(frame_print_of(w, frame, &print)) return -1;
  pv = find_preview_slot_or_minus1(w, frame);
  if(pv < 0)
    return fail(w, "jpeg: the frame is not in the preview (its balance)");
  if(balance_print_by_preview_frame(w, &print, pv)) return -1;
  srgb = qx_print_srgb_or_null(&w->print, &error);
  if(srgb == NULL) return fail_e(w, &error);
  return status_or_fail(
    w,
    qx_output_jpeg_begin(&w->output, frame, &window, &print, srgb,
                         thumb_long_edge, &w->out, &error),
    &error);
}

int ftw_jpeg_lines(ftw* w, int handle, const unsigned short* raw, size_t n) {
  ft_err error = {""};
  return status_or_fail(
    w, qx_output_jpeg_lines(&w->output, handle, raw, n, &w->out, &error),
    &error);
}

int ftw_jpeg_end(ftw* w, int handle) {
  ft_err error = {""};
  return status_or_fail(
    w, qx_output_jpeg_end(&w->output, handle, w->text, &w->out, &error),
    &error);
}

int ftw_jpeg_abort(ftw* w, int handle) {
  ft_err error = {""};
  return status_or_fail(w, qx_output_jpeg_abort(&w->output, handle, &error),
                        &error);
}

int ftw_dng_begin(ftw* w, int frame, const unsigned short* cal, size_t cal_n,
                  const char* faul, size_t faul_n, const char* meta,
                  size_t meta_n, const char* description, size_t description_n,
                  const char* date_time, size_t date_time_n) {
  qx_output_window window = {
    cal, cal_n, faul, faul_n, meta, meta_n, w->lens.ccd_centre_pixel};
  ft_err error = {""};
  return status_or_fail(
    w,
    qx_output_dng_begin(&w->output, frame, &window, description, description_n,
                        date_time, date_time_n,
                        qx_print_clockwise_degrees(&w->print, frame), w->text,
                        &w->out, &error),
    &error);
}

int ftw_dng_lines(ftw* w, int handle, const unsigned short* raw, size_t n) {
  ft_err error = {""};
  return status_or_fail(
    w, qx_output_dng_lines(&w->output, handle, raw, n, &w->out, &error),
    &error);
}

int ftw_dng_end(ftw* w, int handle) {
  ft_err error = {""};
  return status_or_fail(
    w, qx_output_dng_end(&w->output, handle, &w->out, &error), &error);
}

int ftw_dng_abort(ftw* w, int handle) {
  ft_err error = {""};
  return status_or_fail(w, qx_output_dng_abort(&w->output, handle, &error),
                        &error);
}

int ftw_dng_head_bytes(void) { return QX_OUTPUT_DNG_HEAD_BYTES; }

int ftw_render_begin(ftw* w, int frame, const unsigned char* head,
                     size_t head_n, size_t file_n, int thumb_long_edge) {
  qx_frame_print print;
  const ft_output* srgb;
  ft_err error = {""};
  qx_output_render_abort(&w->output);
  if(frame_print_of(w, frame, &print)) return -1;
  srgb = qx_print_srgb_or_null(&w->print, &error);
  if(srgb == NULL) return fail_e(w, &error);
  return status_or_fail(
    w,
    qx_output_render_begin(&w->output, frame, head, head_n, file_n,
                           thumb_long_edge, srgb, w->text, &w->out, &error),
    &error);
}

int ftw_render_measure(ftw* w, const unsigned char* rows, size_t n) {
  qx_frame_print print;
  ft_err error = {""};
  int32_t rows_still_to_come =
    qx_output_render_measure_rows(&w->output, rows, n, &w->out, &error);
  if(rows_still_to_come != 0)
    return status_or_fail(w, rows_still_to_come, &error);
  if(frame_print_of(w, qx_output_render_frame(&w->output), &print) ||
     measure_frame_balance(w, &w->frames.base, qx_frame_print_emulsion(&print),
                           qx_output_render_balance_proxy(&w->output),
                           &print.balance_roll, &print.balance_frame))
    return -1;
  return status_or_fail(
    w, qx_output_render_open(&w->output, &print, &w->out, &error), &error);
}

int ftw_render_rows(ftw* w, const unsigned char* rows, size_t n) {
  ft_err error = {""};
  return status_or_fail(
    w, qx_output_render_rows(&w->output, rows, n, &w->out, &error), &error);
}

int ftw_render_end(ftw* w) {
  ft_err error = {""};
  return status_or_fail(
    w, qx_output_render_end(&w->output, w->text, &w->out, &error), &error);
}

int ftw_render_abort(ftw* w) {
  qx_output_render_abort(&w->output);
  return 0;
}

static int at_most(int value, int limit) {
  return value < limit ? value : limit;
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
  if(qx_box_average_begin(&l->copy[COPY_AS_SCANNED], l->dng_rows_read,
                          l->dng_columns, l->look_width, l->look_height,
                          NULL) ||
     qx_box_average_begin(&l->copy[COPY_DUST_REMOVED], l->look_height,
                          l->look_width, l->look_width, l->look_height, NULL) ||
     qx_box_average_begin(&l->balance_boxes, l->dng_rows_read, l->dng_columns,
                          at_most((int)pw, l->dng_columns),
                          at_most((int)ph, (int)l->dng_rows_read), NULL)) {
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
  qx_frame_print print_it_can_make;
  ftw_look_end(w);
  if(frame_print_of(w, frame, &print_it_can_make) ||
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
  char frame_word[16], emulsion[FT_DNG_DESCRIPTION_BYTES],
    scan[FT_DNG_DESCRIPTION_BYTES];
  long frame = 0;
  bool has_emulsion, has_scan;
  ftw_look_end(w);
  if(read_look_dng_header(w, head, head_n, file_n, long_edge, &h)) return -1;
  if(find_dng_word(h.description, "frame", frame_word, sizeof frame_word))
    frame = strtol(frame_word, NULL, 10);
  if(frame < 1 || frame > INT32_MAX) frame = 1;
  has_emulsion =
    find_dng_word(h.description, "emulsion", emulsion, sizeof emulsion) &&
    ft_find_emulsion(emulsion) != NULL;
  has_scan = find_dng_word(h.description, "scan", scan, sizeof scan);
  if(begin_look(w, (int)frame, &h, long_edge, true)) return -1;
  w->look->is_a_lone_dng = true;
  w->look->dng_orientation = h.orientation;
  qx_out_clear(&w->out);
  if(outf(w, "{\"frame\":%ld", frame) ||
     out_dng_word_or_null(w, "emulsion", emulsion, has_emulsion) ||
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
  qx_box_average* b;
  size_t row_bytes, count;
  if(!l) return fail(w, "look: none begun");
  b = &l->copy[c];
  ft_free_image(&l->resized[c]);
  ft_init_image(&l->resized[c]);
  l->resized_long_edge[c] = 0;
  if(!rows && !n) {
    qx_box_average_reset(b);
    if(c == COPY_AS_SCANNED) {
      qx_box_average_reset(&l->balance_boxes);
      l->balance_measured_for = NO_BALANCE;
    }
    return (int)b->dng_rows;
  }
  row_bytes = (size_t)b->dng_columns * FT_DNG_STREAM_PIXEL_BYTES;
  if(n % row_bytes || !rows) return fail(w, "look: not whole rows");
  count = n / row_bytes;
  if(qx_box_average_add_dng_rows(b, rows, count, NULL) ||
     (c == COPY_AS_SCANNED &&
      qx_box_average_add_dng_rows(&l->balance_boxes, rows, count, NULL)))
    return fail(w, "out of memory");
  return (int)(b->dng_rows - b->dng_rows_in);
}

int ftw_look_scanned_dng_rows(ftw* w) {
  editor_look* l = w->look;
  if(!l) return fail(w, "look: none begun");
  if(l->copy[COPY_AS_SCANNED].dng_rows_in < l->dng_rows_read)
    return fail(w, "look: the rows still to come");
  return out_image_as_dng_samples(w, &l->copy[COPY_AS_SCANNED].image);
}

static int look_print(ftw* w, look_copy c, bool is_base, int long_edge, int* pw,
                      int* ph) {
  editor_look* l = w->look;
  const ft_cmyd no_clicks = {0, 0, 0, 0};
  const ft_tone no_tone = {0, 0, 0, 0};
  qx_frame_print print;
  if(!l) return fail(w, "look: none begun");
  if(l->copy[c].dng_rows_in < l->copy[c].dng_rows)
    return fail(w, c == COPY_DUST_REMOVED
                     ? "look: the cleaned rows still to come"
                     : "look: the rows still to come");
  if(l->balance_boxes.dng_rows_in < l->balance_boxes.dng_rows)
    return fail(w, "look: the rows as scanned still to come (its balance)");
  if(long_edge < 16) return fail(w, "display: too small");
  if(frame_print_of(w, l->frame, &print)) return -1;
  if(is_same_balance(l->balance_measured_for, find_balance_key(w)) == false) {
    l->balance_measured_for = NO_BALANCE;
    if(measure_frame_balance(w, l->is_a_lone_dng ? NULL : &w->frames.base,
                             qx_frame_print_emulsion(&print),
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
           (unsigned)qx_output_exif_orientation_after_turn(
             l->dng_orientation, print.clockwise_degrees));
  if(is_base) {
    print.clicks = no_clicks;
    print.tone = no_tone;
  }
  qx_frame_print_set_balance(&print, &l->balance_roll, &l->balance_frame);
  return out_print_rgba(w, &print, &l->resized[c], 0, pw, ph);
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
  qx_output_digest_begin(&w->output);
  return 0;
}

int ftw_sha256_update(ftw* w, const unsigned char* bytes, size_t n) {
  ft_err error = {""};
  return status_or_fail(w, qx_output_digest_add(&w->output, bytes, n, &error),
                        &error);
}

int ftw_sha256_end(ftw* w) {
  ft_err error = {""};
  return status_or_fail(w, qx_output_digest_end(&w->output, &w->out, &error),
                        &error);
}

int ftw_preview_dng(ftw* w, const char* description, size_t description_n,
                    const char* date_time, size_t date_time_n) {
  char text[FT_DNG_STREAM_DESCRIPTION_MAX],
    stamp[QX_OUTPUT_DNG_DATE_TIME_BYTES];
  ft_dng_stream dng;
  ft_dng_stream_info info;
  size_t header, samples, i;
  ft_err e;
  if(qx_output_copy_dng_description_and_date(
       description, description_n, date_time, date_time_n, text, stamp, &e))
    return fail_e(w, &e);
  if(w->stream.state == QX_STREAM_NONE || w->stream.row_count < 1)
    return fail(w, "preview: no strip rows");
  info.width = (uint32_t)w->stream.pixels_per_line;
  info.height = (uint32_t)w->stream.row_count;
  info.ppi = MM_PER_INCH / w->stream.axes.mm_per_line;
  info.description_or_empty = text;
  info.date_time_exif_or_empty = stamp;
  info.orientation = FT_DNG_STREAM_ORIENTATION_ROWS_ARE_SCAN_LINES;
  info.noise_profile_or_null =
    w->stream.has_noise_profile ? w->stream.noise_profile : NULL;
  if(ft_dng_stream_init(&dng, &info, &e)) return fail_e(w, &e);
  header = ft_dng_stream_header_length(&dng);
  samples = (size_t)info.width * info.height * 3;
  if(qx_out_start_again_with_room_for(&w->out, header + 2 * samples, &e))
    return fail_e(w, &e);
  ft_dng_stream_read_header(&dng, 0, w->out.bytes, (uint32_t)header);
  for(i = 0; i < samples; i++)
    ft_write_little_endian16(w->out.bytes + header + 2 * i,
                             ft_quantise_dng_sample(w->stream.rows[i]));
  qx_out_set_length(&w->out, header + 2 * samples);
  snprintf(w->text, sizeof w->text, "preview=%u %u\nppi=%g\n",
           (unsigned)info.width, (unsigned)info.height, info.ppi);
  return 0;
}

int ftw_preview_load(ftw* w, const unsigned char* dng, size_t n) {
  ft_dng_header header;
  ft_image strip;
  ft_err e;
  int rc;
  if(!dng) return fail(w, "preview: no file");
  if(ft_parse_dng_header(dng, n, n, &header, &e)) return fail_e(w, &e);
  if(header.columns > FT_PREVIEW_PIXEL_COUNT) {
    snprintf(w->err, sizeof w->err,
             "preview: not a strip's preview (%ux%u px: over %d across)",
             (unsigned)header.columns, (unsigned)header.rows,
             FT_PREVIEW_PIXEL_COUNT);
    return -1;
  }
  ft_init_image(&strip);
  if(ft_parse_dng(dng, n, &strip, &e)) return fail_e(w, &e);
  rc = keep_strip_balance_image(w, &strip);
  ft_free_image(&strip);
  return rc;
}

int ftw_stream_begin(ftw* w, const unsigned short* cal, size_t cal_n,
                     const char* faul, size_t faul_n, const char* meta,
                     size_t meta_n, const char* holder, size_t holder_n,
                     int slide, int first_frame) {
  char header_holder[FT_HOLDER_ID_MAX];
  (void)holder_n;
  bool has_header_holder =
    qx_meta_text(meta, meta_n, "holder", header_holder, sizeof header_holder);
  const char* id = has_header_holder ? header_holder : holder;
  const ft_holder* h = ft_find_holder(id);
  ft_film film = slide ? FT_FILM_SLIDE : FT_FILM_NEGATIVE;
  ft_err error = {""};
  if(h == NULL) {
    snprintf(w->err, sizeof w->err, "stream: no holder %s",
             id != NULL && id[0] ? id : "named");
    return -1;
  }
  if(first_frame < 1 || first_frame > MOST_FIRST_FRAME_NUMBER) {
    snprintf(w->err, sizeof w->err,
             "stream: the first frame number %d is not in 1..%d", first_frame,
             MOST_FIRST_FRAME_NUMBER);
    return -1;
  }
  stream_free(w);
  preview_free(w);
  ft_free_image(&w->strip_balance_image);
  w->strip_balance_measured_for = NO_BALANCE;
  if(qx_stream_begin(&w->stream, w->lens.ccd_centre_pixel, cal, cal_n, faul,
                     faul_n, meta, meta_n, film, h, &error))
    return fail_e(w, &error);
  qx_frames_begin_strip(&w->frames, h->id, film, (uint32_t)first_frame);
  return 0;
}

static int32_t take_detected_frame(void* taker, const ft_stream_frame* detected,
                                   const float base_transmittance[3],
                                   bool has_film_base, ft_err* e) {
  ftw* w = taker;
  ft_job_frame added;
  if(w->preview_frame_count == FT_MAX_FRAMES_PER_STRIP)
    return ft_fail(e, "stream: too many frames");
  if(qx_frames_add_detected(&w->frames, detected, base_transmittance,
                            has_film_base, &added, e))
    return -1;
  forget_which_frame_a_slot_holds(&w->preview_frames[w->preview_frame_count]);
  if(cut_preview_frame(w->stream.rows, (int)w->stream.row_count,
                       w->stream.pixels_per_line, &w->stream.axes, &added,
                       &w->preview_frames[w->preview_frame_count], e) < 0)
    return -1;
  if((int)w->preview_frames[w->preview_frame_count].frame == (int)added.number)
    w->preview_frame_count++;
  return 0;
}

static int out_frames_sealed_since(ftw* w, int from) {
  const ft_job* j = &w->frames.base;
  ft_err error = {""};
  int i, rc = 0;
  qx_out_clear(&w->out);
  rc = outf(w, "{\"lines\":%ld,\"grid\":%s,\"frames\":[",
            (long)w->stream.row_count,
            w->stream.has_grid_frame ? "true" : "false");
  for(i = from; !rc && i < (int)j->frame_count; i++)
    rc = qx_frames_frame_json(&j->frames[i], NULL, &w->stream.axes, &w->lens,
                              i == from, &w->out, &error)
           ? fail_e(w, &error)
           : 0;
  rc = rc ? rc : outf(w, "]}");
  return rc ? -1 : (int)j->frame_count - from;
}

int ftw_stream_feed(ftw* w, const unsigned short* raw, size_t n) {
  int from = w->frames.base.frame_count;
  ft_err error = {""};
  if(qx_stream_feed(&w->stream, raw, n, take_detected_frame, w, &error))
    return fail_e(w, &error);
  return out_frames_sealed_since(w, from);
}

int ftw_stream_end(ftw* w) {
  int from = w->frames.base.frame_count;
  ft_err error = {""};
  if(qx_stream_end(&w->stream, take_detected_frame, w, &error))
    return fail_e(w, &error);
  if(w->stream.row_count >= 1) {
    ft_image strip = borrow_stream_rows(w);
    if(keep_strip_balance_image(w, &strip)) return -1;
  }
  return out_frames_sealed_since(w, from);
}

static int recut_edited(ftw* w, int frame, ft_err* e) {
  const ft_job* j = &w->frames.base;
  int i = qx_frames_find_slot_or_minus1(j, frame);
  int k = find_preview_slot_or_minus1(w, frame);
  if(w->stream.state == QX_STREAM_NONE || i < 0) return 0;
  bool is_new_slot = k < 0;
  if(is_new_slot) {
    if(w->preview_frame_count >= FT_MAX_FRAMES_PER_STRIP) return 0;
    k = w->preview_frame_count;
  } else {
    preview_frame_free(&w->preview_frames[k]);
  }
  forget_which_frame_a_slot_holds(&w->preview_frames[k]);
  cut_result cut = cut_preview_frame(w->stream.rows, (int)w->stream.row_count,
                                     w->stream.pixels_per_line, &w->stream.axes,
                                     &j->frames[i], &w->preview_frames[k], e);
  if(cut == CUT_MADE) {
    if(is_new_slot) w->preview_frame_count++;
    return 0;
  }
  if(is_new_slot == false) remove_preview_slot_at(w, k);
  return cut == CUT_FAILED ? -1 : 0;
}

int ftw_stream_windows(ftw* w, const char* text, size_t n) {
  static qx_frames_edit edit;
  ft_err error = {""};
  return previews_follow_the_edit(
    w, qx_frames_take_windows(&w->frames, &w->lens, text, n, &edit, &error),
    &error, &edit);
}

#define UM_PER_MM 1000.0
#define FNV1A32_OFFSET_BASIS 2166136261u
#define FNV1A32_PRIME 16777619u
#define SCAN_KEYS_BYTES_WITH_NUL 8192

static int32_t mm_to_queue_um(double mm) {
  return (int32_t)lround(mm * UM_PER_MM);
}

static int scan_keys_text(const ft_job* j, int scan_or_0, const int* frames,
                          int n, double target_px, char* text,
                          size_t capacity) {
  int32_t length =
    ft_format_scan_metadata(text, capacity, j, scan_or_0, frames, n, target_px);
  return (size_t)length < capacity ? (int)length : -1;
}

typedef enum focus_source { SOURCE_OFFSET, SOURCE_PROBE } focus_source;

static const char* SOURCES[] = {"offset", "probe"};

static bool does_scan_prefer_speed_over_dmax(const ft_job* j, int scan) {
  for(int i = 0; i < (int)j->frame_count; i++) {
    const ft_job_frame* f = &j->frames[i];
    if(f->is_included && f->scan_or_0 == scan)
      return f->prefers_speed_over_dmax;
  }
  return false;
}

static bool has_a_bin(const ft_crop_request* q) {
  return q->bin_or_0_fastest >= 1;
}

static int out_optics_at(ftw* w, double scale, int64_t offset_steps) {
  int64_t ccd, lens;
  if(ft_find_focused_optics_positions(&w->lens, scale, offset_steps, &ccd,
                                      &lens) != 0)
    return outf(w, ",\"ccd\":null,\"lens\":null");
  return outf(w, ",\"ccd\":%lld,\"lens\":%lld", (long long)ccd,
              (long long)lens);
}

static int out_frames_cut_by_the_ccd(ftw* w, const ft_job* j,
                                     const ft_holder* h, int scan) {
  char said[160];
  int rc = 0, cut_count = 0;
  for(int i = 0; i < (int)j->frame_count && rc == 0; i++) {
    const ft_job_frame* f = &j->frames[i];
    ft_text_buffer say = {said, sizeof said, 0};
    if(!f->is_included || f->scan_or_0 != scan) continue;
    if(ft_say_frame_cut_by_the_ccd(f, h, w->lens.ccd_centre_pixel, &say) ==
       false)
      continue;
    rc = outf(w, cut_count++ ? "," : ",\"cut\":[");
    rc = rc ? rc : out_json_string(w, said);
  }
  return rc || cut_count == 0 ? rc : outf(w, "]");
}

static int out_strip_frame(ftw* w, const char* key,
                           const qx_focus_strip_frame* measured_or_null) {
  if(measured_or_null == NULL) return 0;
  return outf(w, ",\"%s\":{\"frame\":%d,\"offset\":%lld}", key,
              (int)measured_or_null->frame_number,
              (long long)measured_or_null->focus_offset_steps);
}

static void get_window_um(const ft_crop_request* q, int32_t window[4]) {
  window[0] = mm_to_queue_um(q->x_mm);
  window[1] = mm_to_queue_um(q->y_mm);
  window[2] = mm_to_queue_um(q->w_mm);
  window[3] = mm_to_queue_um(q->h_mm);
}

static int out_scan_task(ftw* w, const ft_job* named_after, const ft_job* j,
                         const ft_holder* h, int scan, const char* strip,
                         int first) {
  static char keys[SCAN_KEYS_BYTES_WITH_NUL];
  ft_crop_request q, q_named_after;
  int32_t window[4], window_named_after[4];
  double target_px = j->target_long_side_pixels_or_0;
  char name[64], numbers[96];
  size_t length;
  uint32_t hash = FNV1A32_OFFSET_BASIS;
  long ppi;
  int i, n = 0, rc, has_target_px = 0;

  if(ft_make_scan_request(j, h, scan, w->lens.ccd_centre_pixel, &q) != 0 ||
     ft_make_scan_request(named_after, h, scan, w->lens.ccd_centre_pixel,
                          &q_named_after) != 0)
    return fail(w, "tasks: a scan without a frame");
  if(has_a_bin(&q) == false) {
    snprintf(w->err, sizeof w->err, "tasks: no bin for %g ppi", q.ppi);
    return -1;
  }
  ppi = (long)qx_get_window_ppi(&q);
  get_window_um(&q, window);
  get_window_um(&q_named_after, window_named_after);
  qx_strip_view strip_view = qx_stream_strip_view(&w->stream);
  uint32_t longest_x100 =
    qx_get_window_exposure_x100(&q, does_scan_prefer_speed_over_dmax(j, scan));
  bool is_slowed = longest_x100 > FT_EXPOSURE_STOCK_X100;
  length =
    (size_t)snprintf(numbers, sizeof numbers, "%ld,%ld,%ld,%ld,%ld,%d",
                     (long)window_named_after[0], (long)window_named_after[1],
                     (long)window_named_after[2], (long)window_named_after[3],
                     ppi, q.bin_or_0_fastest);
  if(is_slowed)
    snprintf(numbers + length, sizeof numbers - length, ",%lu",
             (unsigned long)longest_x100);
  for(i = 0; numbers[i] != 0; i++) {
    hash ^= (unsigned char)numbers[i];
    hash *= FNV1A32_PRIME;
  }
  length = (size_t)snprintf(name, sizeof name, "w");
  for(i = 0; i < (int)j->frame_count; i++) {
    const ft_job_frame* f = &j->frames[i];
    if(!f->is_included || f->scan_or_0 != scan) continue;
    if(has_target_px == 0)
      target_px = ft_get_frame_target_long_side_pixels(j, f);
    has_target_px = 1;
    if(length + 8 >= sizeof name)
      return fail(w, "tasks: too many frames in a window");
    length += (size_t)snprintf(name + length, sizeof name - length, "%s%02u",
                               length > 1 ? "." : "", (unsigned)f->number);
  }
  if(length + 11 >= sizeof name)
    return fail(w, "tasks: too many frames in a window");
  snprintf(name + length, sizeof name - length, "_h%08lx", (unsigned long)hash);
  if(scan_keys_text(j, scan, NULL, 0, target_px, keys, sizeof keys) < 0) {
    return fail(w, "tasks: the scan keys are too long");
  }

  qx_focus_scan_verdict judged =
    qx_focus_judge_scan(&w->focus, &w->lens, &strip_view, j, scan, &q, ppi);
  const qx_focus_window_verdict* focus = &judged.window;
  const qx_focus_probe_start* probe = &judged.probe;

  rc = outf(w, "%s{", first ? "" : ",");
  rc = rc ? rc : outf(w, "\"task\":{\"strip\":");
  rc = rc ? rc : out_json_string(w, strip);
  rc = rc ? rc : outf(w, ",\"kind\":\"scan\",\"name\":\"%s\",", name);
  rc = rc ? rc
          : outf(w,
                 "\"window\":{\"x\":%ld,\"y\":%ld,\"w\":%ld,\"h\":%ld,"
                 "\"ppi\":%ld,\"bin\":%d},",
                 (long)window[0], (long)window[1], (long)window[2],
                 (long)window[3], ppi, q.bin_or_0_fastest);
  if(judged.is_probe) {
    rc = rc ? rc : outf(w, "\"focus\":{\"sweep\":[");
    for(i = 0; i < probe->crop_count && rc == 0; i++) {
      rc = outf(w, "%s%lld", i ? "," : "",
                (long long)probe->crop_offsets_steps[i]);
    }
    rc = rc ? rc
            : outf(w,
                   "],\"crop\":{\"x\":%ld,\"y\":%ld,\"w\":%ld,"
                   "\"h\":%ld}},",
                   (long)mm_to_queue_um(focus->crop_mm[0]),
                   (long)mm_to_queue_um(focus->crop_mm[1]),
                   (long)mm_to_queue_um(focus->crop_mm[2]),
                   (long)mm_to_queue_um(focus->crop_mm[3]));
  } else {
    rc = rc ? rc
            : outf(w, "\"focus\":{\"offset\":%lld},",
                   (long long)focus->offset_steps);
  }
  rc = rc ? rc : outf(w, "\"frames\":[");
  for(i = 0, n = 0; i < (int)j->frame_count && rc == 0; i++) {
    const ft_job_frame* f = &j->frames[i];
    if(!f->is_included || f->scan_or_0 != scan) continue;
    rc = outf(w, "%s%u", n ? "," : "", (unsigned)f->number);
    n++;
  }
  rc = rc ? rc : outf(w, "],\"then\":\"wait\",\"holder\":");
  rc = rc ? rc : out_json_string(w, h->id);
  if(is_slowed)
    rc = rc ? rc
            : outf(w, ",\"exposure\":%lu",
                   (unsigned long)qx_shorten_until_the_white_fits(
                     longest_x100, (uint32_t)ppi, &w->lens,
                     &w->measured_dmax.clipping_white, strip));
  if(w->focus.is_single_pass) rc = rc ? rc : outf(w, ",\"single_pass\":true");
  rc = rc ? rc : outf(w, "},");
  rc = rc ? rc : outf(w, "\"name\":\"%s\",\"keys\":", name);
  rc = rc ? rc : out_json_string(w, keys);
  rc = rc ? rc
          : outf(w,
                 ",\"scale\":%g,\"step\":%ld,\"n\":%d,\"source\":\"%s\","
                 "\"bucket\":%ld,\"scan\":%lld,\"base\":%lld,"
                 "\"base_source\":%d,\"skipped\":%d",
                 judged.scale, (long)judged.step, (int)probe->crop_count,
                 SOURCES[judged.is_probe ? SOURCE_PROBE : SOURCE_OFFSET],
                 (long)judged.bucket, (long long)focus->offset_steps,
                 (long long)focus->base_steps, (int)focus->base_source,
                 judged.is_skipped);
  rc = rc ? rc : out_optics_at(w, judged.scale, focus->offset_steps);
  if(focus->has_band) {
    rc = rc ? rc
            : outf(w, ",\"frame\":%d,\"band\":%.3f", (int)focus->frame,
                   focus->band_mm);
  }
  if(judged.is_probe) {
    rc = rc ? rc
            : outf(w, ",\"width\":%.3f,\"reference\":%.6f,\"lean\":%d",
                   probe->width, probe->reference, (int)focus->lean);
    rc = rc ? rc : out_strip_frame(w, "lean_from", focus->lean_from_or_null);
  }
  rc = rc ? rc : out_strip_frame(w, "offset_from", focus->offset_from_or_null);
  rc = rc ? rc : out_frames_cut_by_the_ccd(w, j, h, scan);
  return rc ? rc : outf(w, "}");
}

int ftw_single_pass(ftw* w, int is_on) {
  w->focus.is_single_pass = is_on != 0;
  return 0;
}

int ftw_tasks(ftw* w, const char* strip) {
  static ft_job shifted;
  const ft_job* planned = qx_frames_plan_or_null(&w->frames);
  const ft_job* j = planned;
  const ft_holder* h;
  int scan, scans = 0, count = 0, rc, i;
  if(j == NULL) return fail(w, "tasks: no plan");
  if(!qx_focus_has_holder(&w->focus)) {
    return fail(w, "tasks: no holder picked (the focus map needs it)");
  }
  h = ft_find_holder(j->holder_type);
  if(h == NULL) return fail(w, "tasks: unknown holder");
  if(w->focus.is_single_pass) {
    shifted = *j;
    qx_film_shift_move_frames(&shifted, h, w->focus.film_shift_mm);
    j = &shifted;
  }
  for(i = 0; i < (int)j->frame_count; i++) {
    if(j->frames[i].is_included && j->frames[i].scan_or_0 > scans) {
      scans = j->frames[i].scan_or_0;
    }
  }
  qx_out_clear(&w->out);
  rc = outf(w, "[");
  for(scan = 1; scan <= scans && rc == 0; scan++) {
    if(ft_get_scan_todo(j, scan) == 0) continue;
    rc = out_scan_task(w, planned, j, h, scan, strip, count == 0);
    count++;
  }
  rc = rc ? rc : outf(w, "]");
  return rc ? -1 : count;
}

int ftw_frame_estimate(ftw* w, const char* planned_job_text, size_t text_bytes,
                       int frame_number, const char* strip) {
  static ft_job planned;
  ft_err error;
  if(planned_job_text == NULL) return fail(w, "est: no planned job");
  if(ft_parse_job(&planned, planned_job_text, text_bytes, &error) != 0)
    return fail_e(w, &error);
  const ft_job* j = &planned;
  int at = qx_frames_find_slot_or_minus1(j, frame_number);
  const ft_job_frame* f = at >= 0 ? &j->frames[at] : NULL;
  const ft_holder* h = ft_find_holder(j->holder_type);
  ft_crop_request q;
  qx_out_clear(&w->out);
  if(f == NULL ||
     !f->is_included ||
     f->scan_or_0 <= 0 ||
     h == NULL ||
     ft_make_scan_request(j, h, f->scan_or_0, w->lens.ccd_centre_pixel, &q) !=
       0 ||
     has_a_bin(&q) == false)
    return outf(w, "{\"seconds\":null}") ? -1 : 0;
  qx_strip_view strip_view = qx_stream_strip_view(&w->stream);
  qx_focus_scan_verdict judged =
    qx_focus_judge_scan(&w->focus, &w->lens, &strip_view, j, f->scan_or_0, &q,
                        qx_get_window_ppi(&q));
  double seconds;
  bool is_each_crop_its_own_scan =
    judged.is_probe && w->focus.is_single_pass == false;
  if(qx_estimate_frame_seconds(
       f, &q, h,
       is_each_crop_its_own_scan ? (uint32_t)judged.probe.crop_count : 0,
       qx_shorten_until_the_white_fits(
         qx_get_window_exposure_x100(&q, f->prefers_speed_over_dmax),
         (uint32_t)qx_get_window_ppi(&q), &w->lens,
         &w->measured_dmax.clipping_white, strip),
       &seconds, &error) != 0)
    return outf(w, "{\"seconds\":null}") ? -1 : 0;
  return outf(w, "{\"seconds\":%.3f}", seconds) ? -1 : 0;
}

static bool may_a_scan_follow_a_film_shift(const ftw* w, const char* header,
                                           size_t header_n) {
  bool is_calibrated_by_another_part =
    qx_meta_number_or_minus1(header, header_n, "cal_task") > 0 ||
    qx_meta_number_or_minus1(header, header_n, "cal_from") > 0;
  return w->focus.film_shift_mm != 0 || is_calibrated_by_another_part;
}

int ftw_scan_keys(ftw* w, const int* frames, int n, double px,
                  const char* header, size_t header_n) {
  static char keys[SCAN_KEYS_BYTES_WITH_NUL];
  static ft_job shifted;
  const ft_job* j = qx_frames_plan_else_base_or_null(&w->frames);
  int length;
  if(j == NULL) return fail(w, "no strip.job");
  if(n < 1 || !(px > 0)) return fail(w, "keys: frames and a px");
  const ft_holder* h = ft_find_holder(j->holder_type);
  if(h != NULL && may_a_scan_follow_a_film_shift(w, header, header_n)) {
    shifted = *j;
    qx_film_shift_move_frames(
      &shifted, h, qx_film_shift_of_a_scan(j, h, frames, n, header, header_n));
    j = &shifted;
  }
  length = scan_keys_text(j, 0, frames, n, px, keys, sizeof keys);
  if(length < 0) return fail(w, "keys: too long");
  qx_out_clear(&w->out);
  return outf(w, "%s", keys);
}

int ftw_probe_reset(ftw* w) {
  qx_focus_probe_reset(&w->focus);
  return 0;
}

int ftw_probe_point(ftw* w, double offset, double sharpness) {
  ft_err error = {""};
  if(qx_focus_probe_add_crop(&w->focus, offset, sharpness, &error) != 0)
    return fail_e(w, &error);
  return status_or_fail(w, qx_focus_reply_sharpness(&w->out, sharpness, &error),
                        &error);
}

int ftw_probe_add(ftw* w, double offset, const unsigned short* raw,
                  size_t raw_n, const unsigned short* cal, size_t cal_n,
                  const char* faul, size_t faul_n, const char* meta,
                  size_t meta_n) {
  qx_focus_raw_scan scan = {raw, raw_n, cal, cal_n, faul, faul_n, meta, meta_n};
  ft_err error = {""};
  double sharpness;
  if(qx_focus_measure_whole_width_sharpness(&scan, &sharpness, &error) != 0)
    return fail_e(w, &error);
  return ftw_probe_point(w, offset, sharpness);
}

int ftw_focus_sweep_begin(ftw* w, const char* focus_txt, size_t length,
                          const char* connected_scanner_id_or_empty) {
  ft_err error = {""};
  return status_or_fail(
    w,
    qx_focus_sweep_begin(&w->focus_sweep, focus_txt, length,
                         connected_scanner_id_or_empty, &error),
    &error);
}

int ftw_focus_sweep_preview_begin(ftw* w, const unsigned short* cal,
                                  size_t cal_n, const char* faul, size_t faul_n,
                                  const char* meta, size_t meta_n, int slide) {
  ft_err error = {""};
  return status_or_fail(
    w,
    qx_focus_sweep_begin_preview(
      &w->focus_sweep, w->lens.ccd_centre_pixel, cal, cal_n, faul, faul_n, meta,
      meta_n, slide ? FT_FILM_SLIDE : FT_FILM_NEGATIVE, &error),
    &error);
}

int ftw_focus_sweep_preview_feed(ftw* w, const unsigned short* raw,
                                 size_t raw_n) {
  ft_err error = {""};
  return status_or_fail(
    w, qx_focus_sweep_feed_preview(&w->focus_sweep, raw, raw_n, &error),
    &error);
}

int ftw_focus_sweep_preview_end(ftw* w) {
  ft_err error = {""};
  return status_or_fail(w, qx_focus_sweep_end_preview(&w->focus_sweep, &error),
                        &error);
}

int ftw_focus_sweep_next(ftw* w) {
  ft_err error = {""};
  return status_or_fail(
    w, qx_focus_sweep_next(&w->focus_sweep, &w->out, &error), &error);
}

int ftw_focus_sweep_add(ftw* w, double offset, const unsigned short* raw,
                        size_t raw_n, const unsigned short* cal, size_t cal_n,
                        const char* faul, size_t faul_n, const char* meta,
                        size_t meta_n) {
  qx_focus_raw_scan scan = {raw, raw_n, cal, cal_n, faul, faul_n, meta, meta_n};
  ft_err error = {""};
  double sharpness;
  if(qx_focus_measure_whole_width_sharpness(&scan, &sharpness, &error) != 0 ||
     qx_focus_sweep_add_crop(&w->focus_sweep, offset, sharpness, &error) != 0)
    return fail_e(w, &error);
  return 0;
}

int ftw_probe_judge(ftw* w, double ppi, int bin, double centre, double width,
                    double reference, int lean) {
  qx_focus_probe_question question = {ppi, bin, centre, width, reference, lean};
  qx_focus_probe_verdict verdict;
  ft_err error = {""};
  if(qx_focus_judge_probe(&w->focus, &w->lens, &question, &verdict, &error) !=
     0)
    return fail_e(w, &error);
  return status_or_fail(
    w, qx_focus_reply_probe_verdict(&w->out, &verdict, &error), &error);
}

int ftw_focus_strip_load(ftw* w, const char* text, size_t n) {
  return qx_focus_strip_load(&w->focus, text, n);
}

int ftw_focus_strip_put(ftw* w, int frame, double band_mm, int bucket,
                        double offset, double top) {
  ft_err error = {""};
  return status_or_fail(w,
                        qx_focus_strip_put(&w->focus, frame, band_mm, bucket,
                                           offset, top, &w->out, &error),
                        &error);
}

int ftw_film_shift(ftw* w, int frame, int scan_lines_per_line_given,
                   const unsigned short* raw, size_t raw_n,
                   const unsigned short* cal, size_t cal_n, const char* faul,
                   size_t faul_n, const char* meta, size_t meta_n) {
  const ft_job* j = qx_frames_plan_else_base_or_null(&w->frames);
  int at = j == NULL ? -1 : qx_frames_find_slot_or_minus1(j, frame);
  const ft_holder* h = j == NULL ? NULL : ft_find_holder(j->holder_type);
  if(at < 0 || h == NULL) return fail(w, "film shift: no such frame");
  qx_focus_raw_scan scan = {raw, raw_n, cal, cal_n, faul, faul_n, meta, meta_n};
  qx_strip_view strip = qx_stream_strip_view(&w->stream);
  qx_film_shift_question question = {&strip,
                                     h,
                                     &j->frames[at],
                                     &scan,
                                     scan_lines_per_line_given,
                                     w->focus.film_shift_mm,
                                     w->lens.ccd_centre_pixel};
  qx_film_shift found;
  qx_out strip_text = {NULL, 0, 0};
  ft_err error = {""};
  if(qx_film_shift_measure(&question, &found, &error) != 0 ||
     qx_focus_put_film_shift(&w->focus, found.shift_mm, &strip_text, &error) !=
       0 ||
     qx_out_append_bytes(&strip_text, "", 1, &error) != 0) {
    qx_out_free(&strip_text);
    return fail_e(w, &error);
  }
  qx_out_clear(&w->out);
  int rc = outf(w,
                "{\"shift_mm\":%.3f,\"is_measured\":%s,\"match\":%.3f,"
                "\"next_best\":%.3f,\"focus\":",
                found.shift_mm, found.is_measured ? "true" : "false",
                found.match, found.next_best_match);
  rc = rc ? rc : out_json_string(w, (const char*)strip_text.bytes);
  rc = rc ? rc : outf(w, "}");
  qx_out_free(&strip_text);
  return rc ? -1 : 0;
}

int ftw_film_shift_forget(ftw* w) {
  ft_err error = {""};
  qx_out_clear(&w->out);
  if(w->focus.film_shift_mm == 0) return 0;
  return status_or_fail(
    w, qx_focus_put_film_shift(&w->focus, 0, &w->out, &error), &error);
}

int ftw_focusmap_load(ftw* w, const char* text, size_t n) {
  ft_err error = {""};
  return status_or_fail(w, qx_focus_map_load(&w->focus, text, n, &error),
                        &error);
}

int ftw_focusmap_unknown(ftw* w) {
  ft_err error = {""};
  return status_or_fail(
    w, qx_focus_reply_unknown_holders(&w->focus, &w->out, &error), &error);
}

int ftw_focusmap_use(ftw* w, const char* holder) {
  ft_err error = {""};
  return status_or_fail(w, qx_focus_use_holder(&w->focus, holder, &error),
                        &error);
}

int ftw_focusmap_peak(ftw* w, int bucket, double offset, int crops, double miss,
                      double width, double top, int date) {
  qx_focus_peak_result peak = {bucket, offset, crops, miss, width, top, date};
  ft_err error = {""};
  return status_or_fail(
    w, qx_focus_record_peak(&w->focus, &peak, &w->out, &error), &error);
}

int ftw_focusmap_found(ftw* w, const char* task, size_t task_n, int date) {
  qx_focus_peak_result peak;
  ft_err error = {""};
  if(qx_window_read_found_peak(task, task_n, date, &peak, &error) != 0)
    return fail_e(w, &error);
  return status_or_fail(
    w, qx_focus_record_peak(&w->focus, &peak, &w->out, &error), &error);
}

int ftw_focus_calibration(ftw* w, double ppi, int bin) {
  qx_focus_calibration_verdict verdict;
  ft_err error = {""};
  if(qx_focus_judge_calibration(&w->focus, &w->lens, ppi, bin, &verdict,
                                &error) != 0)
    return fail_e(w, &error);
  return status_or_fail(
    w, qx_focus_reply_calibration_verdict(&w->out, &verdict, &error), &error);
}

int ftw_edge_begin(ftw* w, int bucket, const unsigned short* cal, size_t cal_n,
                   const char* meta, size_t meta_n, double along_mm,
                   const char* preview_txt, size_t preview_n) {
  ft_axes preview_axes;
  bool has_preview = preview_txt != NULL && preview_n > 0;
  if(has_preview)
    qx_frames_preview_axes(preview_txt, preview_n, w->lens.ccd_centre_pixel,
                           &preview_axes);
  qx_focus_edge_window window = {
    bucket,
    cal,
    cal_n,
    qx_meta_whole_number_or_minus1(meta, meta_n, "px"),
    qx_meta_whole_number_or_minus1(meta, meta_n, "ppi"),
    along_mm,
    has_preview ? &preview_axes : NULL};
  ft_err error = {""};
  return status_or_fail(w, qx_focus_edge_begin(&w->focus, &window, &error),
                        &error);
}

int ftw_edge_lines(ftw* w, const unsigned short* raw, size_t n) {
  ft_err error = {""};
  return status_or_fail(
    w, qx_focus_edge_add_lines(&w->focus, raw, n, &w->out, &error), &error);
}

int ftw_edge_end(ftw* w) {
  ft_err error = {""};
  return status_or_fail(w, qx_focus_edge_end(&w->focus, &w->out, &error),
                        &error);
}

int ftw_edge_join(ftw* w, int is_new_strip) {
  ft_err error = {""};
  return status_or_fail(
    w, qx_focus_edge_join(&w->focus, is_new_strip != 0, &w->out, &error),
    &error);
}

static bool is_edge_history_joined_for(const edge_joined_strips* joined,
                                       const char* strip) {
  for(uint32_t slot = 0; slot < joined->count; slot++) {
    if(strcmp(joined->names[slot], strip) == 0) return true;
  }
  return false;
}

static void remember_edge_history_joined_for(edge_joined_strips* joined,
                                             const char* strip) {
  snprintf(joined->names[joined->next_slot], STRIP_NAME_BYTES_WITH_NUL, "%s",
           strip);
  joined->next_slot = (joined->next_slot + 1) % EDGE_JOINED_STRIPS_KEPT;
  if(joined->count < EDGE_JOINED_STRIPS_KEPT) joined->count++;
}

int ftw_edge_join_strip(ftw* w, const char* strip, size_t strip_n) {
  char name[STRIP_NAME_BYTES_WITH_NUL];
  if(strip == NULL || strip_n >= sizeof name)
    return fail(w, "edge check: no strip, or its name is too long");
  memcpy(name, strip, strip_n);
  name[strip_n] = 0;
  bool is_new_strip =
    is_edge_history_joined_for(&w->edge_joined, name) == false;
  ft_err error = {""};
  int32_t joined = qx_focus_edge_join(&w->focus, is_new_strip, &w->out, &error);
  if(joined < 0) return fail_e(w, &error);
  if(joined > 0 && is_new_strip)
    remember_edge_history_joined_for(&w->edge_joined, name);
  return (int)joined;
}

int ftw_region_sharpness(ftw* w, const unsigned short* band_lines_raw,
                         size_t band_lines_bytes, const unsigned short* cal,
                         size_t cal_n, const char* faul, size_t faul_n,
                         const char* meta, size_t meta_n, int x0, int nx) {
  qx_focus_raw_scan scan = {band_lines_raw, band_lines_bytes, cal,  cal_n,
                            faul,           faul_n,           meta, meta_n};
  ft_err error = {""};
  double sharpness;
  if(qx_focus_measure_region_sharpness(&scan, x0, nx, &sharpness, &error) != 0)
    return fail_e(w, &error);
  return status_or_fail(w, qx_focus_reply_sharpness(&w->out, sharpness, &error),
                        &error);
}

int ftw_decode_table(ftw* w, const char* encoding) {
  const uint16_t* table = ft_find_decode_table(encoding);
  if(!table) return fail(w, "decode table: unknown encoding");
  return out_copy_little_endian_host_bytes(w, table,
                                           FT_COMPANDING_CODES * sizeof *table);
}

int ftw_dark_offsets(ftw* w, const unsigned char* cal, size_t n,
                     int samples_per_line) {
  ft_companding_dark dark;
  uint16_t offsets[FT_COMPANDING_RGB_CHANNELS];
  size_t line, at;
  if(samples_per_line <= 0 || samples_per_line % FT_COMPANDING_RGB_CHANNELS)
    return fail(w, "dark offsets: bad samples per line");
  line = (size_t)samples_per_line * 2;
  ft_companding_dark_begin(&dark);
  for(at = 0; cal && at + line <= n; at += line)
    ft_companding_dark_take_line(&dark, cal + at, (uint32_t)samples_per_line);
  ft_companding_dark_offsets(&dark, offsets);
  return out_copy_little_endian_host_bytes(w, offsets, sizeof offsets);
}

int ftw_dark_collect(ftw* w, const unsigned short* cal, size_t cal_bytes,
                     const char* part_head, size_t part_head_bytes,
                     const char* faul_or_null, size_t faul_bytes, int boot,
                     int task) {
  qx_dark_calibration calibration = {
    cal,          cal_bytes,  part_head,      part_head_bytes,
    faul_or_null, faul_bytes, (uint32_t)boot, (uint32_t)task};
  ft_err error = {""};
  return status_or_fail(
    w, qx_dark_collect(&w->dark_lines_of_new_scans, &calibration, &error),
    &error);
}

int ftw_dark_fold(ftw* w, const unsigned char* history_or_null,
                  size_t history_bytes, const char* faulty_txt,
                  size_t faulty_txt_bytes, const char* scanner_id_or_empty) {
  qx_dark_stored stored = {history_or_null, history_bytes, faulty_txt,
                           faulty_txt_bytes, scanner_id_or_empty};
  ft_err error = {""};
  if(qx_dark_fold_into_history(&w->dark_lines_of_new_scans, &stored, &w->out,
                               &error) != 0) {
    return fail_e(w, &error);
  }
  return (int)w->dark_lines_of_new_scans.count;
}

int ftw_dark_forget(ftw* w, int count) {
  qx_dark_forget_oldest(&w->dark_lines_of_new_scans, (uint32_t)count);
  return 0;
}

int ftw_faulty_state(ftw* w, const unsigned char* history_or_null,
                     size_t history_bytes, const char* faulty_txt,
                     size_t faulty_txt_bytes, const char* scanner_id_or_empty) {
  qx_dark_stored stored = {history_or_null, history_bytes, faulty_txt,
                           faulty_txt_bytes, scanner_id_or_empty};
  ft_err error = {""};
  return status_or_fail(w, qx_dark_write_setup_state(&stored, &w->out, &error),
                        &error);
}

int ftw_faulty_change(ftw* w, const char* faulty_txt, size_t faulty_txt_bytes,
                      const char* scanner_id_or_empty, int action,
                      int ccd_pixel, int channel_bits) {
  static const ft_faulty_list_action ACTIONS[] = {
    FT_FAULTY_LIST_ADD, FT_FAULTY_LIST_REMOVE, FT_FAULTY_LIST_IGNORE};
  if(action < 0 || action >= (int)(sizeof ACTIONS / sizeof ACTIONS[0]))
    return fail(w, "faulty pixels: no such change");
  qx_dark_stored stored = {NULL, 0, faulty_txt, faulty_txt_bytes,
                           scanner_id_or_empty};
  ft_faulty_list_change change = {ACTIONS[action], ccd_pixel,
                                  (uint8_t)channel_bits};
  ft_err error = {""};
  return status_or_fail(
    w, qx_dark_change_list(&stored, &change, &w->out, &error), &error);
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

static int out_take_owned_text_or_fail(ftw* w, char* text_or_null,
                                       const ft_err* error) {
  if(text_or_null == NULL) return fail_e(w, error);
  return out_take_owned_text(w, text_or_null);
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

int ftw_job_with_probes(ftw* w, const char* text, size_t n, const int* probes,
                        int count, int default_probe) {
  size_t pairs = count_or_zero(count);
  return out_take_owned_text(
    w, qx_job_text_with_probes(text, n, (const int32_t*)probes, pairs,
                               default_probe));
}

int ftw_dust_open(ftw* w, const unsigned char* dust_bin, size_t n) {
  ft_err error;
  qx_dust_network_close(&w->dust_network);
  return status_or_fail(
    w, qx_dust_network_open(dust_bin, n, &w->dust_network, &error), &error);
}

int ftw_dust_begin(ftw* w, int columns, int rows, double ppi,
                   int is_check_before_the_gpu_opens) {
  ft_err error;
  if(is_check_before_the_gpu_opens)
    return status_or_fail(w, qx_dust_check(columns, rows, ppi, &error), &error);
  int slot = 0;
  while(slot < DUST_FRAMES_AT_ONCE && w->dust_cleaners[slot] != NULL) slot++;
  if(slot == DUST_FRAMES_AT_ONCE) {
    return status_or_fail(
      w, ft_fail(&error, "dust removal: more frames at once than it holds"),
      &error);
  }
  w->dust_cleaners[slot] =
    qx_dust_begin(&w->dust_network, columns, rows, ppi, &error);
  return w->dust_cleaners[slot] != NULL ? slot + 1 : fail_e(w, &error);
}

static qx_dust* dust_cleaner_or_null(ftw* w, int handle) {
  return handle >= 1 && handle <= DUST_FRAMES_AT_ONCE
           ? w->dust_cleaners[handle - 1]
           : NULL;
}

int ftw_dust_rows(ftw* w, int handle, const unsigned char* rows, size_t n) {
  ft_err error;
  qx_out_clear(&w->out);
  return status_or_fail(
    w, qx_dust_push(dust_cleaner_or_null(w, handle), rows, n, &w->out, &error),
    &error);
}

int ftw_dust_end(ftw* w, int handle) {
  ft_err error;
  qx_dust* cleaner = dust_cleaner_or_null(w, handle);
  int32_t status = qx_dust_end(cleaner, &error);
  if(cleaner != NULL) {
    qx_dust_free(cleaner);
    w->dust_cleaners[handle - 1] = NULL;
  }
  return status_or_fail(w, status, &error);
}

static int open_orient_network(ftw* w, const unsigned char* orient_bin,
                               size_t n, bool is_digest_checked) {
  ft_err error = {""};
  qx_orient_model model;
  qx_orient_network_close(&w->orient_network);
  int rc = is_digest_checked
             ? qx_orient_model_read(orient_bin, n, &model, &error)
             : qx_orient_model_read_without_digest_check(orient_bin, n, &model,
                                                         &error);
  if(rc == 0) rc = qx_orient_network_open(&model, &w->orient_network, &error);
  qx_orient_model_free(&model);
  return status_or_fail(w, rc, &error);
}

int ftw_orient_open(ftw* w, const unsigned char* orient_bin, size_t n) {
  return open_orient_network(w, orient_bin, n, true);
}

int ftw_orient_open_stand_in(ftw* w, const unsigned char* orient_bin,
                             size_t n) {
  return open_orient_network(w, orient_bin, n, false);
}

static int classify_preview_frame(ftw* w, int frame,
                                  float probabilities[QX_ORIENT_CLASSES]) {
  ft_err error = {""};
  int width = 0, height = 0;
  if(out_preview_rgba(w, frame, QX_ORIENT_INPUT_SIDE_PIXELS, false, &width,
                      &height))
    return -1;
  return qx_orient_classify(&w->orient_network, w->out.bytes, width, height,
                            probabilities, &error);
}

typedef struct orient_said {
  int frame;
  int rotate;
  float probabilities[QX_ORIENT_CLASSES];
} orient_said;

int ftw_orient_preview(ftw* w, const int* frames, int count) {
  ft_err error = {""};
  orient_said said[FT_MAX_FRAMES_PER_STRIP];
  memset(said, 0, sizeof said);
  int classified = 0;
  int turned = 0;
  for(int k = 0; w->orient_network.is_open && k < count; k++) {
    orient_said* one = &said[classified];
    if(classified == FT_MAX_FRAMES_PER_STRIP ||
       find_preview_slot_or_minus1(w, frames[k]) < 0 ||
       qx_print_rotation_of(&w->print, frames[k], &error) != 0 ||
       classify_preview_frame(w, frames[k], one->probabilities) != 0)
      continue;
    int32_t degrees = qx_orient_rotation_to_turn(
      one->probabilities, w->orient_network.shapes_without_weights.cutoff);
    bool is_turned =
      degrees != 0 &&
      qx_print_set_rotation(&w->print, frames[k], degrees, &error) == 0;
    one->frame = frames[k];
    one->rotate = is_turned ? (int)degrees : 0;
    turned += is_turned ? 1 : 0;
    classified++;
  }
  w->err[0] = '\0';
  qx_out_clear(&w->out);
  int rc = outf(w, "{\"frames\":[");
  for(int k = 0; rc == 0 && k < classified; k++)
    rc =
      outf(w, "%s{\"n\":%d,\"rotate\":%d,\"p\":[%.9g,%.9g,%.9g,%.9g]}",
           k > 0 ? "," : "", said[k].frame, said[k].rotate,
           (double)said[k].probabilities[0], (double)said[k].probabilities[1],
           (double)said[k].probabilities[2], (double)said[k].probabilities[3]);
  return rc == 0 && outf(w, "]}") == 0 ? turned : -1;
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

static char* copy_end_word_or_null(const char* end, size_t start,
                                   size_t length) {
  char* word = malloc(length + 1);
  if(word == NULL) return NULL;
  memcpy(word, end + start, length);
  word[length] = 0;
  return word;
}

static int out_holder_decided(ftw* w, const char* choice, const char* code,
                              const char* holder_or_null) {
  ft_holder_code_outcome outcome = FT_HOLDER_CODE_NOT_TRIED;
  uint16_t value = 0;
  ft_holder_decision d;
  if(code[0] && !ft_parse_holder_code(code, &outcome, &value))
    return fail(w, "holder_code: 4 hex digits, none or unclear");
  ft_decide_holder(choice, outcome, value, &d);
  bool is_auto = strcmp(choice, FT_HOLDER_AUTO) == 0;
  const char* type =
    holder_or_null != NULL ? holder_or_null : d.type_or_empty_until_picked;
  qx_out_clear(&w->out);
  int rc = outf(w, "{\"type\":");
  rc = rc ? rc : type[0] ? out_json_string(w, type) : outf(w, "null");
  rc = rc ? rc : outf(w, ",\"code\":");
  rc = rc ? rc : d.code[0] ? out_json_string(w, d.code) : outf(w, "null");
  rc = rc ? rc : outf(w, ",\"note\":");
  rc = rc ? rc
          : out_json_string(w, is_auto && holder_or_null != NULL ? "" : d.note);
  return rc ? rc : outf(w, "}");
}

int ftw_holder_decide_end(ftw* w, const char* choice, size_t choice_n,
                          const char* end, size_t n) {
  size_t code_start = 0, code_length = 0, holder_start = 0, holder_length = 0;
  (void)choice_n;
  bool has_code = qx_texts_find_holder_code(end, n, &code_start, &code_length);
  bool has_holder = qx_texts_find_holder(end, n, &holder_start, &holder_length);
  if(!has_code && !has_holder) {
    qx_out_clear(&w->out);
    return outf(w, "null");
  }
  char* code = copy_end_word_or_null(end, code_start, code_length);
  char* holder =
    has_holder ? copy_end_word_or_null(end, holder_start, holder_length) : NULL;
  int rc = code == NULL || (has_holder && holder == NULL)
             ? fail(w, "out of memory")
             : out_holder_decided(w, choice, code, holder);
  free(code);
  free(holder);
  return rc;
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
  return out_take_owned_text_or_fail(w, view(text, n, &error), &error);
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

int ftw_library_view_cover(ftw* w, const char* text, size_t n) {
  return out_view(w, qx_library_view_cover, text, n);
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

int ftw_plan_frames(ftw* w, const char* text, size_t n) {
  static int32_t numbers[FT_MAX_FRAMES_PER_STRIP];
  qx_plan_sizes sizes;
  ft_err error;
  const ft_job* base = qx_frames_base_or_null(&w->frames);
  if(!base) return fail(w, "no strip.job");
  for(uint32_t i = 0; i < base->frame_count; i++)
    numbers[i] = (int32_t)base->frames[i].number;
  if(qx_plan_sizes_read(text, n, numbers, base->frame_count, &sizes, &error) !=
     0)
    return fail_e(w, &error);
  int rc = 0;
  qx_out_clear(&w->out);
  if(sizes.is_empty == false) {
    rc = status_or_fail(
      w,
      qx_frames_plan(
        &w->frames, &w->lens, sizes.target_long_side_px_or_0_unplanned,
        sizes.count ? (const int*)sizes.focus_probe_before_window : NULL,
        sizes.count ? sizes.speed_over_dmax : NULL, (int32_t)sizes.count,
        &error),
      &error);
    if(rc >= 0 && ftw_job_text(w) != 0) rc = -1;
  } else {
    qx_frames_forget_plan(&w->frames);
  }
  qx_plan_sizes_free(&sizes);
  return rc;
}

int ftw_plan_dofs(ftw* w, const char* preview_txt, size_t n) {
  ft_err error;
  if(ftw_job_json(w, preview_txt, n) != 0) return -1;
  return out_take_owned_text_or_fail(
    w, qx_plan_dofs((const char*)w->out.bytes, w->out.length, &error), &error);
}

int ftw_plan_task(ftw* w, const char* text, size_t n) {
  ft_err error;
  return out_take_owned_text_or_fail(w, qx_plan_task(text, n, &error), &error);
}

int ftw_probe_band(ftw* w, double ppi, double bin, double window_x,
                   double window_y, double crop_x, double crop_y, double crop_w,
                   double crop_h) {
  const double numbers[8] = {ppi,    bin,    window_x, window_y,
                             crop_x, crop_y, crop_w,   crop_h};
  ft_err error;
  return out_take_owned_text_or_fail(w, qx_plan_band(numbers, &error), &error);
}

int ftw_probe_replay(ftw* w, const char* text, size_t n) {
  qx_plan_sharp sharp;
  ft_err error;
  char said[sizeof w->err];
  int rc = 0;
  if(qx_plan_sharp_read(text, n, &sharp, &error) != 0) return fail_e(w, &error);
  ftw_probe_reset(w);
  for(size_t k = 0; k < sharp.count; k++) {
    if(ftw_probe_point(w, sharp.offsets[k], sharp.scores[k]) != 0 && rc == 0) {
      memcpy(said, w->err, sizeof said);
      rc = -1;
    }
  }
  if(rc != 0) memcpy(w->err, said, sizeof said);
  qx_plan_sharp_free(&sharp);
  return rc;
}

int ftw_probe_check(ftw* w, double band_score, const char* found,
                    size_t found_n) {
  ft_err error;
  return out_take_owned_text_or_fail(
    w, qx_plan_probe_check(band_score, found, found_n, &error), &error);
}

int ftw_probe_step(ftw* w, const char* text, size_t n) {
  ft_err error;
  return out_take_owned_text_or_fail(w, qx_plan_probe_step(text, n, &error),
                                     &error);
}

int ftw_probe_answer(ftw* w, double ppi, double bin, double centre,
                     double width, double reference, int lean, double dof,
                     const char* what, size_t what_n) {
  ft_err error;
  (void)what_n;
  if(ftw_probe_judge(w, ppi, qx_plan_js_to_int32(bin), centre, width, reference,
                     lean) != 0)
    return -1;
  qx_plan_probe_asked asked = {dof, ppi, bin, centre, &w->lens};
  return out_take_owned_text_or_fail(
    w,
    (w->focus.is_single_pass ? qx_plan_single_pass_answer : qx_plan_answer)(
      (const char*)w->out.bytes, w->out.length, &asked, what ? what : "",
      &error),
    &error);
}

int ftw_frame_names(ftw* w, const char* prefix, size_t prefix_n, double frame) {
  char kept[QX_PLAN_FRAME_PREFIX_BYTES];
  if(prefix == NULL) prefix_n = 0;
  if(prefix_n >= sizeof kept)
    return fail(w, "frame names: the prefix is too long");
  if(prefix_n > 0) memcpy(kept, prefix, prefix_n);
  kept[prefix_n] = 0;
  return out_take_owned_text(w, qx_plan_frame_names(kept, frame));
}

int ftw_split_cut(ftw* w, double x, double width, double cut, double tap_frame,
                  double tap_x, double frame) {
  qx_out_clear(&w->out);
  return outf(w, "%.17g",
              qx_plan_split_cut(x, width, cut, tap_frame, tap_x, frame));
}

int ftw_scan_new(ftw* w, const char* args, size_t n) {
  ft_err error = {""};
  return out_take_owned_text_or_fail(
    w, qx_scan_record_new(args, n, FT_VERSION, &error), &error);
}

int ftw_scan_change(ftw* w, const char* frames, size_t frames_n,
                    const char* change, size_t change_n) {
  ft_err error = {""};
  return out_take_owned_text_or_fail(
    w, qx_scan_record_change(frames, frames_n, change, change_n, &error),
    &error);
}

int ftw_scan_decode(ftw* w, const char* frames, size_t n) {
  ft_err error = {""};
  return out_take_owned_text_or_fail(
    w, qx_scan_record_decode(frames, n, &error), &error);
}

int ftw_scan_out(ftw* w, const char* args, size_t n) {
  ft_err error = {""};
  return out_take_owned_text_or_fail(w, qx_scan_record_out(args, n, &error),
                                     &error);
}

int ftw_print_from(ftw* w, const char* scan, size_t n) {
  qx_scan_record_print record;
  ft_err error = {""};
  int32_t status;
  if(qx_scan_record_print_read(scan, n, &record, &error) != 0)
    return fail_e(w, &error);
  status = qx_print_from_scan_record(&w->print, &record, &error);
  qx_scan_record_print_free(&record);
  return status_or_fail(w, status, &error);
}

int ftw_print_open(ftw* w, const char* scan, size_t n) {
  if(ftw_print_from(w, scan, n) == 0) {
    qx_out_clear(&w->out);
    return outf(w, "{\"why\":\"\",\"emulsion\":null}");
  }
  char why[sizeof w->err];
  memcpy(why, w->err, sizeof why);
  const char* standard = qx_scan_rules_standard_stock();
  ft_err error = {""};
  if(qx_print_new(&w->print, standard, &error) != 0) return fail_e(w, &error);
  qx_out_clear(&w->out);
  int rc = outf(w, "{\"why\":");
  rc = rc ? rc : out_json_string(w, why);
  rc = rc ? rc : outf(w, ",\"emulsion\":");
  rc = rc ? rc : out_json_string(w, standard);
  return rc ? rc : outf(w, "}");
}

int ftw_queue(ftw* w, const char* call, size_t call_n, const char* text,
              size_t n) {
  (void)call_n;
  ft_err error;
  return out_take_owned_text_or_fail(w, qx_queue(call, text, n, &error),
                                     &error);
}

int ftw_writer(ftw* w, const char* call, size_t call_n, const char* text,
               size_t n) {
  (void)call_n;
  ft_err error;
  return out_take_owned_text_or_fail(w, qx_writer(call, text, n, &error),
                                     &error);
}

int ftw_scan_rules(ftw* w, const char* call, size_t call_n, const char* text,
                   size_t n) {
  (void)call_n;
  ft_err error;
  return out_take_owned_text_or_fail(w, qx_scan_rules(call, text, n, &error),
                                     &error);
}

int ftw_window(ftw* w, const char* call, size_t call_n, const char* text,
               size_t n) {
  (void)call_n;
  ft_err error;
  return out_take_owned_text_or_fail(w, qx_window(call, text, n, &error),
                                     &error);
}

int ftw_thumb_long_side_px(void) { return QX_OUTPUT_THUMB_LONG_SIDE_PX; }

int ftw_library_rules(ftw* w, const char* call, size_t call_n, const char* text,
                      size_t n) {
  (void)call_n;
  ft_err error;
  return out_take_owned_text_or_fail(w, qx_library_rules(call, text, n, &error),
                                     &error);
}

int ftw_print_rules(ftw* w, const char* call, size_t call_n, const char* text,
                    size_t n) {
  (void)call_n;
  ft_err error;
  return out_take_owned_text_or_fail(w, qx_print_rules(call, text, n, &error),
                                     &error);
}

typedef int32_t log_decoder(const uint8_t* bytes, size_t length, qx_out* out,
                            ft_err* error);

static int out_log_answer(ftw* w, log_decoder* decode,
                          const unsigned char* bytes, size_t n) {
  ft_err error = {""};
  qx_out_clear(&w->out);
  return status_or_fail(w, decode(bytes, n, &w->out, &error), &error);
}

int ftw_log_read(ftw* w, const unsigned char* bytes, size_t n) {
  return out_log_answer(w, qx_log_read, bytes, n);
}

int ftw_log_index(ftw* w, const unsigned char* bytes, size_t n) {
  return out_log_answer(w, qx_log_index, bytes, n);
}
