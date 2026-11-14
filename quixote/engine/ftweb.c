/* SPDX-License-Identifier: GPL-2.0-or-later */
/* ftweb.h. Browser tier: heap and snprintf, no files. The steps follow
 * ftdev/ (cut: share.c ftdev_cut; print: print.c ftdev_print) call
 * for call, with the files replaced by what they would hold. */
#include "ftweb.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ft_calib.h"
#include "ft_develop.h"
#include "ft_dmax.h"
#include "ft_dng.h"
#include "ft_emulsion.h"
#include "ft_focus.h"
#include "ft_focus_check.h"
#include "ft_focus_text.h"
#include "ft_focusmap.h"
#include "ft_holder.h"
#include "ft_job.h"
#include "ft_output.h"
#include "ft_plan.h"
#include "ft_pm.h"
#include "ft_preview.h"
#include "ft_print.h"
#include "ft_print_file.h"
#include "ft_resize.h"
#include "ft_share.h"
#include "ft_share_cut.h"
#include "ft_share_job.h"
#include "ft_share_print.h"
#include "ft_sharpness.h"
#include "ft_stream_detect.h"
#include "ft_zip.h"

/* the crops one sweep task may score (ftwebd allows 8) */
#define SWEEP_MAX 16

/* a landed frame, as ftdev cut leaves it on disk: the DNG's samples,
 * ppi and noise profile, and the sidecar as read back */
typedef struct {
  int frame, w, h;
  unsigned short* q;
  double ppi;
  int has_noise;
  double noise[6];
  ft_share_sidecar sc;
  ft_image proxy; /* the stats proxy (ftdev print's) */
} wframe;

/* a frame of the preview (strip.raw): its box cut from the developed
 * preview, x along, as a share frame is */
typedef struct {
  int frame;
  ft_image im;
  ft_image proxy;
  int measured; /* roll and pf: its own balance */
  ft_print_roll roll;
  ft_print_frame pf;
} pframe;

struct ftw {
  ft_lens lens;
  ft_job job; /* the preview's: every plan's base */
  int has_job;
  ft_job plan; /* strip.job as planned */
  int has_plan;
  ft_print_file pf;
  int has_print;
  int n;
  wframe f[FT_MAX_FRAMES]; /* by frame number */
  int measured;            /* per-frame balance: each its own */
  ft_print_roll rolls[FT_MAX_FRAMES];
  ft_print_frame pfr[FT_MAX_FRAMES];
  int npv; /* the preview's frames (ftw_preview_load) */
  pframe pv[FT_MAX_FRAMES];
  /* the live bar (ftw_live_begin): the preview's dark and white from its
   * .cal, px x 3 each; live_px 0: not begun */
  float *live_dark, *live_white;
  int live_px;
  /* the streamed preview (ftw_stream_*): rows calibrated as they come,
   * kept (frames are cut from them), fed to the streaming detector */
  int st_on, st_px;
  long st_x;
  ft_axes st_ax;
  float *st_dark, *st_white; /* px x 3 each */
  float* st_prev;            /* the last two flat-fielded raw lines */
  long st_raw;               /* raw lines in */
  float* st_t;               /* RGB-aligned lines: st_n of st_cap */
  long st_n, st_cap;
  int32_t st_faul[3][FT_FAULTY_PIXEL_MAX];
  uint32_t st_fcount[3];
  ft_stream_detector st_det;
  int st_grid;
  /* the whole strip's balance (ftw_strip_print): measured over the rows
   * in hand, again once more have come, the emulsion or the base changed */
  long st_bal_n; /* the rows it was measured over, 0 none */
  const ft_emulsion* st_bal_em;
  int st_bal_base; /* job.has_film_base then */
  ft_print_roll st_roll;
  ft_print_frame st_pf;
  int disp_frame; /* the cached screen copy's frame, 0 none */
  int disp_edge;  /* and the long edge it was asked at */
  ft_image disp;
  /* the focus sweep being scored (ftw_sweep_*): offsets ascending */
  int64_t sw_off[SWEEP_MAX];
  double sw_sharp[SWEEP_MAX];
  int sw_n;
  /* the focus map (ftw_focusmap_*): Sancho's text as the page read it,
   * kept in step with the lines the page PUTs; the holder, the fill-gaps
   * setting and whether the strip was checked (ftw_focusmap_use) */
  ft_focusmap fm;
  char fm_holder[FT_FOCUSMAP_HOLDER_MAX];
  int fm_fill, fm_checked;
  unsigned char* out;
  size_t nout, cap;
  char text[FT_SHARE_TEXT_BYTES];
  char err[sizeof(((ft_err*)0)->message)];
};

static const char* TYPES[] = {"full", "half", "panorama", "partial"};

static void stream_free(ftw* w);
static int stream_recut(ftw* w, int frame, ft_err* e);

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

/* take ownership of b as the out buffer */
static void out_take(ftw* w, unsigned char* b, size_t n) {
  free(w->out);
  w->out = b;
  w->nout = n;
  w->cap = n;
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
  if(w) {
    w->lens = ft_lens_default;
    ft_init_image(&w->disp);
  }
  return w;
}

static void frame_free(wframe* f) {
  free(f->q);
  ft_free_image(&f->proxy);
  memset(f, 0, sizeof *f);
}

static void preview_free(ftw* w) {
  int i;
  for(i = 0; i < w->npv; i++) {
    ft_free_image(&w->pv[i].im);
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
  for(i = 0; i < w->n; i++) frame_free(&w->f[i]);
  preview_free(w);
  stream_free(w);
  free(w->live_dark);
  free(w->live_white);
  ft_free_image(&w->disp);
  free(w->out);
  free(w);
}

const char* ftw_error(const ftw* w) { return w->err; }

const unsigned char* ftw_out(const ftw* w) { return w->out; }

size_t ftw_out_len(const ftw* w) { return w->nout; }

const char* ftw_text(const ftw* w) { return w->text; }

void* ftw_alloc(size_t n) { return malloc(n ? n : 1); }

void ftw_release(void* p) { free(p); }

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
    rc = rc ? rc : outf(w, ",\"mode\":\"%s\"}", MODE[em->mode]);
  }
  return rc ? rc : outf(w, "]");
}

int ftw_resolutions(ftw* w, const double* ppi, int n) {
  /* today's optics limits: the estimator takes them as parameters */
  const ft_optics_limits lim = {FT_SCALE_MIN_PPI, FT_SCALE_MAX_PPI,
                                &ft_lens_default};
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
    rc =
      outf(w, "%s{\"ppi\":%g,\"mp\":%.1f,\"px\":%.0f,\"dmax\":", i ? "," : "",
           ppi[i], mp, ppi[i] * in);
    if(!rc)
      rc = ft_estimate_dmax(&lim, ppi[i], &dmax) ? outf(w, "%.1f}", dmax)
                                                 : outf(w, "null}");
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

/* ------------------------------------------------------------ job */

int ftw_lens(ftw* w, const char* text, size_t n) {
  ft_err e;
  return ft_parse_lens(&w->lens, text, n, &e) ? fail_e(w, &e) : 0;
}

double ftw_dof95(const ftw* w, double scale, int bin) {
  return ft_estimate_depth_of_field95(&w->lens, scale, bin);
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

/* the "key=" line's value in the preview's metadata; -1 if none */
static long meta_key(const char* t, size_t n, const char* key) {
  size_t at = 0, kl = strlen(key);
  long v = -1;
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
      v = atol(b);
    }
    at += len + 1;
  }
  return v;
}

static long preview_x(const char* t, size_t n) { return meta_key(t, n, "x"); }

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
    dof = ftw_dof95(w, c->ppi * ft_get_frame_bin(c), ft_get_frame_bin(c));
  return outf(w,
              "%s{\"n\":%d,\"type\":\"%s\",\"low\":%s,"
              "\"x\":%.1f,\"y\":%.1f,\"w\":%.1f,\"h\":%.1f,"
              "\"px\":%g,\"ppi\":%g,\"group\":%d,\"done\":%s,"
              "\"dof\":%.0f}",
              first ? "" : ",", f->index,
              (unsigned)f->type <= 3 ? TYPES[f->type] : "full",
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
  j = w->job;
  j.frames[i].along_start_mm = ax.first_line_mm + box[0] * ax.mm_per_line;
  j.frames[i].across_start_mm = ax.first_pixel_mm + box[1] * ax.mm_per_pixel;
  j.frames[i].length_mm = box[2] * ax.mm_per_line;
  j.frames[i].width_mm = box[3] * ax.mm_per_pixel;
  if(ft_validate_job(&j, &w->lens, &e)) return fail_e(w, &e);
  w->job = j;
  if(stream_recut(w, frame, &e)) /* a streamed frame: cut again */
    return fail_e(w, &e);
  len = ft_format_job(&j, NULL, 0);
  out_reset(w);
  if(out_room(w, len)) return fail(w, "out of memory");
  ft_format_job(&j, (char*)w->out, len + 1);
  w->nout = len;
  return 0;
}

