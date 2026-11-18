/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Scans on the wire: FlexColor's captured SetWindow templates and the
 * scan presets, one scan cycle (cmd_scan), synthesized crops and the
 * whole-holder previews, and the scan and crop commands. */
#include <inttypes.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cli_internal.h"
#include "ft_endian.h"
#include "ft_job_window.h"
#include "ft_maint.h"
#include "io_scsi.h"
#include "sc_commands.h"
#include "sc_maint.h"
#include "sc_motion.h"
#include "sc_run.h"
#include "sc_safety.h"
#include "sc_scan.h"
#include "sc_stream.h"
#include "sc_window.h"

/* FlexColor's captured SetWindow templates (scan and end descriptors)
 * live in sancho/sc_run.c (sc_copy_scan_template); IDLE_WIN and EXIT_WIN
 * (the moves' templates) in sancho/sc_motion.c. */

/* Descriptor geometry, all big-endian u32 (session 6: 2000/1000 ppi crops
 * and a 3f strip, checked against the TIFFs FlexColor saved):
 *  @10 resolution x 10000 (5250000 = 525 ppi preview, 63000000 = 6300 ppi
 *      max): line pitch along the strip.
 *  @14 first pixel across the film     @22 pixels per line (block = px*6)
 *  @18 first line along the strip      @26 number of lines
 *  @56 CCD position, @60 lens position, @64 drum position (motor steps,
 *      the CCD/OPTIC/DRUM columns of the scanner's FP<serial>.txt). The host
 *      picks them; they set magnification and focus, see F_CCD.
 * The six 3f frames differ ONLY in @18; each end descriptor is its scan
 * descriptor with bytes 8-52 zeroed. Never command outside the observed
 * range. */
#define F_X 14
#define F_Y 18
#define F_PX 22
#define F_LINES 26
#define F_BIN                                           \
  51 /* CCD pixels summed per output pixel: 12 preview, \
        6 for 1000 ppi and 3f, 3 for 2000 ppi; byte 55  \
        is always 12 / bin. Output pixel j covers CCD   \
        pixels (x + j) * bin + 144 ... + bin - 1 */

/* One scan as cmd_scan sends it: a scan descriptor and the end
 * descriptor that goes with it. */
struct preset {
  const char* name;
  const uint8_t *scan, *end;
  const char* what;
};

/* Captured scan setups (sancho's templates, sc_copy_scan_template). Each
 * pairs a scan descriptor with the end descriptor FlexColor sent after
 * it. */
static const struct preset_template {
  const char* name;
  sc_scan_template template_id;
  const char* what;
} PRESETS[] = {
  {"preview", SC_TEMPLATE_PREVIEW, "525 ppi, whole holder"},
  {"2000", SC_TEMPLATE_2000, "2000 ppi, one frame (session 6 crop)"},
  {"1000", SC_TEMPLATE_1000, "1000 ppi, one frame (session 6 crop)"},
  {"3f", SC_TEMPLATE_3F, "3f raw, 630 ppi, autoframe frame"},
};
/* 3f autoframe start lines for frames 1-6 of the 24x36x6 holder */
static const long F3_Y[6] = {50, 967, 1910, 2852, 3795, 4737};

long g_ccd = -1, g_optic = -1; /* -1: keep the template's */

/* a crop or preview a check refused before anything was sent (a failed
 * scan is 1) */
#define CROP_REFUSED 2

/* sc_are_positions_ok (sc_safety.h): 1 when the CCD/lens pair is safe,
 * else 0 with the reason on stderr. */
int cli_pos_ok(long a, long b) {
  return sc_are_positions_ok(a, b, cli_print_message) ? 1 : 0;
}

/* Lamp level (u8 @76), the only light lever (2026-10-12): FlexColor's
 * maintenance Monitor sends 0..255 here as its lamp spinner moves; its
 * scan descriptors send 0, its idle/exit descriptors 1. 0 keeps the
 * current level, any other value sets it and it sticks across scans.
 * White level vs lamp (1000 ppi crop optics, R): 1 -> 47 %, 32 -> 67 %,
 * 64 -> 84 %, 80 -> 92 %, 96..255 -> 100 % (flat), no hysteresis; dimmer
 * is slightly redder. Nothing raises the light above 96; integration
 * time is not a descriptor field. */
