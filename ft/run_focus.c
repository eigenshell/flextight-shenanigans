/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Focus by scanning: brackets of crops around the focus curve, the
 * frames 3-point check, a share window's focus and calibrate-focus,
 * which fits this scanner's curve into focus.txt. */
#include <inttypes.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cli_internal.h"
#include "ft_focus_io.h"
#include "ft_share_job.h"
#include "ft_sharpness.h"

/* Focus bracket on a 1 mm band centred at (xc, yc), w mm across, at ppi:
 * n (3..9) crops at curve + centre + (i - n/2) * step on the CCD and the
 * lens together, or on the CCD alone (lens on the curve) with ccd_only. Samples
 * are kept by offset; on a peak at an end the bracket moves there (up to
 * twice), scanning only offsets not yet sampled, at most max_samples
 * (n..FB_SAMPLES) in all, and the peak is fitted over every sample. The bracket
 * is clamped to +-FT_BRACKET_MAX_STEPS of the curve
 * (FT_CALIBRATION_BRACKET_MAX_STEPS with ccd_only). Returns 0 with *best = peak
 * offset from the curve; FB_NO_PEAK when the point is unusable (crop refused
 * before scanning, flat response, peak still at an edge); -1 on a scan or file
 * failure. */
#define FB_SAMPLES 17        /* array size; callers pass their own cap */
#define FB_MIN_CONTRAST 0.03 /* (max - min) / max below this: flat */

/* the bin focus crops use; 0: the fastest for the ppi */
int g_focus_bin;

int cli_focus_bracket(double ppi, double xc, double yc, double w,
                      int64_t centre, long step, int n, int max_samples,
                      int ccd_only, int64_t* best) {
  /* a wide bracket (low magnification: cli_share_focus) may reach as far
   * as it spans; every crop still goes through cli_crop_check */
  const long lim = ccd_only ? FT_CALIBRATION_BRACKET_MAX_STEPS
                   : (long)(n - 1) * step > FT_BRACKET_MAX_STEPS
                     ? (long)(n - 1) * step
                     : FT_BRACKET_MAX_STEPS;
  int64_t off[FB_SAMPLES];
  double sh[FB_SAMPLES];
  int ns = 0, tries, i, k, m, dir = 0;
  int bin = g_focus_bin ? g_focus_bin : ft_get_bin_for_ppi(ppi);
  long half, refused_lo = LONG_MAX, refused_hi = LONG_MIN;

  if(n < 3 ||
     n > max_samples ||
     max_samples > FB_SAMPLES ||
     step <= 0 ||
     bin < 1 ||
     (long)(n - 1) * step > 2 * lim) {
    fprintf(stderr, "focus: bad bracket (n %d, step %ld, ppi %g)\n", n, step,
            ppi);
    return FB_NO_PEAK;
  }
  half = (long)(n / 2) * step;
  for(tries = 0; tries < 3; tries++) {
    long lo, mn_i;
    double mx, mn, pk;
    int r;

    /* keep the whole bracket inside +-lim */
    lo = centre - half;
    if(lo < -lim) lo = -lim;
    if(lo + (long)(n - 1) * step > lim) lo = lim - (long)(n - 1) * step;
    for(i = 0; i < n && ns < max_samples; i++) {
      ft_crop_request q;
      int lines = 0, px, rc;
      long o = lo + i * step, x;
      float* t;
      double s;
      for(k = 0; k < ns && off[k] != o; k++);
      if(k < ns) continue; /* sampled on an earlier bracket */
      if(labs(o) > lim) {  /* cannot happen; belt and braces */
        fprintf(stderr, "focus: offset %ld beyond +-%ld\n", o, lim);
        return FB_NO_PEAK;
      }
      memset(&q, 0, sizeof q);
      q.ppi = ppi;
      q.bin = g_focus_bin;
      q.x = xc - w / 2;
      q.y = yc - 0.5;
      q.w = w;
      q.h = 1.0;
      q.ccd = q.optic = -1;
      q.focus_offset = o;
      q.ccd_only = ccd_only;
      q.hold = 3000;
      q.out = "fb.raw";
      cli_pg_focus(++g_pg_crops, o);
      rc = cli_crop_scan(&q);
      if(rc == CROP_REFUSED) {
        /* outside the safe CCD/lens range: unreachable, not fatal
         * (at 3150 ppi the focus sits ~1700 steps above the CCD
         * floor, hardware 2026-10-12) */
        printf("  focus %+6ld: outside the safe range; skipped\n", o);
        if(o < refused_lo) refused_lo = o;
        if(o > refused_hi) refused_hi = o;
        continue;
      }
      if(rc) return -1;
      px = (int)cli_meta_long("fb.raw", "px");
      x = cli_meta_long("fb.raw", "x");
      t = cli_load_corrected("fb.raw", px, bin, x >= 0 ? (int)x : -1, &lines);
      if(!t) return -1;
      s = ft_measure_green_sharpness(t, lines, px);
      free(t);
      printf("  focus %+6ld: sharpness %.4f\n", o, s);
      if(isfinite(s)) cli_pg_sharp(o, s);
      /* insert sorted by offset */
      for(k = ns; k > 0 && off[k - 1] > o; k--) {
        off[k] = off[k - 1];
        sh[k] = sh[k - 1];
      }
      off[k] = o;
      sh[k] = s;
      ns++;
    }

    m = 0;
    mn_i = 0;
    for(k = 1; k < ns; k++) {
      if(sh[k] > sh[m]) m = k;
      if(sh[k] < sh[mn_i]) mn_i = k;
    }
    mx = sh[m];
    mn = sh[mn_i];
    if(ns < 3 ||
       !isfinite(mx) ||
       !isfinite(mn) ||
       !(mx > 0) ||
       (mx - mn) / mx < FB_MIN_CONTRAST) {
      printf("  focus: flat response (%.4f..%.4f); no usable peak\n", mn, mx);
      return FB_NO_PEAK;
    }
    r = ft_find_peak(off, sh, ns, &pk);
    if(r < 0) {
      printf("  focus: no usable sharpness peak\n");
      return FB_NO_PEAK;
    }
    *best = (long)(pk < 0 ? pk - 0.5 : pk + 0.5);
    if(r == 0) return 0;
    /* maximum against the safe limit: nothing sharper is reachable */
    if((m == 0 && refused_lo < off[0]) ||
       (m == ns - 1 && refused_hi > off[ns - 1])) {
      printf("  focus: sharpest at the safe limit (%+" PRId64 ")\n", off[m]);
      *best = off[m];
      return 0;
    }
    /* maximum at an end of everything sampled */
    if(dir != 0 && (m == 0 ? -1 : 1) != dir) {
      printf(
        "  focus: maximum went back to the other end; no usable "
        "peak\n");
      return FB_NO_PEAK;
    }
    dir = m == 0 ? -1 : 1;
    if(tries < 2)
      printf("  focus: still rising at %+" PRId64 "; moving the bracket\n",
             off[m]);
    centre = off[m];
  }
  printf("  focus: peak still at the bracket edge (%+" PRId64
         "); no usable peak\n",
         *best);
  return FB_NO_PEAK;
}

