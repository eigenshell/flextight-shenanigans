/* SPDX-License-Identifier: GPL-2.0-or-later */
/* What ft prints: the scanner candidates and Sancho's messages, the
 * --progress lines for the web server (ft_progress.h), and the job's
 * frame table, optics options and validation warnings. */
#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#include "cli_internal.h"
#include "ft_plan.h"
#include "io_host.h"

/* Like FlexColor's FindDevices: sc_find_and_open_scanner (sancho.h)
 * opens every \\.\ScannerN (Linux: every Imacon /dev/sgN, or --device)
 * and keeps the one whose INQUIRY names Imacon; this prints what each
 * candidate answered. */
void cli_print_inquiry_answer(uint32_t candidate_index,
                              const uint8_t* inquiry_response,
                              int32_t inquiry_length) {
  char path[IO_PATH_MAX + 1];
  if(io_candidate_path((int)candidate_index, path, sizeof path) == 0)
    path[0] = 0;
  if(inquiry_length < 0)
    printf("%s: no INQUIRY answer, skipping\n", path);
  else
    printf("%s: %.8s %.16s %.4s\n", path, inquiry_response + 8,
           inquiry_response + 16, inquiry_response + 32);
}

/* Sancho's messages (sancho.h), where ft always printed them; stdout
 * is flushed so a pipe (ftwebd) sees each line as it happens */
void cli_print_message(sc_message_stream stream, const char* text) {
  if(stream == SC_MESSAGE_ERROR) {
    fputs(text, stderr);
  } else {
    fputs(text, stdout);
    fflush(stdout);
  }
}

/* --progress (any position): machine-readable lines for the web server
 * (ft_progress.h) instead of the \r line counter. Lines are counted only
 * while a unit's own scan runs (g_pg_track), not during focus crops. */
int g_progress, g_pg_track, g_pg_refused;
long g_pg_crops; /* focus crops in this unit */
int g_pg_frame;  /* the frame focus crops are on */

static void pg_emit(const ft_progress* p) {
  char buf[320];
  if(g_progress && ft_format_progress(p, buf, sizeof buf) < sizeof buf) {
    fputs(buf, stdout);
    fflush(stdout);
  }
}

void cli_pg_begin(ft_progress_kind kind, int n) {
  ft_progress p;
  memset(&p, 0, sizeof p);
  p.type = FT_PROGRESS_BEGIN;
  p.kind = kind;
  p.number = n;
  pg_emit(&p);
}

void cli_pg_unit(ft_progress_kind kind, int i, int label) {
  ft_progress p;
  memset(&p, 0, sizeof p);
  p.type = FT_PROGRESS_UNIT;
  p.kind = kind;
  p.number = i;
  p.label = label;
  g_pg_crops = 0;
  pg_emit(&p);
}

void cli_pg_lines(long k, long total) {
  ft_progress p;
  memset(&p, 0, sizeof p);
  p.type = FT_PROGRESS_LINES;
  p.step = k;
  p.total = total;
  pg_emit(&p);
}

void cli_pg_focus(long k, long off) {
  ft_progress p;
  memset(&p, 0, sizeof p);
  p.type = FT_PROGRESS_FOCUS;
  p.step = k;
  p.label = g_pg_frame;
  p.offset = off;
  pg_emit(&p);
}

void cli_pg_sharp(long off, double s) {
  ft_progress p;
  memset(&p, 0, sizeof p);
  p.type = FT_PROGRESS_SHARP;
  p.offset = off;
  p.sharpness = s;
  pg_emit(&p);
}

void cli_pg_focused(long off, ft_progress_how how) {
  ft_progress p;
  memset(&p, 0, sizeof p);
  p.type = FT_PROGRESS_FOCUSED;
  p.offset = off;
  p.how = how;
  pg_emit(&p);
}