#define F_LAMP 76
int g_lamp = -1; /* -1: keep the template's */

/* --probe L[:kinds][,L...] and --stall L:ms (scan, crop): verification
 * hooks in the image flood only (not calibration). At kept line L the read
 * queue is drained, then: i = INQUIRY (live ring indices, state), g = GET
 * WINDOW, p = peek 4000:8ed0 (drum pos + target). Default kinds "i".
 * A stall stops reading for ms at line L (host-stall test). */
/* --probe at image line line (sc_stream.h sc_probe_function): i =
 * INQUIRY (live ring indices, state), g = GET WINDOW, p = peek 4000:8ed0
 * (drum pos + target). */
static void run_probe(int64_t line, const char* kinds, uint32_t t) {
  uint8_t cdb[10], buf[96];
  ft_err e;
  int r, i;
  printf("\nprobe line %ld (+%lu ms):\n", (long)line, (unsigned long)t);
  for(; *kinds; kinds++) {
    if(*kinds == 'i') {
      cli_cmd_inquiry();
    } else if(*kinds == 'g') {
      cli_cmd_getwin();
    } else if(*kinds == 'p' &&
              ft_build_memory_read(0x4000, 0x8ed0, 8, cdb, &e) >= 0) {
      memset(buf, 0, sizeof buf);
      r = sc_maint_peek(cdb, buf, 8);
      if(r < 0) {
        printf("peek 8ed0: %s\n", io_error_text(r));
        continue;
      }
      printf("peek 4000:8ed0:");
      for(i = 0; i < r; i++) printf(" %02x", buf[i]);
      printf("  drum pos %" PRIu32 " tgt %" PRIu32 "\n",
             ft_read_little_endian32(buf), ft_read_little_endian32(buf + 4));
    }
  }
  fflush(stdout);
}

/* A flood's full lines go to its file. */
static int32_t keep_line(FILE* f, const uint8_t* line, uint32_t length) {
  return fwrite(line, 1, length, f) != length;
}

/* without --progress: the \r line counter */
static void report_flood_read(void* context, int64_t kept, int64_t total,
                              bool failed, bool is_full_line) {
  (void)context;
  if(!g_progress && !failed && kept && kept % 500 == 0 && is_full_line)
    printf("  %ld/%ld\r", (long)kept, (long)total), fflush(stdout);
}

/* One scan's files (cmd_scan's sinks for sc_run_scan): <out>.faul,
 * <out>.cal and <out>. */
typedef struct scan_files {
  /* the image file's name */
  const char* out;
  /* <out>.cal and <out>; NULL: not open */
  FILE *cal, *raw;
  /* a sidecar's name */
  char meta[260];
} scan_files;

static void save_faulty_pixels(void* context, const uint8_t* table,
                               uint32_t length) {
  scan_files* files = context;
  sprintf(files->meta, "%s.faul", files->out);
  cli_save_faul(files->meta, table, length);
}

static int32_t open_calibration(void* context) {
  scan_files* files = context;
  sprintf(files->meta, "%s.cal", files->out);
  files->cal = fopen(files->meta, "wb");
  if(!files->cal) {
    perror(files->meta);
    return -1;
  }
  return 0;
}

static int32_t keep_calibration_line(void* context, const uint8_t* line,
                                     uint32_t length) {
  scan_files* files = context;
  return keep_line(files->cal, line, length);
}

static void close_calibration(void* context) {
  scan_files* files = context;
  if(files->cal) fclose(files->cal);
  files->cal = NULL;
}

/* nothing to start once the calibration is kept */
static int32_t go_on(void* context) {
  (void)context;
  return 0;
}