#define TEXTURE_MIN 0.01 /* preview sharpness below this: featureless */

/* the focus window's x margin and minimum width (ft_job_window.h) */
#define FOCUS_X_MARGIN FT_FOCUS_X_MARGIN_MM
#define FOCUS_W_MIN FT_FOCUS_W_MIN_MM

/* One check point on frame fr: 0 with *off, FB_NO_PEAK when the frame
 * cannot give one (no texture, outside the crop area, no peak), -1 on a
 * scan or file failure. */
int cli_focus_point(const float* t, int lines, int px, const ft_axes* ax,
                    double ppi, const ft_job_frame* fr, int64_t* off) {
  double score, x0, x1,
    yc = ft_measure_band_texture(t, lines, px, ax, fr, &score);
  int rc;
  if(!(score >= TEXTURE_MIN)) {
    printf("frame %d: no texture for focus\n", fr->index);
    return FB_NO_PEAK;
  }
  if(ft_get_focus_span(ppi, fr->across_start_mm,
                       fr->across_start_mm + fr->width_mm, &x0, &x1)) {
    printf("frame %d: outside the area a crop can scan\n", fr->index);
    return FB_NO_PEAK;
  }
  printf("focus check, frame %d at %.1f mm (%.1f..%.1f mm across)\n", fr->index,
         yc, x0, x1);
  g_pg_frame = fr->index;
  rc = cli_focus_bracket(ppi, (x0 + x1) / 2, yc, x1 - x0, 0, 500, FOCUS_N,
                         FB_FRAME_SAMPLES, 0, off);
  g_pg_frame = 0;
  return rc;
}

/* 3-point focus check on the first, middle and last whole frame; a point
 * that gives no peak moves to the next whole frame once, then is dropped.
 * Sets j->focus / focus_offset. Returns -1 on a scan or file failure
 * (j untouched), else 0. */
