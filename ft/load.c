/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Files ft reads and writes around a scan: a scan's raw data and .txt
 * metadata, flat-fielded into images, the Faul Pixs table, the focus
 * curve (focus.txt) and the job file's atomic rewrite. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cli_internal.h"
#include "ft_calib.h"
#include "sc_internal.h"

/* Save the device's Faul Pixs table (e0 @ 0x400, 318 B; ASCII, per
 * channel a "100 0" line then "<ccd pixel>\t<+999 | -n>" lines) so the
 * host can interpolate the defective CCD pixels, as FlexColor does. */
void cli_save_faul(const char* path) {
  BYTE cdb[10], buf[0x13e];
  FILE* f;
  int r;
  memcpy(cdb, CDB_PAGE, 10);
  cdb[2] = 0xe0;
  cdb[4] = 0x04;
  cdb[7] = 0x01;
  cdb[8] = 0x3e;
  r = scsi_send_command(cdb, 10, SCSI_FROM_DEVICE, buf, sizeof buf, TIMEOUT_MS);
  if(r < 0) {
    printf("Faul Pixs: %s\n", scsi_error_text(r));
    return;
  }
  f = fopen(path, "wb");
  if(!f) {
    perror(path);
    return;
  }
  fwrite(buf, 1, (size_t)r, f);
  fclose(f);
}

/* Whole file into a malloc'd buffer (NULL on any error; *size set). */
void* cli_load_file(const char* path, long* size) {
  FILE* f = fopen(path, "rb");
  void* buf = NULL;
  long n;
  *size = 0;
  if(!f) return NULL;
  if(fseek(f, 0, SEEK_END) == 0 &&
     (n = ftell(f)) >= 0 &&
     fseek(f, 0, SEEK_SET) == 0) {
    buf = malloc(n > 0 ? (size_t)n : 1);
    if(buf && fread(buf, 1, (size_t)n, f) != (size_t)n) {
      free(buf);
      buf = NULL;
    }
    if(buf) *size = n;
  }
  fclose(f);
  return buf;
}

/* key=value from a scan's .txt; -1 if absent */
long cli_meta_long(const char* scan, const char* key) {
  char path[300], line[128];
  size_t n = strlen(key);
  long v = -1;
  FILE* f;
  if(snprintf(path, sizeof path, "%s.txt", scan) >= (int)sizeof path) return -1;
  f = fopen(path, "r");
  if(!f) return -1;
  while(fgets(line, sizeof line, f))
    if(strncmp(line, key, n) == 0 && line[n] == '=') v = atol(line + n + 1);
  fclose(f);
  return v;
}

/* Load <scan>, <scan>.cal (and .faul when x >= 0: x = the scan's first
 * output pixel) as a flat-fielded, aligned image: returns lines*px*3
 * floats (caller frees), *lines_out set; NULL on failure. */
