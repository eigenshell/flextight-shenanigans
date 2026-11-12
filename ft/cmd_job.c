/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The job commands: frames (preview, frame detection, focus check or a
 * detail/share plan -> the job file) and scan --job, which scans the
 * job's included frames, or hands it to the detail or share scan. */
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cli_internal.h"
#include "ft_job_io.h"
#include "ft_plan.h"

int cli_cmd_frames(int argc, char** argv) {
  const char* base = "strip";
  char raw[260], path[260];
  ft_film film = FT_FILM_NEGATIVE;
  double ppi = 2000, share = 0;
  int sprockets = 0, i, lines = 0, px = 0, rc, focus_failed = 0;
  int hf_half_res = -1;
  const char* select = NULL;
  const ft_holder* h = ft_find_holder("24x217");
  const ft_preview* pm = ft_find_preview("standard");
  static ft_layout L;
  static ft_job j;
  ft_axes ax;
  ft_err e;
  float* t;
  FILE* f;
  /* detailed scans: --detail neg|pos and its options */
  int detail = FT_DETAIL_NONE, dfmt = FT_DETAIL_FORMAT_DNG, dbw = FT_BW_OFF;
  int keep_raw = 0, ring_mb = FT_RING_MEGABYTES_DEFAULT, preview_set = 0;

  for(i = 0; i < argc; i += 2) {
    if(i + 1 >= argc) {
      fprintf(stderr, "frames: %s needs a value\n", argv[i]);
      return 2;
    }
    if(strcmp(argv[i], "--film") == 0) {
      if(strcmp(argv[i + 1], "slide") == 0)
        film = FT_FILM_SLIDE;
      else if(strcmp(argv[i + 1], "neg") == 0)
        film = FT_FILM_NEGATIVE;
      else {
        fprintf(stderr, "frames: --film neg|slide\n");
        return 2;
      }
    } else if(strcmp(argv[i], "--ppi") == 0)
      ppi = atof(argv[i + 1]);
    else if(strcmp(argv[i], "--sprockets") == 0) {
      if(strcmp(argv[i + 1], "yes") == 0)
        sprockets = 1;
      else if(strcmp(argv[i + 1], "no") == 0)
        sprockets = 0;
      else {
        fprintf(stderr, "frames: --sprockets yes|no\n");
        return 2;
      }
    } else if(strcmp(argv[i], "-h") == 0) {
      if(cli_parse_hold(argv[i + 1], &g_first_hold)) return 2;
    } else if(strcmp(argv[i], "--preview") == 0) {
      pm = ft_find_preview(argv[i + 1]);
      preview_set = 1;
      if(!pm) {
        fprintf(stderr, "frames: --preview standard|1000|1500\n");
        return 2;
      }
    } else if(strcmp(argv[i], "--detail") == 0) {
      if(strcmp(argv[i + 1], "neg") == 0)
        detail = FT_DETAIL_NEGATIVE;
      else if(strcmp(argv[i + 1], "pos") == 0)
        detail = FT_DETAIL_POSITIVE;
      else {
        fprintf(stderr, "frames: --detail neg|pos\n");
        return 2;
      }
    } else if(strcmp(argv[i], "--fmt") == 0) {
      if(strcmp(argv[i + 1], "dng") == 0)
        dfmt = FT_DETAIL_FORMAT_DNG;
      else if(strcmp(argv[i + 1], "tiff") == 0)
        dfmt = FT_DETAIL_FORMAT_TIFF;
      else {
        fprintf(stderr, "frames: --fmt dng|tiff\n");
        return 2;
      }
    } else if(strcmp(argv[i], "--bw") == 0) {
      if(strcmp(argv[i + 1], "off") == 0)
        dbw = FT_BW_OFF;
      else if(strcmp(argv[i + 1], "mono") == 0)
        dbw = FT_BW_MONO;
      else if(strcmp(argv[i + 1], "rgb") == 0)
        dbw = FT_BW_RGB;
      else {
        fprintf(stderr, "frames: --bw off|mono|rgb\n");
        return 2;
      }
    } else if(strcmp(argv[i], "--keep-raw") == 0) {
      if(strcmp(argv[i + 1], "yes") == 0)
        keep_raw = 1;
      else if(strcmp(argv[i + 1], "no") == 0)
        keep_raw = 0;
      else {
        fprintf(stderr, "frames: --keep-raw yes|no\n");
        return 2;
      }
    } else if(strcmp(argv[i], "--ring-mb") == 0) {
      ring_mb = atoi(argv[i + 1]);
      if(ring_mb < FT_RING_MEGABYTES_MIN || ring_mb > FT_RING_MEGABYTES_MAX) {
        fprintf(stderr, "frames: --ring-mb %d..%d\n", FT_RING_MEGABYTES_MIN,
                FT_RING_MEGABYTES_MAX);
        return 2;
      }
    } else if(strcmp(argv[i], "--select") == 0)
      select = argv[i + 1];
    else if(strcmp(argv[i], "-o") == 0)
      base = argv[i + 1];
    else if(strcmp(argv[i], "--share") == 0) {
      share = atof(argv[i + 1]);
      if(!(share == 0 || (share >= 100 && share <= 20000))) {
        fprintf(stderr,
                "frames: --share px on the frame's long side "
                "(100..20000; 0 = off)\n");
        return 2;
      }
    } else if(strcmp(argv[i], "--hf-half-res") == 0) {
      if(strcmp(argv[i + 1], "on") == 0)
        hf_half_res = 1;
      else if(strcmp(argv[i + 1], "off") == 0)
        hf_half_res = 0;
      else {
        fprintf(stderr, "frames: --hf-half-res on|off\n");
        return 2;
      }
    } else {
      fprintf(stderr, "frames: unknown option %s\n", argv[i]);
      return 2;
    }
  }
  if(hf_half_res >= 0 && !(share > 0)) {
    fprintf(stderr, "frames: --hf-half-res needs --share\n");
    return 2;
  }
  if(detail == FT_DETAIL_NONE && !(share > 0) && select) {
    fprintf(stderr, "frames: --select needs --detail neg|pos or --share\n");
    return 2;
  }
  if(!ft_is_ppi_supported(ppi)) {
    fprintf(stderr, "frames: ppi %g not supported\n", ppi);
    return 2;
  }
  if(detail == FT_DETAIL_NONE &&
     (dbw != FT_BW_OFF || keep_raw || dfmt != FT_DETAIL_FORMAT_DNG)) {
    fprintf(stderr,
            "frames: --fmt/--bw/--keep-raw need "
            "--detail neg|pos\n");
    return 2;
  }
  if(detail != FT_DETAIL_NONE) {
    /* the preview at the scan's own optics: same light, same Dmax */
    if(ppi != 3150 && ppi != 6300) {
      fprintf(stderr, "frames: --detail scans at --ppi 3150 or 6300\n");
      return 2;
    }
    if(preview_set) {
      fprintf(stderr,
              "frames: --detail previews at the scan's optics "
              "(no --preview)\n");
      return 2;
    }
    if(detail == FT_DETAIL_POSITIVE &&
       (film != FT_FILM_NEGATIVE || dfmt != FT_DETAIL_FORMAT_DNG)) {
      fprintf(stderr,
              "frames: --detail pos is for negatives and "
              "always TIFF (no --fmt)\n");
      return 2;
    }
    if(detail == FT_DETAIL_NEGATIVE && dbw != FT_BW_OFF) {
      fprintf(stderr, "frames: --bw is for --detail pos\n");
      return 2;
    }
    if(detail == FT_DETAIL_POSITIVE) dfmt = FT_DETAIL_FORMAT_TIFF;
    pm = ft_find_preview(ppi == 6300 ? "standard" : "o3150");
  }
  if(!h) {
    fprintf(stderr, "frames: no 24x217 holder geometry\n");
    return 1;
  }
  if(snprintf(raw, sizeof raw, "%s.raw", base) >= (int)sizeof raw ||
     snprintf(path, sizeof path, "%s.job", base) >= (int)sizeof path) {
    fprintf(stderr, "frames: -o name too long\n");
    return 2;
  }

  g_lamp = 255; /* the lamp level persists: set it */
  /* the preview is the run's first scan: it holds g_first_hold (-h) */
  cli_pg_begin(FT_PROGRESS_PREVIEW, 1);
  cli_pg_unit(FT_PROGRESS_PREVIEW, 1, 1);
  g_pg_track = 1;
  rc = cli_preview_scan(pm, 0, g_first_hold, raw);
  g_pg_track = 0;
  if(rc) return 1;
  if(pm->bin == 12) {
    /* the axes below assume SCAN_WIN's geometry: 666 px from pixel 2 */
    if(cli_meta_long(raw, "px") != FT_PREVIEW_PIXEL_COUNT ||
       cli_meta_long(raw, "x") != FT_PREVIEW_FIRST_PIXEL) {
      fprintf(stderr,
              "frames: %s.txt: expected px=666 x=2 (got %ld, "
              "%ld)\n",
              raw, cli_meta_long(raw, "px"), cli_meta_long(raw, "x"));
      return 1;
    }
    px = FT_PREVIEW_PIXEL_COUNT;
    t = cli_load_corrected(raw, px, 12, FT_PREVIEW_FIRST_PIXEL, &lines);
  } else {
    long mpx = cli_meta_long(raw, "px"), mx = cli_meta_long(raw, "x");
    if(cli_meta_long(raw, "bin") != pm->bin ||
       mpx < 1 ||
       mpx > 20000 ||
       mx < 0) {
      fprintf(stderr,
              "frames: %s.txt: unexpected geometry (px %ld, "
              "x %ld, bin %ld)\n",
              raw, mpx, mx, cli_meta_long(raw, "bin"));
      return 1;
    }
    t = cli_load_preview_ds(raw, (int)mpx, pm->bin, (int)mx,
                            pm->detection_factor, &lines, &px);
  }
  if(!t) return 1;

  ft_get_preview_axes(pm, cli_meta_long(raw, "x"), &ax);
  if(ft_detect_frames(t, lines, px, &ax, film, h, &L, &e)) {
    fprintf(stderr, "frames: %s\n", e.message);
    free(t);
    return 1;
  }
  if(L.used_fallback)
    printf(
      "WARNING: no trusted frame edge on part of the strip; "
      "gridded at %g mm there (frames flagged LOW)\n",
      h->grid_pitch_mm);
  if(L.blank_count) printf("note: %d blank frame(s) dropped\n", L.blank_count);
  if(L.blank_end_count)
    printf("note: %d blank frame(s) of unexposed film at the strip ends\n",
           L.blank_end_count);
  ft_convert_layout_to_job(&L, h, film, ppi, sprockets, &j);
  printf("film %s: D %.3f %.3f %.3f (%s)\n",
         film == FT_FILM_SLIDE ? "black" : "base", j.film_base_density[0],
         j.film_base_density[1], j.film_base_density[2],
         L.has_holes ? "rebate between the holes"
                     : "estimated: no hole rows, extreme film pixels");

  if(detail != FT_DETAIL_NONE) {
    j.detail = (ft_detail_output)detail;
    j.detail_format = (ft_detail_format)dfmt;
    j.detail_bw = (ft_detail_bw)dbw;
    j.keep_raw = keep_raw;
    j.ring_megabytes = ring_mb;
    if(cli_detail_plan(t, lines, px, &ax, ppi, select, &j)) {
      free(t);
      return 1;
    }
    focus_failed = 0;
  } else if(share > 0) {
    if(cli_plan_share(&j, h, share, hf_half_res > 0, select)) {
      free(t);
      return 2;
    }
  } else {
    focus_failed = cli_focus_check(t, lines, px, &ax, ppi, &j) != 0;
    if(focus_failed) {
      j.focus_mode = FT_FOCUS_SHIFTED;
      j.focus_offset_steps = 0;
    }
  }
  cli_warn_job(&j, path);

  f = fopen(path, "w");
  rc = !f;
  if(f) {
    rc = ft_write_job(&j, f) != 0;
    rc |= fclose(f) != 0;
  }
  if(rc) {
    fprintf(stderr, "frames: cannot write %s\n", path);
    free(t);
    return 1;
  }
  cli_pg_file(path);
  snprintf(path, sizeof path, "%s.png", base);
  rc = cli_write_strip_png(path, t, lines, px, &ax, &j);
  free(t);
  if(!rc) cli_pg_file(path);
  cli_print_job(&j);
  if(!(share > 0)) cli_print_options(&j);
  printf(
    "\nwrote %s.job and %s.png; edit the job, then: ft scan --job "
    "%s.job\n",
    base, base, base);
  if(detail != FT_DETAIL_NONE)
    printf(
      "detailed scan: %s, %g ppi; scan --job writes %s_frameNN%s\n",
      detail == FT_DETAIL_NEGATIVE ? "digital negatives" : "archive positives",
      ppi, base,
      detail == FT_DETAIL_NEGATIVE && dfmt == FT_DETAIL_FORMAT_DNG ? ".dng"
                                                                   : ".tif");
  if(focus_failed)
    printf(
      "\n*** FOCUS NOT CHECKED: a focus crop %s. The job uses the\n"
      "*** focus curve as is (shifted, offset 0); check the scanner and\n"
      "*** re-run frames, or edit focus/focus_offset by hand.\n",
      g_abort ? "was interrupted" : "failed");
  return rc || focus_failed ? 1 : 0;
}