int cli_focus_check(const float* t, int lines, int px, const ft_axes* ax,
                    double ppi, ft_job* j) {
  int cand[FT_MAX_FRAMES], used[FT_MAX_FRAMES], nc = 0, np = 0, npt = 0;
  int pos[3], dir[3], p, i, k, rc;
  int64_t off[3];

  for(i = 0; i < (int)j->frame_count && i < FT_MAX_FRAMES; i++)
    if(j->frames[i].type != FT_FRAME_PARTIAL) {
      used[nc] = 0;
      cand[nc++] = i;
    }
  if(nc > 0) {
    pos[npt] = 0;
    dir[npt++] = 1;
  }
  if(nc > 2) {
    pos[npt] = nc / 2;
    dir[npt++] = 1;
  }
  if(nc > 1) {
    pos[npt] = nc - 1;
    dir[npt++] = -1;
  }
  if(npt)
    printf("focus check: %d points, ~%d crops (up to %d), ~%d min\n", npt,
           npt * FOCUS_N, npt * 2 * FB_FRAME_SAMPLES,
           (npt * FOCUS_N * CROP_S + 59) / 60);
  for(p = 0; p < npt; p++) {
    int tried = 0, ok = 0;
    for(i = pos[p]; tried < 2 && i >= 0 && i < nc; i += dir[p]) {
      if(used[i]) continue;
      used[i] = 1;
      tried++;
      rc =
        cli_focus_point(t, lines, px, ax, ppi, &j->frames[cand[i]], &off[np]);
      if(rc < 0) return -1;
      if(rc == 0) {
        np++;
        ok = 1;
        break;
      }
      if(tried < 2) printf("  trying the next frame for this point\n");
    }
    if(!ok) printf("focus point %d of %d dropped\n", p + 1, npt);
  }
  if(np == 0) {
    printf("WARNING: no usable focus point; using the focus curve as is\n");
    j->focus_mode = FT_FOCUS_SHIFTED;
    j->focus_offset_steps = 0;
    return 0;
  }
  {
    double s = 0, m;
    long mean;
    for(k = 0; k < np; k++) s += off[k];
    m = s / np;
    mean = (long)(m < 0 ? m - 0.5 : m + 0.5);
    while(np < 3) /* fewer points: repeat the mean */
      off[np++] = mean;
  }
  j->focus_mode = ft_decide_focus_mode(off, &j->focus_offset_steps);
  printf(
    "focus offsets %" PRId64 " %" PRId64 " %" PRId64 " -> %s\n", off[0], off[1],
    off[2],
    j->focus_mode == FT_FOCUS_PER_FRAME ? "per-frame focus" : "shifted curve");
  if(j->focus_mode == FT_FOCUS_PER_FRAME) {
    int n = 0;
    for(i = 0; i < (int)j->frame_count; i++) n += j->frames[i].is_included != 0;
    printf("per-frame focus adds ~%d crops (~%d min) to scan --job\n",
           n * FOCUS_N, (n * FOCUS_N * CROP_S + 59) / 60);
  }
  return 0;
}

#define SHARE_FOCUS_TRIES 2 /* frames of a window tried for a peak */

/* A share window's focus: a bracket of n crops at the window's own
 * optics (q: its ppi, bin and reach across), ft_get_share_focus_step apart, on
 * the centre band of its first included frame, the next one if that
 * gives no peak, centred on centre. 0 with *off, FB_NO_PEAK (no frame
 * gave one), -1 on a scan or file failure. */
int cli_share_focus(const ft_job* j, int g, const ft_crop_request* q,
                    int64_t centre, int n, int64_t* off) {
  double a = q->x + FOCUS_X_MARGIN, b = q->x + q->w - FOCUS_X_MARGIN;
  long step = ft_get_share_focus_step(&g_lens, q->ppi * q->bin, q->bin);
  int i, tried = 0, rc = FB_NO_PEAK, keep = g_focus_bin;
  g_focus_bin = q->bin;
  for(i = 0; i < (int)j->frame_count && tried < SHARE_FOCUS_TRIES; i++) {
    const ft_job_frame* fr = &j->frames[i];
    double lo, hi;
    if(!fr->is_included || fr->group != g) continue;
    lo = fr->across_start_mm > a ? fr->across_start_mm : a;
    hi = fr->across_start_mm + fr->width_mm < b
           ? fr->across_start_mm + fr->width_mm
           : b;
    if(!(hi - lo >= FOCUS_W_MIN)) {
      printf("frame %d: outside the area a focus crop can scan\n", fr->index);
      continue;
    }
    tried++;
    printf(
      "focus, window %d: frame %d at %.1f mm (%.1f..%.1f mm "
      "across), %g ppi, bin %d, %d crops %ld apart\n",
      g, fr->index, fr->along_start_mm + fr->length_mm / 2, lo, hi, q->ppi,
      q->bin, n, step);
    g_pg_frame = fr->index;
    rc = cli_focus_bracket(q->ppi, (lo + hi) / 2,
                           fr->along_start_mm + fr->length_mm / 2, hi - lo,
                           centre, step, n, FB_FRAME_SAMPLES, 0, off);
    g_pg_frame = 0;
    if(rc != FB_NO_PEAK) break;
  }
  g_focus_bin = keep;
  return rc;
}

