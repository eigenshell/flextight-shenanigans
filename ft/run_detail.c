/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Detailed scans (sub-project 2b): the pass plan from the focus per
 * frame, the passes themselves (flood -> ring -> ft_detail worker) and
 * the tight crop each scanned frame appends to its .txt. */
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cli_internal.h"
#include "ft_detail_job.h"
#include "ft_geom.h"
#include "ft_plan.h"
#include "io_host.h"
#include "worker.h"

/* A detailed-scan pass in progress (sub-project 2b): cmd_scan collects
 * the calibration lines in RAM, then starts the worker (ft_detail behind
 * a ring) and floods the image lines into the ring instead of a file.
 * NULL for every other scan. */
struct detail_run {
  ft_detail_options o;
  ft_detail* d;
  ring* r;
  pass_worker w;
  int ring_mb;
  unsigned short* cal;   /* FT_CALIBRATION_LINES lines */
  size_t cal_n, cal_cap; /* bytes */
  int phase;             /* 0: calibration lines, 1: image */
}* g_detail;

static long round_l(double v) { return (long)floor(v + 0.5); }

/* Append the frame's tight crop, in output pixels of the scan as sent
 * (origin and size from <out>.txt), to <out>.txt. Rows count in the
 * RGB-aligned image (ftraw.py, cli_load_corrected): row r is green row
 * r + k of the scan, k = 12 / bin lines dropped at each end. */
void cli_write_crop(const char* out, const ft_job* j, const ft_job_frame* fr,
                    long off) {
  char meta[300];
  long xs = cli_meta_long(out, "x"), ys = cli_meta_long(out, "y");
  long pxs = cli_meta_long(out, "px"), ls = cli_meta_long(out, "lines");
  long cx, cy, cw, ch, k;
  int bin = ft_get_frame_bin(fr);
  double px_mm = fr->ppi / 25.4;
  FILE* m;

  if(snprintf(meta, sizeof meta, "%s.txt", out) >= (int)sizeof meta) {
    fprintf(stderr, "warning: %s: name too long; crop not recorded\n", out);
    return;
  }
  k = bin >= 1 ? 12 / bin : 0;
  ls -= 2 * k; /* aligned image height */
  if(xs < 0 || ys < 0 || pxs < 1 || ls < 1 || bin < 1) {
    fprintf(stderr,
            "warning: %s lacks the scan geometry; crop not "
            "recorded\n",
            meta);
    return;
  }
  /* output pixel j covers CCD pixels (x + j) * bin + FT_CCD_FIRST_PIXEL ... */
  cx = round_l((ft_get_ccd_pixel_from_mm(fr->across_start_mm, fr->ppi * bin) -
                FT_CCD_FIRST_PIXEL) /
               bin) -
       xs;
  cy = round_l(fr->along_start_mm * px_mm) - ys - k;
  cw = round_l(fr->width_mm * px_mm);
  ch = round_l(fr->length_mm * px_mm);
  if(cx < 0) {
    cw += cx;
    cx = 0;
  }
  if(cy < 0) {
    ch += cy;
    cy = 0;
  }
  if(cw > pxs - cx) cw = pxs - cx;
  if(ch > ls - cy) ch = ls - cy;
  m = fopen(meta, "a");
  if(m) {
    fprintf(m,
            "crop_x=%ld\ncrop_y=%ld\ncrop_w=%ld\ncrop_h=%ld\n"
            "tilt=%.3f\nstraighten=%d\nfocus_offset=%ld\n",
            cx, cy, cw, ch, fr->tilt_degrees, fr->should_straighten, off);
    if(j->has_film_base) /* the render's base (ftdev) */
      fprintf(m, "film_base=%.4f %.4f %.4f\n", j->film_base_density[0],
              j->film_base_density[1], j->film_base_density[2]);
    if(fclose(m) != 0) m = NULL;
  }
  if(!m) fprintf(stderr, "warning: cannot append the crop to %s\n", meta);
}

/* flood bytes of a detailed pass: calibration lines to RAM, image lines
 * to the ring (never blocking: a full ring stops the scan) */
int cli_detail_put(const uint8_t* p, uint32_t n) {
  struct detail_run* r = g_detail;
  if(!r) return 0;
  if(r->phase == 0) {
    size_t take = n;
    if(take > r->cal_cap - r->cal_n) take = r->cal_cap - r->cal_n;
    memcpy((uint8_t*)r->cal + r->cal_n, p, take);
    r->cal_n += take;
    return 0;
  }
  if(ring_write(r->r, p, n) == 0) return 0;
  printf("\n%s; stopping the scan\n",
         ring_failed(r->r)
           ? "the pass worker failed"
           : "RING FULL: the disk fell behind the scanner (a larger "
             "ring_mb, a faster card, or a two-stage scan)");
  return -1;
}