static int32_t open_image(void* context, int64_t lines, uint16_t block_length) {
  scan_files* files = context;
  (void)block_length;
  printf("reading %ld lines -> %s\n", (long)lines, files->out);
  files->raw = fopen(files->out, "wb");
  if(!files->raw) {
    perror(files->out);
    return -1;
  }
  return 0;
}

static int32_t keep_image_line(void* context, const uint8_t* line,
                               uint32_t length) {
  scan_files* files = context;
  return keep_line(files->raw, line, length);
}

static void close_image(void* context, int64_t kept, int64_t wanted,
                        uint16_t block_length) {
  scan_files* files = context;
  fclose(files->raw);
  files->raw = NULL;
  printf("\nwrote %ld x %u B -> %s%s\n", (long)kept, block_length, files->out,
         kept == wanted ? "" : " (INCOMPLETE)");
}

/* <out>.txt: the scan's geometry, from the descriptor as the scanner left
 * it (the resolution, pixels and lines from the one sent). */
static void write_metadata(const char* preset, const sc_scan_result* r,
                           scan_files* files) {
  const uint8_t* desc = r->window;
  FILE* f;
  sprintf(files->meta, "%s.txt", files->out);
  f = fopen(files->meta, "w");
  if(f) {
    fprintf(f,
            "preset=%s\n"
            "ppi=%" PRIu32
            "\n"
            "px=%" PRIu32
            "\n"
            "x=%" PRIu32
            "\n"
            "lines=%" PRIu32
            "\n"
            "y=%" PRIu32
            "\n"
            "bin=%u\n"
            "blklen=%u\n"
            "kept=%ld\n"
            "cal_lines=250\n"
            "ccd=%" PRIu32
            "\n"
            "optic=%" PRIu32
            "\n"
            "lamp=%u\n",
            preset, r->resolution / 10000, r->pixels,
            ft_read_big_endian32(desc, F_X), r->window_lines,
            ft_read_big_endian32(desc, F_Y), desc[F_BIN], r->block_length,
            (long)r->kept_lines, ft_read_big_endian32(desc, F_CCD),
            ft_read_big_endian32(desc, F_OPTIC), desc[F_LAMP]);
    fclose(f);
  }
}

/* ft's side of one scan: its files, the sinks into them and the task
 * context sc_window scans with (ft's globals). */
typedef struct scan_run {
  scan_files files;
  sc_scan_sinks sinks;
  sc_task_context context;
} scan_run;

/* Sets up run for a scan into out: 0, or 1 when the name is too long
 * (said why). */
static int prepare_scan(scan_run* run, const char* out) {
  if(strlen(out) + sizeof ".faul" > sizeof run->files.meta) {
    fprintf(stderr, "output name too long: %s\n", out);
    return 1;
  }
  memset(run, 0, sizeof *run);
  run->files.out = out;
  run->sinks.context = &run->files;
  run->sinks.faulty_pixels = save_faulty_pixels;
  run->sinks.calibration_begin = open_calibration;
  run->sinks.calibration_line = keep_calibration_line;
  run->sinks.calibration_end = close_calibration;
  run->sinks.calibration_done = go_on;
  run->sinks.image_begin = open_image;
  run->sinks.image_line = keep_image_line;
  run->sinks.image_end = close_image;
  run->sinks.report = report_flood_read;
  run->sinks.probe = run_probe;
  run->context.abort = &g_abort;
  run->context.lamp = g_lamp;
  run->context.first_hold_ms = g_first_hold;
  run->context.image_hooks_on = true;
  run->context.lens = &g_lens;
  run->context.sinks = &run->sinks;
  run->context.message = cli_print_message;
  return 0;
}

/* One scan (sancho's sc_run_scan, see sc_run.h for the sequence). Its
 * calibration lines go to <out>.cal and its image to <out>, the Faul
 * Pixs table to <out>.faul, the geometry to <out>.txt.
 *
 * y >= 0 moves the window along the strip (only @18 changes, exactly as
 * between FlexColor's 3f frames). keep > 0 stops after that many lines
 * with the end descriptor, as FlexColor's Stop does. */