#define CAL_SCALES 8
#define CAL_MIN 6         /* usable scales needed for a fit */
#define CAL_RMS_MAX 600.0 /* CCD steps */
#define CAL_LENS_RMS_MAX 300.0

/* calibrate-focus <x> <y> <w> [-h s]: fit this scanner's focus curve on a
 * textured window (the 1 mm band at y across x..x+w mm, clipped to the
 * CCD reach per scale). At eight optical scales, the CCD is bracketed
 * with the lens on the current curve: the first usable scale gets a
 * coarse bracket (5 crops, 3000 steps, moving up to
 * +-FT_CALIBRATION_BRACKET_MAX_STEPS), then every scale a fine one (9 crops,
 * 1000 steps) around the coarse peak or the previous scale's. The magnification
 * at the peak is exact for the current curve (the CCD moving by d shortens v by
 * d); thin-lens least squares -> focus.txt in the current directory. focus.txt
 * is only written with >= CAL_MIN usable scales, rms <= CAL_RMS_MAX CCD and
 * CAL_LENS_RMS_MAX lens, every point within FT_CALIBRATION_MARGIN_STEPS of the
 * fit, and every measured scale inside FlexColor's positions. */
int cli_cmd_calibrate_focus(int argc, char** argv) {
  static const double PPI[CAL_SCALES] = {3800, 4000, 1075, 2400,
                                         2700, 2850, 2000, 3150};
  double x, y, w, M[CAL_SCALES], S[CAL_SCALES], rc, rl;
  int64_t C[CAL_SCALES], L[CAL_SCALES], prev = 0;
  ft_lens fit = g_lens;
  char *e1, *e2, *e3;
  FILE* fo;
  int i, n = 0, wr, have_prev = 0;

  if(argc < 3) {
    fprintf(stderr,
            "calibrate-focus <x_mm> <y_mm> <w_mm> [-h s]  (a "
            "textured part of a frame, e.g. 13 130.4 7.6)\n");
    return 2;
  }
  x = strtod(argv[0], &e1);
  y = strtod(argv[1], &e2);
  w = strtod(argv[2], &e3);
  if(*e1 ||
     *e2 ||
     *e3 ||
     e1 == argv[0] ||
     e2 == argv[1] ||
     e3 == argv[2] ||
     !isfinite(x) ||
     !isfinite(y) ||
     !(w > 0) ||
     !isfinite(w)) {
    fprintf(stderr, "calibrate-focus: x y w must be numbers, w > 0\n");
    return 2;
  }
  for(i = 3; i < argc; i += 2) {
    if(strcmp(argv[i], "-h") == 0 && i + 1 < argc) {
      if(cli_parse_hold(argv[i + 1], &g_first_hold)) return 2;
    } else {
      fprintf(stderr, "calibrate-focus: unknown option %s\n", argv[i]);
      return 2;
    }
  }
  g_lamp = 255; /* the lamp level persists: set it */
  printf("calibrate-focus: %d scales, ~%d crops (~%d min)\n", CAL_SCALES,
         5 + CAL_SCALES * 9, ((5 + CAL_SCALES * 9) * CROP_S + 59) / 60);
  for(i = 0; i < CAL_SCALES && !g_abort; i++) {
    double scale = PPI[i] * ft_get_bin_for_ppi(PPI[i]), v, lo, hi;
    int64_t ccd, optic, best = 0, centre = prev;
    int r;
    printf("\n=== scale %.0f (%g ppi)\n", scale, PPI[i]);
    if(ft_find_optics_positions(&g_lens, scale, &ccd, &optic)) {
      printf("WARNING: no focus pair for scale %.0f; skipped\n", scale);
      continue;
    }
    if(ft_get_focus_span(PPI[i], x, x + w, &lo, &hi)) {
      printf(
        "WARNING: %.1f..%.1f mm is outside what a crop at scale "
        "%.0f can scan; skipped\n",
        x, x + w, scale);
      continue;
    }
    r = 0;
    if(!have_prev) {
      printf("coarse bracket\n");
      r = cli_focus_bracket(PPI[i], (lo + hi) / 2, y, hi - lo, 0, 3000, 5,
                            FB_FRAME_SAMPLES, 1, &centre);
      if(r == FB_NO_PEAK) {
        printf(
          "WARNING: no usable coarse peak at scale %.0f; "
          "skipped\n",
          scale);
        continue;
      }
      if(r == 0) printf("fine bracket around %+" PRId64 "\n", centre);
    }
    if(r == 0)
      r = cli_focus_bracket(PPI[i], (lo + hi) / 2, y, hi - lo, centre, 1000, 9,
                            FB_SAMPLES, 1, &best);
    if(r < 0) {
      printf("%s; focus.txt not written\n",
             g_abort ? "interrupted" : "focus crop failed");
      return 1;
    }
    if(r == FB_NO_PEAK) {
      printf("WARNING: no usable peak at scale %.0f; skipped\n", scale);
      continue;
    }
    v = g_lens.focal_length_steps * (1 + g_lens.pixel_pitch_inches * scale);
    S[n] = scale;
    M[n] =
      ((v - best) / g_lens.focal_length_steps - 1) / g_lens.pixel_pitch_inches;
    C[n] = ccd + best;
    L[n] = optic;
    printf("peak: CCD %" PRId64 " (curve %+" PRId64 "), lens %" PRId64
           ", magnification %.0f\n",
           C[n], best, L[n], M[n]);
    prev = best;
    have_prev = 1;
    n++;
  }
  if(g_abort) {
    printf("interrupted; focus.txt not written\n");
    return 1;
  }
  if(n < CAL_MIN) {
    fprintf(stderr,
            "calibrate-focus: %d usable scales (need %d); "
            "focus.txt not written\n",
            n, CAL_MIN);
    return 1;
  }
  if(ft_fit_lens(M, C, L, n, &fit, &rc, &rl)) {
    fprintf(stderr, "calibrate-focus: fit failed; focus.txt not written\n");
    return 1;
  }
  printf(
    "\nfit (%d scales): film %.0f w %.0f fl %.0f p %.4e; rms %.0f CCD "
    "/ %.0f lens\n",
    n, fit.film_steps, fit.gap_offset_steps, fit.focal_length_steps,
    fit.pixel_pitch_inches, rc, rl);
  if(!(rc <= CAL_RMS_MAX) || !(rl <= CAL_LENS_RMS_MAX)) {
    fprintf(stderr,
            "calibrate-focus: residual over %.0f CCD / %.0f lens "
            "steps; focus.txt not written\n",
            CAL_RMS_MAX, CAL_LENS_RMS_MAX);
    return 1;
  }
  for(i = 0; i < n; i++) {
    int64_t pc, po;
    double fc, foo;
    ft_get_lens_at(&fit, M[i], &fc, &foo);
    printf("  scale %.0f: measured CCD %" PRId64 " lens %" PRId64
           ", fit %.0f / %.0f\n",
           S[i], C[i], L[i], fc, foo);
    if(!(fabs(fc - C[i]) <= FT_CALIBRATION_MARGIN_STEPS)) {
      fprintf(stderr,
              "calibrate-focus: scale %.0f is %.0f CCD steps "
              "off the fit (> %ld); focus.txt not written\n",
              S[i], fc - C[i], FT_CALIBRATION_MARGIN_STEPS);
      return 1;
    }
    if(ft_find_optics_positions(&fit, S[i], &pc, &po) ||
       !ft_are_positions_safe(pc, po)) {
      fprintf(stderr,
              "calibrate-focus: the fitted curve puts scale "
              "%.0f outside FlexColor's positions; focus.txt "
              "not written\n",
              S[i]);
      return 1;
    }
  }
  fo = fopen("focus.txt", "w");
  wr = !fo || ft_write_lens(&fit, fo) != 0;
  if(fo) wr |= fclose(fo) != 0;
  if(wr) {
    fprintf(stderr, "cannot write focus.txt\n");
    return 1;
  }
  printf("wrote focus.txt (current directory)\n");
  return 0;
}
