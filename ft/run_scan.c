/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <inttypes.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cli_internal.h"
#include "ft_endian.h"
#include "ft_share_job.h"
#include "io_scsi.h"
#include "sc_commands.h"
#include "sc_motion.h"
#include "sc_run.h"
#include "sc_safety.h"
#include "sc_scan.h"
#include "sc_window.h"

#define F_FIRST_PIXEL 14
#define F_FIRST_LINE 18
#define F_PIXELS_PER_LINE 22
#define F_LINE_COUNT 26
#define F_CCD_PIXELS_PER_OUTPUT_PIXEL 51

struct preset {
  const char* name;
  const uint8_t *scan, *end;
  const char* what;
};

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
static const long THREE_F_FRAME_START_LINES_24X36X6[6] = {50,   967,  1910,
                                                          2852, 3795, 4737};

long g_ccd = CLI_KEEP_TEMPLATE_VALUE, g_optic = CLI_KEEP_TEMPLATE_VALUE;

#define CROP_REFUSED_BEFORE_SENDING 2

int cli_are_positions_ok(long a, long b) {
  return sc_are_positions_ok(a, b, &g_cli_messages) ? 1 : 0;
}

#define F_LAMP_LEVEL 76
int g_lamp = CLI_KEEP_TEMPLATE_VALUE;

#define PROGRESS_EVERY_LINES 500
#define HOLD_WITH_WARM_LAMP_MS 2500

static int32_t keep_line(FILE* f, const uint8_t* line, uint32_t length) {
  return fwrite(line, 1, length, f) != length;
}

static void print_line_count(void* context, const ft_progress* event) {
  (void)context;
  if(event->type == FT_PROGRESS_LINES &&
     event->step % PROGRESS_EVERY_LINES == 0)
    printf("  %ld/%ld\r", (long)event->step, (long)event->total),
      fflush(stdout);
}

typedef struct scan_files {
  const char* image_path;
  FILE *calibration_file_or_null, *image_file_or_null;
  char sidecar_path[260];
} scan_files;

static void save_faulty_pixels(void* context, const uint8_t* table,
                               uint32_t length) {
  scan_files* files = context;
  sprintf(files->sidecar_path, "%s.faul", files->image_path);
  cli_save_faul(files->sidecar_path, table, length);
}

static int32_t open_calibration(void* context) {
  scan_files* files = context;
  sprintf(files->sidecar_path, "%s.cal", files->image_path);
  files->calibration_file_or_null = fopen(files->sidecar_path, "wb");
  if(!files->calibration_file_or_null) {
    perror(files->sidecar_path);
    return -1;
  }
  return 0;
}

static int32_t keep_calibration_line(void* context, const uint8_t* line,
                                     uint32_t length) {
  scan_files* files = context;
  return keep_line(files->calibration_file_or_null, line, length);
}

static void close_calibration(void* context) {
  scan_files* files = context;
  if(files->calibration_file_or_null) fclose(files->calibration_file_or_null);
  files->calibration_file_or_null = NULL;
}

static int32_t open_image(void* context, int64_t lines, uint16_t block_length) {
  scan_files* files = context;
  (void)block_length;
  printf("reading %ld lines -> %s\n", (long)lines, files->image_path);
  files->image_file_or_null = fopen(files->image_path, "wb");
  if(!files->image_file_or_null) {
    perror(files->image_path);
    return -1;
  }
  return 0;
}

static int32_t keep_image_line(void* context, const uint8_t* line,
                               uint32_t length) {
  scan_files* files = context;
  return keep_line(files->image_file_or_null, line, length);
}

static void close_image(void* context, int64_t kept, int64_t wanted,
                        uint16_t block_length) {
  scan_files* files = context;
  fclose(files->image_file_or_null);
  files->image_file_or_null = NULL;
  printf("\nwrote %ld x %u B -> %s%s\n", (long)kept, block_length,
         files->image_path, kept == wanted ? "" : " (INCOMPLETE)");
}

