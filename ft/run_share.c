/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Scan to share: frames --share plans the windows at the optics with
 * the most light, scan --job of a share job scans them (focus measured
 * on one window, carried to the rest). */
#include <stdio.h>
#include <string.h>

#include "cli_internal.h"
#include "ft_plan.h"
#include "ft_share_cut.h"
#include "ft_share_cut_io.h"
#include "ft_share_job.h"

/* frames --share: pick the frames, price every bin (ft_share.h), keep
 * the most light, write the plan into the job. Focus: per-frame, which a
 * share job's scan --job takes as one bracket on the first window, at
 * its own optics, carried to the rest (no 3-point check here: it would bracket
 * at another magnification, the fastest bin at the job's ppi). -1 on a bad
 * selection (message printed). */
int cli_plan_share(ft_job* j, const ft_holder* h, double share, int hf,
                   const char* select) {
  static ft_share_frame sel[FT_MAX_FRAMES];
  static ft_share_estimate c[6];
  ft_share_options o;
  ft_err e;
  uint32_t n;
  int nc, k, i, w;

  ft_init_share_options(&o, h->scan_length_mm);
  o.target_pixels = share;
  o.half_frames_at_full_frame_ppi = hf;
  if(ft_select_share_frames(j, select, sel, &n, &e)) {
    fprintf(stderr, "frames: %s\n", e.message);
    return -1;
  }
  nc = ft_find_share_candidates(sel, n, &o, &g_lens, c, &e);
  if(nc < 1) {
    fprintf(stderr, "frames: %s\n", e.message);
    return -1;
  }
  k = ft_pick_most_light(c, nc);
  ft_apply_share_plan(j, sel, n, &o, &c[k]);
  j->focus_mode = FT_FOCUS_PER_FRAME;
  j->focus_offset_steps = 0;
  printf(
    "\n share: %g px on each frame's long side%s, %d frame(s)\n"
    "   bin   ppi  optics win    scan   focus   total  light  Dmax~\n",
    share, hf ? " (half frames at the FF ppi)" : "", n);
  for(i = 0; i < nc; i++)
    printf(" %s %3d %5.0f %7.0f %3d %5.1f m %5.1f m %5.1f m %5.1fx  %.2f\n",
           i == k ? "*" : " ", c[i].bin, c[i].ppi, c[i].scale_ppi,
           c[i].window_count, c[i].scan_seconds / 60, c[i].focus_seconds / 60,
           c[i].seconds / 60, c[i].relative_light, c[i].dmax);
  printf(" * chosen (most light); windows (job key group):\n");
  for(w = 0; w < (int)c[k].window_count; w++) {
    const ft_share_window* x = &c[k].windows[w];
    printf("   %d: frame %d", w + 1, sel[x->first_frame].index);
    if(x->last_frame > x->first_frame)
      printf(" to %d (%d selected)", sel[x->last_frame].index,
             x->last_frame - x->first_frame + 1);
    printf(", %.1f..%.1f mm\n", x->start_mm, x->start_mm + x->length_mm);
  }
  printf(
    " focus: scan --job brackets the first window, the rest carry "
    "its offset (focus = shifted: none)\n");
  return 0;
}

/* scan --job of a share job: one scan per group not yet done, every
 * window checked (cli_crop_check) before the scanner does anything. Output
 * <jobbase>_winNN.raw; its .txt gets the share keys (ft_share_cut.h) for
 * ftdev cut. A window's frames are marked done together.
 * Focus (focus = per-frame): a tandem offset moves the film-side focus
 * plane, the same at any scale, so one measured window serves the rest:
 * a full bracket until one finds a peak (centred on any offset the job
 * kept, e.g. from a stopped run), then the curve with that offset and no
 * crops, except a 3-crop check where the window's scale is above
 * FT_SHARE_FOCUS_RECHECK x the measured one (less depth of field). */
