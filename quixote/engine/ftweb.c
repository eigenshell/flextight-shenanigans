/* SPDX-License-Identifier: GPL-2.0-or-later */
/* ftweb.h. Browser tier: heap and snprintf, no files. */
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
#include "qx_plan.h"
#include "qx_queue.h"
#include "qx_scan.h"
#include "qx_scan_record.h"
#include "qx_spool.h"
#include "qx_texts.h"
#include "qx_view.h"
#include "qx_words.h"

/* the crops one sweep task may score (ftwebd allows 8) */
#define SWEEP_MAX 16

/* a frame must be this big, mm: along the strip (the detector's own drop,
 * SLIVER_MM) and across (above FT_FOCUS_W_MIN_MM 2.0, so a focus band can
 * sit on a frame alone in its window) */
#define FRAME_MIN_ALONG_MM 3.0
#define FRAME_MIN_ACROSS_MM 3.0
/* closer than this, two frames touch rather than overlap */
#define TOUCH_MM 1e-6

#define MM_PER_INCH 25.4
/* a 16-bit DNG sample's full scale: sample / this is the transmittance
 * (ft_dng.h) */
#define DNG_SAMPLE_SCALE 65535.0f
/* a DNG's DateTime, "YYYY:MM:DD HH:MM:SS", and its NUL */
#define DNG_DATE_BYTES 20

/* a scan's flat field, as develop does it (flat_*): its px per line,
 * the dark and white lines of its .cal (px x 3 each, NULL: none), then
 * its Faul Pixs repaired at its first pixel x and bin */
typedef struct {
  long px, x, bin;
  float *dark, *white;
  int32_t faul[3][FT_FAULTY_PIXEL_MAX];
  uint32_t fcount[3];
} wflat;

/* a DNG's rows averaged into boxes (an area mean, as a binned scan
 * reads them): nr rows of nc columns into im, dw x dh; fed whole rows as
 * the file stores them (16-bit little-endian RGB) */
typedef struct {
  long nr;
  int nc, dw, dh;
  /* each DNG column's box column; DNG columns per box column */
  int* col;
  int* per;
  /* its pixels (none: no row in yet), the box row being filled (sums
   * dw x 3, its row at, the DNG rows summed in it), the DNG rows in */
  ft_image im;
  double* sums;
  int at;
  long summed, got;
} wbox;

/* a frame's JPEG written while its window scans (ftw_jpeg_begin): the
 * window's flat field and Faul Pixs, the frame's box in its aligned rows
 * and columns, the last 2k + 1 lines it needs (k: the RGB row offset),
 * one row in the making and the JPEG stream */
typedef struct {
  int frame;
  int k;
  wflat flat;
  /* the box: aligned rows r0..r0 + nr, columns c0..c0 + nc */
  long r0, nr;
  int c0, nc;
  long raw_in; /* raw lines seen */
  long rows;   /* rows into the JPEG */
  float *line, *ring, *row;
  unsigned char* bytes;
  /* the emulsion as strip.print printed it when the frame began (a
   * paper changed meanwhile reaches the next frame) */
  ft_emulsion em_copy;
  ft_finish_parameters finish_copy;
  const ft_emulsion* em;
  ft_recipe recipe;
  /* compiled at the frame's first row, freed after its last */
  ft_print_render* pr;
  ft_jpeg_stream* js;
  char text[FT_SHARE_TEXT_BYTES];
  /* the thumb's size, px across (columns) and along (rows); 0: none */
  int thumb_width, thumb_height;
  /* the printed linear pixels summed into the thumb row being filled,
   * thumb_width x 3 */
  double* thumb_sums;
  /* the frame's rows summed into it so far */
  long thumb_summed;
  /* per thumb column: how many of the frame's columns it averages */
  int* thumb_columns;
  /* one thumb row averaged (thumb_width x 3), then its 8-bit bytes */
  float* thumb_row;
  unsigned char* thumb_bytes;
  /* the thumb's JPEG, its rows pushed as they fill; NULL: no thumb */
  ft_jpeg_stream* thumb_js;
  /* the thumb's file so far: thumb_length of thumb_capacity bytes */
  unsigned char* thumb_file;
  size_t thumb_length, thumb_capacity;
  /* the sensor noise reduction before the print (ft_share_detail), on
   * the frame's noise profile (the window's .cal, or the DNG's
   * NoiseProfile); has_profile 0: none, the rows go straight to the
   * print. The stream's memory comes at the frame's first row and goes
   * after its last */
  int has_profile;
  double profile[6];
  /* the frame's noise reduction (ftw_detail, else ft_share_detail);
   * nr_sensor 0: none, the rows go straight to the print */
  ft_look_detail detail;
  ft_nr_stream noise;
  void* noise_memory;
  /* a render's (ftw_render_*): its DNG's rows in stats-proxy boxes, the
   * frame's own balance measured from them before its JPEG opens at ppi
   * with a thumb of thumb_edge; NULL: measured, the JPEG open */
  wbox* stats;
  double ppi;
  int thumb_edge;
} wjpeg;

/* a frame's DNG held smaller for the library's editor (ftw_look_*): its
 * rows averaged into boxes, as scanned (copy 0) and with the dust off
 * (copy 1: the rows dust.js cleaned at the DNG's own resolution) */
typedef struct {
  int frame;
  /* the DNG's rows and columns; the look's size */
  long nr;
  int nc, dw, dh;
  wbox copy[2];
  /* the rows as scanned in stats-proxy boxes: the frame's own balance
   * (roll, pf) measured from them, for strip.print's emulsion and paper
   * then (bal_em "": not measured) */
  wbox stats;
  char bal_em[FT_PRINT_ID_BYTES], bal_paper[FT_PRINT_ID_BYTES];
  ft_print_roll roll;
  ft_print_frame pf;
  /* per copy: its pixels resized for the last print (fit), at fit_edge
   * (0: none); a click or a turn prints from it again */
  ft_image fit[2];
  int fit_edge[2];
} wlook;

/* a frame's DNG being written (ftw_dng_begin): the window's flat field
 * and realign over the whole line (ft_flatfield), the frame's rows and
 * columns cut from its output rows */
typedef struct {
  int frame;
  ft_flatfield ff;
  /* ff's core and ring */
  void* core;
  void* ring;
  ft_dng_stream dng;
  /* the frame's box: first aligned row, first pixel, rows, pixels */
  long r0, c0, nr, nc;
  /* aligned rows out of the flat field so far; the frame's rows out */
  long aligned, rows;
  /* the SHA-256 of every byte handed out so far (the header, then the
   * rows), worked out as they go out, and their count: ftw_dng_end's */
  ft_sha256_state digest;
  uint64_t bytes_out;
} wdng;

static void dng_free(wdng* d);
static void look_free(wlook* l);

/* a frame of the preview (strip.raw): its box cut from the developed
 * preview, x along, as a share frame is */
typedef struct {
  int frame;
  ft_image im;
  /* im with the dust taken off (ftw_preview_dust); no pixels: none */
  ft_image clean;
  ft_image proxy;
  int measured; /* roll and pf: its own balance */
  ft_print_roll roll;
  ft_print_frame pf;
} pframe;

/* One measured frame of the strip (strip.focus): where its focus band
 * was, the focus found and what the search started from. */
typedef struct strip_focus {
  /* the frame's number (ft_job_frame index) */
  int frame;
  /* the focus band's middle along the strip, mm */
  double band_mm;
  /* the scale bucket it was measured at */
  int32_t bucket;
  /* the focus found, tandem steps */
  int64_t offset;
  /* the band's in-focus score (rule 3's reference); 0: none */
  double top;
} strip_focus;
/* the strip's proxy (ftw_strip_proxy, plan Q5): the stats proxy of the
 * preview's rows, its samples as a 16-bit DNG stores them */
typedef struct {
  /* the pixels the strip's balance is measured over: the samples /
   * DNG_SAMPLE_SCALE, as ft_parse_dng reads them back (NULL pixels: no
   * proxy) */
  ft_image image;
  /* the same pixels as the DNG's samples: width x height x 3 */
  uint16_t* samples;
  /* the DNG's XResolution */
  uint32_t ppi;
} wproxy;

struct ftw {
  ft_lens lens;
  /* this scanner's measured Dmax (dmax.txt; ftw_dmax_load, _measure) */
  ft_dmax_table dmax;
  ft_job job; /* the preview's: every plan's base */
  int has_job;
  ft_job plan; /* strip.job as planned */
  int has_plan;
  ft_print_file pf;
  int has_print;
  /* strip.print's emulsion on its paper (emulsion()): what every print
   * is made with */
  ft_emulsion print_em;
  ft_finish_parameters print_finish;
  int npv; /* the preview's frames (ftw_stream_*) */
  pframe pv[FT_MAX_FRAMES];
  /* the live bar (ftw_live_begin): the preview's flat field from its
   * .cal (dark NULL: not begun) */
  wflat live;
  /* the streamed preview (ftw_stream_*): rows calibrated as they come,
   * kept (frames are cut from them), fed to the streaming detector */
  int st_on, st_px;
  /* the preview is over (the rows stay for stream_recut) */
  int st_ended;
  /* detector frames taken into the job so far: the job's count moves with
   * edits, the detector's does not */
  int st_sealed;
  ft_axes st_ax;
  wflat st_flat;
  float* st_prev; /* the last two flat-fielded raw lines */
  long st_raw;    /* raw lines in */
  float* st_t;    /* RGB-aligned lines: st_n of st_cap */
  long st_n, st_cap;
  ft_stream_detector st_det;
  int st_grid;
  /* the whole strip's balance (ftw_strip_print): measured over the rows
   * in hand, again once more have come, the emulsion or the base changed */
  long st_bal_n; /* the rows it was measured over, PROXY_KEPT: the proxy */
  const ft_emulsion* st_bal_em;
  int st_bal_base; /* job.has_film_base then */
  ft_print_roll st_roll;
  ft_print_frame st_pf;
  /* the strip's proxy, the balance's one source once there is one: made
   * at the preview's end, or at a stopped preview's first use, or loaded
   * (ftw_proxy_load); dropped by ftw_stream_begin */
  wproxy proxy;
  /* the focus sweep being scored (ftw_sweep_*): offsets ascending */
  int64_t sw_off[SWEEP_MAX];
  double sw_sharp[SWEEP_MAX];
  int sw_n;
  /* the focus map (ftw_focusmap_*): Sancho's text as the page read it,
   * kept in step with the lines the page PUTs; the holder
   * (ftw_focusmap_use) */
  ft_focusmap fm;
  char fm_holder[FT_FOCUSMAP_HOLDER_MAX];
  /* the strip's measured frames (strip.focus, ftw_focus_strip_*; spec
   * 2026-11-25 rules 2 and 3): sf_n of them */
  strip_focus sf[FT_MAX_FRAMES];
  int sf_n;
  /* the live edge check (ftw_edge_*): one window's scan at a time, its
   * holder + bucket, flat field, the blocks handed out so far and the
   * preview's axes (the marks on the strip; has_ax 0: none) */
  ft_edge_scan eg;
  int eg_on;
  char eg_holder[FT_FOCUSMAP_HOLDER_MAX];
  int32_t eg_bucket;
  wflat eg_flat;
  uint32_t eg_told;
  ft_axes eg_ax;
  int eg_has_ax;
  /* the frames' JPEGs being written (ftw_jpeg_begin): handle i + 1; the
   * output colour they share, compiled once */
  wjpeg* jp[FT_MAX_FRAMES];
  ft_output* jp_output;
  /* the frames' DNGs being written (ftw_dng_begin): handle i + 1 */
  wdng* dn[FT_MAX_FRAMES];
  /* the frame being rendered again from its DNG (ftw_render_*): its
   * print and JPEG as a quick JPEG's, no flat field; NULL: none */
  wjpeg* render;
  /* each frame's noise reduction (ftw_detail): nd_n of them; a frame not
   * there takes ft_share_detail */
  struct {
    int frame;
    ft_look_detail detail;
  } nd[FT_MAX_FRAMES];
  int nd_n;
  /* the frame held smaller for the library's editor (ftw_look_*); NULL:
   * none */
  wlook* look;
  /* a file's SHA-256 being worked out (ftw_sha256_*): the digest, the
   * bytes in so far; is_digesting 0: none begun */
  ft_sha256_state digest;
  uint64_t digest_bytes;
  int is_digesting;
  unsigned char* out;
  size_t nout, cap;
  char text[FT_SHARE_TEXT_BYTES];
  char err[sizeof(((ft_err*)0)->message)];
};

static const char* const* const TYPES = ft_frame_type_words;

static void flat_free(wflat* f);
static void stream_free(ftw* w);
static void proxy_free(wproxy* p);
static void jpeg_free(wjpeg* j);
static void box_free(wbox* b);
static int stream_recut(ftw* w, int frame, ft_err* e);
static int recut_edited(ftw* w, int frame, ft_err* e);
static void pv_drop(ftw* w, int frame);
static int refuse_open_preview(ftw* w);

static int fail(ftw* w, const char* msg) {
  snprintf(w->err, sizeof w->err, "%s", msg);
  return -1;
}

static int fail_e(ftw* w, const ft_err* e) { return fail(w, e->message); }

/* ------------------------------------------------------------ out */

static void out_reset(ftw* w) {
  w->nout = 0;
  if(w->out) w->out[0] = 0;
}

static int out_room(ftw* w, size_t more) {
  size_t need = w->nout + more + 1, c = w->cap ? w->cap : 1024;
  unsigned char* nb;
  if(need <= w->cap) return 0;
  while(c < need) c *= 2;
  nb = realloc(w->out, c);
  if(!nb) return -1;
  w->out = nb;
  w->cap = c;
  return 0;
}

#ifdef __GNUC__
__attribute__((format(printf, 2, 3)))
#endif
static int outf(ftw* w, const char* fmt, ...) {
  va_list ap;
  int k;
  va_start(ap, fmt);
  k = vsnprintf(NULL, 0, fmt, ap);
  va_end(ap);
  if(k < 0 || out_room(w, (size_t)k)) return fail(w, "out of memory");
  va_start(ap, fmt);
  vsnprintf((char*)w->out + w->nout, (size_t)k + 1, fmt, ap);
  va_end(ap);
  w->nout += (size_t)k;
  return 0;
}

/* a JSON string's body (ids, names and messages: no control bytes but
 * newlines expected) */
static int out_str(ftw* w, const char* s) {
  int rc = outf(w, "\"");
  for(; *s && !rc; s++)
    rc = *s == '"' || *s == '\\'  ? outf(w, "\\%c", *s)
         : (unsigned char)*s < 32 ? outf(w, "\\u%04x", *s)
                                  : outf(w, "%c", *s);
  return rc ? rc : outf(w, "\"");
}

/* ------------------------------------------------------------ life */

ftw* ftw_new(void) {
  ftw* w = calloc(1, sizeof *w);
  if(w) w->lens = ft_lens_default;
  return w;
}

static void preview_free(ftw* w) {
  int i;
  for(i = 0; i < w->npv; i++) {
    ft_free_image(&w->pv[i].im);
    ft_free_image(&w->pv[i].clean);
    ft_free_image(&w->pv[i].proxy);
  }
  w->npv = 0;
}

/* the preview's frames to be measured again (another emulsion) */
static void pv_unmeasure(ftw* w) {
  int i;
  for(i = 0; i < w->npv; i++) w->pv[i].measured = 0;
}

void ftw_free(ftw* w) {
  int i;
  if(!w) return;
  preview_free(w);
  stream_free(w);
  ft_free_edge_scan(&w->eg);
  flat_free(&w->eg_flat);
  flat_free(&w->live);
  for(i = 0; i < FT_MAX_FRAMES; i++) jpeg_free(w->jp[i]);
  for(i = 0; i < FT_MAX_FRAMES; i++) dng_free(w->dn[i]);
  jpeg_free(w->render);
  look_free(w->look);
  proxy_free(&w->proxy);
  free(w->jp_output);
  free(w->out);
  free(w);
}

const char* ftw_error(const ftw* w) { return w->err; }

const unsigned char* ftw_out(const ftw* w) { return w->out; }

size_t ftw_out_len(const ftw* w) { return w->nout; }

const char* ftw_text(const ftw* w) { return w->text; }

void* ftw_alloc(size_t n) { return malloc(n ? n : 1); }

void ftw_release(void* p) { free(p); }

int ftw_version(ftw* w) {
  out_reset(w);
  return outf(w, "%s", FT_VERSION);
}

int ftw_emulsions(ftw* w) {
  static const char* MODE[3] = {"negative", "slide", "bw"};
  const ft_emulsion* em;
  int i, rc;
  out_reset(w);
  rc = outf(w, "[");
  for(i = 0; !rc && (em = ft_get_emulsion_at(i)) != NULL; i++) {
    rc = outf(w, "%s{\"id\":", i ? "," : "");
    rc = rc ? rc : out_str(w, em->id);
    rc = rc ? rc : outf(w, ",\"name\":");
    rc = rc ? rc : out_str(w, em->name);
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
  out_reset(w);
  rc = outf(w, "[");
  for(i = 0; !rc && (paper = ft_get_paper_at(i)) != NULL; i++) {
    rc = outf(w, "%s{\"id\":", i ? "," : "");
    rc = rc ? rc : out_str(w, paper->id);
    rc = rc ? rc : outf(w, ",\"name\":");
    rc = rc ? rc : out_str(w, paper->name);
    rc = rc ? rc : outf(w, ",\"modes\":[");
    for(mode = 0, first = 1; !rc && mode < 3; mode++) {
      if(!(paper->films & FT_PAPER_PRINTS(mode))) continue;
      rc = outf(w, "%s\"%s\"", first ? "" : ",", MODE[mode]);
      first = 0;
    }
    rc = rc ? rc : outf(w, "]}");
  }
  return rc ? rc : outf(w, "]");
}

int ftw_resolutions(ftw* w, const double* ppi, int n) {
  /* today's optics limits, this scanner's lens and its measurements:
   * the estimator takes them as parameters */
  const ft_optics_limits lim = {FT_SCALE_MIN_PPI, FT_SCALE_MAX_PPI, &w->lens,
                                &w->dmax};
  int i, rc;
  uint32_t bins[6];
  for(i = 0; i < n; i++)
    if(!ft_find_bins_for_ppi(ppi[i], bins)) {
      snprintf(w->err, sizeof w->err, "%g ppi: out of the optics' range",
               ppi[i]);
      return -1;
    }
  out_reset(w);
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
    if(ft_estimate_dmax(&lim, ppi[i], &dmax, &source) == false) {
      rc = outf(w, "null}");
      continue;
    }
    /* where it was measured: the scale and when */
    rc = outf(w, "%.1f,\"dmax_scale\":%g,\"dmax_taken\":", dmax,
              source->scale_ppi);
    rc = rc ? rc : out_str(w, source->taken);
    rc = rc ? rc : outf(w, "}");
  }
  return rc ? rc : outf(w, "]");
}

int ftw_holders(ftw* w) {
  const ft_holder* h;
  int i, rc;
  out_reset(w);
  rc = outf(w, "[");
  for(i = 0; !rc && (h = ft_get_holder_at(i)) != NULL; i++) {
    rc = outf(w, "%s{\"name\":", i ? "," : "");
    rc = rc ? rc : out_str(w, h->name);
    rc = rc ? rc : outf(w, ",\"label\":");
    rc = rc ? rc : out_str(w, h->label);
    rc = rc ? rc : outf(w, ",\"frames\":%u}", h->grid_frame_count);
  }
  return rc ? rc : outf(w, "]");
}

int ftw_holder_decide(ftw* w, const char* choice, const char* code) {
  ft_holder_code_outcome outcome = FT_HOLDER_CODE_NOT_READ;
  uint16_t value = 0;
  ft_holder_decision d;
  int rc;
  if(code[0] && !ft_parse_holder_code(code, &outcome, &value))
    return fail(w, "holder_code: 4 hex digits, none or unclear");
  ft_decide_holder(choice, outcome, value, &d);
  out_reset(w);
  rc = outf(w, "{\"type\":");
  rc = rc ? rc : d.type[0] ? out_str(w, d.type) : outf(w, "null");
  rc = rc ? rc : outf(w, ",\"code\":");
  rc = rc ? rc : d.code[0] ? out_str(w, d.code) : outf(w, "null");
  rc = rc ? rc : outf(w, ",\"note\":");
  rc = rc ? rc : out_str(w, d.note);
  return rc ? rc : outf(w, "}");
}

/* ------------------------------------------------------------ job */

int ftw_lens(ftw* w, const char* text, size_t n) {
  ft_err e;
  return ft_parse_lens(&w->lens, text, n, &e) ? fail_e(w, &e) : 0;
}

static double meta_number(const char* t, size_t n, const char* key);
static long meta_key(const char* t, size_t n, const char* key);

int ftw_dmax_load(ftw* w, const char* text, size_t n) {
  ft_err e;
  return ft_parse_dmax_table(&w->dmax, text, n, &e) ? fail_e(w, &e) : 0;
}

int ftw_dmax_measure(ftw* w, const unsigned char* cal, size_t cal_n,
                     const char* meta, size_t meta_n, const char* taken,
                     size_t taken_n) {
  long px = meta_key(meta, meta_n, "px"), bin = meta_key(meta, meta_n, "bin");
  double ppi = meta_number(meta, meta_n, "ppi");
  ft_dmax_measure m;
  ft_err e;
  size_t i, line_bytes = (size_t)(px > 0 ? px : 0) * 6;
  static char text[4096];
  size_t len;
  if(px < 1 || bin < 1 || !(ppi > 0) || cal_n == 0 || cal_n % line_bytes)
    return fail(w, "dmax: the .txt's px, ppi and bin do not fit the .cal");
  if(taken_n == 0 || taken_n >= sizeof m.taken)
    return fail(w, "dmax: taken must be one word");
  for(i = 0; i < taken_n; i++)
    if(taken[i] <= ' ' || taken[i] == 0x7f)
      return fail(w, "dmax: taken must be one word");
  /* the .cal's bytes are little-endian u16, as the engine's other readers
   * take them (wasm is little-endian) */
  if(ft_measure_dmax((const uint16_t*)(const void*)cal,
                     (uint32_t)(cal_n / line_bytes), (uint32_t)px, ppi * bin,
                     &m, &e))
    return fail_e(w, &e);
  memcpy(m.taken, taken, taken_n);
  m.taken[taken_n] = 0;
  ft_put_dmax_measure(&w->dmax, &m);
  len = ft_format_dmax_table(&w->dmax, text, sizeof text);
  if(len >= sizeof text) return fail(w, "dmax: the table does not fit");
  out_reset(w);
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
  if(job_parse(w, text, n, &w->job)) return -1;
  stream_free(w); /* the box's job: not the stream's */
  w->has_job = 1;
  w->has_plan = 0;
  return 0;
}

int ftw_plan_load(ftw* w, const char* text, size_t n) {
  if(job_parse(w, text, n, &w->plan)) return -1;
  w->has_plan = 1;
  return 0;
}

/* the planned job, else the base; NULL without either */
static const ft_job* job_now(const ftw* w) {
  return w->has_plan ? &w->plan : w->has_job ? &w->job : NULL;
}

/* the "key=" line's value in the preview's metadata, a number; -1 if
 * none */