static void write_metadata(const char* preset, const sc_scan_result* r,
                           scan_files* files) {
  const uint8_t* desc = r->descriptor_after_set_window;
  FILE* f;
  sprintf(files->sidecar_path, "%s.txt", files->image_path);
  f = fopen(files->sidecar_path, "w");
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
            preset, r->resolution_ppi_x10000 / 10000, r->pixels_per_line,
            ft_read_big_endian32(desc, F_FIRST_PIXEL), r->window_lines,
            ft_read_big_endian32(desc, F_FIRST_LINE),
            desc[F_CCD_PIXELS_PER_OUTPUT_PIXEL], r->line_bytes,
            (long)r->kept_lines,
            ft_read_big_endian32(desc, FT_SET_WINDOW_CCD_BE32_OFFSET),
            ft_read_big_endian32(desc, FT_SET_WINDOW_LENS_BE32_OFFSET),
            desc[F_LAMP_LEVEL]);
    fclose(f);
  }
}

typedef struct scan_run {
  scan_files files;
  sc_scan_sinks sinks;
  sc_task_context context;
} scan_run;

static int prepare_scan(scan_run* run, const char* out) {
  if(strlen(out) + sizeof ".faul" > sizeof run->files.sidecar_path) {
    fprintf(stderr, "output name too long: %s\n", out);
    return 1;
  }
  memset(run, 0, sizeof *run);
  run->files.image_path = out;
  run->sinks.context = &run->files;
  run->sinks.faulty_pixels = save_faulty_pixels;
  run->sinks.calibration_begin = open_calibration;
  run->sinks.calibration_line = keep_calibration_line;
  run->sinks.calibration_end = close_calibration;
  run->sinks.image_begin = open_image;
  run->sinks.image_line = keep_image_line;
  run->sinks.image_end = close_image;
  run->sinks.hook = cli_run_hooks;
  run->context.abort_flag_or_null = &g_ctrl_c_pressed;
  run->context.lamp_level_or_keep = g_lamp;
  run->context.first_hold_ms = g_first_scan_minimum_hold_ms;
  run->context.lens = &g_lens;
  run->context.sinks = &run->sinks;
  run->context.progress = print_line_count;
  run->context.message = &g_cli_messages;
  return 0;
}

static int cmd_scan(const struct preset* p, long start_line_or_negative,
                    long stop_after_lines_or_zero, uint8_t line_period_byte,
                    uint32_t hold_ms, const char* out) {
  scan_run run;
  sc_scan_request request;
  sc_scan_result result;
  int32_t rc;

  if(sc_atomic_flag_is_set(&g_ctrl_c_pressed)) {
    printf("interrupted: not starting another scan\n");
    return 1;
  }
  if(prepare_scan(&run, out)) return 1;

  memset(&request, 0, sizeof request);
  request.name = p->name;
  request.what = p->what;
  request.scan_descriptor = p->scan;
  request.end_descriptor = p->end;
  request.ccd_steps_or_keep = g_ccd;
  request.lens_steps = g_optic;
  request.start_line_or_keep = start_line_or_negative;
  request.wanted_lines_or_0_for_window = stop_after_lines_or_zero;
  request.line_period_byte_or_0_to_leave_it = line_period_byte;
  request.hold_before_calibration_ms = hold_ms;

  rc = sc_scan_unchecked_descriptor(g_cli_scanner, &request, &run.context,
                                    &result);
  if(result.has_image_flood_run) write_metadata(p->name, &result, &run.files);
  return rc == 0 ? 0 : 1;
}

static int scan_preset(const struct preset_template* t, long y, long keep,
                       uint8_t line_period_byte, uint32_t hold_ms,
                       const char* out) {
  uint8_t scan[84], end[84];
  struct preset p;
  sc_copy_scan_template(t->template_id, scan, end);
  p.name = t->name;
  p.what = t->what;
  p.scan = scan;
  p.end = end;
  return cmd_scan(&p, y, keep, line_period_byte, hold_ms, out);
}