static int cmd_scan(const struct preset* p, long y, long keep, uint32_t hold_ms,
                    const char* out) {
  scan_run run;
  sc_scan_request request;
  sc_scan_result result;
  int32_t rc;

  if(g_abort) {
    printf("interrupted: not starting another scan\n");
    return 1;
  }
  if(prepare_scan(&run, out)) return 1;

  memset(&request, 0, sizeof request);
  request.name = p->name;
  request.what = p->what;
  request.scan = p->scan;
  request.end = p->end;
  request.ccd = g_ccd;
  request.lens = g_optic;
  request.start_line = y;
  request.wanted_lines = keep;
  request.hold_ms = hold_ms;

  rc = sc_scan_descriptor(&request, &run.context, &result);
  if(result.image_read) write_metadata(p->name, &result, &run.files);
  return rc == 0 ? 0 : 1;
}

/* A captured preset (PRESETS) through cmd_scan. */
static int scan_preset(const struct preset_template* t, long y, long keep,
                       uint32_t hold_ms, const char* out) {
  uint8_t scan[84], end[84];
  struct preset p;
  sc_copy_scan_template(t->template_id, scan, end);
  p.name = t->name;
  p.what = t->what;
  p.scan = scan;
  p.end = end;
  return cmd_scan(&p, y, keep, hold_ms, out);
}

/* Synthesized crop at any resolution: the 2000 ppi crop descriptor with
 * only the decoded fields replaced (session 6):
 *   @10 ppi x 10000, @14/@18 origin and @22/@26 size in output pixels at
 *   that ppi (square pixels; origin fixed on the holder: both captured
 *   crops centre the frame at 16.8 mm across), @51 bin = the largest divisor
 *   of 12 with ppi x bin <= 6300 (preview 12, 1000 -> 6, 2000 -> 3,
 *   1200 -> 4), @55 = 12 / bin.
 * CCD/lens @56/@60: the in-focus pair for the optical scale ppi x bin
 * (ft_find_optics_positions on the focus curve, see cli_load_lens), or -p.
 * mm in, clamped to the area the captured scans covered. */
/* The crop's window, for sc_safety.h. */
static sc_crop_window crop_window(const ft_crop_request* r) {
  sc_crop_window window;
  window.ppi = r->ppi;
  window.x = r->x;
  window.y = r->y;
  window.w = r->w;
  window.h = r->h;
  window.bin = r->bin;
  window.ccd = r->ccd;
  window.lens = r->optic;
  window.focus_offset = r->focus_offset;
  window.ccd_only = r->ccd_only != 0;
  return window;
}

static long crop_bin(const ft_crop_request* r) {
  sc_crop_window window = crop_window(r);
  return sc_crop_bin(&window);
}

/* Every check crop_scan makes before it sends anything (sc_check_crop):
 * 0 with the CCD/lens pair it would use in *ccd / *optic, or
 * CROP_REFUSED (reason printed). */
static int check_crop(const ft_crop_request* r, long* ccd_out,
                      long* optic_out) {
  sc_crop_window window = crop_window(r);
  int64_t ccd, optic;
  if(sc_check_crop(&window, &g_lens, &ccd, &optic, cli_print_message))
    return CROP_REFUSED;
  *ccd_out = (long)ccd;
  *optic_out = (long)optic;
  return 0;
}

/* One scan from the captured 2000 ppi crop descriptor (SCAN_2000) with
 * only the decoded fields replaced: @10 ppi, @14/@18 origin and @22/@26
 * size in output pixels/lines, @51 bin, @55 = 12 / bin and the CCD/lens
 * pair (sancho's sc_scan_fields). Every synthesized scan (crops,
 * 1000/1500 ppi previews) is built there, so all of them follow the
 * same proven construction. */