float* cli_load_corrected(const char* scan, int px, int bin, int x,
                          int* lines_out) {
  char path[300];
  long nraw = 0, ncal = 0, nfaul = 0, lines, cl;
  unsigned short *raw = NULL, *cal = NULL;
  float *dark = NULL, *white = NULL, *t = NULL;
  ft_err e;

  if(px < 1 || px > 20000 || bin < 1 || bin > 12) {
    fprintf(stderr, "%s: bad geometry (px %d, bin %d)\n", scan, px, bin);
    return NULL;
  }
  if(snprintf(path, sizeof path, "%s.cal", scan) >= (int)sizeof path) {
    fprintf(stderr, "%s: name too long\n", scan);
    return NULL;
  }
  raw = cli_load_file(scan, &nraw);
  cal = cli_load_file(path, &ncal);
  dark = malloc((size_t)px * 3 * sizeof *dark);
  white = malloc((size_t)px * 3 * sizeof *white);
  lines = nraw / ((long)px * 6);
  cl = ncal / ((long)px * 6);
  if(!raw ||
     !cal ||
     !dark ||
     !white ||
     lines < 1 ||
     cl < 1 ||
     lines > 1000000) {
    fprintf(stderr, "%s: cannot load scan data\n", scan);
    goto out;
  }
  if(ft_split_calibration(cal, (int)cl, px, dark, white, &e)) {
    fprintf(stderr, "%s: %s\n", scan, e.message);
    goto out;
  }
  t = malloc((size_t)lines * px * 3 * sizeof *t);
  if(!t) {
    fprintf(stderr, "%s: out of memory\n", scan);
    goto out;
  }
  ft_apply_flat_field(raw, (int)lines, px, dark, white, t);
  if(x >= 0) {
    char* faul;
    snprintf(path, sizeof path, "%s.faul", scan);
    faul = cli_load_file(path, &nfaul);
    if(faul) {
      int32_t pixs[3][FT_FAULTY_PIXEL_MAX];
      uint32_t cnt[3];
      ft_parse_faulty_pixels(faul, (size_t)nfaul, pixs, cnt);
      free(faul);
      if(ft_repair_faulty_pixels(t, (int)lines, px, pixs, cnt, x, bin)) {
        fprintf(stderr, "%s: defective pixel fix failed\n", scan);
        free(t);
        t = NULL;
        goto out;
      }
    } else {
      printf("note: no %s; defective pixels left as they are\n", path);
    }
  }
  *lines_out = ft_align_rgb_rows(t, (int)lines, px, 12 / bin);
out:
  free(raw);
  free(cal);
  free(dark);
  free(white);
  return t;
}

#define WHITE_CLIP 15500.0f /* raw white this high: R clips (~15860) */

/* Load a 1000/1500 ppi preview as its detection image: flat-fielded and
 * defect-fixed at full resolution in chunks of lines, box-averaged by f,
 * then RGB-aligned (k / f lines). The full-size image is never held: a
 * 1500 ppi preview is ~13700 x 1900 px, too big as floats for a 32-bit
 * process. Returns (lines/f) x (px/f) x 3 floats, NULL on failure. */
float* cli_load_preview_ds(const char* scan, int px, int bin, int x, int f,
                           int* lines_out, int* px_out) {
  char path[300], *faul;
  long ncal = 0, nfaul = 0, total, cl, done, n, lo, po, i;
  unsigned short *cal = NULL, *buf = NULL;
  float *dark = NULL, *white = NULL, *tf = NULL, *t = NULL;
  int32_t pixs[3][FT_FAULTY_PIXEL_MAX];
  uint32_t cnt[3] = {0, 0, 0};
  int have_faul = 0, ok = 0;
  long chunk = 64L * f;
  FILE* fr = NULL;
  ft_err e;

  if(px < 1 || px > 20000 || bin < 1 || bin > 12 || f < 1 || (12 / bin) % f) {
    fprintf(stderr, "%s: bad geometry (px %d, bin %d, f %d)\n", scan, px, bin,
            f);
    return NULL;
  }
  if(snprintf(path, sizeof path, "%s.cal", scan) >= (int)sizeof path) {
    fprintf(stderr, "%s: name too long\n", scan);
    return NULL;
  }
  cal = cli_load_file(path, &ncal);
  dark = malloc((size_t)px * 3 * sizeof *dark);
  white = malloc((size_t)px * 3 * sizeof *white);
  cl = ncal / ((long)px * 6);
  if(!cal || !dark || !white || cl < 1) {
    fprintf(stderr, "%s: cannot load the calibration lines\n", scan);
    goto out;
  }
  if(ft_split_calibration(cal, (int)cl, px, dark, white, &e)) {
    fprintf(stderr, "%s: %s\n", scan, e.message);
    goto out;
  }
  for(i = 0; i < (long)px * 3; i++)
    if(white[i] >= WHITE_CLIP) {
      printf(
        "WARNING: white reference at %.0f counts (clips at "
        "~15860): open areas may clip; dim the lamp (-l)\n",
        white[i]);
      break;
    }
  snprintf(path, sizeof path, "%s.faul", scan);
  faul = cli_load_file(path, &nfaul);
  if(faul) {
    ft_parse_faulty_pixels(faul, (size_t)nfaul, pixs, cnt);
    free(faul);
    have_faul = 1;
  } else {
    printf("note: no %s; defective pixels left as they are\n", path);
  }
  fr = fopen(scan, "rb");
  if(!fr ||
     fseek(fr, 0, SEEK_END) != 0 ||
     (total = ftell(fr)) < 0 ||
     fseek(fr, 0, SEEK_SET) != 0) {
    fprintf(stderr, "%s: cannot read the scan\n", scan);
    goto out;
  }
  total /= (long)px * 6;
  lo = total / f;
  po = px / f;
  if(lo < 1 || po < 1 || total > 1000000) {
    fprintf(stderr, "%s: cannot load scan data\n", scan);
    goto out;
  }
  t = malloc((size_t)lo * po * 3 * sizeof *t);
  buf = malloc((size_t)chunk * px * 3 * sizeof *buf);
  tf = malloc((size_t)chunk * px * 3 * sizeof *tf);
  if(!t || !buf || !tf) {
    fprintf(stderr, "%s: out of memory\n", scan);
    goto out;
  }
  for(done = 0; done < lo * f; done += n) {
    n = lo * f - done < chunk ? lo * f - done : chunk; /* multiple of f */
    if(fread(buf, (size_t)px * 6, (size_t)n, fr) != (size_t)n) {
      fprintf(stderr, "%s: short read\n", scan);
      goto out;
    }
    ft_apply_flat_field(buf, (int)n, px, dark, white, tf);
    if(have_faul &&
       ft_repair_faulty_pixels(tf, (int)n, px, pixs, cnt, x, bin)) {
      fprintf(stderr, "%s: defective pixel fix failed\n", scan);
      goto out;
    }
    ft_box_average(tf, (int)n, px, f, t + (size_t)(done / f) * po * 3);
  }
  *lines_out = ft_align_rgb_rows(t, (int)lo, (int)po, 12 / bin / f);
  *px_out = (int)po;
  ok = 1;
out:
  if(fr) fclose(fr);
  free(cal);
  free(dark);
  free(white);
  free(buf);
  free(tf);
  if(!ok) {
    free(t);
    t = NULL;
  }
  return t;
}