static sc_crop_window crop_window(const ft_crop_request* r) {
  sc_crop_window window;
  window.output_ppi = r->ppi;
  window.x_across_mm = r->x_mm;
  window.y_along_mm = r->y_mm;
  window.w_mm = r->w_mm;
  window.h_mm = r->h_mm;
  window.bin_or_0_fastest = r->bin_or_0_fastest;
  window.ccd_steps_or_curve = r->ccd;
  window.lens_steps = r->optic;
  window.focus_offset_steps = r->focus_offset;
  window.is_offset_on_ccd_only = r->is_offset_on_ccd_only != 0;
  return window;
}

static long crop_bin(const ft_crop_request* r) {
  sc_crop_window window = crop_window(r);
  return sc_get_crop_bin(&window);
}

static int check_crop(const ft_crop_request* r, long* ccd_out,
                      long* optic_out) {
  sc_crop_window window = crop_window(r);
  int64_t ccd, optic;
  if(sc_check_crop(&window, &g_lens, &ccd, &optic, &g_cli_messages))
    return CROP_REFUSED_BEFORE_SENDING;
  *ccd_out = (long)ccd;
  *optic_out = (long)optic;
  return 0;
}

static int synth_scan(const char* name, const char* what, double ppi, long bin,
                      long x_out, long y_line, long px, long lines, long ccd,
                      long optic, long keep, uint8_t line_period_byte,
                      uint32_t hold, const char* out) {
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
  scan.fields.line_period_byte_or_0_to_leave_it = line_period_byte;
  scan.hold_ms = hold;
  rc = sc_scan_fields(g_cli_scanner, &scan, &run.context, &result);
  if(result.has_image_flood_run) write_metadata(name, &result, &run.files);
  return rc ? 1 : 0;
}

static int crop_scan(const ft_crop_request* r) {
  long bin, ccd, optic;
  double scale, cx;

  if(check_crop(r, &ccd, &optic)) return CROP_REFUSED_BEFORE_SENDING;
  bin = crop_bin(r);
  scale = r->ppi * bin;
  cx = ft_get_ccd_pixel_from_mm(r->x_mm, scale);
  return synth_scan("crop", "synthesized crop", r->ppi, bin,
                    (long)((cx - FT_CCD_PIXEL_AT_WINDOW_X_0) / bin + 0.5),
                    (long)ft_get_output_pixels_from_mm(r->y_mm, r->ppi),
                    (long)ft_get_output_pixels_from_mm(r->w_mm, r->ppi),
                    (long)ft_get_output_pixels_from_mm(r->h_mm, r->ppi), ccd,
                    optic, r->keep, 0, r->hold, r->out);
}