int ftw_plan(ftw* w, const double* px, int n) {
  static ft_job j;
  const ft_holder* h;
  ft_err e;
  int ng;
  if(!w->has_job) return fail(w, "no strip.job");
  if(n != (int)w->job.frame_count)
    return fail(w, "plan: one size per frame of the job");
  j = w->job;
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
  w->measured = 0;
  pv_unmeasure(w);
  w->disp_frame = 0;
  return 0;
}

int ftw_print_new(ftw* w, const char* emulsion) {
  if(!ft_find_emulsion(emulsion)) return fail(w, "not an emulsion");
  ft_init_print_file(&w->pf, emulsion);
  w->has_print = 1;
  w->measured = 0;
  pv_unmeasure(w);
  w->disp_frame = 0;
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
    /* the turn stays whatever the clicks do */
    ft_set_print_rotation(&pf, w->pf.frames[i].index,
                          w->pf.frames[i].rotation_degrees, &e);
  }
  w->pf = pf;
  w->measured = 0;
  pv_unmeasure(w);
  out_reset(w);
  return outf(w, "%s", em->id) ? -1 : dropped;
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

int ftw_print_name(ftw* w, int frame) {
  if(!w->has_print) return fail(w, "no strip.print");
  out_reset(w);
  return outf(w, "%s", ft_get_print_name(&w->pf, frame));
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

/* ------------------------------------------------------------ frames */

/* the frame's image as ft_read_dng gives the DNG back */
static int frame_image(const wframe* f, ft_image* im, ft_err* e) {
  size_t k, n = (size_t)f->w * f->h * 3;
  ft_init_image(im);
  if(ft_allocate_image(im, f->w, f->h, e)) return -1;
  for(k = 0; k < n; k++) im->pixels[k] = (float)f->q[k] / 65535.0f;
  im->ppi = f->ppi;
  im->has_noise_profile = f->has_noise;
  memcpy(im->noise_profile, f->noise, sizeof im->noise_profile);
  return 0;
}

static int frame_at(const ftw* w, int frame) {
  int i;
  for(i = 0; i < w->n; i++)
    if(w->f[i].frame == frame) return i;
  return -1;
}

/* a cut frame -> wf, as ftdev cut writes it and ftdev print reads it */
static int land(const ft_share_metadata* m, const ft_share_cut_frame* c,
                wframe* wf, ft_err* e) {
  char side[1024];
  ft_image hdr, im, cut;
  size_t k, n = (size_t)c->image.width * c->image.height * 3;
  int len;

  memset(wf, 0, sizeof *wf);
  ft_init_image(&wf->proxy);
  len = ft_format_share_sidecar(side, sizeof side, m, c);
  if(len < 0 || len >= (int)sizeof side) return ft_fail(e, "sidecar too long");
  if(ft_parse_share_sidecar(side, (size_t)len, &wf->sc, e)) return -1;
  wf->frame = wf->sc.frame > 0 ? wf->sc.frame : c->index;
  wf->w = c->image.width;
  wf->h = c->image.height;
  wf->q = malloc(n * sizeof *wf->q);
  if(!wf->q) return ft_fail(e, "out of memory");
  for(k = 0; k < n; k++)
    wf->q[k] = (unsigned short)ft_quantise_dng_sample(c->image.pixels[k]);
  hdr = c->image; /* ppi and noise as stored */
  hdr.pixels = NULL;
  ft_simulate_dng_storage(&hdr);
  wf->ppi = hdr.ppi;
  wf->has_noise = hdr.has_noise_profile;
  memcpy(wf->noise, hdr.noise_profile, sizeof wf->noise);
  /* the stats proxy: ftdev print's load_cut + ft_make_share_proxy */
  if(frame_image(wf, &im, e)) goto bad;
  ft_init_image(&cut);
  if(ft_crop_share_frame(&im, &wf->sc, &cut, e)) {
    ft_free_image(&im);
    goto bad;
  }
  ft_free_image(&im);
  if(ft_make_share_proxy(&cut, &wf->proxy, e)) {
    ft_free_image(&cut);
    goto bad;
  }
  ft_free_image(&cut);
  return 0;
bad:
  frame_free(wf);
  return -1;
}

int ftw_cut(ftw* w, const unsigned short* raw, size_t raw_n,
            const unsigned short* cal, size_t cal_n, const char* faul,
            size_t faul_n, const char* meta, size_t meta_n, const char* defects,
            size_t defects_n) {
  static ft_share_cut_result r;
  static ft_share_metadata m;
  static ft_defects dfx;
  static wframe nf;
  ft_err e;
  int i, j, rc;

  if(ft_parse_share_metadata(meta, meta_n, &m, &e)) return fail_e(w, &e);
  if(defects && ft_parse_defects(defects, defects_n, &dfx, &e))
    return fail_e(w, &e);
  if(!raw || !cal) return fail(w, "no scan or no calibration");
  if(ft_cut_share_frames(raw, (int)(raw_n / ((size_t)m.pixel_count * 6)), cal,
                         (int)(cal_n / ((size_t)m.pixel_count * 6)), faul,
                         faul ? faul_n : 0, defects ? &dfx : NULL, &m, &r, &e))
    return fail_e(w, &e);
  out_reset(w);
  rc = outf(w, "{\"detect_ok\":%d,\"noise_note\":", r.was_detected);
  rc = rc ? rc : out_str(w, r.noise_result ? r.noise_error.message : "");
  rc = rc ? rc : outf(w, ",\"frames\":[");
  for(i = 0; !rc && i < (int)r.frame_count; i++) {
    const ft_share_cut_frame* c = &r.frames[i];
    if(land(&m, c, &nf, &e)) {
      rc = fail_e(w, &e);
      break;
    }
    j = frame_at(w, nf.frame);
    if(j >= 0) {
      frame_free(&w->f[j]);
    } else {
      if(w->n == FT_MAX_FRAMES) {
        frame_free(&nf);
        rc = fail(w, "too many frames");
        break;
      }
      for(j = w->n; j > 0 && w->f[j - 1].frame > nf.frame; j--)
        w->f[j] = w->f[j - 1];
      w->n++;
    }
    w->f[j] = nf;
    if(w->disp_frame == nf.frame) w->disp_frame = 0;
    rc = outf(w,
              "%s{\"frame\":%d,\"estimated\":%d,\"shift_mm\":%.3f,"
              "\"w\":%d,\"h\":%d}",
              i ? "," : "", nf.frame, c->is_estimated, c->shift_mm, c->box[2],
              c->box[3]);
  }
  w->measured = 0;
  i = r.frame_count;
  ft_free_share_cut(&r);
  if(rc) return -1;
  return outf(w, "]}") ? -1 : i;
}

int ftw_frames(const ftw* w, int* frames, int cap) {
  int i;
  for(i = 0; i < w->n && i < cap; i++) frames[i] = w->f[i].frame;
  return w->n;
}

/* ------------------------------------------------------------ prints */

static const ft_emulsion* emulsion(ftw* w) {
  const ft_emulsion* em;
  if(!w->has_print) {
    fail(w, "no strip.print");
    return NULL;
  }
  em = ft_find_emulsion(w->pf.emulsion);
  if(!em) fail(w, "not an emulsion");
  return em;
}

/* per-frame balance: each frame is its own region, measured alone
 * (ft_measure_share_balance) with its own film base (its sidecar's, else
 * estimated from it), as ftdev print does one frame a call */
int ftw_measure(ftw* w) {
  const ft_emulsion* em = emulsion(w);
  float base[3];
  int i, idx[FT_MAX_FRAMES], ni = 0, estimated = 0;
  ft_err e;

  if(!em) return -1;
  if(w->n == 0) return fail(w, "no frames");
  out_reset(w);
  for(i = 0; i < w->n; i++) {
    const wframe* f = &w->f[i];
    if((f->sc.film == FT_FILM_SLIDE) != (em->mode == FT_RENDER_SLIDE)) {
      char m[160];
      snprintf(m, sizeof m, "frame %d is a %s; %s prints %s", f->frame,
               f->sc.film == FT_FILM_SLIDE ? "slide" : "negative", em->id,
               em->mode == FT_RENDER_SLIDE ? "slides" : "negatives");
      return fail(w, m);
    }
  }
  if(job_now(w)) {
    const ft_job* j = job_now(w);
    for(i = 0; i < (int)j->frame_count; i++)
      idx[ni++] = (int)j->frames[i].index;
  } else {
    for(i = 0; i < w->n; i++) idx[ni++] = w->f[i].frame;
  }
  if(ft_count_unknown_print_frames(&w->pf, idx, ni, &e))
    outf(w, "warning: strip.print: %s\n", e.message);
  for(i = 0; i < w->n; i++) {
    const wframe* f = &w->f[i];
    const ft_image* one[1];
    bool was_estimated;
    one[0] = &f->proxy;
    if(ft_choose_share_base(f->sc.film_base_density, f->sc.has_film_base, one,
                            1, em->mode, base, &was_estimated, &e))
      return fail_e(w, &e);
    if(was_estimated) estimated = 1;
    if(ft_measure_share_balance(em, base, &f->proxy, &w->rolls[i], &w->pfr[i],
                                &e))
      return fail_e(w, &e);
  }
  if(estimated)
    outf(w,
         "note: no film_base in the sidecars; estimated from the "
         "frames\n");
  w->measured = 1;
  return 0;
}

/* frame i's JPEG into *jpg, its text into w->text */
static int print_one(ftw* w, int i, unsigned char** jpg, size_t* n) {
  const ft_emulsion* em = emulsion(w);
  const wframe* f = &w->f[i];
  ft_share_print_info info;
  ft_image im;
  ft_err e;
  int rc;
  if(!em) return -1;
  if(frame_image(f, &im, &e)) return fail_e(w, &e);
  rc = ft_print_share_frame(em, &w->rolls[i], &w->pfr[i],
                            ft_get_print_clicks(&w->pf, f->frame),
                            ft_get_print_rotation(&w->pf, f->frame), &im,
                            &f->sc, f->frame, jpg, n, w->text, &info, &e);
  ft_free_image(&im);
  return rc ? fail_e(w, &e) : 0;
}

static int ensure_measured(ftw* w) {
  if(w->measured) return 0;
  return ftw_measure(w);
}

int ftw_jpeg(ftw* w, int frame) {
  unsigned char* jpg;
  size_t n;
  int i = frame_at(w, frame);
  if(i < 0) return fail(w, "no such frame");
  if(ensure_measured(w) || print_one(w, i, &jpg, &n)) return -1;
  out_take(w, jpg, n);
  return 0;
}

/* src (transmittance) printed with em's recipe for roll/fr and clicks k,
 * turned rot degrees, sRGB 8-bit -> out: RGBA rows; *pw x *ph */
static int rgba_out(ftw* w, const ft_emulsion* em, const ft_print_roll* roll,
                    const ft_print_frame* fr, ft_cmyd k, const ft_image* src,
                    int rot, int* pw, int* ph) {
  static ft_print_render pr;
  static ft_output out;
  ft_print_auto a;
  ft_recipe r;
  ft_err e;
  float* px = NULL;
  size_t npx, i;
  int y, rw, rh;
  if(ft_make_print_recipe(em, roll, fr, k, &r, &a, NULL, &e) ||
     ft_compile_print(em, &r, &pr, &e) ||
     ft_compile_output(FT_SPACE_SRGB, FT_GAMUT_SOFT, &out, &e))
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

int ftw_display(ftw* w, int frame, int long_edge, int* pw, int* ph) {
  const ft_emulsion* em;
  ft_err e;
  int i = frame_at(w, frame);
  if(i < 0) return fail(w, "no such frame");
  if(long_edge < 16) return fail(w, "display: too small");
  if(ensure_measured(w) || !(em = emulsion(w))) return -1;
  if(w->disp_frame != frame || w->disp_edge != long_edge) {
    const wframe* f = &w->f[i];
    ft_image im, cut;
    ft_free_image(&w->disp);
    w->disp_frame = 0;
    if(frame_image(f, &im, &e)) return fail_e(w, &e);
    ft_init_image(&cut);
    if(ft_crop_share_frame(&im, &f->sc, &cut, &e)) {
      ft_free_image(&im);
      return fail_e(w, &e);
    }
    ft_free_image(&im);
    if(fit(w, &cut, long_edge, &w->disp)) {
      ft_free_image(&cut);
      return -1;
    }
    ft_free_image(&cut);
    w->disp_frame = frame;
    w->disp_edge = long_edge;
  }
  return rgba_out(w, em, &w->rolls[i], &w->pfr[i],
                  ft_get_print_clicks(&w->pf, frame), &w->disp,
                  ft_get_print_rotation(&w->pf, frame), pw, ph);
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

int ftw_preview_load(ftw* w, const unsigned short* raw, size_t raw_n,
                     const unsigned short* cal, size_t cal_n, const char* faul,
                     size_t faul_n, const char* meta, size_t meta_n) {
  const ft_preview* pm = ft_find_preview("standard");
  const ft_job* j = &w->job;
  long px = meta_key(meta, meta_n, "px"), x = meta_key(meta, meta_n, "x"),
       bin = meta_key(meta, meta_n, "bin");
  ft_develop_options o;
  ft_axes ax;
  ft_err e;
  float* t;
  int i, lines, cl;
  uint32_t nl = 0;

  preview_free(w);
  stream_free(w);
  if(!w->has_job) return fail(w, "no strip.job");
  if(px < 1 || px > 20000 || x < 0 || bin != pm->bin)
    return fail(w, "preview: not a standard preview (px, x, bin=12)");
  if(!raw || !cal) return fail(w, "no scan or no calibration");
  lines = (int)(raw_n / ((size_t)px * 6));
  cl = (int)(cal_n / ((size_t)px * 6));
  memset(&o, 0, sizeof o);
  o.first_pixel = (int)x;
  o.bin = (int)bin;
  t = ft_develop_transmittance(raw, lines, (int)px, cal, cl, faul,
                               faul ? faul_n : 0, &o, &nl, &e);
  if(!t) return fail_e(w, &e);
  ft_get_preview_axes(pm, x, &ax);
  for(i = 0; i < (int)j->frame_count; i++) {
    int rc = cut_pframe(t, nl, (int)px, &ax, &j->frames[i], &w->pv[w->npv], &e);
    if(rc < 0) {
      free(t);
      preview_free(w);
      return fail_e(w, &e);
    }
    w->npv += rc;
  }
  free(t);
  return w->npv;
}

/* preview frame i's own balance (per-frame: measured from the frame
 * alone, locked until its box or the emulsion changes) */
static int preview_measure(ftw* w, const ft_emulsion* em, int i) {
  const ft_job* j = &w->job;
  pframe* p = &w->pv[i];
  const ft_image* one[1];
  float base[3];
  ft_err e;
  if(p->measured) return 0;
  if((j->film == FT_FILM_SLIDE) != (em->mode == FT_RENDER_SLIDE))
    return fail(w, j->film == FT_FILM_SLIDE
                     ? "the strip is slide film; the emulsion prints "
                       "negatives"
                     : "the strip is negative film; the emulsion prints "
                       "slides");
  /* the region is the frame alone; the base the job's, else its own */
  one[0] = &p->proxy;
  if(ft_choose_share_base(j->film_base_density, j->has_film_base, one, 1,
                          em->mode, base, NULL, &e))
    return fail_e(w, &e);
  if(ft_measure_share_balance(em, base, &p->proxy, &p->roll, &p->pf, &e))
    return fail_e(w, &e);
  p->measured = 1;
  return 0;
}

/* a preview frame printed; with_print: strip.print's clicks and turn */
static int preview_rgba(ftw* w, int frame, int long_edge, int with_print,
                        int* pw, int* ph) {
  static const ft_cmyd none;
  const ft_emulsion* em;
  ft_image d;
  int i, rc;
  for(i = 0; i < w->npv && w->pv[i].frame != frame; i++);
  if(i == w->npv) return fail(w, "no such frame in the preview");
  if(long_edge < 16) return fail(w, "display: too small");
  if(!(em = emulsion(w)) ||
     preview_measure(w, em, i) ||
     fit(w, &w->pv[i].im, long_edge, &d))
    return -1;
  rc = rgba_out(w, em, &w->pv[i].roll, &w->pv[i].pf,
                with_print ? ft_get_print_clicks(&w->pf, frame) : none, &d,
                with_print ? ft_get_print_rotation(&w->pf, frame) : 0, pw, ph);
  ft_free_image(&d);
  return rc;
}

int ftw_preview_display(ftw* w, int frame, int long_edge, int* pw, int* ph) {
  return preview_rgba(w, frame, long_edge, 0, pw, ph);
}

int ftw_preview_print(ftw* w, int frame, int long_edge, int* pw, int* ph) {
  return preview_rgba(w, frame, long_edge, 1, pw, ph);
}

int ftw_preview_px(void) { return FT_PREVIEW_PIXEL_COUNT; }

/* a frame's JPEG in the zip: its name, else <base>_frameNN */
static void zip_name(const ftw* w, const char* base, int frame, char* name,
                     size_t cap) {
  const char* nm = w->has_print ? ft_get_print_name(&w->pf, frame) : "";
  if(nm[0])
    snprintf(name, cap, "%s.jpg", nm);
  else
    snprintf(name, cap, "%.120s_frame%02d.jpg", base, frame);
}

int ftw_live_begin(ftw* w, const unsigned short* cal, size_t cal_n, int px) {
  /* a line's bytes: px x 3 samples of 2 */
  size_t row = px > 0 ? (size_t)px * 6 : 0;
  ft_err e;
  free(w->live_dark);
  free(w->live_white);
  w->live_dark = w->live_white = NULL;
  w->live_px = 0;
  if(!cal || !row || cal_n % row || !(cal_n / row))
    return fail(w, "live: no calibration of whole lines");
  w->live_dark = malloc((size_t)px * 3 * sizeof *w->live_dark);
  w->live_white = malloc((size_t)px * 3 * sizeof *w->live_white);
  if(!w->live_dark || !w->live_white) return fail(w, "out of memory");
  /* the dark and white lines by their level, as develop does */
  if(ft_split_calibration(cal, (uint32_t)(cal_n / row), (uint32_t)px,
                          w->live_dark, w->live_white, &e))
    return fail_e(w, &e);
  w->live_px = px;
  return 0;
}

int ftw_live_rows(ftw* w, const unsigned short* raw, size_t n, int px) {
  size_t i, lines = px > 0 ? n / ((size_t)px * 3) : 0;
  unsigned char* o;
  float* t;
  if(px <= 0 || n % ((size_t)px * 3) || !lines) {
    snprintf(w->err, sizeof w->err, "live: not whole lines of %d px", px);
    return -1;
  }
  if(w->live_px != px) return fail(w, "live: no calibration for these lines");
  t = malloc(n * sizeof *t);
  out_reset(w);
  if(!t || out_room(w, lines * (size_t)px * 4)) {
    free(t);
    return fail(w, "out of memory");
  }
  /* (raw - dark) / (white - dark), clamped: the film as scanned */
  ft_apply_flat_field(raw, (uint32_t)lines, (uint32_t)px, w->live_dark,
                      w->live_white, t);
  o = w->out;
  for(i = 0; i < n; i++) {
    *o++ = (unsigned char)(pow(t[i], 1 / 2.2) * 255 + 0.5);
    if(i % 3 == 2) *o++ = 255;
  }
  free(t);
  w->nout = lines * (size_t)px * 4;
  return (int)lines;
}

/* the whole strip's own balance: the region is every row the stream has
 * (all its frames and what lies between, not one frame's crop); the base
 * the job's (the stream's first frame's), else estimated from the strip */
static int strip_measure(ftw* w, const ft_emulsion* em) {
  const ft_job* j = &w->job;
  const ft_image* one[1];
  ft_image strip, proxy;
  float base[3];
  ft_err e;
  int rc;
  if(w->st_bal_n == w->st_n &&
     w->st_bal_em == em &&
     w->st_bal_base == j->has_film_base)
    return 0;
  if((j->film == FT_FILM_SLIDE) != (em->mode == FT_RENDER_SLIDE))
    return fail(w, j->film == FT_FILM_SLIDE
                     ? "the strip is slide film; the emulsion prints "
                       "negatives"
                     : "the strip is negative film; the emulsion prints "
                       "slides");
  ft_init_image(&strip);
  strip.width = (uint32_t)w->st_px;
  strip.height = (uint32_t)w->st_n;
  strip.pixels = w->st_t;
  ft_init_image(&proxy);
  if(ft_make_share_proxy(&strip, &proxy, &e)) return fail_e(w, &e);
  one[0] = &proxy;
  rc = ft_choose_share_base(j->film_base_density, j->has_film_base, one, 1,
                            em->mode, base, NULL, &e) ||
       ft_measure_share_balance(em, base, &proxy, &w->st_roll, &w->st_pf, &e);
  ft_free_image(&proxy);
  if(rc) return fail_e(w, &e);
  w->st_bal_n = w->st_n;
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

/* ------------------------------------------------------------ stream */

static void stream_free(ftw* w) {
  free(w->st_dark);
  free(w->st_white);
  free(w->st_prev);
  free(w->st_t);
  ft_free_stream_detector(&w->st_det);
  w->st_dark = w->st_white = w->st_prev = w->st_t = NULL;
  w->st_on = 0;
  w->st_n = w->st_cap = w->st_raw = w->st_bal_n = 0;
}

int ftw_stream_begin(ftw* w, const unsigned short* cal, size_t cal_n,
                     const char* faul, size_t faul_n, const char* meta,
                     size_t meta_n, int slide) {
  const ft_preview* pm = ft_find_preview("standard");
  const ft_holder* h = ft_find_holder("24x217");
  long px = meta_key(meta, meta_n, "px"), x = meta_key(meta, meta_n, "x"),
       bin = meta_key(meta, meta_n, "bin");
  ft_film film = slide ? FT_FILM_SLIDE : FT_FILM_NEGATIVE;
  ft_err e;
  int i;

  stream_free(w);
  preview_free(w);
  if(px < 1 || px > 20000 || x < 0 || bin != pm->bin)
    return fail(w, "stream: not a standard preview (px, x, bin=12)");
  if(!cal) return fail(w, "stream: no calibration yet");
  w->st_dark = malloc((size_t)px * 3 * sizeof *w->st_dark);
  w->st_white = malloc((size_t)px * 3 * sizeof *w->st_white);
  w->st_prev = malloc((size_t)px * 6 * sizeof *w->st_prev);
  if(!w->st_dark || !w->st_white || !w->st_prev) {
    stream_free(w);
    return fail(w, "out of memory");
  }
  if(ft_split_calibration(cal, (int)(cal_n / ((size_t)px * 6)), (int)px,
                          w->st_dark, w->st_white, &e)) {
    stream_free(w);
    return fail_e(w, &e);
  }
  for(i = 0; i < 3; i++) w->st_fcount[i] = 0;
  if(faul) ft_parse_faulty_pixels(faul, faul_n, w->st_faul, w->st_fcount);
  ft_get_preview_axes(pm, x, &w->st_ax);
  if(ft_init_stream_detector(&w->st_det, &w->st_ax, (int)px, film, h, &e)) {
    stream_free(w);
    return fail_e(w, &e);
  }
  w->st_px = (int)px;
  w->st_x = x;
  w->st_on = 1;
  w->st_grid = 0;
  /* the base job: the stream's frames as they seal */
  memset(&w->job, 0, sizeof w->job);
  snprintf(w->job.holder, sizeof w->job.holder, "%s", h->name);
  w->job.film = film;
  w->job.focus_mode = FT_FOCUS_SHIFTED;
  w->has_job = 1;
  w->has_plan = 0;
  return 0;
}

/* detector frame f into the base job (as ft_detect's go:
 * ft_convert_layout_to_job) and cut from the rows in hand */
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
  ft_convert_layout_to_job(&L, h, w->job.film, 2000, 0, &j);
  if(w->job.frame_count == FT_MAX_FRAMES || w->npv == FT_MAX_FRAMES)
    return ft_fail(e, "stream: too many frames");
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
  ft_apply_flat_field(raw, (int)lines, w->st_px, w->st_dark, w->st_white, ff);
  if(lines && ft_repair_faulty_pixels(ff, (int)lines, w->st_px, w->st_faul,
                                      w->st_fcount, (int)w->st_x, 12)) {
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
      while(w->job.frame_count < w->st_det.frame_count)
        if(stream_seal(w, &w->st_det.frames[w->job.frame_count], &e)) {
          free(ff);
          return fail_e(w, &e);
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
  while(w->job.frame_count < w->st_det.frame_count)
    if(stream_seal(w, &w->st_det.frames[w->job.frame_count], &e))
      return fail_e(w, &e);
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
    ft_free_image(&w->pv[k].proxy);
  } else if(w->npv < FT_MAX_FRAMES) {
    k = w->npv;
  } else {
    return 0;
  }
  if(cut_pframe(w->st_t, (int)w->st_n, w->st_px, &w->st_ax, &w->job.frames[i],
                &w->pv[k], e) < 0)
    return -1;
  if(k == w->npv && w->pv[k].frame == frame)
    w->npv++;
  else if(w->pv[k].frame != frame) { /* off the preview now: gone */
    for(; k + 1 < w->npv; k++) w->pv[k] = w->pv[k + 1];
    w->npv--;
  }
  w->disp_frame = 0;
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
/* the crops of a first sweep: nothing saved; a check above the saved
 * scale (cli_scan_share: FOCUS_N, and the 3-crop check) */
#define SWEEP_FULL 5
#define SWEEP_CHECK 3
/* the band a focus crop scans along, centred on its frame (mm) */
#define FOCUS_BAND_MM 1.0
/* (max - min) / max below this: a flat response (cli_focus_bracket's) */
#define SWEEP_MIN_CONTRAST 0.03
/* the CCD's colour rows lie this many lines apart at bin 1 */
#define ALIGN_ROWS_AT_BIN1 12
/* a crop's .txt: px and bin within these */
#define CROP_PX_MAX 20000
#define CROP_BIN_MAX 12
/* FNV-1a 32 (a window's name) */
#define FNV_OFFSET 2166136261u
#define FNV_PRIME 16777619u
/* the ledger's stats text, NUL included (ftwebd: 1..159 characters) */
#define STATS_MAX 160
/* the share keys of one window, NUL included */
#define KEYS_MAX 8192
/* a strip.focus line, NUL included */
#define FOCUS_LINE_MAX 128

/* The strip's last measured focus (strip.focus). */
typedef struct saved_focus {
  /* both keys were there */
  int is_saved;
  /* the offset from the curve (tandem steps) and the scale (ppi x bin)
   * it was measured at */
  int64_t offset;
  double scale;
} saved_focus;

/* mm as the queue's integer micrometres (half away from zero) */
static int32_t to_um(double mm) { return (int32_t)lround(mm * UM_PER_MM); }

/* an offset rounded half away from zero (cli_focus_bracket's) */
static int64_t round_offset(double x) {
  return (int64_t)(x < 0 ? x - 0.5 : x + 0.5);
}

/* strip.focus: "offset = N" and "scale = S" lines (others, as when =,
 * are the reader's); both or neither. 0, or -1 (said) */
static int read_saved_focus(ftw* w, const char* text, size_t n,
                            saved_focus* saved) {
  size_t at = 0;
  int has_offset = 0, has_scale = 0;
  memset(saved, 0, sizeof *saved);
  while(text != NULL && at < n) {
    const char* start = text + at;
    const char* newline = memchr(start, '\n', n - at);
    size_t length = newline != NULL ? (size_t)(newline - start) : n - at;
    char line[FOCUS_LINE_MAX], *end;
    at += length + 1;
    if(length == 0) continue;
    if(length >= sizeof line) return fail(w, "strip.focus: a line too long");
    memcpy(line, start, length);
    line[length] = 0;
    if(strncmp(line, "offset = ", 9) == 0) {
      long long value = strtoll(line + 9, &end, 10);
      if(end == line + 9 || *end != 0) {
        return fail(w, "strip.focus: offset is not a whole number");
      }
      saved->offset = value;
      has_offset = 1;
    } else if(strncmp(line, "scale = ", 8) == 0) {
      double value = strtod(line + 8, &end);
      if(end == line + 8 || *end != 0 || !(value > 0) || !isfinite(value)) {
        return fail(w, "strip.focus: scale is not a positive number");
      }
      saved->scale = value;
      has_scale = 1;
    }
  }
  if(has_offset != has_scale) {
    return fail(w, "strip.focus: needs offset and scale together");
  }
  saved->is_saved = has_offset;
  return 0;
}

/* n offsets step apart centred on centre, the whole sweep inside
 * +-max(its span, FT_BRACKET_MAX_STEPS) (cli_focus_bracket's clamp) */
static void sweep_offsets(int64_t centre, long step, int n, int64_t* out) {
  int64_t span = (int64_t)(n - 1) * step;
  int64_t limit = span > FT_BRACKET_MAX_STEPS ? span : FT_BRACKET_MAX_STEPS;
  int64_t low = centre - (int64_t)(n / 2) * step;
  int i;
  if(low < -limit) low = -limit;
  if(low + span > limit) low = limit - span;
  for(i = 0; i < n; i++) out[i] = low + (int64_t)i * step;
}

/* ft_write_share_metadata's text (ft_share_cut_io.c, stdio, not the
 * browser tier) for the frames of j: group g's included ones (g > 0),
 * else those listed in frames. share: the target px. Its length, or -1
 * when it does not fit capacity. */
static int share_keys_text(const ft_job* j, int g, const int* frames, int n,
                           double share, char* text, size_t capacity) {
  size_t length = 0;
  int i, k, written;
  written =
    snprintf(text, capacity, "film=%s\nholder=%s\nshare=%g\nhf_half_res=%d\n",
             j->film == FT_FILM_SLIDE ? "slide" : "negative", j->holder, share,
             j->half_frames_at_full_frame_ppi ? 1 : 0);
  if(written < 0 || (size_t)written >= capacity) return -1;
  length = (size_t)written;
  if(j->has_film_base) {
    written = snprintf(text + length, capacity - length,
                       "film_base=%.4f %.4f %.4f\n", j->film_base_density[0],
                       j->film_base_density[1], j->film_base_density[2]);
    if(written < 0 || (size_t)written >= capacity - length) return -1;
    length += (size_t)written;
  }
  for(i = 0; i < (int)j->frame_count; i++) {
    const ft_job_frame* f = &j->frames[i];
    int is_picked = 0;
    if(g > 0) {
      is_picked = f->is_included && f->group == g;
    } else {
      for(k = 0; k < n; k++) is_picked |= frames[k] == (int)f->index;
    }
    /* the cast to unsigned also catches values below 0 */
    if(is_picked == 0 || (unsigned)f->type > 3) continue;
    written = snprintf(text + length, capacity - length,
                       "share_frame=%u %s %.3f %.3f %.3f %.3f\n",
                       (unsigned)f->index, TYPES[f->type], f->along_start_mm,
                       f->length_mm, f->across_start_mm, f->width_mm);
    if(written < 0 || (size_t)written >= capacity - length) return -1;
    length += (size_t)written;
  }
  return (int)length;
}

/* The focus crop of group g's window q: a 1 mm band at the centre of the
 * group's first included frame that leaves FT_FOCUS_W_MIN_MM inside the
 * window's reach (cli_share_focus); 0 with crop (mm: x, y, w, h), or -1
 * when no frame does. */
static int focus_band(const ft_job* j, int g, const ft_crop_request* q,
                      double crop[4]) {
  double a = q->x + FT_FOCUS_X_MARGIN_MM,
         b = q->x + q->w - FT_FOCUS_X_MARGIN_MM;
  int i;
  for(i = 0; i < (int)j->frame_count; i++) {
    const ft_job_frame* f = &j->frames[i];
    double low, high;
    if(!f->is_included || f->group != g) continue;
    low = f->across_start_mm > a ? f->across_start_mm : a;
    high = f->across_start_mm + f->width_mm < b
             ? f->across_start_mm + f->width_mm
             : b;
    if(!(high - low >= FT_FOCUS_W_MIN_MM)) continue;
    crop[0] = low;
    crop[1] = f->along_start_mm + f->length_mm / 2 - FOCUS_BAND_MM / 2;
    crop[2] = high - low;
    crop[3] = FOCUS_BAND_MM;
    return 0;
  }
  return -1;
}

/* the last block of a window ending at end_mm (the end itself is the
 * next window's) */
static int32_t last_block(double end_mm) {
  return (int32_t)ceil(end_mm / FT_FOCUSMAP_BLOCK_MM) - 1;
}

/* Map mode (decision 5): a 1 mm band inside the window's centre block,
 * on an included frame of group g that leaves FT_FOCUS_W_MIN_MM across,
 * centred as near the window's centre along as it fits. 0 with crop
 * (mm: x, y, w, h), or -1 when no frame covers 1 mm of the block. */
static int focus_band_centre(const ft_job* j, int g, const ft_crop_request* q,
                             double crop[4]) {
  double a = q->x + FT_FOCUS_X_MARGIN_MM,
         b = q->x + q->w - FT_FOCUS_X_MARGIN_MM;
  double centre = q->y + q->h / 2, best = HUGE_VAL;
  int32_t block = ft_get_focusmap_block(centre);
  double block_low = block * FT_FOCUSMAP_BLOCK_MM,
         block_high = block_low + FT_FOCUSMAP_BLOCK_MM;
  int i, rc = -1;
  if(block < 0) return -1;
  for(i = 0; i < (int)j->frame_count; i++) {
    const ft_job_frame* f = &j->frames[i];
    double low, high, along_low, along_high, c;
    if(!f->is_included || f->group != g) continue;
    low = f->across_start_mm > a ? f->across_start_mm : a;
    high = f->across_start_mm + f->width_mm < b
             ? f->across_start_mm + f->width_mm
             : b;
    if(!(high - low >= FT_FOCUS_W_MIN_MM)) continue;
    along_low = f->along_start_mm > block_low ? f->along_start_mm : block_low;
    along_high = f->along_start_mm + f->length_mm < block_high
                   ? f->along_start_mm + f->length_mm
                   : block_high;
    if(!(along_high - along_low >= FOCUS_BAND_MM)) continue;
    c = centre;
    if(c < along_low + FOCUS_BAND_MM / 2) c = along_low + FOCUS_BAND_MM / 2;
    if(c > along_high - FOCUS_BAND_MM / 2) c = along_high - FOCUS_BAND_MM / 2;
    if(!(fabs(c - centre) < best)) continue;
    best = fabs(c - centre);
    crop[0] = low;
    crop[1] = c - FOCUS_BAND_MM / 2;
    crop[2] = high - low;
    crop[3] = FOCUS_BAND_MM;
    rc = 0;
  }
  return rc;
}

/* How a window finds its focus. */
typedef enum focus_source {
  /* the map's cell at the window's centre block */
  SOURCE_MAP,
  /* the bow fit over the measured blocks (fill gaps on): interpolated */
  SOURCE_FILL,
  /* the strip's first window: 3 crops around its cell (spec 5) */
  SOURCE_CHECK,
  /* a sweep: no usable cell, or (today's rule) nothing saved or a
   * check above the saved scale */
  SOURCE_SWEEP,
  /* strip.focus carried (today's rule: no cell at this bucket) */
  SOURCE_STRIP
} focus_source;

static const char* SOURCES[] = {"map", "fill", "check", "sweep", "strip"};

/* One window's focus as planned. */
typedef struct window_focus {
  focus_source source;
  /* the window's centre block */
  int32_t block;
  /* sweep, check: the crops, n of them */
  int n;
  int64_t offsets[SWEEP_FULL];
  /* map, fill, strip, check: the offset the window scans at */
  int64_t offset;
  /* check: the cell checked */
  int64_t cell;
  /* a focus crop fits; its band (mm) and the block under its centre
   * (-1: none) */
  int has_band;
  double crop[4];
  int32_t crop_block;
} window_focus;

/* the focus of group g's window q (spec 2, 4, 5; decisions 4, 5, 7) */
static void plan_focus(const ftw* w, const ft_job* j, int g,
                       const ft_crop_request* q, long step, int32_t bucket,
                       const saved_focus* saved, double scale, int first,
                       window_focus* f) {
  const ft_focusmap_cell* cell;
  int64_t filled;
  int is_map = ft_has_focusmap_bucket(&w->fm, w->fm_holder, bucket);
  int is_measured;
  memset(f, 0, sizeof *f);
  f->block = ft_get_focusmap_block(q->y + q->h / 2);
  f->has_band = is_map && focus_band_centre(j, g, q, f->crop) == 0;
  if(!f->has_band) f->has_band = focus_band(j, g, q, f->crop) == 0;
  f->crop_block =
    f->has_band ? ft_get_focusmap_block(f->crop[1] + f->crop[3] / 2) : -1;
  if(!is_map) {
    /* cli_scan_share's rule on the saved offset */
    if(saved->is_saved && scale <= saved->scale * FT_SHARE_FOCUS_RECHECK) {
      f->source = SOURCE_STRIP;
      f->offset = saved->offset;
      return;
    }
    f->source = SOURCE_SWEEP;
    f->n = saved->is_saved ? SWEEP_CHECK : SWEEP_FULL;
    sweep_offsets(saved->is_saved ? saved->offset : 0, step, f->n, f->offsets);
    return;
  }
  cell = ft_find_focusmap_cell(&w->fm, w->fm_holder, bucket, f->block);
  is_measured = cell != NULL && !cell->is_suspect;
  if(is_measured && first && !w->fm_checked && f->crop_block == f->block) {
    f->source = SOURCE_CHECK;
    f->cell = cell->offset;
    f->offset = cell->offset;
    f->n = SWEEP_CHECK;
    sweep_offsets(cell->offset, step, SWEEP_CHECK, f->offsets);
    return;
  }
  if(is_measured) {
    f->source = SOURCE_MAP;
    f->offset = cell->offset;
    return;
  }
  if(w->fm_fill && ft_fill_focusmap_gap(&w->fm, w->fm_holder, bucket, f->block,
                                        &filled) == 0) {
    f->source = SOURCE_FILL;
    f->offset = filled;
    return;
  }
  f->source = SOURCE_SWEEP;
  f->n = SWEEP_FULL;
  sweep_offsets(0, step, SWEEP_FULL, f->offsets);
}

/* group g of plan j as one task (or a "none") -> out */
static int task_json(ftw* w, const ft_job* j, const ft_holder* h, int g,
                     const char* strip, const char* kind,
                     const saved_focus* saved, int first) {
  static char keys[KEYS_MAX];
  ft_crop_request q;
  int32_t window[4];
  window_focus f;
  double share = j->share_pixels, scale, dof;
  int32_t bucket;
  int64_t spread, curl;
  char name[64], numbers[96];
  size_t length;
  uint32_t hash = FNV_OFFSET;
  long ppi, ppi_max, step;
  int i, n = 0, rc, is_sweep, has_band, has_share = 0;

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

  /* the focus: the map's rule when this holder has a cell at the
   * window's bucket (the task's integer ppi x bin), else cli_scan_share's
   * on the saved offset; and the curl warning (spec 2) */
  scale = q.ppi * q.bin;
  step = ft_get_share_focus_step(&w->lens, scale, q.bin);
  bucket = ft_get_focusmap_bucket((double)ppi, q.bin);
  plan_focus(w, j, g, &q, step, bucket, saved, scale, first, &f);
  is_sweep = f.source == SOURCE_SWEEP || f.source == SOURCE_CHECK;
  has_band = f.has_band;
  /* a bucket-level rule: DOF95 at the bucket's scale, bin 1 (decision 6) */
  dof = ft_estimate_depth_of_field95(&w->lens, bucket, 1);
  spread =
    ft_get_focusmap_spread(&w->fm, w->fm_holder, bucket,
                           ft_get_focusmap_block(q.y), last_block(q.y + q.h));
  curl = spread > dof / 2 ? spread : 0;

  rc = outf(w, "%s{", first ? "" : ",");
  if(is_sweep && !has_band) {
    rc = rc ? rc
            : outf(w,
                   "\"none\":\"no frame of the window leaves %g mm across "
                   "for a focus crop\",",
                   FT_FOCUS_W_MIN_MM);
  } else {
    rc = rc ? rc : outf(w, "\"task\":{\"strip\":");
    rc = rc ? rc : out_str(w, strip);
    rc = rc ? rc : outf(w, ",\"kind\":\"%s\",\"name\":\"%s\",", kind, name);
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
      rc =
        rc ? rc : outf(w, "\"focus\":{\"offset\":%lld},", (long long)f.offset);
    }
    rc = rc ? rc : outf(w, "\"frames\":[");
    for(i = 0, n = 0; i < (int)j->frame_count && rc == 0; i++) {
      const ft_job_frame* f = &j->frames[i];
      if(!f->is_included || f->group != g) continue;
      rc = outf(w, "%s%u", n ? "," : "", (unsigned)f->index);
      n++;
    }
    rc = rc ? rc : outf(w, "],\"then\":\"wait\"},");
  }
  rc = rc ? rc : outf(w, "\"name\":\"%s\",\"keys\":", name);
  rc = rc ? rc : out_str(w, keys);
  rc = rc ? rc
          : outf(w,
                 ",\"scale\":%g,\"step\":%ld,\"n\":%d,\"source\":\"%s\","
                 "\"bucket\":%ld,\"block\":%ld,\"crop_block\":%ld,"
                 "\"curl\":%lld",
                 scale, step, f.n, SOURCES[f.source], (long)bucket,
                 (long)f.block, (long)f.crop_block, (long long)curl);
  if(f.source == SOURCE_CHECK) {
    rc = rc ? rc : outf(w, ",\"cell\":%lld", (long long)f.cell);
  }
  if(!is_sweep || f.source == SOURCE_CHECK) {
    rc = rc ? rc : outf(w, ",\"scan\":%lld", (long long)f.offset);
  }
  return rc ? rc : outf(w, "}");
}

int ftw_tasks(ftw* w, const char* strip, const char* kind, const char* focus,
              size_t focus_n) {
  const ft_job* j = w->has_plan ? &w->plan : NULL;
  const ft_holder* h;
  saved_focus saved;
  int g, groups = 0, count = 0, rc, i;
  if(j == NULL) return fail(w, "tasks: no plan");
  if(strcmp(kind, "share") != 0 && strcmp(kind, "archive") != 0) {
    return fail(w, "tasks: kind is share or archive");
  }
  if(w->fm_holder[0] == 0) {
    return fail(w, "tasks: no holder picked (the focus map needs it)");
  }
  h = ft_find_holder(j->holder);
  if(h == NULL) return fail(w, "tasks: unknown holder");
  if(read_saved_focus(w, focus, focus_n, &saved) != 0) return -1;
  for(i = 0; i < (int)j->frame_count; i++) {
    if(j->frames[i].is_included && j->frames[i].group > groups) {
      groups = j->frames[i].group;
    }
  }
  out_reset(w);
  rc = outf(w, "[");
  for(g = 1; g <= groups && rc == 0; g++) {
    if(ft_get_group_todo(j, g) == 0) continue;
    rc = task_json(w, j, h, g, strip, kind, &saved, count == 0);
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

int ftw_sweep_add(ftw* w, double offset, const unsigned short* raw,
                  size_t raw_n, const unsigned short* cal, size_t cal_n,
                  const char* faul, size_t faul_n, const char* meta,
                  size_t meta_n) {
  long px = meta_key(meta, meta_n, "px"), x = meta_key(meta, meta_n, "x"),
       bin = meta_key(meta, meta_n, "bin");
  size_t lines, cal_lines;
  float *dark = NULL, *white = NULL, *t = NULL;
  double sharpness;
  ft_err e;
  int rc = -1;
  if(px < 1 || px > CROP_PX_MAX || bin < 1 || bin > CROP_BIN_MAX) {
    return fail(w, "sweep: the crop's .txt has no px or bin");
  }
  if(raw == NULL || cal == NULL) return fail(w, "no scan or no calibration");
  lines = raw_n / ((size_t)px * 6);
  cal_lines = cal_n / ((size_t)px * 6);
  if(lines < 1 || cal_lines < 1) return fail(w, "sweep: an empty crop");
  dark = malloc((size_t)px * 3 * sizeof *dark);
  white = malloc((size_t)px * 3 * sizeof *white);
  t = malloc(lines * (size_t)px * 3 * sizeof *t);
  if(dark == NULL || white == NULL || t == NULL) {
    fail(w, "out of memory");
    goto out;
  }
  if(ft_split_calibration(cal, (uint32_t)cal_lines, (uint32_t)px, dark, white,
                          &e) != 0) {
    fail_e(w, &e);
    goto out;
  }
  ft_apply_flat_field(raw, (uint32_t)lines, (uint32_t)px, dark, white, t);
  if(faul != NULL && x >= 0) {
    int32_t faulty[3][FT_FAULTY_PIXEL_MAX];
    uint32_t count[3];
    ft_parse_faulty_pixels(faul, faul_n, faulty, count);
    if(ft_repair_faulty_pixels(t, (uint32_t)lines, (uint32_t)px, faulty, count,
                               (int32_t)x, (uint32_t)bin) != 0) {
      fail(w, "out of memory");
      goto out;
    }
  }
  lines = ft_align_rgb_rows(t, (uint32_t)lines, (uint32_t)px,
                            (uint32_t)(ALIGN_ROWS_AT_BIN1 / bin));
  sharpness = ft_measure_green_sharpness(t, (int)lines, (int)px);
  rc = ftw_sweep_point(w, offset, sharpness);
out:
  free(dark);
  free(white);
  free(t);
  return rc;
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

int ftw_sweep_decide(ftw* w, int n, double ppi, int bin) {
  char stats[STATS_MAX], why[160];
  int64_t next[SWEEP_MAX];
  long step;
  double low, high, peak;
  int top = 0, bottom = 0, k, i, count = 0, rc, edge = 0;
  ft_peak_result found;
  if(n < SWEEP_CHECK || n > SWEEP_MAX || !(ppi > 0) || bin < 1) {
    return fail(w, "sweep: n, ppi and bin");
  }
  step = ft_get_share_focus_step(&w->lens, ppi * bin, bin);
  sweep_stats(w, stats);
  why[0] = 0;
  for(k = 1; k < w->sw_n; k++) {
    if(w->sw_sharp[k] > w->sw_sharp[top]) top = k;
    if(w->sw_sharp[k] < w->sw_sharp[bottom]) bottom = k;
  }
  high = w->sw_n > 0 ? w->sw_sharp[top] : NAN;
  low = w->sw_n > 0 ? w->sw_sharp[bottom] : NAN;
  out_reset(w);
  if(w->sw_n < 3 ||
     !isfinite(high) ||
     !isfinite(low) ||
     !(high > 0) ||
     (high - low) / high < SWEEP_MIN_CONTRAST) {
    snprintf(why, sizeof why, "flat response (%.4f..%.4f): no usable peak", low,
             high);
  } else {
    found = ft_find_peak(w->sw_off, w->sw_sharp, (uint32_t)w->sw_n, &peak);
    if(found == FT_PEAK_NONE) {
      snprintf(why, sizeof why, "no usable sharpness peak");
    } else if(found == FT_PEAK_FOUND) {
      rc = outf(w, "{\"offset\":%lld,\"peak\":%.3f,",
                (long long)round_offset(peak), peak);
      rc = rc ? rc : outf(w, "\"step\":%ld,\"stats\":", step);
      rc = rc ? rc : out_str(w, stats);
      return rc ? rc : outf(w, "}");
    } else if(w->sw_n > n) {
      snprintf(why, sizeof why,
               "peak still at the end of the sweep (%+lld): no usable peak",
               (long long)w->sw_off[top]);
      edge = 1;
    } else {
      /* the first sweep's peak at an end: one more sweep of n centred
       * there, the offsets not yet scanned (cli_focus_bracket's move) */
      int64_t all[SWEEP_MAX];
      sweep_offsets(w->sw_off[top], step, n, all);
      for(i = 0; i < n; i++) {
        int is_new = 1;
        for(k = 0; k < w->sw_n; k++) is_new &= w->sw_off[k] != all[i];
        if(is_new) next[count++] = all[i];
      }
      if(count == 0) {
        snprintf(why, sizeof why,
                 "peak at the end of the reach (%+lld): no usable peak",
                 (long long)w->sw_off[top]);
        edge = 1;
      }
    }
  }
  if(why[0] != 0) {
    rc = outf(w, "{\"none\":");
    rc = rc ? rc : out_str(w, why);
    /* rule (a), spec 10: no peak inside the reach */
    if(edge) rc = rc ? rc : outf(w, ",\"edge\":1");
  } else {
    rc = outf(w, "{\"sweep\":[");
    for(i = 0; i < count && rc == 0; i++) {
      rc = outf(w, "%s%lld", i ? "," : "", (long long)next[i]);
    }
    rc = rc ? rc : outf(w, "]");
  }
  rc = rc ? rc : outf(w, ",\"step\":%ld,\"stats\":", step);
  rc = rc ? rc : out_str(w, stats);
  return rc ? rc : outf(w, "}");
}

int ftw_check_decide(ftw* w, double cell, double ppi, int bin) {
  char stats[STATS_MAX], why[200];
  double low, high, peak = 0, half;
  int top = 0, bottom = 0, k, rc, has_peak = 0;
  if(!isfinite(cell) || !(ppi > 0) || bin < 1) {
    return fail(w, "check: cell, ppi and bin");
  }
  half = ft_estimate_depth_of_field95(&w->lens, ppi * bin, bin) / 2;
  sweep_stats(w, stats);
  why[0] = 0;
  for(k = 1; k < w->sw_n; k++) {
    if(w->sw_sharp[k] > w->sw_sharp[top]) top = k;
    if(w->sw_sharp[k] < w->sw_sharp[bottom]) bottom = k;
  }
  high = w->sw_n > 0 ? w->sw_sharp[top] : NAN;
  low = w->sw_n > 0 ? w->sw_sharp[bottom] : NAN;
  if(w->sw_n < 3 ||
     !isfinite(high) ||
     !isfinite(low) ||
     !(high > 0) ||
     (high - low) / high < SWEEP_MIN_CONTRAST) {
    snprintf(why, sizeof why, "flat response (%.4f..%.4f): no usable peak", low,
             high);
  } else {
    switch(ft_find_peak(w->sw_off, w->sw_sharp, (uint32_t)w->sw_n, &peak)) {
      case FT_PEAK_NONE:
        snprintf(why, sizeof why, "no usable sharpness peak");
        break;
      case FT_PEAK_AT_END:
        has_peak = 1;
        snprintf(why, sizeof why, "peak at an end crop (%+lld)",
                 (long long)round_offset(peak));
        break;
      case FT_PEAK_FOUND:
        has_peak = 1;
        if(fabs(peak - cell) > half) {
          snprintf(why, sizeof why,
                   "peak %+lld is %lld steps from the map's %+lld (more than "
                   "DOF95/2 = %.0f)",
                   (long long)round_offset(peak),
                   (long long)round_offset(fabs(peak - cell)),
                   (long long)round_offset(cell), half);
        }
        break;
    }
  }
  out_reset(w);
  rc = outf(w, "{\"in_spec\":%d,", why[0] == 0 ? 1 : 0);
  if(why[0] != 0) {
    rc = rc ? rc : outf(w, "\"why\":");
    rc = rc ? rc : out_str(w, why);
    rc = rc ? rc : outf(w, ",");
  }
  if(has_peak) rc = rc ? rc : outf(w, "\"peak\":%.3f,", peak);
  rc = rc ? rc : outf(w, "\"stats\":");
  rc = rc ? rc : out_str(w, stats);
  return rc ? rc : outf(w, "}");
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
  return (int)w->fm.count;
}

int ftw_focusmap_holders(ftw* w) {
  int rc, count = 0;
  uint32_t i;
  out_reset(w);
  rc = outf(w, "[");
  for(i = 0; i < w->fm.count && rc == 0; i++) {
    const char* id = w->fm.cells[i].holder;
    /* the cells are in key order: a holder's cells come together */
    if(i > 0 && strcmp(w->fm.cells[i - 1].holder, id) == 0) continue;
    rc = outf(w, "%s", count ? "," : "");
    rc = rc ? rc : out_str(w, id);
    count++;
  }
  rc = rc ? rc : outf(w, "]");
  return rc ? -1 : count;
}

int ftw_focusmap_use(ftw* w, const char* holder, int fill, int checked) {
  if(!ft_is_focusmap_holder(holder)) {
    return fail(w, "focus map: a holder id is 1..31 of A-Z a-z 0-9 . _ -");
  }
  memcpy(w->fm_holder, holder, strlen(holder) + 1);
  w->fm_fill = fill != 0;
  w->fm_checked = checked != 0;
  return 0;
}

/* a changed cell as its line -> out */
static int out_cell(ftw* w, const ft_focusmap_cell* cell) {
  char line[FT_FOCUSMAP_LINE_MAX];
  ft_format_focusmap_cell(cell, line);
  out_reset(w);
  return outf(w, "%s", line);
}

int ftw_focusmap_sweep(ftw* w, int bucket, int block, double offset, int date) {
  ft_focusmap_cell cell;
  if(w->fm_holder[0] == 0) return fail(w, "focus map: no holder picked");
  if(!isfinite(offset) || offset != floor(offset)) {
    return fail(w, "focus map: an offset is a whole number");
  }
  switch(ft_record_focusmap_sweep(&w->fm, w->fm_holder, bucket, block,
                                  (int64_t)offset, (uint32_t)date, &cell)) {
    case FT_FOCUSMAP_OK:
      return out_cell(w, &cell);
    case FT_FOCUSMAP_FULL:
      return fail(w, "focus map: full (1024 cells)");
    case FT_FOCUSMAP_BAD:
      return fail(w, "focus map: a bad cell (scale, block or date)");
  }
  return -1;
}

int ftw_focusmap_pass(ftw* w, int bucket, int block, int date) {
  ft_focusmap_cell cell;
  if(w->fm_holder[0] == 0) return fail(w, "focus map: no holder picked");
  if(date < 0 ||
     ft_record_focusmap_pass(&w->fm, w->fm_holder, bucket, block,
                             (uint32_t)date, &cell) != FT_FOCUSMAP_OK) {
    return fail(w, "focus map: no measured cell there");
  }
  return out_cell(w, &cell);
}

int ftw_focus_calibration(ftw* w, double ppi, int bin) {
  int32_t bucket;
  double dof;
  int64_t median = 0;
  uint32_t cells;
  int is_warned;
  if(!(ppi > 0) || bin < 1) return fail(w, "calibration: ppi and bin");
  bucket = ft_get_focusmap_bucket(ppi, bin);
  dof = ft_estimate_depth_of_field95(&w->lens, bucket, 1);
  is_warned = ft_needs_focus_calibration(&w->fm, bucket, dof, &median);
  cells = ft_get_focusmap_median(&w->fm, bucket, &median);
  out_reset(w);
  return outf(w,
              "{\"bucket\":%ld,\"cells\":%u,\"median\":%lld,"
              "\"dof95\":%.1f,\"warn\":%d}",
              (long)bucket, (unsigned)cells, (long long)median, dof,
              is_warned ? 1 : 0);
}

/* ------------------------------------------------------------ in-scan watch */

int ftw_band_ratio(ftw* w, int frame) {
  int i = frame_at(w, frame);
  float* plane;
  size_t k, n;
  double ratio;
  if(i < 0) return fail(w, "band ratio: no such frame");
  n = (size_t)w->f[i].w * w->f[i].h;
  plane = malloc(n * sizeof *plane);
  if(plane == NULL) return fail(w, "out of memory");
  /* green: the DNG's samples are RGB per pixel */
  for(k = 0; k < n; k++) plane[k] = (float)w->f[i].q[3 * k + 1] / 65535.0f;
  ratio =
    ft_measure_band_ratio(plane, (uint32_t)w->f[i].w, (uint32_t)w->f[i].h);
  free(plane);
  out_reset(w);
  return isfinite(ratio) ? outf(w, "{\"ratio\":%.4f}", ratio)
                         : outf(w, "{\"ratio\":null}");
}

int ftw_region_sharpness(ftw* w, const unsigned short* raw, size_t raw_n,
                         const unsigned short* cal, size_t cal_n,
                         const char* faul, size_t faul_n, const char* meta,
                         size_t meta_n, int x0, int nx, int y0, int ny) {
  long px = meta_key(meta, meta_n, "px"), x = meta_key(meta, meta_n, "x"),
       bin = meta_key(meta, meta_n, "bin");
  size_t lines, cal_lines;
  float *dark = NULL, *white = NULL, *t = NULL, *sub = NULL;
  double sharpness;
  ft_err e;
  int rc = -1, row;
  if(px < 1 || bin < 1 || bin > CROP_BIN_MAX) {
    return fail(w, "region: the .txt has no px or bin");
  }
  if(raw == NULL || cal == NULL) return fail(w, "no scan or no calibration");
  lines = raw_n / ((size_t)px * 6);
  cal_lines = cal_n / ((size_t)px * 6);
  if(x0 < 0 ||
     nx < 8 ||
     x0 + nx > px ||
     y0 < 0 ||
     ny < 8 ||
     (size_t)y0 + (size_t)ny > lines ||
     cal_lines < 1) {
    return fail(w, "region: outside the scan");
  }
  dark = malloc((size_t)px * 3 * sizeof *dark);
  white = malloc((size_t)px * 3 * sizeof *white);
  t = malloc((size_t)ny * (size_t)px * 3 * sizeof *t);
  sub = malloc((size_t)ny * (size_t)nx * 3 * sizeof *sub);
  if(dark == NULL || white == NULL || t == NULL || sub == NULL) {
    fail(w, "out of memory");
    goto out;
  }
  if(ft_split_calibration(cal, (uint32_t)cal_lines, (uint32_t)px, dark, white,
                          &e) != 0) {
    fail_e(w, &e);
    goto out;
  }
  ft_apply_flat_field(raw + (size_t)y0 * (size_t)px * 3, (uint32_t)ny,
                      (uint32_t)px, dark, white, t);
  if(faul != NULL && x >= 0) {
    int32_t faulty[3][FT_FAULTY_PIXEL_MAX];
    uint32_t count[3];
    ft_parse_faulty_pixels(faul, faul_n, faulty, count);
    if(ft_repair_faulty_pixels(t, (uint32_t)ny, (uint32_t)px, faulty, count,
                               (int32_t)x, (uint32_t)bin) != 0) {
      fail(w, "out of memory");
      goto out;
    }
  }
  for(row = 0; row < ny; row++) {
    memcpy(sub + (size_t)row * nx * 3, t + ((size_t)row * px + x0) * 3,
           (size_t)nx * 3 * sizeof *sub);
  }
  lines = ft_align_rgb_rows(sub, (uint32_t)ny, (uint32_t)nx,
                            (uint32_t)(ALIGN_ROWS_AT_BIN1 / bin));
  sharpness = ft_measure_green_sharpness(sub, (int)lines, nx);
  out_reset(w);
  rc = isfinite(sharpness) ? outf(w, "{\"sharp\":%.6f}", sharpness)
                           : outf(w, "{\"sharp\":null}");
out:
  free(dark);
  free(white);
  free(t);
  free(sub);
  return rc;
}

int ftw_zip(ftw* w, const char* base) {
  ft_zip z;
  ft_err e;
  unsigned char *jpg, *zb;
  size_t n, nz;
  char name[160];
  int i;
  if(w->n == 0) return fail(w, "no frames");
  if(ensure_measured(w)) return -1;
  ft_init_zip(&z);
  for(i = 0; i < w->n; i++) {
    if(print_one(w, i, &jpg, &n)) {
      ft_free_zip(&z);
      return -1;
    }
    zip_name(w, base, w->f[i].frame, name, sizeof name);
    if(ft_add_to_zip(&z, name, jpg, n, &e)) {
      free(jpg);
      ft_free_zip(&z);
      return fail_e(w, &e);
    }
    free(jpg);
    snprintf(name + strlen(name), sizeof name - strlen(name), ".txt");
    if(ft_add_to_zip(&z, name, w->text, strlen(w->text), &e)) {
      ft_free_zip(&z);
      return fail_e(w, &e);
    }
  }
  if(ft_finish_zip(&z, &zb, &nz, &e)) return fail_e(w, &e);
  out_take(w, zb, nz);
  return 0;
}