/* after the calibration lines: open the pass (its files are created
 * here) and the worker thread behind the ring cli_scan_detail allocated */
int cli_detail_start(const char* out) {
  struct detail_run* r = g_detail;
  char fp[300];
  char* faul;
  long nfaul = 0;
  ft_err e;

  if(r->cal_n < r->cal_cap) {
    printf("detail: %lu of %lu calibration bytes\n", (unsigned long)r->cal_n,
           (unsigned long)r->cal_cap);
    return 1;
  }
  snprintf(fp, sizeof fp, "%s.faul", out);
  faul = cli_load_file(fp, &nfaul);
  r->d = ft_open_detail(&r->o, r->cal, FT_CALIBRATION_LINES, faul,
                        (size_t)(faul ? nfaul : 0), &e);
  free(faul);
  if(!r->d) {
    printf("detail: %s\n", e.message);
    return 1;
  }
  memset(&r->w, 0, sizeof r->w);
  r->w.r = r->r;
  r->w.d = r->d;
  if(pass_worker_start(&r->w)) {
    printf("detail: cannot start the worker thread\n");
    ft_abort_detail(r->d);
    r->d = NULL;
    return 1;
  }
  r->phase = 1;
  return 0;
}

/* frames --detail: a focus point on every selected frame at the scan's
 * optics (bin 1), then the passes (ft_detail_plan) written into the job */
int cli_detail_plan(const float* t, int lines, int px, const ft_axes* ax,
                    double ppi, const char* select, ft_job* j) {
  static ft_detail_frame df[FT_MAX_FRAMES];
  static ft_detail_plan plan;
  const ft_holder* h = ft_find_holder(j->holder);
  int idx[FT_MAX_FRAMES], ok[FT_MAX_FRAMES], n = 0, i, k, p, nok = 0;
  int64_t meas[FT_MAX_FRAMES], med = 0;
  double total_s = 0, total_b = 0;
  ft_err e;

  for(i = 0; i < (int)j->frame_count; i++) {
    ft_job_frame* f = &j->frames[i];
    int sel = f->type != FT_FRAME_PARTIAL;
    if(select && (sel = ft_is_frame_selected(select, f->index, &e)) < 0) {
      fprintf(stderr, "frames: %s\n", e.message);
      return -1;
    }
    f->is_included = sel;
    f->pass = 0;
    f->ppi = ppi;
    f->bin = FT_DETAIL_BIN;
    f->focus_offset_steps = 0;
    if(sel) idx[n++] = i;
  }
  if(!n) {
    fprintf(stderr, "frames: no frame selected\n");
    return -1;
  }
  printf("detail focus: %d frame(s) at %g ppi, bin 1, ~%d min\n", n, ppi,
         (n * FOCUS_N * CROP_S + 59) / 60);
  g_focus_bin = FT_DETAIL_BIN;
  for(k = 0; k < n; k++) {
    int rc =
      cli_focus_point(t, lines, px, ax, ppi, &j->frames[idx[k]], &meas[k]);
    if(rc < 0) {
      g_focus_bin = 0;
      return -1;
    }
    ok[k] = rc == 0;
    nok += ok[k];
  }
  g_focus_bin = 0;
  if(nok) { /* frames without a peak: the median */
    long v[FT_MAX_FRAMES];
    int m = 0, a, b;
    for(k = 0; k < n; k++)
      if(ok[k]) v[m++] = meas[k];
    for(a = 1; a < m; a++)
      for(b = a; b > 0 && v[b - 1] > v[b]; b--) {
        long tmp = v[b];
        v[b] = v[b - 1];
        v[b - 1] = tmp;
      }
    med = m % 2 ? v[m / 2] : ft_get_focus_middle(v[m / 2 - 1], v[m / 2]);
  }
  for(k = 0; k < n; k++) {
    const ft_job_frame* f = &j->frames[idx[k]];
    if(!ok[k])
      printf("WARNING: frame %d: no focus peak; using %" PRId64
             " (the median "
             "of the others)\n",
             f->index, med);
    df[k].index = f->index;
    df[k].start_mm = f->along_start_mm;
    df[k].length_mm = f->length_mm;
    df[k].focus_offset_steps = ok[k] ? meas[k] : med;
  }
  if(ft_make_detail_plan(df, n, ppi, h->scan_length_mm,
                         FT_DETAIL_FOCUS_SPAN_STEPS, &plan, &e)) {
    fprintf(stderr, "frames: %s\n", e.message);
    return -1;
  }
  j->focus_mode = FT_FOCUS_PER_FRAME;
  j->focus_offset_steps = 0;
  printf("\ndetailed scan: %d pass(es)\n", plan.pass_count);
  for(p = 0; p < (int)plan.pass_count; p++) {
    const ft_detail_pass* ps = &plan.passes[p];
    ft_crop_request q;
    ft_detail_scan ds;
    double b;
    for(k = (int)ps->first_frame; k <= (int)ps->last_frame; k++) {
      j->frames[idx[k]].pass = p + 1;
      j->frames[idx[k]].focus_offset_steps = df[k].focus_offset_steps;
    }
    ft_make_detail_window(j, p + 1, h, &q, &ds);
    b = ft_estimate_detail_bytes(j, p + 1, &ds);
    printf("  pass %d: frames %d..%d, %.1f..%.1f mm, focus %+" PRId64
           ", ~%.0f s, "
           "%.0f MB\n",
           p + 1, df[ps->first_frame].index, df[ps->last_frame].index,
           ps->start_mm, ps->start_mm + ps->length_mm, ps->focus_offset_steps,
           ps->seconds, b / 1048576);
    total_s += ps->seconds;
    total_b += b;
  }
  printf("  total ~%.0f min, %.0f MB\n", total_s / 60, total_b / 1048576);
  return 0;
}