static int preview_scan(const ft_preview* m, long keep,
                        uint8_t line_period_byte, uint32_t hold,
                        const char* out) {
  static char what[80];
  double x0, w, len, scale = m->ppi_along_and_across * m->bin;
  int64_t ccd, optic;
  long x_out, px;

  if(ft_find_optics_positions(&g_lens, scale, &ccd, &optic)) {
    fprintf(stderr, "preview %s: no focus for optical scale %.0f\n", m->name,
            scale);
    return CROP_REFUSED_BEFORE_SENDING;
  }
  if(!cli_are_positions_ok(ccd, optic)) return CROP_REFUSED_BEFORE_SENDING;
  ft_get_preview_window(&x0, &w, &len);
  x_out =
    (long)((ft_get_ccd_pixel_from_mm(x0, scale) - FT_CCD_PIXEL_AT_WINDOW_X_0) /
             m->bin +
           0.5);
  px = (long)ft_get_output_pixels_from_mm(w, m->ppi_along_and_across);
  if(x_out < 0 ||
     (x_out + px) * m->bin > FT_CCD_PIXELS_READ ||
     px * 6 > 60000) {
    fprintf(stderr, "preview %s: window runs off the CCD\n", m->name);
    return CROP_REFUSED_BEFORE_SENDING;
  }
  snprintf(what, sizeof what,
           "%g ppi preview, whole holder (optics %.0f, "
           "bin %d)",
           m->ppi_along_and_across, scale, m->bin);
  return synth_scan(m->name, what, m->ppi_along_and_across, m->bin, x_out, 0,
                    px, ft_get_preview_line_count(m), ccd, optic, keep,
                    line_period_byte, hold, out);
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
  r.x_mm = atof(argv[1]);
  r.y_mm = atof(argv[2]);
  r.w_mm = atof(argv[3]);
  r.h_mm = atof(argv[4]);
  r.ccd = r.optic = -1;
  r.hold = 10000;
  r.out = "crop.raw";
  for(i = 5; i + 1 < argc; i += 2) {
    if(strcmp(argv[i], "-n") == 0)
      r.keep = atol(argv[i + 1]);
    else if(strcmp(argv[i], "-b") == 0)
      r.bin_or_0_fastest = atoi(argv[i + 1]);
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
      g_ccd = g_optic = CLI_KEEP_TEMPLATE_VALUE;
    } else if(strcmp(argv[i], "-l") == 0) {
      if(cli_parse_lamp(argv[i + 1])) return 2;
    } else {
      fprintf(stderr, "crop: unknown option %s\n", argv[i]);
      return 2;
    }
  }
  return crop_scan(&r) ? 1 : 0;
}

static int parse_line_period_byte(const char* text, uint8_t* byte) {
  char* end = NULL;
  long value = strtol(text, &end, 0);
  if(end == text || *end != '\0' || value < 1 || value > UINT8_MAX) {
    fprintf(stderr,
            "scan: --line-period-byte 1..255 (stock %d); it is written to "
            "0x342 for this scan only\n",
            SC_LINE_PERIOD_BYTE_STOCK);
    return 1;
  }
  *byte = (uint8_t)value;
  return 0;
}

int cli_scan_args(int argc, char** argv) {
  const struct preset_template* p = &PRESETS[0];
  const ft_preview* pm = NULL;
  long keep = 0, y = -1;
  uint8_t line_period_byte = 0;
  int frame = -1, i, rc = 0;
  uint32_t hold = 10000;
  const char* out = "scan.raw";
  char name[32];

  for(i = 0; i < argc; i++) {
    const char* a = argv[i];
    if(strcmp(a, "--line-period-byte") == 0 && i + 1 < argc) {
      if(parse_line_period_byte(argv[++i], &line_period_byte)) return 2;
    } else if(a[0] == '-' && a[1] && !a[2] && i + 1 < argc) {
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
    return preview_scan(pm, keep, line_period_byte, hold, out) ? 1 : 0;
  }
  if(frame >= 0 && strcmp(p->name, "3f") != 0) {
    fprintf(stderr, "scan: -f only applies to the 3f preset\n");
    return 2;
  }
  if(frame > 6) {
    fprintf(stderr, "scan: frame 1-6 (0 = all)\n");
    return 2;
  }
  if(frame > 0)
    return scan_preset(p, THREE_F_FRAME_START_LINES_24X36X6[frame - 1], keep,
                       line_period_byte, hold, out);
  if(frame == 0) {
    for(i = 0; i < 6 && rc == 0; i++) {
      sprintf(name, "frame%d.raw", i + 1);
      printf("\n=== frame %d/6\n", i + 1);
      rc = scan_preset(p, THREE_F_FRAME_START_LINES_24X36X6[i], keep,
                       line_period_byte, hold, name);
      hold = HOLD_WITH_WARM_LAMP_MS;
    }
    return rc;
  }
  return scan_preset(p, y, keep, line_period_byte, hold, out);
}