/* Focus: thin lens on one rail (libft/core/ft_focus.h), fitted to the sharpest
 * point of eight CCD focus brackets at 3807..6230 px/inch (2026-10-12).
 * FlexColor's own crop/preview pairs sit 9000-10000 CCD steps short of
 * that peak on this scanner, and are visibly softer, so crop does not use
 * them. The curve: focus.txt in the current directory if present (written
 * by calibrate-focus), else this scanner's fit compiled into libft. */
ft_lens g_lens;

void cli_load_lens(void) {
  FILE* f = fopen("focus.txt", "r");
  ft_err e;
  g_lens = ft_lens_default;
  if(!f) return;
  if(ft_read_lens(&g_lens, f, &e)) {
    fprintf(stderr, "focus.txt: %s; using the built-in curve\n", e.message);
    g_lens = ft_lens_default;
  } else {
    printf("focus.txt: film=%.0f w=%.0f fl=%.0f p=%.4e\n", g_lens.film_steps,
           g_lens.gap_offset_steps, g_lens.focal_length_steps,
           g_lens.pixel_pitch_inches);
  }
  fclose(f);
}

/* Atomic rewrite: <path>.tmp, then renamed over path, so an interrupted
 * write never leaves a truncated job. */
int cli_save_job(const char* path, const ft_job* j) {
  char tmp[300];
  FILE* f;
  int rc;
  if(snprintf(tmp, sizeof tmp, "%s.tmp", path) >= (int)sizeof tmp) {
    fprintf(stderr, "%s: name too long\n", path);
    return 1;
  }
  f = fopen(tmp, "w");
  rc = !f;
  if(f) {
    rc = ft_write_job(j, f) != 0;
    rc |= fclose(f) != 0;
  }
  if(!rc && replace_file(tmp, path)) {
    fprintf(stderr, "cannot replace %s (%s)\n", path, os_error_text());
    rc = 1;
  }
  if(rc) {
    fprintf(stderr, "cannot rewrite %s\n", path);
    remove(tmp);
  }
  return rc;
}