void cli_pg_file(const char* path) {
  ft_progress p;
  memset(&p, 0, sizeof p);
  p.type = FT_PROGRESS_FILE;
  if(strlen(path) < sizeof p.path) {
    strcpy(p.path, path);
    pg_emit(&p);
  }
}

void cli_pg_end(ft_progress_status s) {
  ft_progress p;
  memset(&p, 0, sizeof p);
  p.type = FT_PROGRESS_END;
  p.status = s;
  pg_emit(&p);
}

/* Per included frame: every usable bin at its ppi with the scan time,
 * light per sample and per-read Dmax estimate (ft_plan.h); totals for
 * the fastest and the most-light choice. The job's bin key picks one. */
void cli_print_options(const ft_job* j) {
  double t_fast = 0, t_light = 0;
  int i, k, n, any = 0;
  uint32_t b[6];
  printf(
    "\n optics per frame: bin = time, light per sample, Dmax~ "
    "(job key bin; 0 = fastest)\n");
  for(i = 0; i < (int)j->frame_count; i++) {
    const ft_job_frame* f = &j->frames[i];
    if(!f->is_included) continue;
    n = ft_find_bins_for_ppi(f->ppi, b);
    if(n < 1) continue;
    any = 1;
    printf(" %3d %5g ppi ", f->index, f->ppi);
    for(k = 0; k < n; k++) {
      double l = ft_estimate_relative_light(&g_lens, f->ppi * b[k]);
      printf(" %s%d: %3.0f s %.1fx %.2f", k ? "| " : "", b[k],
             ft_estimate_scan_seconds(f->ppi, b[k], f->length_mm), l,
             ft_estimate_dmax_for_light(l));
    }
    printf("\n");
    t_fast += ft_estimate_scan_seconds(f->ppi, b[0], f->length_mm);
    t_light += ft_estimate_scan_seconds(f->ppi, b[n - 1], f->length_mm);
  }
  if(any)
    printf(
      " all included frames: ~%.1f min fastest, ~%.1f min most "
      "light (plus focus crops)\n",
      t_fast / 60, t_light / 60);
}

const char* cli_type_name(ft_frame_type t) {
  static const char* const names[] = {"full", "half", "panorama", "partial"};
  return (unsigned)t < sizeof names / sizeof names[0] ? names[t] : "?";
}

void cli_print_job(const ft_job* j) {
  int i;
  printf("\n frame  type      y0     len    x0   width  tilt  ppi   conf\n");
  for(i = 0; i < (int)j->frame_count; i++) {
    const ft_job_frame* f = &j->frames[i];
    printf(" %3d%s  %-8s %6.1f %6.1f %5.1f %6.1f %5.2f %5g  %s\n", f->index,
           f->is_included ? " " : "-", cli_type_name(f->type),
           f->along_start_mm, f->length_mm, f->across_start_mm, f->width_mm,
           f->tilt_degrees, f->ppi, f->is_confidence_low ? "LOW" : "ok");
  }
  printf(" focus: %s, offset %" PRId64 " CCD steps\n",
         j->focus_mode == FT_FOCUS_PER_FRAME ? "per frame" : "shifted curve",
         j->focus_offset_steps);
}

/* Warn (per included frame) about anything ft_validate_job would refuse
 * in scan --job; the job is written regardless, to be fixed by hand. */
void cli_warn_job(const ft_job* j, const char* path) {
  static ft_job one;
  ft_err e, all;
  int i, n = 0;

  if(ft_validate_job(j, &g_lens, &all) == 0) return;
  printf("WARNING: scan --job will refuse %s as written (fix it there):\n",
         path);
  for(i = 0; i < (int)j->frame_count; i++) {
    if(!j->frames[i].is_included) continue;
    one = *j;
    one.frame_count = 1;
    one.frames[0] = j->frames[i];
    if(ft_validate_job(&one, &g_lens, &e)) {
      printf("  %s\n", e.message);
      n++;
    }
  }
  if(!n) printf("  %s\n", all.message);
}