static int synth_scan(const char* name, const char* what, double ppi, long bin,
                      long x_out, long y_line, long px, long lines, long ccd,
                      long optic, long keep, uint32_t hold, const char* out) {
  scan_run run;
  sc_fields_scan scan;
  sc_scan_result result;
  int32_t rc;

  if(prepare_scan(&run, out)) return 1;
  memset(&scan, 0, sizeof scan);
  scan.name = name;
  scan.what = what;
  scan.fields.resolution = (uint32_t)(long)(ppi * 10000 + 0.5);
  scan.fields.bin = (uint32_t)bin;
  scan.fields.first_pixel = (uint32_t)x_out;
  scan.fields.first_line = (uint32_t)y_line;
  scan.fields.pixels = (uint32_t)px;
  scan.fields.lines = (uint32_t)lines;
  scan.fields.ccd = ccd;
  scan.fields.lens = optic;
  scan.keep_lines = keep;
  scan.hold_ms = hold;
  rc = sc_scan_fields(&scan, &run.context, &result);
  if(result.image_read) write_metadata(name, &result, &run.files);
  return rc ? 1 : 0;
}

static int crop_scan(const ft_crop_request* r) {
  long bin, ccd, optic;
  double scale, cx;

  if(check_crop(r, &ccd, &optic)) return CROP_REFUSED;
  bin = crop_bin(r); /* check_crop: valid */
  scale = r->ppi * bin;
  cx = ft_get_ccd_pixel_from_mm(r->x, scale);
  return synth_scan(
    "crop", "synthesized crop", r->ppi, bin,
    (long)((cx - FT_CCD_FIRST_PIXEL) / bin + 0.5),
    (long)(r->y / 25.4 * r->ppi + 0.5), (long)(r->w / 25.4 * r->ppi + 0.5),
    (long)(r->h / 25.4 * r->ppi + 0.5), ccd, optic, r->keep, r->hold, r->out);
}

/* A whole-holder preview at 1000 or 1500 ppi (libft/core/ft_preview.h):
 * synthesized over the standard preview's window at their optics (bin 6
 * / 4), on the focus curve: the fastest way to those resolutions. */
static int preview_scan(const ft_preview* m, long keep, uint32_t hold,
                        const char* out) {
  static char what[80];
  double x0, w, len, scale = m->ppi * m->bin;
  int64_t ccd, optic;
  long x_out, px;

  if(ft_find_optics_positions(&g_lens, scale, &ccd, &optic)) {
    fprintf(stderr, "preview %s: no focus for optical scale %.0f\n", m->name,
            scale);
    return CROP_REFUSED;
  }
  if(!cli_pos_ok(ccd, optic)) return CROP_REFUSED;
  ft_get_preview_window(&x0, &w, &len);
  x_out =
    (long)((ft_get_ccd_pixel_from_mm(x0, scale) - FT_CCD_FIRST_PIXEL) / m->bin +
           0.5);
  px = (long)(w / 25.4 * m->ppi + 0.5);
  if(x_out < 0 ||
     (x_out + px) * m->bin > FT_CCD_PIXEL_COUNT ||
     px * 6 > 60000) {
    fprintf(stderr, "preview %s: window runs off the CCD\n", m->name);
    return CROP_REFUSED;
  }
  snprintf(what, sizeof what,
           "%g ppi preview, whole holder (optics %.0f, "
           "bin %d)",
           m->ppi, scale, m->bin);
  return synth_scan(m->name, what, m->ppi, m->bin, x_out, 0, px,
                    ft_get_preview_line_count(m), ccd, optic, keep, hold, out);
}