/* scan --job <file> [-h s]: scan every included frame not yet done.
 * The job is validated and every frame's scan window checked (cli_crop_check)
 * before the scanner does anything; refused frames are listed, skipped,
 * left not done, and make the exit status non-zero. Per-frame focus: a
 * bracket on the frame's centre band first, centred on its focus_offset
 * (the strip's when 0); without a usable peak that centre is used. A scan
 * failure or Ctrl+C saves the job and stops; finished frames are marked
 * done, so a re-run resumes. */
int cli_cmd_scanjob(int argc, char** argv) {
  static ft_job j;
  const ft_holder* h;
  const char *path, *dot, *sep;
  char jobbase[240]; /* + _frameNN.raw.faul < 260 */
  ft_err e;
  FILE* f;
  char ref[FT_MAX_FRAMES];
  int i, nscan = 0, nref = 0, ntodo = 0, left;

  if(argc < 1) {
    fprintf(stderr, "scan --job <file.job> [-h s]\n");
    return 2;
  }
  path = argv[0];
  for(i = 1; i < argc; i += 2) {
    if(strcmp(argv[i], "-h") == 0 && i + 1 < argc) {
      if(cli_parse_hold(argv[i + 1], &g_first_hold)) return 2;
    } else {
      fprintf(stderr, "scan --job <file.job> [-h s]\n");
      return 2;
    }
  }
  /* outputs are <jobbase>_frameNN.raw: the job path without its
   * extension, so scans of different jobs never overwrite each other */
  dot = strrchr(path, '.');
  sep = strrchr(path, '/');
  if(!sep || (strrchr(path, '\\') && strrchr(path, '\\') > sep))
    sep = strrchr(path, '\\');
  if(!dot || (sep && dot < sep) || dot == (sep ? sep + 1 : path))
    dot = path + strlen(path);
  if((size_t)(dot - path) + sizeof "_frame00.raw" > sizeof jobbase) {
    fprintf(stderr, "scan --job: job path too long\n");
    return 2;
  }
  memcpy(jobbase, path, (size_t)(dot - path));
  jobbase[dot - path] = 0;
  f = fopen(path, "r");
  if(!f) {
    perror(path);
    return 1;
  }
  if(ft_read_job(&j, f, &e)) {
    fclose(f);
    fprintf(stderr, "%s: %s\n", path, e.message);
    return 1;
  }
  fclose(f);
  if(ft_validate_job(&j, &g_lens, &e)) {
    fprintf(stderr, "%s: %s\n", path, e.message);
    return 1;
  }
  h = ft_find_holder(j.holder);
  if(!h) return 1; /* validate checked it */
  if(j.detail != FT_DETAIL_NONE) return cli_scan_detail(&j, path, jobbase, h);
  if(j.share_pixels > 0) return cli_scan_share(&j, path, jobbase, h);
  /* every window through cli_crop_scan's checks before any scanner action */
  memset(ref, 0, sizeof ref);
  for(i = 0; i < (int)j.frame_count; i++) {
    const ft_job_frame* fr = &j.frames[i];
    ft_crop_request q;
    long ccd, optic;
    if(!fr->is_included || fr->is_done) continue;
    ft_make_job_window(fr, h,
                       j.focus_mode == FT_FOCUS_PER_FRAME
                         ? ft_get_frame_focus_base(&j, fr)
                         : j.focus_offset_steps,
                       &q);
    if(cli_crop_check(&q, &ccd, &optic)) {
      printf("frame %d: REFUSED (reason above); it will be skipped\n",
             fr->index);
      ref[i] = 1;
      nref++;
      g_pg_refused = 1;
    } else {
      ntodo++;
    }
  }
  cli_pg_begin(FT_PROGRESS_FRAME, ntodo);
  printf("%s: %d frame(s) to scan%s", path, ntodo, nref ? ", refused:" : "\n");
  for(i = 0; nref && i < (int)j.frame_count; i++)
    if(ref[i]) printf(" %d", j.frames[i].index);
  if(nref) printf("\n");

  g_lamp = 255; /* the lamp level persists: set it */
  for(i = 0; i < (int)j.frame_count && !g_abort; i++) {
    ft_job_frame* fr = &j.frames[i];
    ft_crop_request q;
    char out[300];
    int64_t off = j.focus_offset_steps;
    int rc;

    if(!fr->is_included || fr->is_done || ref[i]) continue;
    cli_pg_unit(FT_PROGRESS_FRAME, nscan + 1, fr->index);
    if(j.focus_mode == FT_FOCUS_PER_FRAME) {
      long base = ft_get_frame_focus_base(&j, fr);
      double lo, hi;
      printf("\n=== frame %d: focus\n", fr->index);
      if(ft_get_focus_span(fr->ppi, fr->across_start_mm,
                           fr->across_start_mm + fr->width_mm, &lo, &hi)) {
        printf("frame %d: outside the area a focus crop can scan\n", fr->index);
        rc = FB_NO_PEAK;
      } else {
        g_pg_frame = fr->index;
        rc = cli_focus_bracket(fr->ppi, (lo + hi) / 2,
                               fr->along_start_mm + fr->length_mm / 2, hi - lo,
                               base, 500, FOCUS_N, FB_FRAME_SAMPLES, 0, &off);
        g_pg_frame = 0;
      }
      if(rc < 0) {
        cli_save_job(path, &j);
        printf(
          "%s; stopped (finished frames are marked done in "
          "%s)\n",
          g_abort ? "interrupted" : "focus crop failed", path);
        return 1;
      }
      if(rc == FB_NO_PEAK) {
        printf(
          "WARNING: frame %d: no usable focus peak; using "
          "offset %ld\n",
          fr->index, base);
        off = base;
        cli_pg_focused(off, FT_PROGRESS_NONE);
      } else {
        fr->focus_offset_steps = off;
        cli_pg_focused(off, FT_PROGRESS_MEASURED);
      }
    }
    ft_make_job_window(fr, h, off, &q);
    snprintf(out, sizeof out, "%s_frame%02d.raw", jobbase, fr->index);
    q.out = out;
    printf(
      "\n=== frame %d: %s, %g ppi, bin %d (~%.0f s), focus offset "
      "%" PRId64 "\n",
      fr->index, cli_type_name(fr->type), fr->ppi, ft_get_frame_bin(fr),
      ft_estimate_scan_seconds(fr->ppi, ft_get_frame_bin(fr), q.h), off);
    g_pg_track = 1;
    rc = cli_crop_scan(&q);
    g_pg_track = 0;
    if(rc == CROP_REFUSED) {
      printf(
        "frame %d: REFUSED (reason above); not scanned, left "
        "not done\n",
        fr->index);
      ref[i] = 1;
      nref++;
      g_pg_refused = 1;
      continue;
    }
    if(rc) {
      cli_save_job(path, &j);
      printf(
        "frame %d: %s; stopped (finished frames are marked done "
        "in %s)\n",
        fr->index, g_abort ? "interrupted" : "scan failed", path);
      return 1;
    }
    nscan++;
    cli_write_crop(out, &j, fr, off);
    fr->is_done = 1;
    if(cli_save_job(path, &j)) return 1;
    cli_pg_file(out);
  }
  for(i = left = 0; i < (int)j.frame_count; i++)
    left += j.frames[i].is_included && !j.frames[i].is_done && !ref[i];
  if(g_abort && left) {
    cli_save_job(path, &j);
    printf("interrupted; finished frames are marked done in %s\n", path);
    return 1;
  }
  if(nref) {
    printf("\n%d frame(s) scanned; REFUSED:", nscan);
    for(i = 0; i < (int)j.frame_count; i++)
      if(ref[i]) printf(" %d", j.frames[i].index);
    printf(" (fix them in %s and run again)\n", path);
    return 1;
  }
  printf(nscan ? "\nall frames scanned\n"
               : "\nnothing to scan (every "
                 "included frame is done)\n");
  return 0;
}