int cli_scan_share(ft_job* j, const char* path, const char* jobbase,
                   const ft_holder* h) {
  char ref[FT_MAX_FRAMES + 1];
  int g, ng = 0, i, nref = 0, ntodo = 0, nscan = 0;
  long centre = j->focus_offset_steps; /* the next bracket's centre */
  double mscale = 0;                   /* scale measured at; 0: none yet */

  for(i = 0; i < (int)j->frame_count; i++)
    if(j->frames[i].is_included && j->frames[i].group > ng)
      ng = j->frames[i].group;
  memset(ref, 0, sizeof ref);
  for(g = 1; g <= ng; g++) {
    ft_crop_request q;
    long ccd, optic;
    if(!ft_get_group_todo(j, g)) continue;
    if(ft_make_share_request(j, h, g, &q) || cli_crop_check(&q, &ccd, &optic)) {
      printf("window %d: REFUSED (reason above); it will be skipped\n", g);
      ref[g] = 1;
      nref++;
      g_pg_refused = 1;
    } else {
      ntodo++;
    }
  }
  for(i = 0; i < (int)j->frame_count; i++) /* an offset a stopped run kept */
    if(j->frames[i].is_included && j->frames[i].focus_offset_steps)
      centre = j->frames[i].focus_offset_steps;
  printf("%s: share job, %d window(s) to scan\n", path, ntodo);
  cli_pg_begin(FT_PROGRESS_WINDOW, ntodo);
  g_lamp = 255; /* the lamp level persists: set it */
  for(g = 1; g <= ng && !g_abort; g++) {
    ft_crop_request q;
    char out[300], meta[310];
    FILE* m;
    int rc;
    if(!ft_get_group_todo(j, g) || ref[g]) continue;
    ft_make_share_request(j, h, g, &q);
    snprintf(out, sizeof out, "%s_win%02d.raw", jobbase, g);
    q.out = out;
    cli_pg_unit(FT_PROGRESS_WINDOW, nscan + 1, g);
    if(j->focus_mode == FT_FOCUS_PER_FRAME) {
      double scale = q.ppi * q.bin;
      int64_t off = 0;
      ft_progress_how how;
      if(mscale > 0 && scale <= mscale * FT_SHARE_FOCUS_RECHECK) {
        printf(
          "\n=== window %d: focus offset %ld carried (measured "
          "at scale %g, this is %g): no crops\n",
          g, centre, mscale, scale);
        rc = 0;
        off = centre;
        how = FT_PROGRESS_CARRIED;
      } else {
        int check = mscale > 0;
        if(check)
          printf(
            "\n=== window %d: focus check, scale %g above "
            "%g x the measured %g\n",
            g, scale, FT_SHARE_FOCUS_RECHECK, mscale);
        else
          printf("\n=== window %d: focus\n", g);
        rc = cli_share_focus(j, g, &q, centre, check ? 3 : FOCUS_N, &off);
        if(rc < 0) {
          cli_save_job(path, j);
          printf(
            "%s; stopped (finished windows are marked done "
            "in %s)\n",
            g_abort ? "interrupted" : "focus crop failed", path);
          return 1;
        }
        how = check ? FT_PROGRESS_CHECKED : FT_PROGRESS_MEASURED;
        if(rc == FB_NO_PEAK && check) {
          printf(
            "window %d: no peak in the check; offset %ld "
            "carried\n",
            g, centre);
          off = centre;
          how = FT_PROGRESS_CARRIED;
        } else if(rc == FB_NO_PEAK) {
          printf(
            "WARNING: window %d: no usable focus peak; using "
            "offset %ld\n",
            g, centre);
          off = centre;
          how = FT_PROGRESS_NONE;
        } else {
          mscale = scale;
        }
      }
      centre = off;
      if(how != FT_PROGRESS_NONE)
        for(i = 0; i < (int)j->frame_count; i++)
          if(j->frames[i].is_included && j->frames[i].group == g)
            j->frames[i].focus_offset_steps = off;
      cli_pg_focused(off, how);
      q.focus_offset = off;
    }
    printf(
      "\n=== window %d: %.1f..%.1f mm, %g ppi, bin %d (~%.0f s), "
      "focus offset %ld\n",
      g, q.y, q.y + q.h, q.ppi, q.bin,
      ft_estimate_scan_seconds(q.ppi, q.bin, q.h), q.focus_offset);
    g_pg_track = 1;
    rc = cli_crop_scan(&q);
    g_pg_track = 0;
    if(rc == CROP_REFUSED) {
      printf("window %d: REFUSED (reason above); not scanned\n", g);
      ref[g] = 1;
      nref++;
      g_pg_refused = 1;
      continue;
    }
    if(rc) {
      cli_save_job(path, j);
      printf(
        "window %d: %s; stopped (finished windows are marked done "
        "in %s)\n",
        g, g_abort ? "interrupted" : "scan failed", path);
      return 1;
    }
    nscan++;
    snprintf(meta, sizeof meta, "%s.txt", out);
    m = fopen(meta, "a");
    if(m) {
      int bad = ft_write_share_metadata(m, j, g) != 0;
      if(fclose(m) != 0 || bad) m = NULL;
    }
    if(!m)
      fprintf(stderr,
              "warning: cannot append the share keys to %s; "
              "ftdev cut will refuse it\n",
              meta);
    for(i = 0; i < (int)j->frame_count; i++)
      if(j->frames[i].is_included && j->frames[i].group == g)
        j->frames[i].is_done = 1;
    if(cli_save_job(path, j)) return 1;
    if(m) /* the window, its share keys too */
      cli_pg_file(out);
    printf("next: ftdev cut %s\n", out);
  }
  for(g = 1, i = 0; g <= ng; g++) i += ft_get_group_todo(j, g) && !ref[g];
  if(g_abort && i) {
    cli_save_job(path, j);
    printf("interrupted; finished windows are marked done in %s\n", path);
    return 1;
  }
  if(nref) {
    printf("\n%d window(s) scanned; REFUSED:", nscan);
    for(g = 1; g <= ng; g++)
      if(ref[g]) printf(" %d", g);
    printf(" (fix them in %s and run again)\n", path);
    return 1;
  }
  printf(nscan ? "\nall windows scanned\n"
               : "\nnothing to scan (every "
                 "window is done)\n");
  return 0;
}