int cli_cmd_crop(int argc, char** argv) {
  ft_crop_request r;
  int i;

  if(argc < 5) {
    fprintf(stderr,
            "crop <ppi> <x_mm> <y_mm> <w_mm> <h_mm> "
            "[-b bin] [-n lines] [-h s] [-p ccd,lens] [-l lamp] "
            "[-o file]\n");
    return 2;
  }
  memset(&r, 0, sizeof r);
  r.ppi = atof(argv[0]);
  r.x = atof(argv[1]);
  r.y = atof(argv[2]);
  r.w = atof(argv[3]);
  r.h = atof(argv[4]);
  r.ccd = r.optic = -1;
  r.hold = 10000;
  r.out = "crop.raw";
  for(i = 5; i + 1 < argc; i += 2) {
    if(strcmp(argv[i], "-n") == 0)
      r.keep = atol(argv[i + 1]);
    else if(strcmp(argv[i], "-b") == 0)
      r.bin = atoi(argv[i + 1]);
    else if(strcmp(argv[i], "-h") == 0) {
      uint32_t hold;
      if(cli_parse_hold(argv[i + 1], &hold)) return 2;
      r.hold = hold;
    } else if(strcmp(argv[i], "-o") == 0)
      r.out = argv[i + 1];
    else if(strcmp(argv[i], "-p") == 0) {
      if(cli_parse_pos(argv[i + 1])) return 2;
      r.ccd = g_ccd;
      r.optic = g_optic;
      g_ccd = g_optic = -1;
    } else if(strcmp(argv[i], "-l") == 0) {
      if(cli_parse_lamp(argv[i + 1])) return 2;
    } else {
      fprintf(stderr, "crop: unknown option %s\n", argv[i]);
      return 2;
    }
  }
  return crop_scan(&r) ? 1 : 0;
}

int cli_scan_args(int argc, char** argv) {
  const struct preset_template* p = &PRESETS[0];
  const ft_preview* pm = NULL;
  long keep = 0, y = -1;
  int frame = -1, i, rc = 0;
  uint32_t hold = 10000;
  const char* out = "scan.raw";
  char name[32];

  for(i = 0; i < argc; i++) {
    const char* a = argv[i];
    if(a[0] == '-' && a[1] && !a[2] && i + 1 < argc) {
      const char* v = argv[++i];
      switch(a[1]) {
        case 'n':
          keep = atol(v);
          break;
        case 'y':
          y = atol(v);
          break;
        case 'f':
          frame = atoi(v);
          break;
        case 'h':
          if(cli_parse_hold(v, &hold)) return 2;
          break;
        case 'o':
          out = v;
          break;
        case 'p':
          if(cli_parse_pos(v)) return 2;
          break;
        case 'l':
          if(cli_parse_lamp(v)) return 2;
          break;
        default:
          fprintf(stderr, "scan: unknown option %s\n", a);
          return 2;
      }
    } else {
      size_t k;
      if(strcmp(a, "preview1000") == 0 || strcmp(a, "preview1500") == 0) {
        pm = ft_find_preview(a + 7);
        continue;
      }
      for(k = 0; k < sizeof PRESETS / sizeof PRESETS[0]; k++)
        if(strcmp(a, PRESETS[k].name) == 0) break;
      if(k == sizeof PRESETS / sizeof PRESETS[0]) {
        fprintf(stderr, "scan: unknown preset %s\n", a);
        return 2;
      }
      p = &PRESETS[k];
    }
  }
  if(pm) {
    if(y >= 0 || frame >= 0 || g_ccd >= 0) {
      fprintf(stderr,
              "scan %s: -y, -f and -p do not apply (whole "
              "holder, optics from the focus curve)\n",
              pm->name);
      return 2;
    }
    return preview_scan(pm, keep, hold, out) ? 1 : 0;
  }
  if(frame >= 0 && strcmp(p->name, "3f") != 0) {
    fprintf(stderr, "scan: -f only applies to the 3f preset\n");
    return 2;
  }
  if(frame > 6) {
    fprintf(stderr, "scan: frame 1-6 (0 = all)\n");
    return 2;
  }
  if(frame > 0) return scan_preset(p, F3_Y[frame - 1], keep, hold, out);
  if(frame == 0) {
    /* FlexColor's 3f strip: one full scan cycle per frame */
    for(i = 0; i < 6 && rc == 0; i++) {
      sprintf(name, "frame%d.raw", i + 1);
      printf("\n=== frame %d/6\n", i + 1);
      rc = scan_preset(p, F3_Y[i], keep, hold, name);
      hold = 2500; /* lamp warm after the first frame */
    }
    return rc;
  }
  return scan_preset(p, y, keep, hold, out);
}