/* scan --job for a detailed scan: one scan per pass, developed and
 * written while it arrives. Every pass is checked and the disk's free
 * space with it before the scanner moves. */
int cli_scan_detail(ft_job* j, const char* path, const char* jobbase,
                    const ft_holder* h) {
  static struct detail_run run;
  static ft_detail_result res;
  static ft_image meta;
  int maxp = 0, npass = 0, p, i, k;
  double need = 0, secs = 0;
  double freeb;
  char dir[260];

  for(i = 0; i < (int)j->frame_count; i++)
    if(j->frames[i].is_included &&
       !j->frames[i].is_done &&
       j->frames[i].pass > maxp)
      maxp = j->frames[i].pass;
  for(p = 1; p <= maxp; p++) {
    ft_crop_request q;
    ft_detail_scan ds;
    long ccd, optic;
    if(!ft_count_pass_frames_to_do(j, p) ||
       ft_make_detail_window(j, p, h, &q, &ds))
      continue;
    npass++;
    if(cli_crop_check(&q, &ccd, &optic)) {
      printf("pass %d: REFUSED (reason above); nothing scanned\n", p);
      g_pg_refused = 1;
      return 1;
    }
    need += ft_estimate_detail_bytes(j, p, &ds);
    secs += ft_estimate_scan_seconds(q.ppi, q.bin, q.h);
  }
  if(!maxp) {
    printf("\nnothing to scan (every included frame is done)\n");
    return 0;
  }
  snprintf(dir, sizeof dir, "%s", jobbase);
  for(k = (int)strlen(dir); k > 0 && dir[k - 1] != '/' && dir[k - 1] != '\\';
      k--);
  dir[k] = 0;
  if(io_disk_free_bytes(k ? dir : NULL, &freeb) == 0) {
    printf("%s: %d pass(es), ~%.0f min, %.0f MB of files, %.0f MB free\n", path,
           npass, secs / 60, need / 1048576, freeb / 1048576);
    if(freeb < need * 1.05) {
      printf(
        "not enough free space (outputs + 5 %%); nothing "
        "scanned\n");
      return 1;
    }
  } else {
    printf("WARNING: free space unknown (%s)\n", io_os_error_text());
  }

  ft_init_image(&meta);
  g_lamp = 255;
  cli_pg_begin(FT_PROGRESS_PASS, npass);
  npass = 0; /* now: passes started */
  for(p = 1; p <= maxp && !g_abort; p++) {
    ft_crop_request q;
    ft_detail_scan ds;
    long ccd, optic;
    char out[300], report[256];
    double t0;
    int rc, n = 0;
    ft_err e;

    if(!ft_count_pass_frames_to_do(j, p) ||
       ft_make_detail_window(j, p, h, &q, &ds))
      continue;
    memset(&run, 0, sizeof run);
    run.o.scan = ds;
    run.o.film = j->film;
    run.o.output = j->detail;
    run.o.format = j->detail_format;
    run.o.bw = j->detail_bw;
    memcpy(run.o.film_base_density, j->film_base_density,
           sizeof run.o.film_base_density);
    run.o.margin_mm = FT_DETAIL_MARGIN_MM;
    run.o.holder = h;
    run.o.metadata = &meta;
    run.o.base_path = jobbase;
    run.o.pass = p;
    run.o.focus_offset_steps = q.focus_offset;
    run.o.keep_raw = j->keep_raw;
    for(i = 0; i < (int)j->frame_count; i++) {
      const ft_job_frame* f = &j->frames[i];
      if(!f->is_included || f->pass != p) continue;
      run.o.frames[n].index = f->index;
      run.o.frames[n].start_mm = f->along_start_mm;
      run.o.frames[n].end_mm = f->along_start_mm + f->length_mm;
      run.o.frames[n].across_start_mm = f->across_start_mm;
      run.o.frames[n].across_end_mm = f->across_start_mm + f->width_mm;
      n++;
    }
    run.o.frame_count = n;
    run.ring_mb = j->ring_megabytes;
    run.cal_cap = (size_t)FT_CALIBRATION_LINES * ds.pixel_count * 6;
    run.cal = malloc(run.cal_cap);
    if(!run.cal || cli_crop_check(&q, &ccd, &optic)) {
      free(run.cal);
      printf("pass %d: out of memory or refused; stopped\n", p);
      return 1;
    }
    /* the ring before the scanner moves: a failed allocation now
     * stops the job, not the scan halfway through calibration */
    run.r = ring_open((size_t)ds.pixel_count * 6, (size_t)run.ring_mb << 20);
    if(!run.r) {
      free(run.cal);
      printf(
        "pass %d: no room for a %d MB ring (a smaller ring_mb); "
        "stopped\n",
        p, run.ring_mb);
      return 1;
    }
    snprintf(out, sizeof out, "%s_pass%02d.raw", jobbase, p);
    printf(
      "\n=== pass %d: %d frame(s), %g ppi, bin 1, %.1f..%.1f mm "
      "(~%.0f s), focus offset %+ld\n",
      p, n, q.ppi, q.y, q.y + q.h, ft_estimate_scan_seconds(q.ppi, 1, q.h),
      q.focus_offset);
    g_detail = &run;
    t0 = ring_ms();
    cli_pg_unit(FT_PROGRESS_PASS, ++npass, p);
    g_pg_track = 1;
    rc = cli_synth_scan("detail", "detailed-scan pass", q.ppi, 1,
                        ds.first_pixel, ds.first_line, ds.pixel_count,
                        ds.line_count, ccd, optic, 0, q.hold, out);
    g_pg_track = 0;
    g_detail = NULL;
    if(run.d) {
      ring_end(run.r);
      pass_worker_join(&run.w);
      pass_worker_report(&run.w, (ring_ms() - t0) / 1000, report,
                         sizeof report);
      printf("pass %d: %s\n", p, report);
    }
    if(!j->keep_raw) {
      char fp[320];
      snprintf(fp, sizeof fp, "%s.faul", out);
      remove(fp);
    }
    if(rc || !run.d || run.w.failed) {
      if(run.w.failed) printf("pass %d: %s\n", p, run.w.e.message);
      if(run.d) ft_abort_detail(run.d);
      ring_close(run.r);
      free(run.cal);
      cli_save_job(path, j);
      printf(
        "pass %d: %s; its frames stay .partial, finished passes "
        "are marked done in %s\n",
        p, g_abort ? "interrupted" : "failed", path);
      return 1;
    }
    rc = ft_close_detail(run.d, &res, &e);
    ring_close(run.r);
    free(run.cal);
    for(i = 0; i < (int)res.frame_count; i++) {
      const ft_detail_frame_result* f = &res.frames[i];
      printf("  %s: frame %d at %d,%d %dx%d px, shift %+.2f mm%s%s\n", f->path,
             f->index, f->box[0], f->box[1], f->box[2], f->box[3], f->shift_mm,
             f->is_estimated ? "  ESTIMATED: not found on the scan" : "",
             f->touches_edge ? "  WARNING: at the file edge, frame may be "
                               "cut (margin too small)"
                             : "");
    }
    if(rc) {
      printf("pass %d: %s\n", p, e.message);
      cli_save_job(path, j);
      return 1;
    }
    for(i = 0; i < (int)j->frame_count; i++)
      if(j->frames[i].is_included && j->frames[i].pass == p)
        j->frames[i].is_done = 1;
    if(cli_save_job(path, j)) return 1;
    for(i = 0; i < (int)res.frame_count; i++) cli_pg_file(res.frames[i].path);
  }
  if(g_abort) {
    cli_save_job(path, j);
    printf("interrupted; finished passes are marked done in %s\n", path);
    return 1;
  }
  printf("\nall passes scanned\n");
  return 0;
}