static double meta_number(const char* t, size_t n, const char* key) {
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

/* the "key=" line's value as a whole number (cut, as atol); -1 if none */
static long meta_key(const char* t, size_t n, const char* key) {
  return (long)meta_number(t, n, key);
}

static long preview_x(const char* t, size_t n) { return meta_key(t, n, "x"); }

/* the preview's axes for a preview text (as ftw_frame_box) */
static void preview_axes_of(const char* preview_txt, size_t n, ft_axes* ax) {
  long x = preview_x(preview_txt, n);
  ft_get_preview_axes(ft_find_preview("standard"),
                      x >= 0 ? x : FT_PREVIEW_FIRST_PIXEL, ax);
}

/* mm on the job text's grid (ft_format_job writes %.3f): an edit's frames
 * are what a reload of its text gives, so parts that touch still touch */
static double mm_grid(double mm) { return round(mm * 1000) / 1000; }

/* a box in the preview's pixels -> holder mm (as ftw_frame_box), its edges
 * on the text's grid */
static void box_to_mm(const ft_axes* ax, const double* box, ft_job_frame* f) {
  double along = mm_grid(ax->first_line_mm + box[0] * ax->mm_per_line);
  double across = mm_grid(ax->first_pixel_mm + box[1] * ax->mm_per_pixel);
  f->along_start_mm = along;
  f->across_start_mm = across;
  f->length_mm = mm_grid(along + box[2] * ax->mm_per_line) - along;
  f->width_mm = mm_grid(across + box[3] * ax->mm_per_pixel) - across;
}

/* an along position in the preview's pixels -> holder mm */
static double along_to_mm(const ft_axes* ax, double x) {
  return ax->first_line_mm + x * ax->mm_per_line;
}

/* the slot of frame in the job; -1 when it is not there */
static int find_frame(const ft_job* j, int frame) {
  int i;
  for(i = 0; i < (int)j->frame_count && (int)j->frames[i].index != frame; i++);
  return i < (int)j->frame_count ? i : -1;
}

/* the job's frames in strip order (along_start_mm, ties by number), so the
 * page lists them in strip order and a share job passes
 * ft_validate_job's "frames must follow the strip" */
static void sort_job(ft_job* j) {
  uint32_t i;
  for(i = 1; i < j->frame_count; i++) {
    ft_job_frame f = j->frames[i];
    uint32_t k = i;
    while(k > 0 && (j->frames[k - 1].along_start_mm > f.along_start_mm ||
                    (j->frames[k - 1].along_start_mm == f.along_start_mm &&
                     j->frames[k - 1].index > f.index))) {
      j->frames[k] = j->frames[k - 1];
      k--;
    }
    j->frames[k] = f;
  }
}

/* the two ranges share more than a touch */
static bool ranges_overlap(double a0, double a1, double b0, double b1) {
  double low = a0 > b0 ? a0 : b0;
  double high = a1 < b1 ? a1 : b1;
  return high - low > TOUCH_MM;
}

/* two frames share an area: they may touch along or across */
static bool frames_overlap(const ft_job_frame* a, const ft_job_frame* b) {
  return ranges_overlap(a->along_start_mm, a->along_start_mm + a->length_mm,
                        b->along_start_mm, b->along_start_mm + b->length_mm) &&
         ranges_overlap(a->across_start_mm, a->across_start_mm + a->width_mm,
                        b->across_start_mm, b->across_start_mm + b->width_mm);
}

/* the area two boxes share, mm2 */
static double overlap_area(const ft_job_frame* a, const ft_job_frame* b) {
  double along_low = a->along_start_mm > b->along_start_mm ? a->along_start_mm
                                                           : b->along_start_mm;
  double along_high =
    a->along_start_mm + a->length_mm < b->along_start_mm + b->length_mm
      ? a->along_start_mm + a->length_mm
      : b->along_start_mm + b->length_mm;
  double across_low = a->across_start_mm > b->across_start_mm
                        ? a->across_start_mm
                        : b->across_start_mm;
  double across_high =
    a->across_start_mm + a->width_mm < b->across_start_mm + b->width_mm
      ? a->across_start_mm + a->width_mm
      : b->across_start_mm + b->width_mm;
  if(along_high - along_low <= 0 || across_high - across_low <= 0) return 0;
  return (along_high - along_low) * (across_high - across_low);
}

/* the median of n values (the array is sorted in place) */
static double median_of(double* values, int n) {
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

/* the base job an op edits: the strip's own keys, the plan's fields gone
 * (a job loaded from a planned strip.job has share and a group per frame,
 * and a new frame with group 0 would fail check_share_groups), the frames
 * in strip order */
static void base_job(ftw* w, ft_job* j) {
  uint32_t index;
  *j = w->job;
  j->share_pixels = 0;
  for(index = 0; index < j->frame_count; index++) {
    j->frames[index].group = 0;
    j->frames[index].share_pixels = 0;
  }
  sort_job(j);
}

/* What a box got wrong. */
typedef enum frame_fit {
  /* the box fits */
  FIT_OK,
  /* under FRAME_MIN_ALONG_MM or FRAME_MIN_ACROSS_MM */
  FIT_TOO_SMALL,
  /* it shares an area with another frame */
  FIT_OVERLAP
} frame_fit;

/* Check one frame's box: big enough, clear of every other frame (the two
 * merge partners are skipped). Fills w->err and returns -1 when it does
 * not fit; number < 0 names it "the new frame". */
static int check_fit(ftw* w, const ft_job* j, int slot, int skip_a, int skip_b,
                     int number) {
  const ft_job_frame* f = &j->frames[slot];
  char where[32], message[140];
  frame_fit fit = FIT_OK;
  int i, other = -1;
  if(number > 0) {
    snprintf(where, sizeof where, "frame %d", number);
  } else {
    snprintf(where, sizeof where, "the new frame");
  }
  if(!(f->length_mm >= FRAME_MIN_ALONG_MM) ||
     !(f->width_mm >= FRAME_MIN_ACROSS_MM)) {
    fit = FIT_TOO_SMALL;
  }
  for(i = 0; fit == FIT_OK && i < (int)j->frame_count; i++) {
    if(i == slot || i == skip_a || i == skip_b) continue;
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
               where, f->length_mm, f->width_mm, FRAME_MIN_ALONG_MM,
               FRAME_MIN_ACROSS_MM);
      return fail(w, message);
    case FIT_OVERLAP:
      snprintf(message, sizeof message, "%s: it overlaps frame %d", where,
               (int)j->frames[other].index);
      return fail(w, message);
  }
  return 0;
}

/* the box, the type and the inclusion: what an edit can change */
static bool frame_is_same(const ft_job_frame* a, const ft_job_frame* b) {
  return a->type == b->type &&
         a->is_included == b->is_included &&
         a->along_start_mm == b->along_start_mm &&
         a->across_start_mm == b->across_start_mm &&
         a->length_mm == b->length_mm &&
         a->width_mm == b->width_mm;
}

/* the ppi and bin a frame the user made scans with: the nearest frame's
 * in strip order (the plan overwrites both); 2000 at bin 0 with no frames
 * yet, the planner's own target */
static void give_ppi(const ftw* w, ft_job_frame* f) {
  double at = f->along_start_mm + f->length_mm / 2, best = HUGE_VAL;
  int i, nearest = -1;
  for(i = 0; i < (int)w->job.frame_count; i++) {
    const ft_job_frame* other = &w->job.frames[i];
    double centre = other->along_start_mm + other->length_mm / 2;
    double distance = fabs(centre - at);
    if(distance < best) {
      best = distance;
      nearest = i;
    }
  }
  if(nearest >= 0) {
    f->ppi = w->job.frames[nearest].ppi;
    f->bin = w->job.frames[nearest].bin;
  } else {
    f->ppi = 2000;
    f->bin = 0;
  }
}

/* text as a JSON string (the job text has no '"' today; escaped anyway) */
static int out_json(ftw* w, const char* text) {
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

/* an op's out: {"n":[the numbers it made],<extra>"text":the job's text};
 * extra is "" or more keys, each with its comma */
static int edit_out(ftw* w, const int* numbers, int count, const char* extra) {
  size_t length = ft_format_job(&w->job, NULL, 0);
  char* text;
  int i, rc;
  if(length == FT_JOB_BAD) return fail(w, "the job is out of range");
  text = malloc(length + 1);
  if(!text) return fail(w, "out of memory");
  ft_format_job(&w->job, text, length + 1);
  out_reset(w);
  rc = outf(w, "{\"n\":[");
  for(i = 0; !rc && i < count; i++) {
    rc = outf(w, "%s%d", i ? "," : "", numbers[i]);
  }
  rc = rc ? rc : outf(w, "],%s\"text\":", extra);
  rc = rc ? rc : out_json(w, text);
  rc = rc ? rc : outf(w, "}");
  free(text);
  return rc ? -1 : 0;
}

static int op_out(ftw* w, const int* numbers, int count) {
  return edit_out(w, numbers, count, "");
}

/* job frame f as the page's frame object: its box in preview px (ax),
 * its planned px, ppi, group and done (plan p, NULL none) */
static int frame_json(ftw* w, const ft_job_frame* f, const ft_job* p,
                      const ft_axes* ax, int first) {
  const ft_job_frame* c = NULL;
  double px = 0, dof = 0;
  int g;
  for(g = 0; p && g < (int)p->frame_count; g++)
    if(p->frames[g].index == f->index) c = &p->frames[g];
  if(c && c->is_included && p->share_pixels > 0)
    px = ft_get_frame_share_pixels(p, c);
  if(px > 0)
    dof = ft_estimate_depth_of_field95(&w->lens, c->ppi * ft_get_frame_bin(c),
                                       ft_get_frame_bin(c));
  return outf(w,
              "%s{\"n\":%d,\"type\":\"%s\",\"low\":%s,"
              "\"x\":%.1f,\"y\":%.1f,\"w\":%.1f,\"h\":%.1f,"
              "\"px\":%g,\"ppi\":%g,\"group\":%d,\"done\":%s,"
              "\"dof\":%.0f}",
              first ? "" : ",", f->index,
              (unsigned)f->type < FT_FRAME_TYPE_COUNT ? TYPES[f->type] : "full",
              f->is_confidence_low ? "true" : "false",
              (f->along_start_mm - ax->first_line_mm) / ax->mm_per_line,
              (f->across_start_mm - ax->first_pixel_mm) / ax->mm_per_pixel,
              f->length_mm / ax->mm_per_line, f->width_mm / ax->mm_per_pixel,
              px, px > 0 ? c->ppi : 0, px > 0 ? c->group : 0,
              px > 0 && c->is_done ? "true" : "false", isfinite(dof) ? dof : 0);
}

int ftw_job_json(ftw* w, const char* preview_txt, size_t n) {
  const ft_job *j = &w->job, *p = w->has_plan ? &w->plan : NULL;
  const ft_preview* pm = ft_find_preview("standard");
  long x = preview_x(preview_txt, n);
  int i, g, rc, groups[FT_MAX_FRAMES], ng = 0;
  ft_axes ax;
  if(!w->has_job) return fail(w, "no strip.job");
  ft_get_preview_axes(pm, x >= 0 ? x : FT_PREVIEW_FIRST_PIXEL, &ax);
  for(i = 0; p && p->share_pixels > 0 && i < (int)p->frame_count; i++) {
    if(!p->frames[i].is_included) continue;
    for(g = 0; g < ng && groups[g] != p->frames[i].group; g++);
    if(g == ng) groups[ng++] = p->frames[i].group;
  }
  out_reset(w);
  rc = outf(w, "{\"film\":\"%s\",\"holder\":",
            j->film == FT_FILM_SLIDE ? "slide" : "neg");
  rc = rc ? rc : out_str(w, j->holder);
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
  if(!w->has_job) return fail(w, "no strip.job");
  for(i = 0;
      i < (int)w->job.frame_count && (int)w->job.frames[i].index != frame; i++);
  if(i == (int)w->job.frame_count) {
    snprintf(w->err, sizeof w->err, "frame %d is not in the job", frame);
    return -1;
  }
  ft_get_preview_axes(ft_find_preview("standard"),
                      x >= 0 ? x : FT_PREVIEW_FIRST_PIXEL, &ax);
  /* the base job: the plan's fields gone, the frames in strip order (the
   * slot moves with the sort, so it is looked up again) */
  base_job(w, &j);
  i = find_frame(&j, frame);
  j.frames[i].along_start_mm = ax.first_line_mm + box[0] * ax.mm_per_line;
  j.frames[i].across_start_mm = ax.first_pixel_mm + box[1] * ax.mm_per_pixel;
  j.frames[i].length_mm = box[2] * ax.mm_per_line;
  j.frames[i].width_mm = box[3] * ax.mm_per_pixel;
  /* the crop is the user's box: the frame is not the detector's any more,
   * and its old scan is stale */
  j.frames[i].is_done = false;
  /* the crop may move it past another frame: strip order again */
  sort_job(&j);
  if(ft_validate_job(&j, &w->lens, &e)) return fail_e(w, &e);
  w->job = j;
  /* a streamed frame: cut again */
  if(stream_recut(w, frame, &e)) return fail_e(w, &e);
  len = ft_format_job(&j, NULL, 0);
  out_reset(w);
  if(out_room(w, len)) return fail(w, "out of memory");
  ft_format_job(&j, (char*)w->out, len + 1);
  w->nout = len;
  return 0;
}

/* the job's frames and next_frame from a snapshot's text (undo, redo, a
 * reload): the [strip] section stays (the film, the holder, the pricing),
 * the plan's own fields are cleared (a plan re-adds them), numbers the
 * snapshot dropped lose their cuts. Their strip.print entries stay: an
 * undo or a redo brings the number back, its clicks with it. -> out:
 * {"n":[the numbers added or changed],"text":...} */
int ftw_frames_set(ftw* w, const char* text, size_t n) {
  static ft_job before, snapshot, j;
  static int changed[FT_MAX_FRAMES];
  ft_err e;
  int i, k, count = 0;
  if(!w->has_job) return fail(w, "no strip.job");
  if(refuse_open_preview(w)) return -1;
  if(ft_parse_job(&snapshot, text, n, &e)) return fail_e(w, &e);
  before = w->job;
  base_job(w, &j);
  j.frame_count = snapshot.frame_count;
  for(i = 0; i < (int)snapshot.frame_count; i++) {
    j.frames[i] = snapshot.frames[i];
    /* a planned snapshot's group and target are not the base job's */
    j.frames[i].group = 0;
    j.frames[i].share_pixels = 0;
  }
  if(snapshot.next_frame > j.next_frame) j.next_frame = snapshot.next_frame;
  sort_job(&j);
  if(ft_validate_job(&j, &w->lens, &e)) return fail_e(w, &e);
  w->job = j;
  w->has_plan = 0;
  for(i = 0; i < (int)j.frame_count; i++) {
    int at = find_frame(&before, (int)j.frames[i].index);
    if(at < 0 || !frame_is_same(&before.frames[at], &j.frames[i])) {
      changed[count++] = (int)j.frames[i].index;
    }
  }
  for(k = 0; k < (int)before.frame_count; k++) {
    if(find_frame(&j, (int)before.frames[k].index) < 0) {
      pv_drop(w, (int)before.frames[k].index);
    }
  }
  for(i = 0; i < count; i++) {
    if(recut_edited(w, changed[i], &e)) return fail_e(w, &e);
  }
  return op_out(w, changed, count);
}

/* a drawn frame: box in the preview's pixels (as ftw_frame_box) -> a USER
 * frame, included, numbered from next_frame. Refused: under the minimum,
 * overlapping another frame, outside the holder, 64 frames. -> out:
 * {"n":[the new number],"text":...} */
int ftw_frame_add(ftw* w, const double* box, const char* preview_txt,
                  size_t n) {
  static ft_job j;
  ft_job_frame added;
  ft_axes ax;
  ft_err e;
  int made;
  if(!w->has_job) return fail(w, "no strip.job");
  if(refuse_open_preview(w)) return -1;
  if(w->job.frame_count >= FT_MAX_FRAMES) {
    return fail(w, "no room for another frame (64 at most)");
  }
  preview_axes_of(preview_txt, n, &ax);
  memset(&added, 0, sizeof added);
  box_to_mm(&ax, box, &added);
  added.type = FT_FRAME_USER;
  added.is_included = true;
  added.tilt_degrees = 0;
  added.is_confidence_low = false;
  give_ppi(w, &added);
  made = (int)w->job.next_frame;
  added.index = (uint32_t)made;
  base_job(w, &j);
  j.frames[j.frame_count++] = added;
  sort_job(&j);
  if(check_fit(w, &j, find_frame(&j, made), -1, -1, -1)) return -1;
  if(ft_validate_job(&j, &w->lens, &e)) return fail_e(w, &e);
  j.next_frame++;
  w->job = j;
  w->has_plan = 0;
  if(recut_edited(w, made, &e)) return fail_e(w, &e);
  return op_out(w, &made, 1);
}

/* frame -> two USER frames at the preview's along position `at`: the
 * upper part keeps the number, the other takes next_frame; both keep the
 * across extent and touch at `at`. Refused: a part under 3 mm along, a
 * frame not in the job, 64 frames. -> out: {"n":[left,right],"text":...} */
int ftw_frame_split(ftw* w, int frame, double at, const char* preview_txt,
                    size_t n) {
  static ft_job j;
  ft_axes ax;
  ft_err e;
  double start_mm, at_mm, end_mm;
  int i, made, numbers[2];
  if(!w->has_job) return fail(w, "no strip.job");
  if(refuse_open_preview(w)) return -1;
  i = find_frame(&w->job, frame);
  if(i < 0) {
    char message[64];
    snprintf(message, sizeof message, "frame %d is not in the job", frame);
    return fail(w, message);
  }
  if(w->job.frame_count >= FT_MAX_FRAMES) {
    return fail(w, "no room for another frame (64 at most)");
  }
  preview_axes_of(preview_txt, n, &ax);
  /* the edges on the text's grid: the parts touch after a reload too */
  start_mm = mm_grid(w->job.frames[i].along_start_mm);
  at_mm = mm_grid(along_to_mm(&ax, at));
  end_mm =
    mm_grid(w->job.frames[i].along_start_mm + w->job.frames[i].length_mm);
  if(!(at_mm - start_mm >= FRAME_MIN_ALONG_MM) ||
     !(end_mm - at_mm >= FRAME_MIN_ALONG_MM)) {
    /* named by the job's number, as the page shows it */
    char message[96];
    snprintf(message, sizeof message,
             "frame %d: the split leaves a part under %.0f mm along", frame,
             FRAME_MIN_ALONG_MM);
    return fail(w, message);
  }
  base_job(w, &j);
  /* the base job sorts its frames: the slot is taken again */
  i = find_frame(&j, frame);
  made = (int)j.next_frame;
  {
    /* the right part: the source's fields, its along range the rest */
    ft_job_frame right = j.frames[i];
    right.index = (uint32_t)made;
    right.along_start_mm = at_mm;
    right.length_mm = end_mm - at_mm;
    right.type = FT_FRAME_USER;
    right.is_confidence_low = false;
    right.is_included = true;
    right.is_done = false;
    j.frames[i].along_start_mm = start_mm;
    j.frames[i].length_mm = at_mm - start_mm;
    j.frames[i].type = FT_FRAME_USER;
    j.frames[i].is_confidence_low = false;
    j.frames[i].is_included = true;
    j.frames[i].is_done = false;
    j.frames[j.frame_count++] = right;
  }
  sort_job(&j);
  if(check_fit(w, &j, find_frame(&j, frame), -1, -1, frame)) return -1;
  if(check_fit(w, &j, find_frame(&j, made), -1, -1, made)) return -1;
  if(ft_validate_job(&j, &w->lens, &e)) return fail_e(w, &e);
  j.next_frame++;
  w->job = j;
  w->has_plan = 0;
  if(recut_edited(w, frame, &e) || recut_edited(w, made, &e)) {
    return fail_e(w, &e);
  }
  numbers[0] = frame;
  numbers[1] = made;
  return op_out(w, numbers, 2);
}

/* frame + the next frame in strip order -> one USER frame: their union
 * (the gap between them included, whatever its size, no question asked),
 * the lower of the two numbers, the other retired. Refused: no next frame,
 * the union overlapping a third frame. -> out:
 * {"n":[the kept number],"text":...} */
int ftw_frame_merge(ftw* w, int frame, const char* preview_txt, size_t n) {
  static ft_job j;
  ft_err e;
  int i, next, made, retired, k;
  /* the boxes are in mm already: the union needs no preview geometry */
  (void)preview_txt;
  (void)n;
  if(!w->has_job) return fail(w, "no strip.job");
  if(refuse_open_preview(w)) return -1;
  i = find_frame(&w->job, frame);
  if(i < 0) {
    char message[64];
    snprintf(message, sizeof message, "frame %d is not in the job", frame);
    return fail(w, message);
  }
  base_job(w, &j);
  /* the base job sorts its frames: i and its next are taken again (the
   * job's own order need not be the strip's) */
  i = find_frame(&j, frame);
  next = i + 1;
  if(next >= (int)j.frame_count) {
    char message[96];
    snprintf(message, sizeof message,
             "frame %d is the last frame in strip order: nothing to merge it "
             "with",
             frame);
    return fail(w, message);
  }
  made = (int)j.frames[i].index < (int)j.frames[next].index
           ? (int)j.frames[i].index
           : (int)j.frames[next].index;
  retired = made == (int)j.frames[i].index ? (int)j.frames[next].index
                                           : (int)j.frames[i].index;
  {
    /* the union: the selected frame's fields (ppi, bin, tilt, focus), the
     * box around both */
    ft_job_frame unioned = j.frames[i];
    const ft_job_frame* other = &j.frames[next];
    double start = j.frames[i].along_start_mm;
    double end = start + j.frames[i].length_mm;
    double across = j.frames[i].across_start_mm;
    double across_end = across + j.frames[i].width_mm;
    if(other->along_start_mm < start) start = other->along_start_mm;
    if(other->along_start_mm + other->length_mm > end) {
      end = other->along_start_mm + other->length_mm;
    }
    if(other->across_start_mm < across) across = other->across_start_mm;
    if(other->across_start_mm + other->width_mm > across_end) {
      across_end = other->across_start_mm + other->width_mm;
    }
    /* the edges on the text's grid */
    start = mm_grid(start);
    end = mm_grid(end);
    across = mm_grid(across);
    across_end = mm_grid(across_end);
    unioned.index = (uint32_t)made;
    unioned.along_start_mm = start;
    unioned.length_mm = end - start;
    unioned.across_start_mm = across;
    unioned.width_mm = across_end - across;
    unioned.type = FT_FRAME_USER;
    unioned.is_confidence_low = false;
    unioned.is_included = true;
    unioned.is_done = false;
    /* both slots go, the union takes the array's end */
    for(k = next; k + 1 < (int)j.frame_count; k++) {
      j.frames[k] = j.frames[k + 1];
    }
    j.frame_count--;
    for(k = i; k + 1 < (int)j.frame_count; k++) j.frames[k] = j.frames[k + 1];
    j.frame_count--;
    j.frames[j.frame_count++] = unioned;
  }
  sort_job(&j);
  if(check_fit(w, &j, find_frame(&j, made), -1, -1, made)) return -1;
  if(ft_validate_job(&j, &w->lens, &e)) return fail_e(w, &e);
  w->job = j;
  w->has_plan = 0;
  if(recut_edited(w, made, &e)) return fail_e(w, &e);
  pv_drop(w, retired);
  return op_out(w, &made, 1);
}

/* a re-detect: w->job is the new detection (a fresh preview); old_text is
 * the strip.job before it. The user's frames are kept with their numbers,
 * moved by the median shift of the detected frames that matched old ones
 * (more than half the new frame's area); a detected frame over a user frame
 * is dropped; the rest number from next_frame. -> out: {"n":[the user
 * frames],"shift":[along, across] or null,"text":...} */
int ftw_frames_redetect(ftw* w, const char* old_text, size_t n,
                        const char* preview_txt, size_t m) {
  static ft_job old, j;
  static ft_job_frame detected[FT_MAX_FRAMES], user[FT_MAX_FRAMES];
  static ft_job_frame installed[FT_MAX_FRAMES];
  static double along_shift[FT_MAX_FRAMES], across_shift[FT_MAX_FRAMES];
  static int numbers[FT_MAX_FRAMES];
  ft_err e;
  const ft_holder* h;
  int i, k, detected_count = 0, user_count = 0, installed_count = 0;
  int shifts = 0, next_number, has_shift = 0;
  double median_along = 0, median_across = 0;
  char shift[80];
  /* the boxes come in mm from both jobs */
  (void)preview_txt;
  (void)m;
  if(!w->has_job) return fail(w, "no strip.job");
  if(refuse_open_preview(w)) return -1;
  if(ft_parse_job(&old, old_text, n, &e)) return fail_e(w, &e);
  h = ft_find_holder(w->job.holder);
  if(!h) return fail(w, "unknown holder");
  for(i = 0; i < (int)old.frame_count; i++) {
    if(old.frames[i].type == FT_FRAME_USER) {
      user[user_count++] = old.frames[i];
    } else {
      detected[detected_count++] = old.frames[i];
    }
  }
  next_number = (int)old.next_frame > (int)w->job.next_frame
                  ? (int)old.next_frame
                  : (int)w->job.next_frame;
  /* the new detection: match, or a fresh number */
  for(i = 0; i < (int)w->job.frame_count; i++) {
    ft_job_frame f = w->job.frames[i];
    double best = 0;
    int at = -1;
    for(k = 0; k < detected_count; k++) {
      double area;
      /* taken */
      if((int)detected[k].index == 0) continue;
      area = overlap_area(&f, &detected[k]);
      if(area > best) {
        best = area;
        at = k;
      }
    }
    if(at >= 0 && best > 0.5 * f.length_mm * f.width_mm) {
      f.index = detected[at].index;
      along_shift[shifts] = f.along_start_mm - detected[at].along_start_mm;
      across_shift[shifts] = f.across_start_mm - detected[at].across_start_mm;
      shifts++;
      /* matched: never matched again */
      detected[at].index = 0;
    } else {
      f.index = (uint32_t)next_number++;
    }
    installed[installed_count++] = f;
  }
  if(shifts > 0) {
    median_along = median_of(along_shift, shifts);
    median_across = median_of(across_shift, shifts);
    has_shift = 1;
  }
  /* the user's frames: moved with the film, inside the holder */
  for(i = 0; i < user_count; i++) {
    ft_job_frame f = user[i];
    if(has_shift) {
      f.along_start_mm += median_along;
      f.across_start_mm += median_across;
      if(f.along_start_mm < 0) f.along_start_mm = 0;
      if(f.across_start_mm < 0) f.across_start_mm = 0;
      if(f.along_start_mm + f.length_mm > h->scan_length_mm) {
        f.along_start_mm = h->scan_length_mm - f.length_mm;
      }
      if(f.across_start_mm + f.width_mm > h->scan_width_mm) {
        f.across_start_mm = h->scan_width_mm - f.width_mm;
      }
    }
    f.group = 0;
    f.share_pixels = 0;
    numbers[i] = (int)f.index;
    user[i] = f;
  }
  /* a detected frame over a user frame (after the shift) is dropped */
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
  if(installed_count + user_count > FT_MAX_FRAMES) {
    return fail(w, "re-detect: more than 64 frames");
  }
  for(i = 0; i < user_count; i++) installed[installed_count++] = user[i];
  /* the [strip] section (film, holder, the pricing), the plan's fields gone */
  base_job(w, &j);
  j.frame_count = (uint32_t)installed_count;
  for(i = 0; i < installed_count; i++) {
    j.frames[i] = installed[i];
    /* the plan's fields are not the base job's (the copy above is the
     * detection's, which a loaded strip.job may have grouped) */
    j.frames[i].group = 0;
    j.frames[i].share_pixels = 0;
  }
  j.next_frame = (uint32_t)next_number;
  sort_job(&j);
  /* the clamp to the holder may lay a user frame over another */
  for(i = 0; i < user_count; i++) {
    if(check_fit(w, &j, find_frame(&j, numbers[i]), -1, -1, numbers[i])) {
      return -1;
    }
  }
  if(ft_validate_job(&j, &w->lens, &e)) return fail_e(w, &e);
  w->job = j;
  w->has_plan = 0;
  /* the cuts: the fresh detection's numbers are gone, every frame is cut
   * again from the rows (a re-detect is rare) */
  for(k = w->npv - 1; k >= 0; k--) {
    if(find_frame(&j, (int)w->pv[k].frame) < 0) pv_drop(w, (int)w->pv[k].frame);
  }
  for(i = 0; i < installed_count; i++) {
    if(recut_edited(w, (int)j.frames[i].index, &e)) return fail_e(w, &e);
  }
  if(has_shift) {
    snprintf(shift, sizeof shift, "\"shift\":[%.4f,%.4f],", median_along,
             median_across);
  } else {
    snprintf(shift, sizeof shift, "\"shift\":null,");
  }
  return edit_out(w, numbers, user_count, shift);
}

int ftw_plan(ftw* w, const double* px, const int* peek, int n) {
  static ft_job j;
  const ft_holder* h;
  ft_err e;
  int ng, i;
  if(!w->has_job) return fail(w, "no strip.job");
  if(n != (int)w->job.frame_count)
    return fail(w, "plan: one size per frame of the job");
  j = w->job;
  /* each frame's peek: runs split on it (ft_plan_share_sizes) */
  for(i = 0; i < n; i++) j.frames[i].is_peek = peek && peek[i] != 0;
  h = ft_find_holder(j.holder);
  if(!h) return fail(w, "plan: unknown holder");
  ng = ft_plan_share_sizes(&j, px, j.half_frames_at_full_frame_ppi, &w->lens,
                           h->scan_length_mm, &e);
  if(ng < 0 || ft_validate_job(&j, &w->lens, &e)) return fail_e(w, &e);
  w->plan = j;
  w->has_plan = 1;
  return ng;
}

int ftw_job_text(ftw* w) {
  const ft_job* j = job_now(w);
  size_t n;
  if(!j) return fail(w, "no strip.job");
  n = ft_format_job(j, NULL, 0);
  out_reset(w);
  if(out_room(w, n)) return fail(w, "out of memory");
  ft_format_job(j, (char*)w->out, n + 1);
  w->nout = n;
  return 0;
}

/* ------------------------------------------------------------ print */

int ftw_print_load(ftw* w, const char* text, size_t n) {
  static ft_print_file pf;
  ft_err e;
  if(ft_parse_print_file(text, n, &pf, &e)) return fail_e(w, &e);
  w->pf = pf;
  w->has_print = 1;
  w->st_bal_em = NULL;
  pv_unmeasure(w);
  return 0;
}

int ftw_print_new(ftw* w, const char* emulsion) {
  if(!ft_find_emulsion(emulsion)) return fail(w, "not an emulsion");
  ft_init_print_file(&w->pf, emulsion);
  w->has_print = 1;
  w->st_bal_em = NULL;
  pv_unmeasure(w);
  return 0;
}

int ftw_print_emulsion(ftw* w, const char* emulsion) {
  static ft_print_file pf;
  const ft_emulsion* em = ft_find_emulsion(emulsion);
  ft_err e;
  int i, dropped = 0;
  if(!w->has_print) return fail(w, "no strip.print");
  if(!em) return fail(w, "not an emulsion");
  ft_init_print_file(&pf, em->id);
  for(i = 0; i < (int)w->pf.frame_count; i++) {
    if(ft_check_print_clicks(em, w->pf.frames[i].clicks, &e) ||
       ft_set_print_clicks(&pf, w->pf.frames[i].index, w->pf.frames[i].clicks,
                           &e))
      dropped++;
    /* the turn and the name stay whatever the clicks do */
    ft_set_print_rotation(&pf, w->pf.frames[i].index,
                          w->pf.frames[i].rotation_degrees, &e);
    ft_set_print_name(&pf, w->pf.frames[i].index, w->pf.frames[i].name, &e);
  }
  /* the paper stays when it prints the new emulsion too */
  if(w->pf.paper[0]) ft_set_print_paper(&pf, w->pf.paper, &e);
  w->pf = pf;
  w->st_bal_em = NULL;
  pv_unmeasure(w);
  out_reset(w);
  return outf(w, "%s", em->id) ? -1 : dropped;
}

int ftw_print_paper(ftw* w, const char* paper) {
  ft_err e;
  if(!w->has_print) return fail(w, "no strip.print");
  if(ft_set_print_paper(&w->pf, paper, &e)) return fail_e(w, &e);
  /* the balance does not depend on the paper; the prints do */
  pv_unmeasure(w);
  out_reset(w);
  return outf(w, "%s", w->pf.paper) ? -1 : 0;
}

int ftw_print_film(ftw* w) {
  int rc;
  if(!w->has_print) return fail(w, "no strip.print");
  out_reset(w);
  rc = outf(w, "{\"emulsion\":");
  rc = rc ? rc : out_str(w, w->pf.emulsion);
  rc = rc ? rc : outf(w, ",\"paper\":");
  rc = rc ? rc : out_str(w, w->pf.paper);
  return rc ? rc : outf(w, "}");
}

int ftw_print_get(ftw* w, int frame, int* cmyd) {
  ft_cmyd k;
  if(!w->has_print) return fail(w, "no strip.print");
  k = ft_get_print_clicks(&w->pf, frame);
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
  if(ft_check_print_clicks(ft_find_emulsion(w->pf.emulsion), k, &e) ||
     ft_set_print_clicks(&w->pf, frame, k, &e))
    return fail_e(w, &e);
  return 0;
}

int ftw_print_rotate(ftw* w, int frame, int deg) {
  ft_err e;
  if(!w->has_print) return fail(w, "no strip.print");
  if(ft_set_print_rotation(&w->pf, frame, deg, &e)) return fail_e(w, &e);
  return 0;
}

int ftw_print_set_name(ftw* w, int frame, const char* name) {
  ft_err e;
  if(!w->has_print) return fail(w, "no strip.print");
  if(ft_set_print_name(&w->pf, frame, name, &e)) return fail_e(w, &e);
  return 0;
}

int ftw_print_rotation(ftw* w, int frame) {
  if(!w->has_print) return fail(w, "no strip.print");
  return ft_get_print_rotation(&w->pf, frame);
}

int ftw_print_text(ftw* w) {
  size_t n;
  if(!w->has_print) return fail(w, "no strip.print");
  n = ft_format_print_file(&w->pf, NULL, 0);
  out_reset(w);
  if(out_room(w, n)) return fail(w, "out of memory");
  ft_format_print_file(&w->pf, (char*)w->out, n + 1);
  w->nout = n;
  return 0;
}

int ftw_print_state(ftw* w) {
  int index, rc;
  if(!w->has_print) return fail(w, "no strip.print");
  out_reset(w);
  rc = outf(w, "[");
  for(index = 0; rc == 0 && index < (int)w->pf.frame_count; index++) {
    const ft_print_file_frame* frame = &w->pf.frames[index];
    rc = outf(w, "%s{\"n\":%d,\"cmyd\":[%d,%d,%d,%d],\"rot\":%d,\"name\":",
              index ? "," : "", (int)frame->index, (int)frame->clicks.cyan,
              (int)frame->clicks.magenta, (int)frame->clicks.yellow,
              (int)frame->clicks.density, (int)frame->rotation_degrees);
    rc = rc ? rc : out_str(w, frame->name);
    rc = rc ? rc : outf(w, "}");
  }
  rc = rc ? rc : outf(w, "]");
  return rc ? -1 : (int)w->pf.frame_count;
}

/* ------------------------------------------------------------ prints */

/* strip.print's emulsion on its paper: the one place a print's science
 * is chosen */
static const ft_emulsion* emulsion(ftw* w) {
  const ft_emulsion* em;
  const ft_paper* paper = NULL;
  ft_err e;
  if(!w->has_print) {
    fail(w, "no strip.print");
    return NULL;
  }
  em = ft_find_emulsion(w->pf.emulsion);
  if(!em) {
    fail(w, "not an emulsion");
    return NULL;
  }
  if(w->pf.paper[0] && !(paper = ft_find_paper(w->pf.paper))) {
    fail(w, "not a paper");
    return NULL;
  }
  if(ft_get_paper_emulsion(em, paper, &w->print_em, &w->print_finish, &e)) {
    fail_e(w, &e);
    return NULL;
  }
  return &w->print_em;
}

/* src (transmittance) printed with em's recipe for roll/fr and clicks k,
 * turned rot degrees, sRGB 8-bit -> out: RGBA rows; *pw x *ph */
static int rgba_out(ftw* w, const ft_emulsion* em, const ft_print_roll* roll,
                    const ft_print_frame* fr, ft_cmyd k, const ft_image* src,
                    int rot, int* pw, int* ph) {
  static ft_print_render pr;
  /* the screen's output colour: the same for every print, compiled once */
  static ft_output out;
  static int has_out;
  ft_print_auto a;
  ft_recipe r;
  ft_err e;
  float* px = NULL;
  size_t npx, i;
  int y, rw, rh;
  if(!has_out) {
    if(ft_compile_output(FT_SPACE_SRGB, FT_GAMUT_SOFT, &out, &e))
      return fail_e(w, &e);
    has_out = 1;
  }
  if(ft_make_print_recipe(em, roll, fr, k, &r, &a, NULL, &e) ||
     ft_compile_print(em, &r, &pr, &e))
    return fail_e(w, &e);
  npx = (size_t)src->width * src->height;
  px = malloc(npx * 3 * sizeof *px);
  out_reset(w);
  if(!px || out_room(w, npx * 4)) {
    free(px);
    return fail(w, "out of memory");
  }
  ft_apply_print(&pr, src->pixels, px, npx);
  rw = src->width;
  rh = src->height;
  if(rot) { /* the print's turn */
    ft_image ia, ib;
    ft_init_image(&ia);
    ft_init_image(&ib);
    ia.width = rw;
    ia.height = rh;
    ia.pixels = px;
    if(ft_rotate_image(&ia, rot, &ib, &e)) {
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
    unsigned char* o = w->out + (size_t)y * rw * 4;
    ft_apply_output(&out, row, row, (size_t)rw);
    /* RGB at the row's end, then spread to RGBA in place */
    ft_quantise_output8(row, o + (size_t)rw, (size_t)rw, (size_t)y * rw);
    for(i = 0; i < (size_t)rw; i++) {
      const unsigned char* s = o + (size_t)rw + i * 3;
      unsigned char t0 = s[0], t1 = s[1], t2 = s[2];
      o[i * 4] = t0;
      o[i * 4 + 1] = t1;
      o[i * 4 + 2] = t2;
      o[i * 4 + 3] = 255;
    }
  }
  free(px);
  w->nout = npx * 4;
  *pw = rw;
  *ph = rh;
  return 0;
}

/* src resized so its long side is at most long_edge (never up) -> dst */
static int fit(ftw* w, const ft_image* src, int long_edge, ft_image* dst) {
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

/* ------------------------------------------------------------ preview */

/* job frame f's box cut from the preview t (nl lines x px, RGB-aligned;
 * ax its axes) into p, x along, as a share frame is cut, with its stats
 * proxy; to be measured. 1 cut, 0 off the preview, -1 with e filled */
static int cut_pframe(const float* t, int nl, int px, const ft_axes* ax,
                      const ft_job_frame* f, pframe* p, ft_err* e) {
  ft_develop_options co;
  long l0 = (long)((f->along_start_mm - ax->first_line_mm) / ax->mm_per_line +
                   0.5),
       l1 = (long)((f->along_start_mm + f->length_mm - ax->first_line_mm) /
                     ax->mm_per_line +
                   0.5),
       c0 =
         (long)((f->across_start_mm - ax->first_pixel_mm) / ax->mm_per_pixel +
                0.5),
       c1 = (long)((f->across_start_mm + f->width_mm - ax->first_pixel_mm) /
                     ax->mm_per_pixel +
                   0.5);
  if(l0 < 0) l0 = 0;
  if(c0 < 0) c0 = 0;
  if(l1 > nl) l1 = nl;
  if(c1 > px) c1 = px;
  if(l1 - l0 < 8 || c1 - c0 < 8) return 0; /* off the preview: no frame */
  memset(&co, 0, sizeof co);
  co.crop_x = (int)c0;
  co.crop_y = (int)l0;
  co.crop_width = (int)(c1 - c0);
  co.crop_height = (int)(l1 - l0);
  ft_init_image(&p->im);
  ft_init_image(&p->clean);
  ft_init_image(&p->proxy);
  if(ft_crop_and_orient(t, nl, px, &co, &p->im, e) ||
     ft_make_share_proxy(&p->im, &p->proxy, e)) {
    ft_free_image(&p->im);
    ft_free_image(&p->proxy);
    return -1;
  }
  p->frame = f->index;
  p->measured = 0;
  return 1;
}

/* a frame's own balance for em -> roll, pf: measured over its stats
 * proxy alone, on the job's film base, else the base estimated from the
 * proxy. 0, or -1 said */
static int frame_measure(ftw* w, const ft_emulsion* em, const ft_image* proxy,
                         ft_print_roll* roll, ft_print_frame* pf) {
  const ft_job* j = &w->job;
  const ft_image* one[1];
  float base[3];
  ft_err e;
  if((j->film == FT_FILM_SLIDE) != (em->mode == FT_RENDER_SLIDE))
    return fail(w, j->film == FT_FILM_SLIDE
                     ? "the strip is slide film; the emulsion prints "
                       "negatives"
                     : "the strip is negative film; the emulsion prints "
                       "slides");
  one[0] = proxy;
  if(ft_choose_share_base(j->film_base_density, j->has_film_base, one, 1,
                          em->mode, base, NULL, &e) ||
     ft_measure_share_balance(em, base, proxy, roll, pf, &e))
    return fail_e(w, &e);
  return 0;
}

/* preview frame i's own balance (from its preview crop's stats proxy),
 * locked until its box or the emulsion changes; its JPEG takes it too */
static int preview_measure(ftw* w, const ft_emulsion* em, int i) {
  pframe* p = &w->pv[i];
  if(p->measured) return 0;
  if(frame_measure(w, em, &p->proxy, &p->roll, &p->pf)) return -1;
  p->measured = 1;
  return 0;
}

/* a preview frame printed with strip.print's clicks and turn, from its
 * cleaned copy when it has one */
int ftw_preview_print(ftw* w, int frame, int long_edge, int* pw, int* ph) {
  const ft_emulsion* em;
  ft_image d;
  int i, rc;
  for(i = 0; i < w->npv && w->pv[i].frame != frame; i++);
  if(i == w->npv) return fail(w, "no such frame in the preview");
  if(long_edge < 16) return fail(w, "display: too small");
  if(!(em = emulsion(w)) ||
     preview_measure(w, em, i) ||
     fit(w, w->pv[i].clean.pixels ? &w->pv[i].clean : &w->pv[i].im, long_edge,
         &d))
    return -1;
  rc = rgba_out(w, em, &w->pv[i].roll, &w->pv[i].pf,
                ft_get_print_clicks(&w->pf, frame), &d,
                ft_get_print_rotation(&w->pf, frame), pw, ph);
  ft_free_image(&d);
  return rc;
}

int ftw_preview_px(void) { return FT_PREVIEW_PIXEL_COUNT; }

/* preview frame `frame`'s slot, else -1 (said) */
static int pv_find(ftw* w, int frame) {
  int i;
  for(i = 0; i < w->npv && w->pv[i].frame != frame; i++);
  if(i == w->npv) return fail(w, "no such frame in the preview");
  return i;
}

int ftw_preview_frame(ftw* w, int frame) {
  int i = pv_find(w, frame);
  const ft_image* im;
  size_t k, n;
  if(i < 0) return -1;
  im = &w->pv[i].im;
  n = (size_t)im->width * im->height * 3;
  out_reset(w);
  if(out_room(w, 2 * n)) return fail(w, "out of memory");
  for(k = 0; k < n; k++)
    ft_write_little_endian16(w->out + 2 * k,
                             ft_quantise_dng_sample(im->pixels[k]));
  w->nout = 2 * n;
  snprintf(w->text, sizeof w->text, "columns=%u\nrows=%u\n",
           (unsigned)im->width, (unsigned)im->height);
  return 0;
}

int ftw_preview_dust(ftw* w, int frame, const unsigned char* rows, size_t n) {
  int i = pv_find(w, frame);
  pframe* p;
  size_t k, count;
  if(i < 0) return -1;
  p = &w->pv[i];
  ft_free_image(&p->clean);
  if(!rows) return 0;
  count = (size_t)p->im.width * p->im.height * 3;
  if(n != 2 * count) return fail(w, "dust: not the frame's rows");
  p->clean = p->im;
  p->clean.pixels = malloc(count * sizeof *p->clean.pixels);
  if(!p->clean.pixels) return fail(w, "out of memory");
  for(k = 0; k < count; k++) {
    uint16_t v = ft_read_little_endian16(rows + 2 * k);
    float own = p->im.pixels[k];
    /* untouched: the frame's own value, not its 16-bit copy */
    p->clean.pixels[k] =
      v == ft_quantise_dng_sample(own) ? own : (float)v / DNG_SAMPLE_SCALE;
  }
  return 0;
}

int ftw_preview_dusted(ftw* w, int frame) {
  int i = pv_find(w, frame);
  if(i < 0) return -1;
  return w->pv[i].clean.pixels ? 1 : 0;
}

/* ------------------------------------------------------------ flat field */

/* px, x and bin from a scan's .txt ("key=" lines; -1 where none) */
static void flat_meta(wflat* f, const char* meta, size_t meta_n) {
  f->px = meta_key(meta, meta_n, "px");
  f->x = meta_key(meta, meta_n, "x");
  f->bin = meta_key(meta, meta_n, "bin");
}

static void flat_free(wflat* f) {
  free(f->dark);
  free(f->white);
  f->dark = f->white = NULL;
}

/* f (px, x and bin set) from the .cal's lines: the dark and white lines
 * by their level, and the Faul Pixs of faul (NULL: none; none either
 * without a first pixel, x < 0). 0, or -1 said (f freed) */
static int flat_begin(ftw* w, wflat* f, const unsigned short* cal, size_t lines,
                      const char* faul, size_t faul_n) {
  ft_err e;
  f->fcount[0] = f->fcount[1] = f->fcount[2] = 0;
  f->dark = malloc((size_t)f->px * 3 * sizeof *f->dark);
  f->white = malloc((size_t)f->px * 3 * sizeof *f->white);
  if(!f->dark || !f->white) {
    flat_free(f);
    return fail(w, "out of memory");
  }
  if(ft_split_calibration(cal, (uint32_t)lines, (uint32_t)f->px, f->dark,
                          f->white, &e)) {
    flat_free(f);
    return fail_e(w, &e);
  }
  if(faul && f->x >= 0)
    ft_parse_faulty_pixels(faul, faul_n, f->faul, f->fcount);
  return 0;
}

/* raw lines (px x 3 samples each) -> t: (raw - dark) / (white - dark),
 * clamped, then the Faul Pixs repaired. 0, or -1: out of memory */
static int flat_lines(wflat* f, const unsigned short* raw, size_t lines,
                      float* t) {
  ft_apply_flat_field(raw, (uint32_t)lines, (uint32_t)f->px, f->dark, f->white,
                      t);
  if(!lines || !(f->fcount[0] + f->fcount[1] + f->fcount[2])) return 0;
  return ft_repair_faulty_pixels(t, (uint32_t)lines, (uint32_t)f->px, f->faul,
                                 f->fcount, (int32_t)f->x, (uint32_t)f->bin)
           ? -1
           : 0;
}

/* ------------------------------------------------------------ live bar */

int ftw_live_begin(ftw* w, const unsigned short* cal, size_t cal_n, int px) {
  /* a line's bytes: px x 3 samples of 2 */
  size_t row = px > 0 ? (size_t)px * 6 : 0;
  flat_free(&w->live);
  if(!cal || !row || cal_n % row || !(cal_n / row))
    return fail(w, "live: no calibration of whole lines");
  w->live.px = px;
  return flat_begin(w, &w->live, cal, cal_n / row, NULL, 0);
}

int ftw_live_rows(ftw* w, const unsigned short* raw, size_t n, int px) {
  size_t i, lines = px > 0 ? n / ((size_t)px * 3) : 0;
  unsigned char* o;
  float* t;
  if(px <= 0 || n % ((size_t)px * 3) || !lines) {
    snprintf(w->err, sizeof w->err, "live: not whole lines of %d px", px);
    return -1;
  }
  if(!w->live.dark || w->live.px != px)
    return fail(w, "live: no calibration for these lines");
  t = malloc(n * sizeof *t);
  out_reset(w);
  if(!t || out_room(w, lines * (size_t)px * 4)) {
    free(t);
    return fail(w, "out of memory");
  }
  /* the film as scanned */
  flat_lines(&w->live, raw, lines, t);
  o = w->out;
  for(i = 0; i < n; i++) {
    *o++ = (unsigned char)(pow(t[i], 1 / 2.2) * 255 + 0.5);
    if(i % 3 == 2) *o++ = 255;
  }
  free(t);
  w->nout = lines * (size_t)px * 4;
  return (int)lines;
}

/* ------------------------------------------------------------ strip proxy */

/* st_bal_n when the balance was measured over the strip's proxy */
#define PROXY_KEPT (-1L)

static void proxy_free(wproxy* p) {
  ft_free_image(&p->image);
  free(p->samples);
  p->samples = NULL;
  p->ppi = 0;
}

/* p: the stats proxy of every row the stream has (st_n >= 1), each
 * sample quantised as the DNG stores it and read back as ft_parse_dng
 * reads it. 0, or -1 said (p freed) */
static int proxy_make(ftw* w, wproxy* p) {
  ft_image strip;
  ft_err e;
  size_t count, i;
  double ppi;
  ft_init_image(&strip);
  strip.width = (uint32_t)w->st_px;
  strip.height = (uint32_t)w->st_n;
  strip.pixels = w->st_t;
  memset(p, 0, sizeof *p);
  ft_init_image(&p->image);
  if(ft_make_share_proxy(&strip, &p->image, &e)) return fail_e(w, &e);
  count = (size_t)p->image.width * p->image.height * 3;
  p->samples = malloc(count * sizeof *p->samples);
  if(!p->samples) {
    proxy_free(p);
    return fail(w, "out of memory");
  }
  for(i = 0; i < count; i++) {
    p->samples[i] = ft_quantise_dng_sample(p->image.pixels[i]);
    p->image.pixels[i] = (float)p->samples[i] / DNG_SAMPLE_SCALE;
  }
  /* the preview's lines per inch (525), scaled as the proxy's rows were */
  ppi = MM_PER_INCH / w->st_ax.mm_per_line * p->image.height / (double)w->st_n;
  p->ppi = ppi < 1 ? 1 : (uint32_t)lround(ppi);
  p->image.ppi = p->ppi;
  return 0;
}

/* the strip's proxy made from every row the stream has and kept, in
 * place of any before. 0, or -1 said (the one before kept) */
static int proxy_keep(ftw* w) {
  wproxy made;
  if(proxy_make(w, &made)) return -1;
  proxy_free(&w->proxy);
  w->proxy = made;
  /* the balance to be measured again, over this one */
  w->st_bal_em = NULL;
  return 0;
}

/* the strip's proxy there for a use: kept already, or made now from the
 * rows of a preview that stopped before its end; else -1 with why */
static int proxy_need(ftw* w, const char* why) {
  if(w->proxy.image.pixels) return 0;
  if(w->st_on && w->st_n >= 1) return proxy_keep(w);
  return fail(w, why);
}

/* the whole strip's own balance: the region is every row of the
 * preview (all its frames and what lies between, not one frame's crop),
 * as the strip's proxy holds it; while the preview still comes and there
 * is no proxy, a proxy of the rows in hand, made the same way and not
 * kept. The base the job's (the stream's first frame's), else estimated
 * from the proxy */
static int strip_measure(ftw* w, const ft_emulsion* em) {
  const ft_job* j = &w->job;
  const ft_image* one[1];
  wproxy rows;
  const wproxy* source = &w->proxy;
  long over = w->proxy.image.pixels ? PROXY_KEPT : w->st_n;
  float base[3];
  ft_err e;
  int rc;
  if(w->st_bal_n == over &&
     w->st_bal_em == em &&
     w->st_bal_base == j->has_film_base)
    return 0;
  if((j->film == FT_FILM_SLIDE) != (em->mode == FT_RENDER_SLIDE))
    return fail(w, j->film == FT_FILM_SLIDE
                     ? "the strip is slide film; the emulsion prints "
                       "negatives"
                     : "the strip is negative film; the emulsion prints "
                       "slides");
  if(over != PROXY_KEPT) {
    if(proxy_make(w, &rows)) return -1;
    source = &rows;
  }
  one[0] = &source->image;
  rc = ft_choose_share_base(j->film_base_density, j->has_film_base, one, 1,
                            em->mode, base, NULL, &e) ||
       ft_measure_share_balance(em, base, &source->image, &w->st_roll,
                                &w->st_pf, &e);
  if(source == &rows) proxy_free(&rows);
  if(rc) return fail_e(w, &e);
  w->st_bal_n = over;
  w->st_bal_em = em;
  w->st_bal_base = j->has_film_base;
  return 0;
}

int ftw_strip_print(ftw* w, int long_edge, int* pw, int* ph) {
  static const ft_cmyd none;
  const ft_emulsion* em;
  ft_image strip, d;
  int rc;
  if(!w->st_on || w->st_n < 1) return fail(w, "strip: no preview rows");
  if(long_edge < 16) return fail(w, "display: too small");
  if(!(em = emulsion(w)) || strip_measure(w, em)) return -1;
  /* the stream's rows as they are (lines x px), resized for the screen */
  ft_init_image(&strip);
  strip.width = (uint32_t)w->st_px;
  strip.height = (uint32_t)w->st_n;
  strip.pixels = w->st_t;
  if(fit(w, &strip, long_edge, &d)) return -1;
  rc = rgba_out(w, em, &w->st_roll, &w->st_pf, none, &d, 0, pw, ph);
  ft_free_image(&d);
  return rc ? rc : (int)w->st_n;
}

/* ------------------------------------------------------------ quick JPEG */

static void jpeg_free(wjpeg* j) {
  if(!j) return;
  flat_free(&j->flat);
  free(j->line);
  free(j->ring);
  free(j->row);
  free(j->bytes);
  free(j->pr);
  ft_free_jpeg_stream(j->js);
  free(j->thumb_sums);
  free(j->thumb_columns);
  free(j->thumb_row);
  free(j->thumb_bytes);
  ft_free_jpeg_stream(j->thumb_js);
  free(j->thumb_file);
  free(j->noise_memory);
  if(j->stats) box_free(j->stats);
  free(j->stats);
  free(j);
}

/* the window's noise profile from its .cal (lines of px x 3 samples):
 * 1, or 0 when it has none (too few dark or white lines) */
static int cal_noise_profile(const unsigned short* cal, size_t lines, long px,
                             double profile[6]) {
  ft_err e;
  return ft_measure_noise_profile((const uint16_t*)cal, (uint32_t)lines,
                                  (uint32_t)px, profile, &e) != FT_NOISE_NONE;
}

/* the stream's pieces onto out */
static int32_t jpeg_sink(void* context, const uint8_t* bytes, size_t length) {
  ftw* w = context;
  if(out_room(w, length)) return -1;
  memcpy(w->out + w->nout, bytes, length);
  w->nout += length;
  return 0;
}

/* the thumb stream's pieces onto its handle's file so far */
static int32_t thumb_sink(void* context, const uint8_t* bytes, size_t length) {
  wjpeg* j = context;
  if(j->thumb_length + length > j->thumb_capacity) {
    size_t capacity = j->thumb_capacity ? j->thumb_capacity : 16384;
    unsigned char* grown;
    while(capacity < j->thumb_length + length) capacity *= 2;
    grown = realloc(j->thumb_file, capacity);
    if(!grown) return -1;
    j->thumb_file = grown;
    j->thumb_capacity = capacity;
  }
  memcpy(j->thumb_file + j->thumb_length, bytes, length);
  j->thumb_length += length;
  return 0;
}

/* the thumb of a frame nc x nr px at most long_edge px on its long side
 * (the frame's own size when it is smaller: never up), its buffers and
 * its JPEG begun (settings as the frame's; no comment). 0, or -1 said */
static int thumb_begin(ftw* w, wjpeg* j, int long_edge,
                       const ft_jpeg_settings* frame_settings) {
  ft_jpeg_settings set = *frame_settings;
  uint32_t width = (uint32_t)j->nc, height = (uint32_t)j->nr;
  long long_side = j->nc > j->nr ? (long)j->nc : j->nr;
  ft_err e;
  int c;
  if(long_edge < long_side)
    ft_get_resized_size((uint32_t)j->nc, (uint32_t)j->nr,
                        (double)long_edge / long_side, &width, &height);
  j->thumb_width = (int)width;
  j->thumb_height = (int)height;
  j->thumb_sums = calloc((size_t)width * 3, sizeof *j->thumb_sums);
  j->thumb_columns = calloc(width, sizeof *j->thumb_columns);
  j->thumb_row = malloc((size_t)width * 3 * sizeof *j->thumb_row);
  j->thumb_bytes = malloc((size_t)width * 3);
  if(!j->thumb_sums || !j->thumb_columns || !j->thumb_row || !j->thumb_bytes)
    return fail(w, "out of memory");
  /* the frame's columns each thumb column averages (the same mapping
   * as thumb_add's) */
  for(c = 0; c < j->nc; c++)
    j->thumb_columns[(int64_t)c * j->thumb_width / j->nc]++;
  set.comment = NULL;
  set.ppi = frame_settings->ppi * j->thumb_width / j->nc;
  if(ft_begin_jpeg_stream(width, height, &set, thumb_sink, j, &j->thumb_js, &e))
    return fail_e(w, &e);
  return 0;
}

/* frame row a, printed and still linear (j->row), into the thumb: summed
 * into its thumb row (a x th / nr), which is averaged, encoded as the
 * frame's rows are and pushed once its last row is in. 0, or -1 said */
static int thumb_add(ftw* w, wjpeg* j, long a) {
  long at = (long)((int64_t)a * j->thumb_height / j->nr);
  long next = (long)((int64_t)(a + 1) * j->thumb_height / j->nr);
  size_t n = (size_t)j->thumb_width * 3, c, k;
  ft_err e;
  for(c = 0; c < (size_t)j->nc; c++) {
    size_t column = (size_t)((int64_t)c * j->thumb_width / j->nc);
    for(k = 0; k < 3; k++) j->thumb_sums[column * 3 + k] += j->row[c * 3 + k];
  }
  j->thumb_summed++;
  /* more frame rows to come into this thumb row */
  if(a + 1 < j->nr && next == at) return 0;
  for(c = 0; c < n; c++) {
    double count = (double)j->thumb_summed * j->thumb_columns[c / 3];
    j->thumb_row[c] = (float)(j->thumb_sums[c] / count);
    j->thumb_sums[c] = 0;
  }
  j->thumb_summed = 0;
  ft_apply_output(w->jp_output, j->thumb_row, j->thumb_row,
                  (size_t)j->thumb_width);
  ft_quantise_output8(j->thumb_row, j->thumb_bytes, (size_t)j->thumb_width,
                      (size_t)at * (size_t)j->thumb_width);
  if(ft_push_jpeg_rows(j->thumb_js, j->thumb_bytes, 1, &e))
    return fail_e(w, &e);
  return 0;
}

/* the EXIF Orientation that shows rows in scan order (lines across the
 * film) as the share shows the frame: the image is the rows transposed
 * (5, as the DNG), then the print's turn clockwise */
static uint32_t turn_orientation(int degrees) {
  switch(degrees) {
    case 90:
      return 2;
    case 180:
      return 7;
    case 270:
      return 4;
    default:
      return 5;
  }
}

/* the user's defects added to the Faul Pixs, per channel, as
 * ft_repair_defects merges them; -1: a channel full */
static int flat_defects(wflat* f, const ft_defects* d) {
  uint32_t i, c;
  for(i = 0; d && i < d->count; i++) {
    for(c = 0; c < 3; c++) {
      if(!(d->channels[i] & (1u << c))) continue;
      if(f->fcount[c] == FT_FAULTY_PIXEL_MAX) return -1;
      f->faul[c][f->fcount[c]++] = d->ccd_pixel[i];
    }
  }
  return 0;
}

/* the output colour every JPEG and thumb share (sRGB soft), compiled
 * once. 0, or -1 said */
static int output_need(ftw* w) {
  ft_err e;
  if(w->jp_output) return 0;
  w->jp_output = malloc(sizeof *w->jp_output);
  if(!w->jp_output) return fail(w, "out of memory");
  if(ft_compile_output(FT_SPACE_SRGB, FT_GAMUT_SOFT, w->jp_output, &e)) {
    free(w->jp_output);
    w->jp_output = NULL;
    return fail_e(w, &e);
  }
  return 0;
}

/* j's print and JPEG begun, for a frame of nc x nr px (j->frame, nc and
 * nr set): em (strip.print's emulsion on its paper) copied as it is now,
 * the recipe from the strip's balance and the frame's clicks, the share's
 * text (no NR, no sharpening; rotate= when turned), the JPEG's settings
 * (ppi, the sRGB ICC profile, the text as its comment, the frame's turn as
 * its EXIF Orientation), its stream begun onto out and the thumb (0:
 * none). What a quick JPEG and a render share. 0, or -1 said */
/* frame's noise reduction: its own (ftw_detail), else ft_share_detail */
static ft_look_detail frame_detail(const ftw* w, int frame) {
  int i;
  for(i = 0; i < w->nd_n; i++)
    if(w->nd[i].frame == frame) return w->nd[i].detail;
  return ft_share_detail;
}

/* the JPEG's rows through the noise reduction: a noise profile and a
 * strength */
static int nr_on(const wjpeg* j) {
  return j->has_profile && j->detail.nr_sensor > 0;
}

int ftw_detail(ftw* w, int frame, double nr_sensor, double nr_chroma) {
  ft_look_detail d = ft_share_detail;
  int i;
  if(!(nr_sensor >= 0 && nr_sensor <= 16 && nr_chroma >= 0 && nr_chroma <= 16))
    return fail(w, "detail: a strength from 0 to 16");
  d.nr_sensor = nr_sensor;
  d.nr_chroma = nr_chroma;
  for(i = 0; i < w->nd_n && w->nd[i].frame != frame; i++);
  if(i == w->nd_n) {
    /* full: the oldest frame's goes (it takes ft_share_detail again) */
    if(w->nd_n == FT_MAX_FRAMES) {
      memmove(w->nd, w->nd + 1, (FT_MAX_FRAMES - 1) * sizeof w->nd[0]);
      w->nd_n--;
    }
    i = w->nd_n++;
  }
  w->nd[i].frame = frame;
  w->nd[i].detail = d;
  return 0;
}

static int jpeg_open(ftw* w, wjpeg* j, const ft_emulsion* em,
                     const ft_print_roll* roll, const ft_print_frame* fr,
                     double ppi, int thumb_long_edge) {
  static const ft_look_detail none;
  ft_jpeg_settings set;
  ft_print_auto automatic;
  ft_cmyd clicks;
  unsigned char* icc;
  ft_err e;
  int rot, len, rc = 0;
  j->em_copy = *em;
  if(em->print_parameters == &w->print_finish) {
    j->finish_copy = w->print_finish;
    j->em_copy.print_parameters = &j->finish_copy;
  }
  j->em = &j->em_copy;
  j->detail = frame_detail(w, j->frame);
  j->row = malloc((size_t)j->nc * 3 * sizeof *j->row);
  j->bytes = malloc((size_t)j->nc * 3);
  icc = malloc(FT_ICC_MAX_BYTES);
  if(!j->row || !j->bytes || !icc) {
    free(icc);
    return fail(w, "out of memory");
  }
  /* the print: the frame's own balance, its clicks and turn */
  clicks = ft_get_print_clicks(&w->pf, j->frame);
  rot = ft_get_print_rotation(&w->pf, j->frame);
  if(ft_make_print_recipe(em, roll, fr, clicks, &j->recipe, &automatic, NULL,
                          &e))
    rc = fail_e(w, &e);
  if(!rc) {
    /* the share's text, with what this JPEG did: the frame's noise
     * reduction when it has a noise profile, no sharpening */
    len = ft_format_share_print_text(j->text, sizeof j->text, em, j->frame,
                                     clicks, &automatic, &j->recipe,
                                     nr_on(j) ? &j->detail : &none);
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
    set.orientation = turn_orientation(rot);
    out_reset(w);
    if(ft_begin_jpeg_stream((uint32_t)j->nc, (uint32_t)j->nr, &set, jpeg_sink,
                            w, &j->js, &e))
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
  int64_t box[4];
  wjpeg* j;
  ft_err e;
  int slot, pv, rc;
  size_t row;

  if(!(em = emulsion(w))) return -1;
  if(thumb_long_edge < 0) return fail(w, "jpeg: a thumb's long edge is >= 0");
  /* the frame's own balance: its preview crop's, as the review shows it */
  for(pv = 0; pv < w->npv && w->pv[pv].frame != frame; pv++);
  if(pv == w->npv)
    return fail(w, "jpeg: the frame is not in the preview (its balance)");
  if(preview_measure(w, em, pv)) return -1;
  if(ft_parse_share_metadata(meta, meta_n, &m, &e)) return fail_e(w, &e);
  if(defects && ft_parse_defects(defects, defects_n, &dfx, &e))
    return fail_e(w, &e);
  if(ft_locate_share_frame(&m, (uint32_t)frame, box, &e)) return fail_e(w, &e);
  row = (size_t)m.pixel_count * 6;
  if(!cal || cal_n % row || !(cal_n / row))
    return fail(w, "jpeg: no calibration of whole lines");
  for(slot = 0; slot < FT_MAX_FRAMES; slot++) {
    if(w->jp[slot] && w->jp[slot]->frame == frame)
      return fail(w, "jpeg: that frame is open already");
  }
  for(slot = 0; slot < FT_MAX_FRAMES && w->jp[slot]; slot++);
  if(slot == FT_MAX_FRAMES) return fail(w, "jpeg: too many frames open");
  if(output_need(w)) return -1;
  j = calloc(1, sizeof *j);
  if(!j) return fail(w, "out of memory");
  j->frame = frame;
  j->flat.px = m.pixel_count;
  j->flat.x = (long)m.first_pixel;
  j->flat.bin = m.bin;
  j->k = FT_CCD_ROW_SPACING_LINES / m.bin;
  j->r0 = (long)box[0];
  j->nr = (long)box[2];
  j->c0 = (int)box[1];
  j->nc = (int)box[3];
  j->line = malloc((size_t)j->flat.px * 3 * sizeof *j->line);
  j->ring = malloc((size_t)(2 * j->k + 1) * j->nc * 3 * sizeof *j->ring);
  if(!j->line || !j->ring) {
    jpeg_free(j);
    return fail(w, "out of memory");
  }
  rc = flat_begin(w, &j->flat, cal, cal_n / row, faul, faul ? faul_n : 0);
  if(!rc && flat_defects(&j->flat, defects ? &dfx : NULL))
    rc = fail(w, "jpeg: too many faulty pixels in a channel");
  j->has_profile =
    cal_noise_profile(cal, cal_n / row, (long)m.pixel_count, j->profile);
  if(!rc)
    rc = jpeg_open(w, j, em, &w->pv[pv].roll, &w->pv[pv].pf, m.ppi,
                   thumb_long_edge);
  if(rc) {
    jpeg_free(j);
    return -1;
  }
  w->jp[slot] = j;
  return slot + 1;
}

static wjpeg* jpeg_at(ftw* w, int handle) {
  if(handle < 1 || handle > FT_MAX_FRAMES || !w->jp[handle - 1]) {
    fail(w, "jpeg: no such handle");
    return NULL;
  }
  return w->jp[handle - 1];
}

/* the frame's next row, in j->row (transmittance, nc x 3), printed into
 * the JPEG: the print (compiled at the frame's first row, freed after
 * its last), the thumb, the output colour, 8 bits dithered, pushed. The
 * row print a quick JPEG and a render share. 0, or -1 said */
static int print_row(ftw* w, wjpeg* j) {
  ft_err e;
  if(!j->pr) {
    j->pr = malloc(sizeof *j->pr);
    if(!j->pr) return fail(w, "out of memory");
    if(ft_compile_print(j->em, &j->recipe, j->pr, &e)) return fail_e(w, &e);
  }
  ft_apply_print(j->pr, j->row, j->row, (size_t)j->nc);
  if(j->thumb_js && thumb_add(w, j, j->rows)) return -1;
  ft_apply_output(w->jp_output, j->row, j->row, (size_t)j->nc);
  ft_quantise_output8(j->row, j->bytes, (size_t)j->nc,
                      (size_t)j->rows * (size_t)j->nc);
  if(ft_push_jpeg_rows(j->js, j->bytes, 1, &e)) return fail_e(w, &e);
  j->rows++;
  if(j->rows == j->nr) {
    free(j->pr);
    j->pr = NULL;
  }
  return 0;
}

/* where the noise reduction gives its rows: the frame's print */
typedef struct noise_target {
  ftw* w;
  wjpeg* j;
  int is_failed;
} noise_target;

static int32_t print_reduced(void* context, const float* row) {
  noise_target* t = context;
  memcpy(t->j->row, row, (size_t)t->j->nc * 3 * sizeof *t->j->row);
  if(print_row(t->w, t->j) == 0) return 0;
  t->is_failed = 1;
  return -1;
}

/* the frame's next row (j->row, transmittance) on to the print: with a
 * noise profile through the noise reduction (ft_nr_stream: printed a
 * band behind, the rest at the frame's last row), else printed now. 0,
 * or -1 said */
static int reduce_row(ftw* w, wjpeg* j) {
  noise_target t = {w, j, 0};
  if(!nr_on(j)) return print_row(w, j);
  if(!j->noise_memory) {
    j->noise_memory = malloc(ft_get_nr_stream_bytes((uint32_t)j->nc));
    if(!j->noise_memory) return fail(w, "out of memory");
    ft_begin_nr_stream(&j->noise, (uint32_t)j->nc, (uint32_t)j->nr, j->profile,
                       j->detail.nr_sensor,
                       j->detail.nr_sensor * j->detail.nr_chroma,
                       j->noise_memory);
  }
  if(ft_push_nr_stream_row(&j->noise, j->row, print_reduced, &t))
    return t.is_failed ? -1 : fail(w, "noise reduction: a row past the frame");
  if(j->rows == j->nr) {
    free(j->noise_memory);
    j->noise_memory = NULL;
  }
  return 0;
}

/* aligned row a (its last raw line just in) printed into the JPEG */
static int jpeg_row(ftw* w, wjpeg* j, long a) {
  size_t s = (size_t)(2 * j->k + 1), n = (size_t)j->nc * 3, c;
  const float* red = j->ring + (size_t)((a + 2 * j->k) % (long)s) * n;
  const float* green = j->ring + (size_t)((a + j->k) % (long)s) * n;
  const float* blue = j->ring + (size_t)(a % (long)s) * n;
  /* develop's alignment: red, green and blue from their CCD rows */
  for(c = 0; c < n; c += 3) {
    j->row[c] = red[c];
    j->row[c + 1] = green[c + 1];
    j->row[c + 2] = blue[c + 2];
  }
  return reduce_row(w, j);
}

int ftw_jpeg_lines(ftw* w, int handle, const unsigned short* raw, size_t n) {
  wjpeg* j = jpeg_at(w, handle);
  size_t row, lines, i;
  if(!j) return -1;
  row = (size_t)j->flat.px * 3;
  if(n % (row * 2)) return fail(w, "jpeg: not whole lines");
  lines = n / (row * 2);
  out_reset(w);
  for(i = 0; i < lines && j->rows < j->nr; i++) {
    long l = j->raw_in++, a = l - 2 * j->k;
    /* the frame's rows need raw lines r0 (blue) .. r0 + nr - 1 + 2k (red) */
    if(l < j->r0) continue;
    if(flat_lines(&j->flat, raw + i * row, 1, j->line))
      return fail(w, "out of memory");
    memcpy(j->ring + (size_t)(l % (2 * j->k + 1)) * j->nc * 3,
           j->line + (size_t)j->c0 * 3, (size_t)j->nc * 3 * sizeof *j->line);
    if(a >= j->r0 && jpeg_row(w, j, a)) return -1;
  }
  return (int)(j->nr - j->rows);
}

/* j's JPEG ended -> out: its last bytes (to EOI), then the thumb's whole
 * file; ftw_text: its text. The count of the JPEG's bytes, or -1 said (a
 * row short). j stays: the caller frees it */
static int jpeg_finish(ftw* w, wjpeg* j) {
  ft_err e;
  size_t jpeg_bytes = 0;
  int rc = 0;
  out_reset(w);
  if(ft_end_jpeg_stream(j->js, &e)) {
    rc = fail_e(w, &e);
  } else if(j->thumb_js && ft_end_jpeg_stream(j->thumb_js, &e)) {
    rc = fail_e(w, &e);
  } else {
    /* the JPEG's last bytes, then the thumb's file after them */
    jpeg_bytes = w->nout;
    if(j->thumb_length && out_room(w, j->thumb_length)) {
      rc = fail(w, "out of memory");
    } else if(j->thumb_length) {
      memcpy(w->out + w->nout, j->thumb_file, j->thumb_length);
      w->nout += j->thumb_length;
    }
    snprintf(w->text, sizeof w->text, "%s", j->text);
  }
  return rc ? rc : (int)jpeg_bytes;
}

int ftw_jpeg_end(ftw* w, int handle) {
  wjpeg* j = jpeg_at(w, handle);
  int rc;
  if(!j) return -1;
  rc = jpeg_finish(w, j);
  jpeg_free(j);
  w->jp[handle - 1] = NULL;
  return rc;
}

int ftw_jpeg_abort(ftw* w, int handle) {
  wjpeg* j = jpeg_at(w, handle);
  if(!j) return -1;
  jpeg_free(j);
  w->jp[handle - 1] = NULL;
  return 0;
}

/* ------------------------------------------------------------ frame DNG */

static void dng_free(wdng* d) {
  if(!d) return;
  free(d->core);
  free(d->ring);
  free(d);
}

/* a DNG's ImageDescription and DateTime as the page gave them (bytes,
 * no NUL) into text and stamp, NUL-terminated. 0, or -1 said */
static int dng_words(ftw* w, const char* description, size_t description_n,
                     const char* date_time, size_t date_time_n,
                     char text[FT_DNG_STREAM_DESCRIPTION_MAX],
                     char stamp[DNG_DATE_BYTES]) {
  if(description_n >= FT_DNG_STREAM_DESCRIPTION_MAX)
    return fail(w, "dng: description too long");
  if(date_time_n != 0 && date_time_n != DNG_DATE_BYTES - 1)
    return fail(w, "dng: the date is YYYY:MM:DD HH:MM:SS");
  if(description_n) memcpy(text, description, description_n);
  text[description_n] = 0;
  if(date_time_n) memcpy(stamp, date_time, date_time_n);
  stamp[date_time_n] = 0;
  return 0;
}

/* the Orientation that shows a frame's DNG as its print shows it: the
 * live JPEG's (5 unturned); the whole window is never turned */
static uint16_t dng_orientation(ftw* w, int frame) {
  if(frame == 0 || !w->has_print) return FT_DNG_STREAM_SCAN_ORIENTATION;
  return (uint16_t)turn_orientation(ft_get_print_rotation(&w->pf, frame));
}

int ftw_dng_begin(ftw* w, int frame, const unsigned short* cal, size_t cal_n,
                  const char* faul, size_t faul_n, const char* meta,
                  size_t meta_n, const char* description, size_t description_n,
                  const char* date_time, size_t date_time_n) {
  static ft_share_metadata m;
  char text[FT_DNG_STREAM_DESCRIPTION_MAX], stamp[DNG_DATE_BYTES];
  const unsigned char* cb = (const unsigned char*)(const void*)cal;
  ft_dng_stream_info info;
  double profile[6];
  int64_t box[4];
  long px, x, bin, ppi, lines;
  size_t row, core_n, ring_n, at, hl;
  wdng* d;
  ft_err e;
  int slot, rc = 0;

  if(dng_words(w, description, description_n, date_time, date_time_n, text,
               stamp))
    return -1;
  if(frame == 0) {
    /* the whole window, as Sancho's archive wrote it */
    px = meta_key(meta, meta_n, "px");
    x = meta_key(meta, meta_n, "x");
    bin = meta_key(meta, meta_n, "bin");
    ppi = meta_key(meta, meta_n, "ppi");
    lines = meta_key(meta, meta_n, "lines");
    if(px < 1 || x < 0 || bin < 1 || ppi < 1 || lines < 1)
      return fail(w, "dng: the window's px, x, bin, ppi and lines");
    box[0] = 0;
    box[1] = 0;
    box[2] = lines - 2 * (FT_CCD_ROW_SPACING_LINES / bin);
    box[3] = px;
    if(box[2] < 1) return fail(w, "dng: no rows after the realign");
  } else {
    if(ft_parse_share_metadata(meta, meta_n, &m, &e)) return fail_e(w, &e);
    if(ft_locate_share_frame(&m, (uint32_t)frame, box, &e))
      return fail_e(w, &e);
    px = m.pixel_count;
    x = (long)m.first_pixel;
    bin = m.bin;
    ppi = lround(m.ppi);
  }
  for(slot = 0; slot < FT_MAX_FRAMES; slot++) {
    if(w->dn[slot] && w->dn[slot]->frame == frame)
      return fail(w, "dng: that frame is open already");
  }
  for(slot = 0; slot < FT_MAX_FRAMES && w->dn[slot]; slot++);
  if(slot == FT_MAX_FRAMES) return fail(w, "dng: too many frames open");
  row = (size_t)px * 6;
  if(!cal || cal_n % row || !(cal_n / row))
    return fail(w, "dng: no calibration of whole lines");
  core_n = ft_flatfield_core_bytes((uint32_t)px, (uint32_t)bin);
  ring_n = ft_flatfield_ring_bytes((uint32_t)px, (uint32_t)bin);
  if(!core_n || !ring_n) return fail(w, "dng: the window's px or bin");
  d = calloc(1, sizeof *d);
  if(!d) return fail(w, "out of memory");
  d->frame = frame;
  d->r0 = (long)box[0];
  d->c0 = (long)box[1];
  d->nr = (long)box[2];
  d->nc = (long)box[3];
  d->core = malloc(core_n);
  d->ring = malloc(ring_n);
  if(!d->core || !d->ring) rc = fail(w, "out of memory");
  if(!rc && ft_flatfield_init(&d->ff, d->core, core_n, d->ring, ring_n,
                              (uint32_t)px, (uint32_t)bin, (int32_t)x, &e))
    rc = fail_e(w, &e);
  if(!rc && faul)
    ft_flatfield_faulty_pixels(&d->ff, (const uint8_t*)faul, (uint32_t)faul_n);
  for(at = 0; !rc && at < cal_n; at += row) {
    if(ft_flatfield_calibration_line(&d->ff, cb + at, (uint32_t)row, &e))
      rc = fail_e(w, &e);
  }
  if(!rc && ft_flatfield_calibration_done(&d->ff, &e)) rc = fail_e(w, &e);
  if(!rc) {
    info.width = (uint32_t)d->nc;
    info.height = (uint32_t)d->nr;
    info.ppi = (uint32_t)ppi;
    info.description = text;
    info.date_time = stamp;
    info.orientation = dng_orientation(w, frame);
    /* the window's noise profile, for a JPEG made from the DNG later */
    info.noise_profile =
      cal_noise_profile(cal, cal_n / row, px, profile) ? profile : NULL;
    if(ft_dng_stream_init(&d->dng, &info, &e)) rc = fail_e(w, &e);
  }
  if(!rc) {
    hl = ft_dng_stream_header_length(&d->dng);
    out_reset(w);
    if(out_room(w, hl)) {
      rc = fail(w, "out of memory");
    } else {
      ft_dng_stream_read_header(&d->dng, 0, w->out, (uint32_t)hl);
      w->nout = hl;
      /* the file's digest starts with its header */
      ft_sha256_begin(&d->digest);
      ft_sha256_add(&d->digest, w->out, hl);
      d->bytes_out = hl;
    }
  }
  if(rc) {
    dng_free(d);
    return -1;
  }
  snprintf(w->text, sizeof w->text, "box=%ld %ld %ld %ld\nppi=%ld\n", d->r0,
           d->c0, d->nr, d->nc, ppi);
  w->dn[slot] = d;
  return slot + 1;
}

static wdng* dng_at(ftw* w, int handle) {
  if(handle < 1 || handle > FT_MAX_FRAMES || !w->dn[handle - 1]) {
    fail(w, "dng: no such handle");
    return NULL;
  }
  return w->dn[handle - 1];
}

int ftw_dng_lines(ftw* w, int handle, const unsigned short* raw, size_t n) {
  wdng* d = dng_at(w, handle);
  const unsigned char* rb = (const unsigned char*)(const void*)raw;
  size_t row, lines, i, bytes;
  ft_err e;
  if(!d) return -1;
  row = (size_t)d->ff.values * 2;
  if(n % row) return fail(w, "dng: not whole lines");
  lines = n / row;
  bytes = (size_t)d->nc * FT_DNG_STREAM_PIXEL_BYTES;
  out_reset(w);
  for(i = 0; i < lines && d->rows < d->nr; i++) {
    int32_t ready =
      ft_flatfield_image_line(&d->ff, rb + i * row, (uint32_t)row, &e);
    long a;
    if(ready < 0) return fail_e(w, &e);
    /* the ring still filling: no row yet */
    if(ready == 0) continue;
    a = d->aligned++;
    if(a < d->r0) continue;
    if(out_room(w, bytes)) return fail(w, "out of memory");
    /* the frame's columns of the realigned row, as the file stores them */
    ft_dng_stream_read_row(d->ff.line + (size_t)d->c0 * 3, 0, w->out + w->nout,
                           (uint32_t)bytes);
    ft_sha256_add(&d->digest, w->out + w->nout, bytes);
    d->bytes_out += bytes;
    w->nout += bytes;
    d->rows++;
  }
  return (int)(d->nr - d->rows);
}

int ftw_dng_end(ftw* w, int handle) {
  wdng* d = dng_at(w, handle);
  uint8_t digest[FT_SHA256_BYTES];
  char hex[FT_SHA256_HEX_BYTES];
  int rc = 0;
  if(!d) return -1;
  out_reset(w);
  if(d->rows < d->nr) {
    snprintf(w->err, sizeof w->err, "dng: %ld of %ld rows", d->rows, d->nr);
    rc = -1;
  } else {
    ft_sha256_end(&d->digest, digest);
    ft_sha256_hex(digest, hex);
    rc = outf(w, "{\"sha256\":\"%s\",\"bytes\":%llu}", hex,
              (unsigned long long)d->bytes_out);
  }
  dng_free(d);
  w->dn[handle - 1] = NULL;
  return rc;
}

int ftw_dng_abort(ftw* w, int handle) {
  wdng* d = dng_at(w, handle);
  if(!d) return -1;
  dng_free(d);
  w->dn[handle - 1] = NULL;
  return 0;
}

/* ------------------------------------------------------------ boxes */

static void box_init(wbox* b) {
  memset(b, 0, sizeof *b);
  ft_init_image(&b->im);
}

/* b's pixels gone, no row in: begun again */
static void box_reset(wbox* b) {
  ft_free_image(&b->im);
  ft_init_image(&b->im);
  free(b->sums);
  b->sums = NULL;
  b->at = 0;
  b->summed = b->got = 0;
}

static void box_free(wbox* b) {
  box_reset(b);
  free(b->col);
  free(b->per);
  box_init(b);
}

/* b made for nr rows of nc columns into dw x dh boxes (never more than
 * the rows and columns). 0, or -1: out of memory */
static int box_begin(wbox* b, long nr, int nc, int dw, int dh) {
  int x;
  box_init(b);
  b->nr = nr;
  b->nc = nc;
  b->dw = dw;
  b->dh = dh;
  b->col = malloc((size_t)nc * sizeof *b->col);
  b->per = calloc((size_t)dw, sizeof *b->per);
  if(!b->col || !b->per) {
    box_free(b);
    return -1;
  }
  for(x = 0; x < nc; x++) {
    b->col[x] = (int)((int64_t)x * dw / nc);
    b->per[b->col[x]]++;
  }
  return 0;
}

/* b's box row at: its sums over the DNG rows and columns in it */
static void box_put(wbox* b) {
  float* o = b->im.pixels + (size_t)b->at * b->dw * 3;
  double* t = b->sums;
  int x, k;
  for(x = 0; x < b->dw; x++)
    for(k = 0; k < 3; k++)
      o[x * 3 + k] = (float)(t[x * 3 + k] / ((double)b->summed * b->per[x]));
  memset(t, 0, (size_t)b->dw * 3 * sizeof *t);
  b->summed = 0;
}

/* the DNG's next count whole rows into b (any past its last left out).
 * 0, or -1: out of memory */
static int box_rows(wbox* b, const unsigned char* rows, size_t count) {
  size_t row_bytes = (size_t)b->nc * FT_DNG_STREAM_PIXEL_BYTES, i;
  ft_err e;
  int x, k;
  if(!b->im.pixels) {
    b->sums = calloc((size_t)b->dw * 3, sizeof *b->sums);
    if(!b->sums ||
       ft_allocate_image(&b->im, (uint32_t)b->dw, (uint32_t)b->dh, &e))
      return -1;
  }
  for(i = 0; i < count && b->got < b->nr; i++) {
    const unsigned char* r = rows + i * row_bytes;
    int at = (int)((int64_t)b->got * b->dh / b->nr);
    if(b->summed && at != b->at) box_put(b);
    b->at = at;
    /* the samples as the file stores them (16-bit little-endian), read
     * as a render reads them: the transmittance */
    for(x = 0; x < b->nc; x++) {
      double* t = b->sums + (size_t)b->col[x] * 3;
      for(k = 0; k < 3; k++)
        t[k] += ft_read_little_endian16(r + 2 * ((size_t)x * 3 + k)) /
                (double)DNG_SAMPLE_SCALE;
    }
    b->summed++;
    if(++b->got == b->nr) box_put(b);
  }
  return 0;
}

/* ------------------------------------------------------------ re-apply */

int ftw_render_begin(ftw* w, int frame, const unsigned char* head,
                     size_t head_n, size_t file_n, int thumb_long_edge) {
  const ft_emulsion* em;
  ft_dng_header h;
  wjpeg* j;
  ft_err e;
  uint32_t pw, ph;
  ftw_render_abort(w);
  if(!(em = emulsion(w))) return -1;
  if(thumb_long_edge < 0) return fail(w, "render: a thumb's long edge is >= 0");
  if(!head) return fail(w, "render: no DNG header");
  if(ft_parse_dng_header(head, head_n, file_n, &h, &e)) return fail_e(w, &e);
  if(h.row_bytes != h.columns * FT_DNG_STREAM_PIXEL_BYTES)
    return fail(w, "render: not 16-bit RGB rows");
  if(output_need(w)) return -1;
  j = calloc(1, sizeof *j);
  if(!j) return fail(w, "out of memory");
  j->frame = frame;
  j->nr = (long)h.rows;
  j->nc = (int)h.columns;
  /* the noise reduction on the DNG's NoiseProfile; a DNG without one
   * (made before it was written) renders without */
  j->has_profile = h.has_noise_profile;
  memcpy(j->profile, h.noise_profile, sizeof j->profile);
  j->ppi = h.ppi;
  j->thumb_edge = thumb_long_edge;
  /* the frame's own balance first: its rows in stats-proxy boxes */
  ft_get_print_proxy_size(h.columns, h.rows, &pw, &ph);
  j->stats = malloc(sizeof *j->stats);
  if(!j->stats || box_begin(j->stats, j->nr, j->nc, (int)pw, (int)ph)) {
    free(j->stats);
    j->stats = NULL;
    jpeg_free(j);
    return fail(w, "out of memory");
  }
  w->render = j;
  out_reset(w);
  snprintf(w->text, sizeof w->text,
           "rows=%u\ncolumns=%u\ndata=%llu\nrow_bytes=%u\n", (unsigned)h.rows,
           (unsigned)h.columns, (unsigned long long)h.data_offset,
           (unsigned)h.row_bytes);
  return 0;
}

int ftw_render_measure(ftw* w, const unsigned char* rows, size_t n) {
  wjpeg* j = w->render;
  const ft_emulsion* em;
  ft_print_roll roll;
  ft_print_frame pf;
  size_t row_bytes;
  if(!j) return fail(w, "render: none begun");
  if(!j->stats) return fail(w, "render: measured already");
  row_bytes = (size_t)j->nc * FT_DNG_STREAM_PIXEL_BYTES;
  if(n % row_bytes || (n && !rows)) return fail(w, "render: not whole rows");
  out_reset(w);
  if(box_rows(j->stats, rows, n / row_bytes)) return fail(w, "out of memory");
  if(j->stats->got < j->nr) return (int)(j->nr - j->stats->got);
  /* every row in: the frame's own balance, then its JPEG begun (out: its
   * first bytes) */
  if(!(em = emulsion(w)) || frame_measure(w, em, &j->stats->im, &roll, &pf))
    return -1;
  box_free(j->stats);
  free(j->stats);
  j->stats = NULL;
  return jpeg_open(w, j, em, &roll, &pf, j->ppi, j->thumb_edge);
}

int ftw_render_rows(ftw* w, const unsigned char* rows, size_t n) {
  wjpeg* j = w->render;
  size_t row_bytes, count, i, c;
  if(!j) return fail(w, "render: none begun");
  if(!j->js) return fail(w, "render: its rows measured first");
  row_bytes = (size_t)j->nc * FT_DNG_STREAM_PIXEL_BYTES;
  if(n % row_bytes || (n && !rows)) return fail(w, "render: not whole rows");
  count = n / row_bytes;
  out_reset(w);
  for(i = 0; i < count && j->rows < j->nr; i++) {
    const unsigned char* row = rows + i * row_bytes;
    /* the samples as the file stores them (16-bit little-endian), read
     * as ft_parse_dng reads them: the transmittance */
    for(c = 0; c < (size_t)j->nc * 3; c++)
      j->row[c] =
        (float)ft_read_little_endian16(row + 2 * c) / DNG_SAMPLE_SCALE;
    if(reduce_row(w, j)) return -1;
  }
  return (int)(j->nr - j->rows);
}

int ftw_render_end(ftw* w) {
  wjpeg* j = w->render;
  int rc;
  if(!j) return fail(w, "render: none begun");
  if(!j->js) return fail(w, "render: its rows measured first");
  rc = jpeg_finish(w, j);
  jpeg_free(j);
  w->render = NULL;
  return rc;
}

int ftw_render_abort(ftw* w) {
  jpeg_free(w->render);
  w->render = NULL;
  return 0;
}

/* ------------------------------------------------------------ look */

static void look_free(wlook* l) {
  int c;
  if(!l) return;
  for(c = 0; c < 2; c++) {
    box_free(&l->copy[c]);
    ft_free_image(&l->fit[c]);
  }
  box_free(&l->stats);
  free(l);
}

int ftw_look_begin(ftw* w, int frame, const unsigned char* head, size_t head_n,
                   size_t file_n, int long_edge) {
  ft_dng_header h;
  wlook* l;
  ft_err e;
  uint32_t dw, dh, pw, ph, big;
  double scale;
  ftw_look_end(w);
  if(!emulsion(w)) return -1;
  if(long_edge < 16) return fail(w, "look: too small");
  if(!head) return fail(w, "look: no DNG header");
  if(ft_parse_dng_header(head, head_n, file_n, &h, &e)) return fail_e(w, &e);
  if(h.row_bytes != h.columns * FT_DNG_STREAM_PIXEL_BYTES)
    return fail(w, "look: not 16-bit RGB rows");
  big = h.columns > h.rows ? h.columns : h.rows;
  scale = (double)long_edge / big;
  ft_get_resized_size(h.columns, h.rows, scale > 1 ? 1 : scale, &dw, &dh);
  ft_get_print_proxy_size(h.columns, h.rows, &pw, &ph);
  l = calloc(1, sizeof *l);
  if(!l) return fail(w, "out of memory");
  l->frame = frame;
  l->nr = (long)h.rows;
  l->nc = (int)h.columns;
  l->dw = (int)dw;
  l->dh = (int)dh;
  ft_init_image(&l->fit[0]);
  ft_init_image(&l->fit[1]);
  if(box_begin(&l->copy[0], l->nr, l->nc, l->dw, l->dh) ||
     box_begin(&l->copy[1], l->nr, l->nc, l->dw, l->dh) ||
     box_begin(&l->stats, l->nr, l->nc, (int)pw, (int)ph)) {
    look_free(l);
    return fail(w, "out of memory");
  }
  w->look = l;
  snprintf(w->text, sizeof w->text,
           "rows=%u\ncolumns=%u\ndata=%llu\nrow_bytes=%u\nwidth=%d\n"
           "height=%d\n",
           (unsigned)h.rows, (unsigned)h.columns,
           (unsigned long long)h.data_offset, (unsigned)h.row_bytes, l->dw,
           l->dh);
  return 0;
}

int ftw_look_rows(ftw* w, int cleaned, const unsigned char* rows, size_t n) {
  wlook* l = w->look;
  int c = cleaned ? 1 : 0;
  size_t row_bytes, count;
  if(!l) return fail(w, "look: none begun");
  /* its pixels change: the print's resized copy goes */
  ft_free_image(&l->fit[c]);
  ft_init_image(&l->fit[c]);
  l->fit_edge[c] = 0;
  /* no rows: the copy begun again (a cleaning that stopped half way) */
  if(!rows && !n) {
    box_reset(&l->copy[c]);
    if(!c) {
      box_reset(&l->stats);
      l->bal_em[0] = '\0';
    }
    return (int)l->nr;
  }
  row_bytes = (size_t)l->nc * FT_DNG_STREAM_PIXEL_BYTES;
  if(n % row_bytes || !rows) return fail(w, "look: not whole rows");
  count = n / row_bytes;
  /* the rows as scanned measure the frame's balance too */
  if(box_rows(&l->copy[c], rows, count) ||
     (!c && box_rows(&l->stats, rows, count)))
    return fail(w, "out of memory");
  return (int)(l->nr - l->copy[c].got);
}

int ftw_look_print(ftw* w, int cleaned, int long_edge, int* pw, int* ph) {
  wlook* l = w->look;
  int c = cleaned ? 1 : 0;
  const ft_emulsion* em;
  if(!l) return fail(w, "look: none begun");
  if(l->copy[c].got < l->nr)
    return fail(w, c ? "look: the cleaned rows still to come"
                     : "look: the rows still to come");
  if(l->stats.got < l->nr)
    return fail(w, "look: the rows as scanned still to come (its balance)");
  if(long_edge < 16) return fail(w, "display: too small");
  if(!(em = emulsion(w))) return -1;
  /* the frame's own balance, measured again for another emulsion or
   * paper (a click or a turn keeps it) */
  if(strcmp(l->bal_em, w->pf.emulsion) || strcmp(l->bal_paper, w->pf.paper)) {
    l->bal_em[0] = '\0';
    if(frame_measure(w, em, &l->stats.im, &l->roll, &l->pf)) return -1;
    snprintf(l->bal_em, sizeof l->bal_em, "%s", w->pf.emulsion);
    snprintf(l->bal_paper, sizeof l->bal_paper, "%s", w->pf.paper);
  }
  if(l->fit_edge[c] != long_edge) {
    ft_free_image(&l->fit[c]);
    l->fit_edge[c] = 0;
    if(fit(w, &l->copy[c].im, long_edge, &l->fit[c])) return -1;
    l->fit_edge[c] = long_edge;
  }
  /* the rows as the DNG stores them; the turn as its JPEG's tag says it
   * (the page shows it) */
  snprintf(w->text, sizeof w->text, "orientation=%u\n",
           (unsigned)turn_orientation(ft_get_print_rotation(&w->pf, l->frame)));
  return rgba_out(w, em, &l->roll, &l->pf,
                  ft_get_print_clicks(&w->pf, l->frame), &l->fit[c], 0, pw, ph);
}

int ftw_look_end(ftw* w) {
  look_free(w->look);
  w->look = NULL;
  return 0;
}

int ftw_sha256_begin(ftw* w) {
  ft_sha256_begin(&w->digest);
  w->digest_bytes = 0;
  w->is_digesting = 1;
  return 0;
}

int ftw_sha256_update(ftw* w, const unsigned char* bytes, size_t n) {
  if(!w->is_digesting) return fail(w, "sha256: none begun");
  if(n && !bytes) return fail(w, "sha256: no bytes");
  ft_sha256_add(&w->digest, bytes, n);
  w->digest_bytes += n;
  return 0;
}

int ftw_sha256_end(ftw* w) {
  uint8_t digest[FT_SHA256_BYTES];
  char hex[FT_SHA256_HEX_BYTES];
  if(!w->is_digesting) return fail(w, "sha256: none begun");
  w->is_digesting = 0;
  ft_sha256_end(&w->digest, digest);
  ft_sha256_hex(digest, hex);
  out_reset(w);
  return outf(w, "{\"sha256\":\"%s\",\"bytes\":%llu}", hex,
              (unsigned long long)w->digest_bytes);
}

/* ------------------------------------------------------------ proxy DNG */

int ftw_strip_proxy(ftw* w, const char* description, size_t description_n,
                    const char* date_time, size_t date_time_n) {
  char text[FT_DNG_STREAM_DESCRIPTION_MAX], stamp[DNG_DATE_BYTES];
  ft_dng_stream dng;
  ft_dng_stream_info info;
  const wproxy* p = &w->proxy;
  size_t header, row, total;
  uint32_t y;
  ft_err e;
  if(dng_words(w, description, description_n, date_time, date_time_n, text,
               stamp) ||
     proxy_need(w, "proxy: no strip preview rows"))
    return -1;
  info.width = p->image.width;
  info.height = p->image.height;
  info.ppi = p->ppi;
  info.description = text;
  info.date_time = stamp;
  info.orientation = FT_DNG_STREAM_SCAN_ORIENTATION;
  /* the strip's balance only: never rendered */
  info.noise_profile = NULL;
  if(ft_dng_stream_init(&dng, &info, &e)) return fail_e(w, &e);
  header = ft_dng_stream_header_length(&dng);
  row = (size_t)p->image.width * FT_DNG_STREAM_PIXEL_BYTES;
  total = header + row * p->image.height;
  out_reset(w);
  if(out_room(w, total)) return fail(w, "out of memory");
  ft_dng_stream_read_header(&dng, 0, w->out, (uint32_t)header);
  for(y = 0; y < p->image.height; y++)
    ft_dng_stream_read_row(p->samples + (size_t)y * p->image.width * 3, 0,
                           w->out + header + (size_t)y * row, (uint32_t)row);
  w->nout = total;
  snprintf(w->text, sizeof w->text, "proxy=%u %u\nppi=%u\n",
           (unsigned)p->image.width, (unsigned)p->image.height,
           (unsigned)p->ppi);
  return 0;
}

int ftw_proxy_load(ftw* w, const unsigned char* dng, size_t n) {
  wproxy loaded;
  ft_err e;
  size_t count, i;
  memset(&loaded, 0, sizeof loaded);
  ft_init_image(&loaded.image);
  if(!dng) return fail(w, "proxy: no file");
  if(ft_parse_dng(dng, n, &loaded.image, &e)) return fail_e(w, &e);
  /* a proxy's long side is at most the stats edge (ft_make_share_proxy):
   * a frame's DNG is no proxy */
  if(loaded.image.width > FT_PRINT_STATS_EDGE_PIXELS ||
     loaded.image.height > FT_PRINT_STATS_EDGE_PIXELS) {
    snprintf(w->err, sizeof w->err,
             "proxy: not a strip proxy (%ux%u px: over %d on a side)",
             (unsigned)loaded.image.width, (unsigned)loaded.image.height,
             FT_PRINT_STATS_EDGE_PIXELS);
    ft_free_image(&loaded.image);
    return -1;
  }
  count = (size_t)loaded.image.width * loaded.image.height * 3;
  loaded.samples = malloc(count * sizeof *loaded.samples);
  if(!loaded.samples) {
    proxy_free(&loaded);
    return fail(w, "out of memory");
  }
  /* the pixels are samples / 65535 (ft_parse_dng): back to the samples,
   * exactly */
  for(i = 0; i < count; i++)
    loaded.samples[i] = ft_quantise_dng_sample(loaded.image.pixels[i]);
  loaded.ppi = loaded.image.ppi < 1 ? 1 : (uint32_t)lround(loaded.image.ppi);
  proxy_free(&w->proxy);
  w->proxy = loaded;
  w->st_bal_em = NULL;
  return 0;
}

/* ------------------------------------------------------------ stream */

static void stream_free(ftw* w) {
  flat_free(&w->st_flat);
  free(w->st_prev);
  free(w->st_t);
  ft_free_stream_detector(&w->st_det);
  w->st_prev = w->st_t = NULL;
  w->st_on = 0;
  w->st_ended = 0;
  w->st_sealed = 0;
  w->st_n = w->st_cap = w->st_raw = w->st_bal_n = 0;
}

int ftw_stream_begin(ftw* w, const unsigned short* cal, size_t cal_n,
                     const char* faul, size_t faul_n, const char* meta,
                     size_t meta_n, int slide) {
  const ft_preview* pm = ft_find_preview("standard");
  const ft_holder* h = ft_find_holder("24x217");
  wflat* f = &w->st_flat;
  ft_film film = slide ? FT_FILM_SLIDE : FT_FILM_NEGATIVE;
  ft_err e;
  long px;

  stream_free(w);
  preview_free(w);
  /* the strip's proxy was the earlier preview's */
  proxy_free(&w->proxy);
  w->st_bal_em = NULL;
  flat_meta(f, meta, meta_n);
  px = f->px;
  if(px < 1 || px > 20000 || f->x < 0 || f->bin != pm->bin)
    return fail(w, "stream: not a standard preview (px, x, bin=12)");
  if(!cal) return fail(w, "stream: no calibration yet");
  w->st_prev = malloc((size_t)px * 6 * sizeof *w->st_prev);
  if(!w->st_prev) {
    stream_free(w);
    return fail(w, "out of memory");
  }
  if(flat_begin(w, f, cal, cal_n / ((size_t)px * 6), faul, faul_n)) {
    stream_free(w);
    return -1;
  }
  ft_get_preview_axes(pm, f->x, &w->st_ax);
  if(ft_init_stream_detector(&w->st_det, &w->st_ax, (int)px, film, h, &e)) {
    stream_free(w);
    return fail_e(w, &e);
  }
  w->st_px = (int)px;
  w->st_on = 1;
  w->st_grid = 0;
  w->st_ended = 0;
  w->st_sealed = 0;
  /* the base job: the stream's frames as they seal */
  memset(&w->job, 0, sizeof w->job);
  snprintf(w->job.holder, sizeof w->job.holder, "%s", h->name);
  w->job.film = film;
  w->job.focus_mode = FT_FOCUS_SHIFTED;
  /* every frame at the strip's ppi (the widened hf_half_res): the page
   * plans with it on, and old strip.job files keep their meaning */
  w->job.half_frames_at_full_frame_ppi = true;
  w->job.next_frame = 1;
  w->has_job = 1;
  w->has_plan = 0;
  return 0;
}

/* detector frame f into the base job (ft_convert_layout_to_job) and cut
 * from the rows in hand */
static int stream_seal(ftw* w, const ft_stream_frame* f, ft_err* e) {
  static ft_layout L;
  static ft_job j;
  const ft_holder* h = ft_find_holder("24x217");
  int has_base;
  memset(&L, 0, sizeof L);
  has_base = ft_get_stream_base(&w->st_det, L.base_transmittance);
  L.frame_count = 1;
  L.frames[0].index = f->index;
  L.frames[0].type = f->type;
  L.frames[0].start_mm = f->start_mm;
  L.frames[0].end_mm = f->end_mm;
  L.frames[0].across_start_mm = f->across_start_mm;
  L.frames[0].across_end_mm = f->across_end_mm;
  L.frames[0].is_confidence_low = f->is_from_grid;
  ft_convert_layout_to_job(&L, h, w->job.film, 2000, &j);
  if(w->job.frame_count == FT_MAX_FRAMES || w->npv == FT_MAX_FRAMES)
    return ft_fail(e, "stream: too many frames");
  /* a re-detect over a job with frames numbers from next_frame: the
   * detector's own 1.. may be in use or retired */
  if(w->job.frame_count == 0) {
    if(f->index + 1 > w->job.next_frame) w->job.next_frame = f->index + 1;
    j.frames[0].index = f->index;
  } else {
    j.frames[0].index = w->job.next_frame++;
  }
  /* the film base: the first frame's, kept for every frame after */
  if(w->job.frame_count == 0 && has_base) {
    memcpy(w->job.film_base_density, j.film_base_density,
           sizeof j.film_base_density);
    w->job.has_film_base = 1;
  }
  w->job.frames[w->job.frame_count++] = j.frames[0];
  w->st_grid |= f->is_from_grid;
  if(cut_pframe(w->st_t, (int)w->st_n, w->st_px, &w->st_ax, &j.frames[0],
                &w->pv[w->npv], e) < 0)
    return -1;
  if((int)w->pv[w->npv].frame == (int)f->index) w->npv++;
  return 0;
}

/* the frames sealed since job frame `from`, as JSON -> out */
static int stream_out(ftw* w, int from) {
  int i, rc = 0;
  out_reset(w);
  rc = outf(w, "{\"lines\":%ld,\"grid\":%s,\"frames\":[", w->st_n,
            w->st_grid ? "true" : "false");
  for(i = from; !rc && i < (int)w->job.frame_count; i++)
    rc = frame_json(w, &w->job.frames[i], NULL, &w->st_ax, i == from);
  rc = rc ? rc : outf(w, "]}");
  return rc ? -1 : (int)w->job.frame_count - from;
}

int ftw_stream_feed(ftw* w, const unsigned short* raw, size_t n) {
  size_t row = (size_t)w->st_px * 3, lines, i;
  int from = w->job.frame_count;
  float* ff;
  ft_err e;
  if(!w->st_on) return fail(w, "stream: not begun");
  if(n % (row * 2)) return fail(w, "stream: not whole lines");
  lines = n / (row * 2);
  if(w->st_n + (long)lines > w->st_cap) {
    long cap = w->st_cap ? w->st_cap : 1024;
    float* nt;
    while(cap < w->st_n + (long)lines) cap *= 2;
    nt = realloc(w->st_t, (size_t)cap * row * sizeof *nt);
    if(!nt) return fail(w, "out of memory");
    w->st_t = nt;
    w->st_cap = cap;
  }
  ff = malloc((lines ? lines : 1) * row * sizeof *ff);
  if(!ff) return fail(w, "out of memory");
  /* develop's stages, line by line: flat-field, Faul Pixs, then the
   * tri-linear realignment (R two lines on, G one: ft_align_rgb_rows, k 1) */
  if(flat_lines(&w->st_flat, raw, lines, ff)) {
    free(ff);
    return fail(w, "out of memory");
  }
  for(i = 0; i < lines; i++) {
    const float* r = ff + i * row;
    if(w->st_raw >= 2) {
      float* o = w->st_t + (size_t)w->st_n * row;
      const float *g = w->st_prev + ((w->st_raw - 1) % 2) * row,
                  *b = w->st_prev + ((w->st_raw - 2) % 2) * row;
      size_t c;
      for(c = 0; c < row; c += 3) {
        o[c] = r[c];
        o[c + 1] = g[c + 1];
        o[c + 2] = b[c + 2];
      }
      w->st_n++;
      ft_detect_stream_line(&w->st_det, o);
      /* the job's count is the frames' (edits move it): the sealed count
       * is how many of the detector's frames have been taken */
      while(w->st_sealed < (int)w->st_det.frame_count) {
        if(stream_seal(w, &w->st_det.frames[w->st_sealed], &e)) {
          free(ff);
          return fail_e(w, &e);
        }
        w->st_sealed++;
      }
    }
    memcpy(w->st_prev + (w->st_raw % 2) * row, r, row * sizeof *r);
    w->st_raw++;
  }
  free(ff);
  return stream_out(w, from);
}

int ftw_stream_end(ftw* w) {
  int from = w->job.frame_count;
  ft_err e;
  if(!w->st_on) return fail(w, "stream: not begun");
  ft_end_stream_detection(&w->st_det);
  while(w->st_sealed < (int)w->st_det.frame_count) {
    if(stream_seal(w, &w->st_det.frames[w->st_sealed], &e)) {
      return fail_e(w, &e);
    }
    w->st_sealed++;
  }
  w->st_ended = 1;
  /* the strip's proxy: every row of the preview */
  if(w->st_n >= 1 && proxy_keep(w)) return -1;
  return stream_out(w, from);
}

/* frame `frame` of the stream cut again from the rows (its box moved) */
static int stream_recut(ftw* w, int frame, ft_err* e) {
  int i, k;
  for(i = 0;
      i < (int)w->job.frame_count && (int)w->job.frames[i].index != frame; i++);
  for(k = 0; k < w->npv && w->pv[k].frame != frame; k++);
  if(!w->st_on || i == (int)w->job.frame_count) return 0;
  if(k < w->npv) {
    ft_free_image(&w->pv[k].im);
    ft_free_image(&w->pv[k].clean);
    ft_free_image(&w->pv[k].proxy);
  } else if(w->npv < FT_MAX_FRAMES) {
    k = w->npv;
  } else {
    /* no slot: the frame still cuts, it is only not drawn from the preview */
    return 0;
  }
  if(cut_pframe(w->st_t, (int)w->st_n, w->st_px, &w->st_ax, &w->job.frames[i],
                &w->pv[k], e) < 0)
    return -1;
  /* the base job changed under the plan: ftw_plan is run again by the page
   * (the ops clear has_plan; this keeps a recut from resurrecting it) */
  if(k == w->npv && w->pv[k].frame == frame)
    w->npv++;
  else if(w->pv[k].frame != frame) { /* off the preview now: gone */
    for(; k + 1 < w->npv; k++) w->pv[k] = w->pv[k + 1];
    w->npv--;
  }
  return 0;
}

/* an edited frame's preview cut again from the stream rows; 0 without a
 * stream (a job from files: the preview print comes from the next scan) */
static int recut_edited(ftw* w, int frame, ft_err* e) {
  if(!w->st_on) return 0;
  return stream_recut(w, frame, e);
}

/* a retired number's preview frame: its images freed, its slot gone */
static void pv_drop(ftw* w, int frame) {
  int k;
  for(k = 0; k < w->npv && w->pv[k].frame != frame; k++);
  if(k == w->npv) return;
  ft_free_image(&w->pv[k].im);
  ft_free_image(&w->pv[k].clean);
  ft_free_image(&w->pv[k].proxy);
  for(; k + 1 < w->npv; k++) w->pv[k] = w->pv[k + 1];
  w->npv--;
}

/* the ops are refused while the preview is open: the rows are still
 * coming and the job is the stream's (st_on stays set after
 * ftw_stream_end for stream_recut, so st_ended says it is over) */
static int refuse_open_preview(ftw* w) {
  if(w->st_on && !w->st_ended) return fail(w, "the preview is still coming");
  return 0;
}

int ftw_stream_windows(ftw* w, const char* text, size_t n) {
  static ft_job j;
  ft_err e;
  int i, k, got = 0;
  if(!w->has_job) return fail(w, "no strip.job");
  if(ft_parse_job(&j, text, n, &e)) return fail_e(w, &e);
  for(i = 0; i < (int)j.frame_count; i++)
    for(k = 0; k < (int)w->job.frame_count; k++) {
      ft_job_frame* f = &w->job.frames[k];
      if(f->index != j.frames[i].index) continue;
      /* the job's text keeps 0.001 mm: closer is the same window */
      if(fabs(f->along_start_mm - j.frames[i].along_start_mm) > 6e-4 ||
         fabs(f->across_start_mm - j.frames[i].across_start_mm) > 6e-4 ||
         fabs(f->length_mm - j.frames[i].length_mm) > 6e-4 ||
         fabs(f->width_mm - j.frames[i].width_mm) > 6e-4) {
        f->along_start_mm = j.frames[i].along_start_mm;
        f->across_start_mm = j.frames[i].across_start_mm;
        f->length_mm = j.frames[i].length_mm;
        f->width_mm = j.frames[i].width_mm;
        if(stream_recut(w, f->index, &e)) return fail_e(w, &e);
        got++;
      }
    }
  return got;
}

/* ------------------------------------------------------------ queue */

/* micrometres in a millimetre: the queue's window unit */
#define UM_PER_MM 1000.0
/* the band a focus crop scans along at most (mm; focus_band_mm) */
#define FOCUS_BAND_MM 1.0
/* the CCD's colour rows lie this many lines apart at bin 1 */
#define ALIGN_ROWS_AT_BIN1 12
/* a crop's .txt: px and bin within these */
#define CROP_PX_MAX 20000
#define CROP_BIN_MAX 12
/* rule 7's region at its smallest, lines and columns */
#define REGION_MIN 8
/* FNV-1a 32 (a window's name) */
#define FNV_OFFSET 2166136261u
#define FNV_PRIME 16777619u
/* the ledger's stats text, NUL included (ftwebd: 1..159 characters) */
#define STATS_MAX 160
/* the share keys of one window, NUL included */
#define KEYS_MAX 8192

/* mm as the queue's integer micrometres (half away from zero) */
static int32_t to_um(double mm) { return (int32_t)lround(mm * UM_PER_MM); }

/* an offset rounded half away from zero (cli_focus_bracket's) */
static int64_t round_offset(double x) { return (int64_t)round(x); }

/* how far from the curve a focus search may go: +-4 steps, at least
 * FT_BRACKET_MAX_STEPS (the old sweeps' reach) */
static int64_t search_reach(long step) {
  int64_t four = 4 * (int64_t)step;
  return four > FT_BRACKET_MAX_STEPS ? four : FT_BRACKET_MAX_STEPS;
}

/* ft_format_share_metadata's text for the frames of j: group g's
 * included ones (g > 0), else those listed in frames. share: the target
 * px. Its length, or -1 when it does not fit capacity. */
static int share_keys_text(const ft_job* j, int g, const int* frames, int n,
                           double share, char* text, size_t capacity) {
  int32_t length =
    ft_format_share_metadata(text, capacity, j, g, frames, n, share);
  return (size_t)length < capacity ? (int)length : -1;
}

/* The focus crop of group g's window q (spec 2026-11-25 rule 5): a 1 mm
 * band across the group's first included frame that leaves
 * FT_FOCUS_W_MIN_MM inside the window's reach, along at the frame's band
 * with the most grain signal (ft_find_focus_band on the preview's rows:
 * textured, then the most light; the frame's middle when the rows are
 * gone, after a reload); 0 with crop
 * (mm: x, y, w, h), the frame's index and the band's middle along, or
 * -1 when no frame does. */
/* a focus band's lines the grain score needs, after the colour rows'
 * alignment (ALIGN_ROWS_AT_BIN1 / bin lines) and a line each side
 * (hardware 2026-11-25, 6300: 78 lines gave the 248-line peak within
 * 17 steps; a crop's image lines are a third of its ~68 s there) */
#define FOCUS_BAND_LINES 64

/* the focus band's height along at ppi and bin (mm): FOCUS_BAND_LINES and
 * the alignment's, at most FOCUS_BAND_MM */
static double focus_band_mm(double ppi, int bin) {
  double lines =
    FOCUS_BAND_LINES + ALIGN_ROWS_AT_BIN1 / (bin > 0 ? bin : 1) + 2;
  double mm = lines * 25.4 / ppi;
  return ppi > 0 && mm < FOCUS_BAND_MM ? mm : FOCUS_BAND_MM;
}

static int focus_band(const ftw* w, const ft_job* j, int g,
                      const ft_crop_request* q, double crop[4], int* frame,
                      double* band_mm) {
  double a = q->x + FT_FOCUS_X_MARGIN_MM,
         b = q->x + q->w - FT_FOCUS_X_MARGIN_MM;
  int i;
  for(i = 0; i < (int)j->frame_count; i++) {
    const ft_job_frame* f = &j->frames[i];
    double low, high, middle = f->along_start_mm + f->length_mm / 2, score;
    if(!f->is_included || f->group != g) continue;
    low = f->across_start_mm > a ? f->across_start_mm : a;
    high = f->across_start_mm + f->width_mm < b
             ? f->across_start_mm + f->width_mm
             : b;
    if(!(high - low >= FT_FOCUS_W_MIN_MM)) continue;
    if(w->st_t != NULL && w->st_n > 0) {
      double textured = ft_find_focus_band(w->st_t, (int)w->st_n, w->st_px,
                                           &w->st_ax, f, &score);
      if(score > 0) middle = textured;
    }
    double height = focus_band_mm(q->ppi, q->bin);
    crop[0] = low;
    crop[1] = middle - height / 2;
    crop[2] = high - low;
    crop[3] = height;
    *frame = (int)f->index;
    *band_mm = middle;
    return 0;
  }
  return -1;
}

/* How a window finds its focus (spec 2026-11-25). */
typedef enum focus_source {
  /* the prior (rule 2), no crops: the frames do not peek, the window has
   * no room for a crop band, or the history says the crops can go
   * (rule 9) */
  SOURCE_OFFSET,
  /* the peek: a focus search from the prior (rules 3 and 4) */
  SOURCE_SEARCH
} focus_source;

static const char* SOURCES[] = {"offset", "search"};

/* One window's focus as planned. */
typedef struct window_focus {
  focus_source source;
  /* search: its first crops, n of them (1 with a reference, else 2) */
  int n;
  int64_t offsets[2];
  /* the prior: the window scans at it (offset) or the search starts
   * there; the base + this strip's deviation from its nearest measured
   * frame (rule 2) */
  int64_t offset;
  /* rule 2: the holder + bucket's base and where it came from */
  int64_t base;
  ft_focusmap_base_source base_source;
  /* the search's inputs: the bucket's width ratio (0: not measured),
   * the band's reference score (0: none), the bucket's typical in-focus
   * score (0: unknown), the side rule 3 tries first */
  double width;
  double reference;
  double typical;
  int lean;
  /* rule 9 dropped the crops */
  int is_skipped;
  /* a focus crop fits; its band (mm), its frame and middle along */
  int has_band;
  double crop[4];
  int frame;
  double band_mm;
} window_focus;

/* A measured frame's deviation now: its focus - its bucket's base as the
 * map has it now (not as it was then: once the frame's own result is in
 * the base, the deviation shrinks by it, never counted twice). */
static int64_t deviation_now(const ftw* w, const strip_focus* r) {
  int64_t base;
  ft_get_focusmap_base(&w->fm, w->fm_holder, r->bucket, &base);
  return r->offset - base;
}

/* Rule 2's strip deviation for a band at band_mm: the nearest measured
 * frame's (by its band); 0 when none. *lean: the side the strip's
 * deviation moves toward band_mm (the two nearest frames' trend), +1
 * without two. */
static int64_t strip_deviation(const ftw* w, double band_mm, int* lean) {
  int nearest = -1, second = -1;
  *lean = 1;
  for(int i = 0; i < w->sf_n; i++) {
    double d = fabs(w->sf[i].band_mm - band_mm);
    if(nearest < 0 || d < fabs(w->sf[nearest].band_mm - band_mm)) {
      second = nearest;
      nearest = i;
    } else if(second < 0 || d < fabs(w->sf[second].band_mm - band_mm)) {
      second = i;
    }
  }
  if(nearest < 0) return 0;
  int64_t deviation = deviation_now(w, &w->sf[nearest]);
  if(second >= 0 && w->sf[second].band_mm != w->sf[nearest].band_mm) {
    /* the deviation's slope along the strip, carried to band_mm */
    double slope = (double)(deviation - deviation_now(w, &w->sf[second])) /
                   (w->sf[nearest].band_mm - w->sf[second].band_mm);
    double ahead = slope * (band_mm - w->sf[nearest].band_mm);
    *lean = ahead < 0 ? -1 : 1;
  }
  return deviation;
}

/* Rule 3's reference: this frame's own band measured before at this
 * bucket (the same place, within a quarter of the band); 0: none. */
static double strip_reference(const ftw* w, int frame, int32_t bucket,
                              double band_mm) {
  for(int i = 0; i < w->sf_n; i++) {
    const strip_focus* r = &w->sf[i];
    if(r->frame == frame &&
       r->bucket == bucket &&
       fabs(r->band_mm - band_mm) < FOCUS_BAND_MM / 4 &&
       r->top > 0) {
      return r->top;
    }
  }
  return 0;
}

/* the focus of group g's window q (spec 2026-11-25): the prior (rule 2:
 * the holder + bucket's base, plus this strip's deviation); with is_peek
 * (the window's frames peek) and room for a crop band, a search from it
 * (rules 3 and 4), unless the holder's history drops the crops (rule 9).
 */
static void plan_focus(const ftw* w, const ft_job* j, int g,
                       const ft_crop_request* q, long step, int32_t bucket,
                       double scale, bool is_peek, window_focus* f) {
  memset(f, 0, sizeof *f);
  f->has_band = focus_band(w, j, g, q, f->crop, &f->frame, &f->band_mm) == 0;
  f->base_source = ft_get_focusmap_base(&w->fm, w->fm_holder, bucket, &f->base);
  f->offset =
    f->base + (f->has_band ? strip_deviation(w, f->band_mm, &f->lean) : 0);
  f->source = SOURCE_OFFSET;
  if(!is_peek || !f->has_band) return;
  double dof95 = ft_estimate_depth_of_field95(&w->lens, scale, q->bin);
  if(ft_can_skip_focus_crops(&w->fm, w->fm_holder, dof95)) {
    f->is_skipped = 1;
    return;
  }
  f->width = ft_get_focusmap_width(&w->fm, w->fm_holder, bucket);
  f->typical = ft_get_focusmap_typical(&w->fm, w->fm_holder, bucket);
  f->reference = strip_reference(w, f->frame, bucket, f->band_mm);
  ft_focus_search search;
  ft_begin_focus_search(&search, dof95, step, f->offset, f->width, f->reference,
                        f->lean, search_reach(step));
  f->n = (int)ft_get_first_focus_crops(&search, f->offsets);
  f->source = SOURCE_SEARCH;
}

/* group g's frames peek (ftw_plan) */
static int group_peeks(const ft_job* j, int g) {
  int i;
  for(i = 0; i < (int)j->frame_count; i++) {
    if(j->frames[i].is_included &&
       j->frames[i].group == g &&
       j->frames[i].is_peek)
      return 1;
  }
  return 0;
}

/* group g of plan j as one task -> out; the peek is the group's
 * frames' (group_peeks) */
static int task_json(ftw* w, const ft_job* j, const ft_holder* h, int g,
                     const char* strip, int first) {
  static char keys[KEYS_MAX];
  ft_crop_request q;
  int32_t window[4];
  window_focus f;
  double share = j->share_pixels, scale;
  int32_t bucket;
  char name[64], numbers[96];
  size_t length;
  uint32_t hash = FNV_OFFSET;
  long ppi, ppi_max, step;
  int i, n = 0, rc, is_sweep, has_share = 0;

  if(ft_make_share_request(j, h, g, &q) != 0)
    return fail(w, "tasks: a group without a frame");
  /* the queue's ppi is an integer: the nearest, the scale kept at or
   * under the optics' top */
  ppi = lround(q.ppi);
  ppi_max = (long)(FT_SCALE_MAX_PPI / q.bin);
  if(ppi > ppi_max) ppi = ppi_max;
  window[0] = to_um(q.x);
  window[1] = to_um(q.y);
  window[2] = to_um(q.w);
  window[3] = to_um(q.h);
  /* the name: the frames, then the window's numbers hashed */
  snprintf(numbers, sizeof numbers, "%ld,%ld,%ld,%ld,%ld,%d", (long)window[0],
           (long)window[1], (long)window[2], (long)window[3], ppi, q.bin);
  for(i = 0; numbers[i] != 0; i++) {
    hash ^= (unsigned char)numbers[i];
    hash *= FNV_PRIME;
  }
  length = (size_t)snprintf(name, sizeof name, "w");
  for(i = 0; i < (int)j->frame_count; i++) {
    const ft_job_frame* f = &j->frames[i];
    if(!f->is_included || f->group != g) continue;
    /* the group's target: its first included frame's */
    if(has_share == 0) share = ft_get_frame_share_pixels(j, f);
    has_share = 1;
    if(length + 8 >= sizeof name)
      return fail(w, "tasks: too many frames in a window");
    length += (size_t)snprintf(name + length, sizeof name - length, "%s%02u",
                               length > 1 ? "." : "", (unsigned)f->index);
  }
  if(length + 11 >= sizeof name)
    return fail(w, "tasks: too many frames in a window");
  snprintf(name + length, sizeof name - length, "_h%08lx", (unsigned long)hash);
  if(share_keys_text(j, g, NULL, 0, share, keys, sizeof keys) < 0) {
    return fail(w, "tasks: the share keys are too long");
  }

  /* the focus: the holder + bucket's (the task's integer ppi x bin) */
  scale = q.ppi * q.bin;
  step = ft_get_share_focus_step(&w->lens, scale, q.bin);
  bucket = ft_get_focusmap_bucket((double)ppi, q.bin);
  plan_focus(w, j, g, &q, step, bucket, scale, group_peeks(j, g), &f);
  is_sweep = f.source == SOURCE_SEARCH;

  rc = outf(w, "%s{", first ? "" : ",");
  rc = rc ? rc : outf(w, "\"task\":{\"strip\":");
  rc = rc ? rc : out_str(w, strip);
  rc = rc ? rc : outf(w, ",\"kind\":\"share\",\"name\":\"%s\",", name);
  rc = rc ? rc
          : outf(w,
                 "\"window\":{\"x\":%ld,\"y\":%ld,\"w\":%ld,\"h\":%ld,"
                 "\"ppi\":%ld,\"bin\":%d},",
                 (long)window[0], (long)window[1], (long)window[2],
                 (long)window[3], ppi, q.bin);
  if(is_sweep) {
    rc = rc ? rc : outf(w, "\"focus\":{\"sweep\":[");
    for(i = 0; i < f.n && rc == 0; i++) {
      rc = outf(w, "%s%lld", i ? "," : "", (long long)f.offsets[i]);
    }
    rc = rc ? rc
            : outf(w,
                   "],\"crop\":{\"x\":%ld,\"y\":%ld,\"w\":%ld,"
                   "\"h\":%ld}},",
                   (long)to_um(f.crop[0]), (long)to_um(f.crop[1]),
                   (long)to_um(f.crop[2]), (long)to_um(f.crop[3]));
  } else {
    rc = rc ? rc : outf(w, "\"focus\":{\"offset\":%lld},", (long long)f.offset);
  }
  rc = rc ? rc : outf(w, "\"frames\":[");
  for(i = 0, n = 0; i < (int)j->frame_count && rc == 0; i++) {
    const ft_job_frame* f = &j->frames[i];
    if(!f->is_included || f->group != g) continue;
    rc = outf(w, "%s%u", n ? "," : "", (unsigned)f->index);
    n++;
  }
  rc = rc ? rc : outf(w, "],\"then\":\"wait\"},");
  rc = rc ? rc : outf(w, "\"name\":\"%s\",\"keys\":", name);
  rc = rc ? rc : out_str(w, keys);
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
  const ft_job* j = w->has_plan ? &w->plan : NULL;
  const ft_holder* h;
  int g, groups = 0, count = 0, rc, i;
  if(j == NULL) return fail(w, "tasks: no plan");
  if(w->fm_holder[0] == 0) {
    return fail(w, "tasks: no holder picked (the focus map needs it)");
  }
  h = ft_find_holder(j->holder);
  if(h == NULL) return fail(w, "tasks: unknown holder");
  for(i = 0; i < (int)j->frame_count; i++) {
    if(j->frames[i].is_included && j->frames[i].group > groups) {
      groups = j->frames[i].group;
    }
  }
  out_reset(w);
  rc = outf(w, "[");
  for(g = 1; g <= groups && rc == 0; g++) {
    if(ft_get_group_todo(j, g) == 0) continue;
    rc = task_json(w, j, h, g, strip, count == 0);
    count++;
  }
  rc = rc ? rc : outf(w, "]");
  return rc ? -1 : count;
}

int ftw_share_keys(ftw* w, const int* frames, int n, double px) {
  static char keys[KEYS_MAX];
  const ft_job* j = job_now(w);
  int length;
  if(j == NULL) return fail(w, "no strip.job");
  if(n < 1 || !(px > 0)) return fail(w, "keys: frames and a px");
  length = share_keys_text(j, 0, frames, n, px, keys, sizeof keys);
  if(length < 0) return fail(w, "keys: too long");
  out_reset(w);
  return outf(w, "%s", keys);
}

int ftw_sweep_reset(ftw* w) {
  w->sw_n = 0;
  return 0;
}

int ftw_sweep_point(ftw* w, double offset, double sharpness) {
  int64_t o;
  int k;
  if(!isfinite(offset) || offset != floor(offset)) {
    return fail(w, "sweep: an offset is a whole number");
  }
  o = (int64_t)offset;
  if(w->sw_n == SWEEP_MAX) return fail(w, "sweep: too many crops");
  for(k = 0; k < w->sw_n; k++) {
    if(w->sw_off[k] == o) return fail(w, "sweep: an offset twice");
  }
  /* insert sorted by offset (cli_focus_bracket's) */
  for(k = w->sw_n; k > 0 && w->sw_off[k - 1] > o; k--) {
    w->sw_off[k] = w->sw_off[k - 1];
    w->sw_sharp[k] = w->sw_sharp[k - 1];
  }
  w->sw_off[k] = o;
  w->sw_sharp[k] = sharpness;
  w->sw_n++;
  out_reset(w);
  return isfinite(sharpness) ? outf(w, "{\"sharp\":%.6f}", sharpness)
                             : outf(w, "{\"sharp\":null}");
}

/* Columns first..first + count of a scan (raw, its .cal, .faul or NULL,
 * .txt: px, x, bin), all its lines, scored by their grain (spec
 * 2026-11-25): flat-fielded and repaired as develop does (flat_*), the
 * colour rows aligned, the sensor noise of its own calibration taken
 * out (ft_measure_grain_sharpness). At least min_lines lines. 0 with
 * *score, or -1 (said). */
static int score_columns(ftw* w, const unsigned short* raw, size_t raw_n,
                         const unsigned short* cal, size_t cal_n,
                         const char* faul, size_t faul_n, const char* meta,
                         size_t meta_n, long first, long count,
                         size_t min_lines, double* score) {
  wflat f = {0};
  float *t = NULL, *columns = NULL, *dark_pairs = NULL, *white_pairs = NULL;
  ft_err e;
  int rc = -1;
  flat_meta(&f, meta, meta_n);
  if(f.px < 1 || f.px > CROP_PX_MAX || f.bin < 1 || f.bin > CROP_BIN_MAX) {
    return fail(w, "the scan's .txt has no px or bin");
  }
  if(raw == NULL || cal == NULL) return fail(w, "no scan or no calibration");
  size_t lines = raw_n / ((size_t)f.px * 6);
  size_t cal_lines = cal_n / ((size_t)f.px * 6);
  if(cal_lines < 1 || lines < min_lines || lines < 1) {
    return fail(w, "too few lines");
  }
  if(first < 0 || count < 1 || first + count > f.px) {
    return fail(w, "columns outside the scan");
  }
  t = malloc(lines * (size_t)f.px * 3 * sizeof *t);
  dark_pairs = malloc((size_t)f.px * sizeof *dark_pairs);
  white_pairs = malloc((size_t)f.px * sizeof *white_pairs);
  if(t == NULL || dark_pairs == NULL || white_pairs == NULL) {
    fail(w, "out of memory");
    goto out;
  }
  if(flat_begin(w, &f, cal, cal_lines, faul, faul_n)) goto out;
  if(flat_lines(&f, raw, lines, t)) {
    fail(w, "out of memory");
    goto out;
  }
  /* the columns alone (all of them: the lines as they are) */
  columns = t;
  if(first > 0 || count < f.px) {
    columns = malloc(lines * (size_t)count * 3 * sizeof *columns);
    if(columns == NULL) {
      fail(w, "out of memory");
      goto out;
    }
    for(size_t line = 0; line < lines; line++) {
      memcpy(columns + line * (size_t)count * 3,
             t + (line * (size_t)f.px + (size_t)first) * 3,
             (size_t)count * 3 * sizeof *columns);
    }
  }
  lines = ft_align_rgb_rows(columns, (uint32_t)lines, (uint32_t)count,
                            (uint32_t)(ALIGN_ROWS_AT_BIN1 / f.bin));
  if(ft_measure_calibration_noise(cal, (uint32_t)cal_lines, (uint32_t)f.px, 1,
                                  f.dark, f.white, dark_pairs, white_pairs,
                                  &e) != 0) {
    fail_e(w, &e);
    goto out;
  }
  /* the calibration's pairs start at the columns' first */
  *score =
    ft_measure_grain_sharpness(columns, (uint32_t)lines, (uint32_t)count,
                               dark_pairs + first, white_pairs + first, NULL);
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
  wflat f = {0};
  double sharpness;
  flat_meta(&f, meta, meta_n);
  if(score_columns(w, raw, raw_n, cal, cal_n, faul, faul_n, meta, meta_n, 0,
                   f.px, 1, &sharpness) != 0) {
    return -1;
  }
  return ftw_sweep_point(w, offset, sharpness);
}

/* the scores as the ledger's stats: "sharp=<offset>:<score>,..." (as
 * many as fit) */
static void sweep_stats(const ftw* w, char stats[STATS_MAX]) {
  size_t length = (size_t)snprintf(stats, STATS_MAX, "sharp=");
  int k;
  for(k = 0; k < w->sw_n; k++) {
    char one[48];
    int written = snprintf(one, sizeof one, "%s%lld:%.4f", k ? "," : "",
                           (long long)w->sw_off[k], w->sw_sharp[k]);
    if(written < 0 || length + (size_t)written >= STATS_MAX) break;
    memcpy(stats + length, one, (size_t)written + 1);
    length += (size_t)written;
  }
}

/* the focus search (spec 2026-11-25) over the crops scored so far
 * (ftw_sweep_reset, _add, _point): sw_off / sw_sharp into search */
static void search_of(const ftw* w, double ppi, int bin, double centre,
                      double width, double reference, int lean,
                      ft_focus_search* search) {
  double scale = ppi * bin;
  long step = ft_get_share_focus_step(&w->lens, scale, bin);
  double dof95 = ft_estimate_depth_of_field95(&w->lens, scale, bin);
  ft_begin_focus_search(search, dof95, step, round_offset(centre), width,
                        reference, lean, search_reach(step));
  for(int k = 0; k < w->sw_n; k++) {
    ft_add_focus_crop(search, w->sw_off[k], w->sw_sharp[k]);
  }
}

int ftw_search_decide(ftw* w, double ppi, int bin, double centre, double width,
                      double reference, double typical, int lean) {
  char stats[STATS_MAX];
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
  if(w->sw_n > FT_SEARCH_CROPS_MAX) return fail(w, "search: too many crops");
  search_of(w, ppi, bin, centre, width, reference, lean, &search);
  ft_set_focus_typical(&search, typical);
  ft_search_decision d = ft_decide_focus_search(&search);
  double model = ft_get_focus_width_k(search.dof95_steps);
  sweep_stats(w, stats);
  out_reset(w);
  switch(d.outcome) {
    case FT_SEARCH_NEXT:
      rc = outf(w, "{\"next\":%lld,", (long long)d.next_steps);
      break;
    case FT_SEARCH_DONE:
      rc = outf(w, "{\"peak\":%.1f,\"top\":%.6f,\"width\":%.3f,\"crops\":%d,",
                d.peak_steps, d.top_score,
                d.measured_k > 0 && model > 0 ? d.measured_k / model : 0.0,
                w->sw_n);
      break;
    case FT_SEARCH_NONE:
    default:
      rc = outf(w, "{\"none\":");
      rc = rc ? rc : out_str(w, ft_describe_search_why(d.why));
      rc = rc ? rc
              : outf(w, ",\"edge\":%d,", d.why == FT_SEARCH_WHY_REACH ? 1 : 0);
      break;
  }
  rc = rc ? rc : outf(w, "\"step\":%ld,\"stats\":", (long)search.step_steps);
  rc = rc ? rc : out_str(w, stats);
  return rc ? rc : outf(w, "}");
}

int ftw_search_after(ftw* w, double ppi, int bin, double window_offset,
                     double window_score) {
  ft_focus_search search;
  double peak, k, top;
  if(!(ppi > 0) || bin < 1 || !isfinite(window_offset)) {
    return fail(w, "after: ppi, bin and the window's offset");
  }
  search_of(w, ppi, bin, window_offset, 0, 0, 1, &search);
  out_reset(w);
  if(!ft_check_focus_after_scan(&search, round_offset(window_offset),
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

/* ------------------------------------------------------------ strip focus */

int ftw_focus_strip_load(ftw* w, const char* text, size_t n) {
  w->sf_n = 0;
  size_t at = 0;
  while(text != NULL && at < n && w->sf_n < FT_MAX_FRAMES) {
    size_t end = at;
    while(end < n && text[end] != '\n') end++;
    char line[160];
    size_t length = end - at < sizeof line - 1 ? end - at : sizeof line - 1;
    memcpy(line, text + at, length);
    line[length] = 0;
    at = end + 1;
    /* "frame <n> = <band_mm> <bucket> <offset> <top>"; other lines are
     * skipped */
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
    strip_focus* r = &w->sf[w->sf_n++];
    r->frame = (int)frame;
    r->band_mm = values[0];
    r->bucket = (int32_t)values[1];
    r->offset = (int64_t)values[2];
    r->top = values[3];
  }
  return w->sf_n;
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
  /* one record per frame: a frame measured again replaces its record */
  for(i = 0; i < w->sf_n && w->sf[i].frame != frame; i++) {
  }
  if(i == w->sf_n) {
    if(w->sf_n == FT_MAX_FRAMES) return fail(w, "strip focus: full");
    w->sf_n++;
  }
  strip_focus* r = &w->sf[i];
  r->frame = frame;
  r->band_mm = band_mm;
  r->bucket = bucket;
  r->offset = round_offset(offset);
  r->top = top;
  out_reset(w);
  rc = outf(w,
            "# focus per frame (spec 2026-11-25): band_mm bucket offset "
            "top\n");
  for(i = 0; i < w->sf_n && rc == 0; i++) {
    rc = outf(w, "frame %d = %.3f %ld %lld %.6f\n", w->sf[i].frame,
              w->sf[i].band_mm, (long)w->sf[i].bucket,
              (long long)w->sf[i].offset, w->sf[i].top);
  }
  return rc;
}

/* ------------------------------------------------------------ focus map */

int ftw_focusmap_load(ftw* w, const char* text, size_t n) {
  ft_err e;
  if(text == NULL || n == 0) {
    ft_clear_focusmap(&w->fm);
    return 0;
  }
  if(ft_parse_focusmap(&w->fm, text, n, &e) != FT_FOCUSMAP_OK) {
    return fail_e(w, &e);
  }
  return (int)w->fm.trust_count;
}

int ftw_focusmap_unknown(ftw* w) {
  const ft_focusmap* m = &w->fm;
  const char* last = NULL;
  int rc, count = 0;
  out_reset(w);
  rc = outf(w, "[");
  /* the holder + bucket records are in holder order: each holder once */
  for(uint32_t at = 0; rc == 0 && at < m->trust_count; at++) {
    const char* id = m->trusts[at].holder;
    if(last != NULL && strcmp(last, id) == 0) continue;
    last = id;
    /* a holder type: in use, not reported */
    if(ft_find_holder(id) != NULL) continue;
    rc = outf(w, "%s", count ? "," : "");
    rc = rc ? rc : out_str(w, id);
    count++;
  }
  rc = rc ? rc : outf(w, "]");
  return rc ? -1 : count;
}

int ftw_focusmap_use(ftw* w, const char* holder) {
  if(!ft_is_focusmap_holder(holder) || ft_find_holder(holder) == NULL) {
    return fail(w, "focus map: not a holder type");
  }
  memcpy(w->fm_holder, holder, strlen(holder) + 1);
  return 0;
}

int ftw_focusmap_peak(ftw* w, int bucket, double offset, int crops, double miss,
                      double width, double top, int date) {
  ft_focusmap_trust trust;
  char line[FT_FOCUSMAP_PEAKS_LINE_MAX];
  if(w->fm_holder[0] == 0) return fail(w, "focus map: no holder picked");
  if(!isfinite(offset) ||
     !(miss >= 0) ||
     !(width >= 0) ||
     !(top >= 0) ||
     crops < 0) {
    return fail(w, "focus map: offset, crops, miss, width and top");
  }
  ft_focusmap_peak p;
  p.offset = round_offset(offset);
  p.date = (uint32_t)date;
  p.crops = (uint32_t)crops;
  p.miss = (uint32_t)(miss + 0.5);
  p.width_milli = (uint32_t)(width * 1000 + 0.5);
  p.top_millionths = (uint32_t)(top * 1e6 + 0.5);
  switch(ft_record_focusmap_peak(&w->fm, w->fm_holder, bucket, &p, &trust)) {
    case FT_FOCUSMAP_OK:
      ft_format_focusmap_peaks(&trust, line);
      out_reset(w);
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
  dof = ft_estimate_depth_of_field95(&w->lens, bucket, 1);
  is_warned = ft_needs_focus_calibration(&w->fm, bucket, dof, &median);
  results = ft_get_focusmap_median(&w->fm, bucket, &median);
  out_reset(w);
  return outf(w,
              "{\"bucket\":%ld,\"results\":%u,\"median\":%lld,"
              "\"dof95\":%.1f,\"warn\":%d}",
              (long)bucket, (unsigned)results, (long long)median, dof,
              is_warned ? 1 : 0);
}

/* ------------------------------------------------------------ edge check */

static const char* VERDICTS[] = {"none", "learning", "in", "out"};

static void edge_stop(ftw* w) {
  ft_free_edge_scan(&w->eg);
  flat_free(&w->eg_flat);
  w->eg_on = 0;
}

int ftw_edge_begin(ftw* w, int bucket, const unsigned short* cal, size_t cal_n,
                   const char* meta, size_t meta_n, double along_mm,
                   const char* preview_txt, size_t preview_n) {
  long px = meta_key(meta, meta_n, "px"), ppi = meta_key(meta, meta_n, "ppi");
  const ft_focusmap_trust* trust;
  size_t cal_lines;
  ft_err e;
  edge_stop(w);
  if(w->fm_holder[0] == 0) return fail(w, "edge check: no holder picked");
  if(px < 8 || px > CROP_PX_MAX || ppi < 1) {
    return fail(w, "edge check: the window's .txt has no px or ppi");
  }
  if(cal == NULL) return fail(w, "edge check: no calibration");
  cal_lines = cal_n / ((size_t)px * 6);
  if(cal_lines < 1) return fail(w, "edge check: no calibration lines");
  w->eg_flat.px = px;
  if(flat_begin(w, &w->eg_flat, cal, cal_lines, NULL, 0)) {
    edge_stop(w);
    return -1;
  }
  trust = ft_find_focusmap_trust(&w->fm, w->fm_holder, bucket);
  if(ft_begin_edge_scan(&w->eg, (uint32_t)px, (double)ppi, along_mm,
                        trust != NULL ? &trust->edges : NULL, &e) != 0) {
    edge_stop(w);
    return fail_e(w, &e);
  }
  memcpy(w->eg_holder, w->fm_holder, sizeof w->eg_holder);
  w->eg_bucket = bucket;
  w->eg_told = 0;
  w->eg_has_ax = preview_txt != NULL && preview_n > 0;
  if(w->eg_has_ax) preview_axes_of(preview_txt, preview_n, &w->eg_ax);
  w->eg_on = 1;
  return 0;
}

/* the blocks closed since the last call -> out: {"blocks":[{block, mm,
 * at (preview lines; with a preview), edges, spread (um or null),
 * verdict}], "low", "high" (the band, null while learning), "strips"} */
static int edge_out(ftw* w) {
  const ft_edgeband* h = &w->eg.history;
  double low, high;
  int rc, n = 0;
  out_reset(w);
  rc = outf(w, "{\"blocks\":[");
  for(; rc == 0 && w->eg_told < w->eg.count; w->eg_told++, n++) {
    const ft_edge_block* b = &w->eg.blocks[w->eg_told];
    double a = b->block * FT_EDGE_BLOCK_MM, z = a + FT_EDGE_BLOCK_MM;
    rc = outf(w, "%s{\"block\":%ld,\"mm\":[%g,%g],", n ? "," : "",
              (long)b->block, a, z);
    if(rc == 0 && w->eg_has_ax) {
      rc = outf(w, "\"at\":[%.1f,%.1f],",
                (a - w->eg_ax.first_line_mm) / w->eg_ax.mm_per_line,
                (z - w->eg_ax.first_line_mm) / w->eg_ax.mm_per_line);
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
  return rc ? rc : outf(w, "\"strips\":%u}", (unsigned)h->strips);
}

int ftw_edge_lines(ftw* w, const unsigned short* raw, size_t n) {
  /* a line's bytes: px x 3 samples of 2 */
  size_t row = (size_t)w->eg.px * 6, lines;
  float* t;
  if(!w->eg_on) return fail(w, "edge check: not begun");
  lines = n / row;
  if(raw == NULL || n % row != 0) {
    return fail(w, "edge check: not whole lines");
  }
  if(lines > 0) {
    t = malloc(lines * (size_t)w->eg.px * 3 * sizeof *t);
    if(t == NULL) return fail(w, "out of memory");
    flat_lines(&w->eg_flat, raw, lines, t);
    ft_add_edge_lines(&w->eg, t, (uint32_t)lines);
    free(t);
  }
  return edge_out(w);
}

int ftw_edge_end(ftw* w) {
  if(!w->eg_on) return fail(w, "edge check: not begun");
  ft_end_edge_scan(&w->eg);
  return edge_out(w);
}

int ftw_edge_join(ftw* w, int is_new_strip) {
  ft_focusmap_trust written;
  ft_edgeband history;
  const ft_focusmap_trust* trust;
  char line[FT_FOCUSMAP_LINE_MAX];
  uint32_t joined;
  if(!w->eg_on) return fail(w, "edge check: not begun");
  trust = ft_find_focusmap_trust(&w->fm, w->eg_holder, w->eg_bucket);
  if(trust != NULL) {
    history = trust->edges;
  } else {
    memset(&history, 0, sizeof history);
  }
  joined = ft_join_edge_scan(&w->eg, &history, is_new_strip != 0);
  out_reset(w);
  if(joined > 0) {
    if(ft_record_focusmap_edges(&w->fm, w->eg_holder, w->eg_bucket, &history,
                                &written) != FT_FOCUSMAP_OK) {
      edge_stop(w);
      return fail(w, "focus map: the edge history not kept (full)");
    }
    ft_format_focusmap_edges(&written, line);
    outf(w, "%s", line);
  }
  edge_stop(w);
  return (int)joined;
}

/* ------------------------------------------------------------ rule 7 */

int ftw_region_sharpness(ftw* w, const unsigned short* raw, size_t raw_n,
                         const unsigned short* cal, size_t cal_n,
                         const char* faul, size_t faul_n, const char* meta,
                         size_t meta_n, int x0, int nx) {
  double sharpness;
  if(nx < REGION_MIN) return fail(w, "region: outside the scan");
  if(score_columns(w, raw, raw_n, cal, cal_n, faul, faul_n, meta, meta_n, x0,
                   nx, REGION_MIN, &sharpness) != 0) {
    return -1;
  }
  out_reset(w);
  return isfinite(sharpness) ? outf(w, "{\"sharp\":%.6f}", sharpness)
                             : outf(w, "{\"sharp\":null}");
}

int ftw_decode_table(ftw* w, const char* encoding) {
  const uint16_t* table = ft_find_decode_table(encoding);
  int code;
  if(!table) return fail(w, "decode table: unknown encoding");
  out_reset(w);
  if(out_room(w, FT_COMPANDING_CODES * 2)) return fail(w, "out of memory");
  for(code = 0; code < FT_COMPANDING_CODES; code++) {
    /* little-endian: the low 8 bits first, then the high 8 */
    w->out[2 * code] = (unsigned char)(table[code] & 0xff);
    w->out[2 * code + 1] = (unsigned char)(table[code] >> 8);
  }
  w->nout = FT_COMPANDING_CODES * 2;
  return 0;
}

int ftw_dark_offsets(ftw* w, const unsigned char* cal, size_t n,
                     int samples_per_line) {
  ft_companding_dark dark;
  uint16_t offsets[FT_COMPANDING_CHANNELS];
  size_t line, at;
  int c;
  if(samples_per_line <= 0 || samples_per_line % FT_COMPANDING_CHANNELS)
    return fail(w, "dark offsets: bad samples per line");
  line = (size_t)samples_per_line * 2;
  ft_companding_dark_begin(&dark);
  for(at = 0; cal && at + line <= n; at += line)
    ft_companding_dark_take_line(&dark, cal + at, (uint32_t)samples_per_line);
  ft_companding_dark_offsets(&dark, offsets);
  out_reset(w);
  if(out_room(w, FT_COMPANDING_CHANNELS * 2)) return fail(w, "out of memory");
  for(c = 0; c < FT_COMPANDING_CHANNELS; c++) {
    /* little-endian: the low 8 bits first, then the high 8 */
    w->out[2 * c] = (unsigned char)(offsets[c] & 0xff);
    w->out[2 * c + 1] = (unsigned char)(offsets[c] >> 8);
  }
  w->nout = FT_COMPANDING_CHANNELS * 2;
  return 0;
}

/* ------------------------------------------------------------ microcode */

int ftw_microcode_check(ftw* w, const unsigned char* image, size_t n) {
  static const char* RESULTS[] = {"ok", "size", "unknown"};
  ft_microcode_match match =
    ft_check_microcode(image, n, ft_microcode_known, ft_microcode_known_count);
  out_reset(w);
  int rc = outf(w,
                "{\"result\":\"%s\",\"size\":%lu,\"sha256\":\"%s\","
                "\"entry\":",
                RESULTS[match.result], (unsigned long)n, match.sha256);
  if(rc == 0 && match.entry == NULL) rc = outf(w, "null");
  if(rc == 0 && match.entry != NULL) {
    rc = outf(w, "{\"sha256\":\"%s\",\"version\":", match.entry->sha256);
    rc = rc ? rc : out_str(w, match.entry->version);
    rc = rc ? rc : outf(w, ",\"models\":");
    rc = rc ? rc : out_str(w, match.entry->models);
    rc = rc ? rc : outf(w, "}");
  }
  return rc ? rc : outf(w, "}");
}

/* ------------------------------------------------------------ qx */
/* The page's logic in C, one qx_ module each: these only carry their
 * texts out. */

/* text (malloc'd by a qx_ module; NULL: memory ran out) as out, freed */
static int out_take(ftw* w, char* text) {
  if(text == NULL) return fail(w, "out of memory");
  out_reset(w);
  size_t length = strlen(text);
  if(out_room(w, length) != 0) {
    free(text);
    return fail(w, "out of memory");
  }
  memcpy(w->out, text, length + 1);
  w->nout = length;
  free(text);
  return 0;
}

int ftw_scan_state(ftw* w, const char* text, size_t n) {
  return out_take(w, qx_scan_state(text, n));
}

int ftw_scan_check(ftw* w, const char* text, size_t n) {
  return out_take(w, qx_scan_check(text, n));
}

int ftw_job_is_structural(ftw* w, const char* text, size_t n) {
  (void)w;
  return qx_job_text_is_structural(text, n) ? 1 : 0;
}

int ftw_job_changed(ftw* w, const char* was, size_t was_n, const char* now,
                    size_t now_n) {
  return out_take(w, qx_job_text_changed(was, was_n, now, now_n));
}

int ftw_job_with_peeks(ftw* w, const char* text, size_t n, const int* peeks,
                       int count, int default_peek) {
  /* safe: count is the pairs' count, never negative from the page */
  size_t pairs = count > 0 ? (size_t)count : 0;
  return out_take(w, qx_job_text_with_peeks(text, n, (const int32_t*)peeks,
                                            pairs, default_peek));
}

int ftw_dust_model(ftw* w, const unsigned char* bytes, size_t n, int part) {
  qx_dust_model model;
  ft_err error;
  if(qx_dust_model_read(bytes, n, &model, &error) != 0)
    return fail_e(w, &error);
  int rc = 0;
  if(part == 0) {
    rc = out_take(w, qx_dust_model_layout(&model));
  } else {
    size_t length = model.data_count * sizeof *model.data;
    out_reset(w);
    rc = out_room(w, length) != 0 ? fail(w, "out of memory") : 0;
    if(rc == 0) {
      /* the floats' bytes as they lie (little-endian: wasm's, and the
       * page's, which dust.js checks) */
      memcpy(w->out, model.data, length);
      w->nout = length;
    }
  }
  qx_dust_model_free(&model);
  return rc;
}

int ftw_keymaps(ftw* w) { return out_take(w, qx_keymap_json()); }

int ftw_library_state(ftw* w, const char* text, size_t n) {
  return out_take(w, qx_library_state(text, n));
}

int ftw_library_new(ftw* w) { return out_take(w, qx_library_new_text()); }

int ftw_view(ftw* w, const double* numbers, int count) {
  qx_view_input input;
  /* safe: count is the page's numbers' count, never negative from it */
  size_t given = count > 0 ? (size_t)count : 0;
  if(qx_view_input_read(numbers, given, &input) != 0)
    return fail(w, "the view takes 13 numbers");
  qx_view view = qx_view_make(&input);
  double numbers_out[QX_VIEW_NUMBERS];
  qx_view_write(&view, numbers_out);
  out_reset(w);
  if(out_room(w, sizeof numbers_out) != 0) return fail(w, "out of memory");
  /* the doubles' bytes as they lie (little-endian: wasm's, the page's) */
  memcpy(w->out, numbers_out, sizeof numbers_out);
  w->nout = sizeof numbers_out;
  return 0;
}

/* the page's words from the engine's results (qx_texts.c) */

/* out as a new text (malloc'd; NULL: memory ran out) */
static char* texts_out_copy(ftw* w) {
  char* text = malloc(w->nout + 1);
  if(text == NULL) return NULL;
  if(w->nout > 0) memcpy(text, w->out, w->nout);
  text[w->nout] = 0;
  return text;
}

/* a qx_texts result: its text (malloc'd) as out, or its error */
static int texts_out(ftw* w, int32_t rc, char* text, const ft_err* error) {
  if(rc != 0) return fail_e(w, error);
  return out_take(w, text);
}

int ftw_dng_text(ftw* w, const char* words, size_t n, const int* clock,
                 int count) {
  char* text = NULL;
  ft_err error;
  /* safe: count is the clock's fields, never negative from the page */
  size_t fields = count > 0 ? (size_t)count : 0;
  int32_t rc =
    qx_texts_dng(words, n, (const int32_t*)clock, fields, &text, &error);
  return texts_out(w, rc, text, &error);
}

int ftw_day(ftw* w, const int* clock, int count) {
  ft_err error;
  size_t fields = count > 0 ? (size_t)count : 0;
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
  /* unreadable: said, and the map starts empty */
  if(is_read == false) {
    memcpy(load_error, w->err, sizeof load_error);
    if(ftw_focusmap_load(w, NULL, 0) < 0) return -1;
  }
  if(ftw_focusmap_unknown(w) < 0) return -1;
  char* unknown = texts_out_copy(w);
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
    out_reset(w);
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
  char* list = texts_out_copy(w);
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
    out_reset(w);
    return 0;
  }
  if(count != QX_DUST_LEVELS) return fail(w, "dust: not the network's widths");
  uint32_t levels[QX_DUST_LEVELS];
  for(int k = 0; k < QX_DUST_LEVELS; k++) {
    /* safe: the widths come from the engine's own layout, never negative */
    levels[k] = (uint32_t)widths[k];
  }
  char* text = qx_dust_plan(columns, rows, ppi, levels, &error);
  if(text == NULL) return fail_e(w, &error);
  return out_take(w, text);
}

/* ---- qx_words, qx_spool, qx_fields: the update's and the microcode's
 * words, the spool's end, the engine's own texts as JSON ---- */

int ftw_update_view(ftw* w, const char* status, size_t n, const char* running) {
  return out_take(w, qx_words_update_view(status, n, running));
}

int ftw_microcode_status(ftw* w, const char* status, size_t n) {
  return out_take(w, qx_words_microcode_status(status, n));
}

int ftw_microcode_sent(ftw* w, int http_status, const char* answer, size_t n) {
  return out_take(w, qx_words_microcode_sent(http_status, answer, n));
}

int ftw_microcode_picked(ftw* w, const unsigned char* image, size_t n,
                         const char* name) {
  ft_microcode_match match =
    ft_check_microcode(image, n, ft_microcode_known, ft_microcode_known_count);
  return out_take(w, qx_words_microcode_picked(&match, n, name));
}

int ftw_spool_ends_whole(ftw* w, const unsigned char* tail, size_t n) {
  (void)w;
  return qx_spool_ends_whole(tail, n) ? 1 : 0;
}

int ftw_text_fields(ftw* w) { return out_take(w, qx_fields_json(w->text)); }

/* a qx_library_view call: its JSON text out, or its error */
static int out_view(ftw* w, char* (*view)(const char*, size_t, ft_err*),
                    const char* text, size_t n) {
  ft_err error;
  char* said = view(text, n, &error);
  if(said == NULL) return fail_e(w, &error);
  return out_take(w, said);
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

/* ---- qx_plan: the review's planning of its windows */

/* a qx_plan text as out, or its refusal */
static int plan_out(ftw* w, char* text, const ft_err* error) {
  return text == NULL ? fail_e(w, error) : out_take(w, text);
}

int ftw_plan_frames(ftw* w, const char* text, size_t n) {
  qx_plan_sizes sizes;
  ft_err error;
  if(qx_plan_sizes_read(text, n, &sizes, &error) != 0) return fail_e(w, &error);
  int rc = 0;
  out_reset(w);
  if(sizes.is_empty == false) {
    rc = ftw_plan(w, sizes.px, sizes.count ? (const int*)sizes.peeks : NULL,
                  (int)sizes.count);
    if(rc >= 0 && ftw_job_text(w) != 0) rc = -1;
  }
  qx_plan_sizes_free(&sizes);
  return rc;
}

int ftw_plan_dofs(ftw* w, const char* preview_txt, size_t n) {
  ft_err error;
  if(ftw_job_json(w, preview_txt, n) != 0) return -1;
  return plan_out(w, qx_plan_dofs((const char*)w->out, w->nout, &error),
                  &error);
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

/* the crops [[offset, score]] into the sweep anew, each in turn (the
 * first refused one said, the others still in): their best in *best */
static int sweep_replay(ftw* w, const char* text, size_t n, double* best) {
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
  *best = sharp.best;
  qx_plan_sharp_free(&sharp);
  return rc;
}

int ftw_sweep_replay(ftw* w, const char* text, size_t n) {
  double best;
  return sweep_replay(w, text, n, &best);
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
  if(sweep_replay(w, sharp, sharp_n, &best) != 0) return -1;
  /* no band score (NaN): no check */
  if(!isnan(score)) {
    if(ftw_search_after(w, ppi, qx_plan_to_int32(bin),
                        qx_plan_found_offset(found, found_n), score) != 0)
      return -1;
    after = (const char*)w->out;
    after_n = w->nout;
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
  if(ftw_search_decide(w, ppi, qx_plan_to_int32(bin), centre, width, reference,
                       typical, lean) != 0)
    return -1;
  return plan_out(w,
                  qx_plan_answer((const char*)w->out, w->nout, dof, ppi, bin,
                                 what ? what : "", &error),
                  &error);
}

int ftw_frame_names(ftw* w, double frame) {
  return out_take(w, qx_plan_frame_names(frame));
}

int ftw_split_cut(ftw* w, double x, double width, double cut, double tap_frame,
                  double tap_x, double frame) {
  out_reset(w);
  return outf(w, "%.17g",
              qx_plan_split_cut(x, width, cut, tap_frame, tap_x, frame));
}

/* the open scan's record (qx_scan_record.c): a new scan's, its frames
 * changed, read back, a frame's JPEG record */
int ftw_scan_new(ftw* w, const char* args, size_t n) {
  ft_err error = {""};
  char* text = qx_scan_record_new(args, n, FT_VERSION, &error);
  return text == NULL ? fail_e(w, &error) : out_take(w, text);
}

int ftw_scan_change(ftw* w, const char* frames, size_t frames_n,
                    const char* change, size_t change_n) {
  ft_err error = {""};
  char* text =
    qx_scan_record_change(frames, frames_n, change, change_n, &error);
  return text == NULL ? fail_e(w, &error) : out_take(w, text);
}

int ftw_scan_decode(ftw* w, const char* frames, size_t n) {
  ft_err error = {""};
  char* text = qx_scan_record_decode(frames, n, &error);
  return text == NULL ? fail_e(w, &error) : out_take(w, text);
}

int ftw_scan_out(ftw* w, const char* args, size_t n) {
  ft_err error = {""};
  char* text = qx_scan_record_out(args, n, &error);
  return text == NULL ? fail_e(w, &error) : out_take(w, text);
}

int ftw_print_from(ftw* w, const char* scan, size_t n) {
  qx_scan_record_print print;
  ft_err error;
  if(qx_scan_record_print_read(scan, n, &print, &error) != 0)
    return fail_e(w, &error);
  /* the page's calls, in its order; the first refusal is the answer */
  int rc = ftw_print_new(w, print.stock);
  if(rc >= 0 && print.look != NULL) rc = ftw_print_paper(w, print.look);
  for(size_t i = 0; rc >= 0 && i < print.frame_count; i++) {
    const qx_scan_record_print_frame* f = &print.frames[i];
    if(f->has_clicks)
      rc = ftw_print_clicks(w, f->n, f->cmyd[0], f->cmyd[1], f->cmyd[2],
                            f->cmyd[3]);
    if(rc >= 0 && f->has_rotate) rc = ftw_print_rotate(w, f->n, f->rotate);
    if(rc >= 0 && f->name != NULL) rc = ftw_print_set_name(w, f->n, f->name);
  }
  qx_scan_record_print_free(&print);
  return rc < 0 ? -1 : 0;
}

int ftw_queue(ftw* w, const char* call, size_t call_n, const char* text,
              size_t n) {
  (void)call_n;
  ft_err error;
  char* said = qx_queue(call, text, n, &error);
  return said != NULL ? out_take(w, said) : fail_e(w, &error);
}
