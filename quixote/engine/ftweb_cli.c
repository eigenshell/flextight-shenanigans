/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * ftweb_cli: the page's engine (ftweb.h) driven from files, as the page
 * drives it from the box's bytes. The test harness for "the page makes
 * the CLI's JPEGs" (tests/test_ftweb.py), native and as a WASI program.
 *
 *   ftweb_cli --print strip.print [--job strip.job] -o outdir
 *             [--display N px] window.raw...
 *
 * Each window: <w>.raw, <w>.raw.cal, <w>.raw.txt and <w>.raw.faul if
 * there. Then every frame: <base>_frameNN.jpg and .jpg.txt (base: the
 * first window's name without .raw and _winNN, as ftdev cut), and
 * <base>.zip; --display: the screen copy of frame N as display.rgba.
 *
 *   ftweb_cli [--lens focus.txt] --dof95 scale bin
 *
 * ftw_dof95 on that lens (default: libft's), printed as %.6f.
 *
 *   ftweb_cli --stream <base> [--chunk N] [--slide] [--sqrt1]
 *             [--print strip.print --strip-print N out.rgba]
 *
 * The streamed preview: <base>.raw.cal, .raw.txt (.raw.faul if there),
 * then <base>.raw fed N lines a call (0: 1..400 lines, from a fixed
 * seed), as the live bar reads it; one line per call that sealed frames
 * ("feed <lines in>: <json>"), "end: <json>", then the base job's text.
 * --sqrt1: the raw first sent as the preview travels (each sample to its
 * sqrt1 code above its channel's dark offset from the .cal,
 * ft_encode_sqrt1, as Sancho sends it; back through ftw_decode_table +
 * the offset, as the page widens it); says "dark <R> <G> <B>".
 * --strip-print: at the end,
 * the whole strip printed with strip.print (ftw_strip_print, the page's
 * Invert) at most N px along -> out.rgba; "strip <w> <h>".
 *   ftweb_cli --quick <base> --print strip.print [--chunk N] -o outdir
 *             window.raw...
 *
 * The quick scan's JPEGs written while the windows scan: the preview
 * <base> streamed whole (as --stream), then for each window every
 * share_frame of its .txt begun (ftw_jpeg_begin) and its lines fed N a
 * call (0: 1..400, from a fixed seed) to every open frame, each ended
 * when it has its rows: outdir/quick_frameNN.jpg and .jpg.txt; one line
 * per frame, "quick NN: <pieces> <bytes>".
 *
 *   ftweb_cli --dng [--chunk N] [--frame N] [--print strip.print]
 *             -o outdir window.raw...
 *
 * The frames' DNGs written while the windows scan (ftw_dng_*): for each
 * window its .cal, .txt, .faul (if there) and .desc (if there: the
 * ImageDescription, then the DateTime, a line each) begun for every
 * share_frame of its .txt, or only frame N (0: the whole window), its
 * lines fed N a call (0: 1..400 from a fixed seed): outdir/dng_frameNN.dng;
 * one line per frame, "dng NN: <pieces> <bytes> box=<r0> <c0> <rows>
 * <cols>". --print: the turns (the Orientation).
 *
 *   ftweb_cli --resolutions [--lens focus.txt] [--dmax dmax.txt] ppi...
 *
 * ftw_resolutions' JSON for those ppi, on that lens and those
 * measurements (ftw_lens, ftw_dmax_load; without: none, so every dmax
 * is null).
 *
 *   ftweb_cli --dmax dmax.txt ppi
 *
 * libft's Dmax estimate (ft_estimate_dmax on today's optics limits, the
 * built-in lens and that table) as %.6f, or null without one.
 *
 *   ftweb_cli --dmax-measure scan.raw taken [dmax.txt]
 *
 * ftw_dmax_measure on the scan's .cal and .txt (dmax.txt loaded first
 * when given): the new dmax.txt on stdout.
 *
 *   ftweb_cli --tasks job strip lens|- map|- holder strip.focus|- px[:1]...
 *
 * The job (strip.job) planned with one px per frame, ":1" after it when
 * the frame peeks (ftw_plan), then ftw_tasks' JSON (lens: a focus.txt;
 * map: a focusmap.txt; holder: ftw_focusmap_use; strip.focus: the
 * strip's measured frames, ftw_focus_strip_load).
 *
 *   ftweb_cli --keys job px frame...
 *
 * ftw_share_keys' text for those frames of the job.
 *
 *   ftweb_cli --search ppi bin centre width reference typical lean item...
 *   ftweb_cli --after ppi bin window_offset window_score item...
 *
 * The focus search (spec 2026-11-25) over the crops: each item
 * offset=score (ftw_sweep_point) or offset@crop.raw (ftw_sweep_add with
 * crop.raw, .cal, .faul, .txt: its {"sharp"} printed), then
 * ftw_search_decide's JSON (the next crop, the peak or none), or rule
 * 7's free check after the window (ftw_search_after).
 *
 *   ftweb_cli --strip-focus strip.focus|- frame band bucket offset base top
 *
 * The strip's measured frames loaded, one frame's result put
 * (ftw_focus_strip_put): the whole strip.focus text printed.
 *
 *   ftweb_cli --focusmap map|- holder unknown|sweep bucket block offset
 *             date|offset bucket offset date|calib
 *             ppi bin|peak bucket offset crops miss width top date
 *
 * The focus map calls: the map's file loaded (-: empty), the holder
 * set (ftw_focusmap_use), then one call; its out printed.
 *
 *   ftweb_cli --edge map|- holder bucket along new window.raw
 *
 * The live edge check over a window's scan (window.raw, .cal, .txt):
 * ftw_edge_begin (along: its first line, mm), the lines fed whole,
 * ftw_edge_end, then ftw_edge_join (new: 0/1); both outs printed, one a
 * line.
 *
 *   ftweb_cli --region x0 nx y0 ny window.raw
 *
 * ftw_region_sharpness's JSON on that region of the scan.
 *
 *   ftweb_cli --edit job.txt meta.txt add x y w h | split frame at |
 *             merge frame | set snapshot.txt | box frame x y w h |
 *             redetect old.txt
 *
 * The frame ops: one JSON line per op, the op's out, and a refusal ends it
 * with exit 1.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ft.h"
#include "ft_companding.h"
#include "ft_dmax.h"
#include "ft_dmax_text.h"
#include "ft_version.h"
#include "ftweb.h"

/* the whole file in an ftw_alloc buffer; NULL if unreadable */
static void* load(const char* path, size_t* n) {
  FILE* f = fopen(path, "rb");
  unsigned char* b = NULL;
  size_t cap = 0, got;
  *n = 0;
  if(!f) return NULL;
  for(;;) {
    if(*n + 65536 > cap) {
      unsigned char* nb;
      cap = cap ? cap * 2 : 1 << 20;
      nb = realloc(b, cap);
      if(!nb) {
        free(b);
        fclose(f);
        return NULL;
      }
      b = nb;
    }
    got = fread(b + *n, 1, cap - *n, f);
    *n += got;
    if(got == 0) break;
  }
  fclose(f);
  return b;
}

static int save(const char* path, const void* b, size_t n) {
  FILE* f = fopen(path, "wb");
  int bad = !f || fwrite(b, 1, n, f) != n;
  if(f && fclose(f)) bad = 1;
  if(bad) fprintf(stderr, "ftweb_cli: cannot write %s\n", path);
  return bad;
}

/* what --stream does besides feeding the preview */
typedef struct {
  /* lines a call (0: 1..400 from a fixed seed) */
  int chunk;
  /* the film is slide (else negative) */
  int slide;
  /* the raw round-tripped through sqrt1 first (round_trip_sqrt1) */
  int is_sqrt1;
  /* strip.print to load first; NULL: none */
  const char* print;
  /* --strip-print: px along, and the RGBA file; NULL: none */
  int strip_px;
  const char* strip_out;
} stream_options;

/* raw as it reaches the engine on the page: the dark offsets from the
 * CAL lines (ftw_dark_offsets, the page's; Sancho's ft_companding_dark
 * gives the same), each sample to its sqrt1 code above its channel's
 * offset (ft_encode_sqrt1, Sancho's), then back through the engine's
 * decode table plus the offset (ftw_decode_table, the page's widening).
 * 0, or 1 (said). */
static int round_trip_sqrt1(ftw* w, unsigned char* raw, size_t n,
                            const unsigned char* cal, size_t nc) {
  size_t samples = n / 2, i;
  unsigned char table[FT_COMPANDING_CODES * 2];
  const unsigned char* o;
  uint16_t offsets[FT_COMPANDING_CHANNELS];
  int c;
  unsigned char* codes = malloc(samples ? samples : 1);
  if(!codes) {
    fprintf(stderr, "ftweb_cli: out of memory\n");
    return 1;
  }
  if(ftw_decode_table(w, FT_COMPANDING_SQRT1) ||
     ftw_out_len(w) != sizeof table) {
    fprintf(stderr, "ftweb_cli: %s\n", ftw_error(w));
    free(codes);
    return 1;
  }
  memcpy(table, ftw_out(w), sizeof table);
  if(ftw_dark_offsets(w, cal, nc, ftw_preview_px() * 3) ||
     ftw_out_len(w) != FT_COMPANDING_CHANNELS * 2) {
    fprintf(stderr, "ftweb_cli: %s\n", ftw_error(w));
    free(codes);
    return 1;
  }
  o = ftw_out(w);
  for(c = 0; c < FT_COMPANDING_CHANNELS; c++)
    offsets[c] = (uint16_t)(o[2 * c] | o[2 * c + 1] << 8);
  printf("dark %u %u %u\n", offsets[0], offsets[1], offsets[2]);
  ft_encode_sqrt1(raw, (uint32_t)samples, offsets, codes);
  for(i = 0; i < samples; i++) {
    const unsigned char* t = table + 2 * codes[i];
    unsigned v =
      (unsigned)(t[0] | t[1] << 8) + offsets[i % FT_COMPANDING_CHANNELS];
    if(v > 65535) v = 65535;
    raw[2 * i] = (unsigned char)(v & 0xff);
    raw[2 * i + 1] = (unsigned char)(v >> 8);
  }
  free(codes);
  return 0;
}

/* strip.print into the engine. 0, or 1 (said). */
static int load_print(ftw* w, const char* print) {
  size_t n;
  char* t = load(print, &n);
  int bad = !t || ftw_print_load(w, t, n);
  if(bad)
    fprintf(stderr, "ftweb_cli: %s: %s\n", print,
            t ? ftw_error(w) : "cannot read");
  free(t);
  return bad;
}

/* the whole strip printed (ftw_strip_print) -> path, RGBA rows; says
 * "strip <w> <h>". 0, or 1 (said). */
static int write_strip_print(ftw* w, int px, const char* path) {
  int pw = 0, ph = 0;
  if(ftw_strip_print(w, px, &pw, &ph) < 0) {
    fprintf(stderr, "ftweb_cli: %s\n", ftw_error(w));
    return 1;
  }
  if(save(path, ftw_out(w), ftw_out_len(w))) return 1;
  printf("strip %d %d\n", pw, ph);
  return 0;
}

static int stream(ftw* w, const char* base, const stream_options* o) {
  char path[1024];
  size_t nr, nc, nm, nf = 0, at = 0, row;
  unsigned char* raw;
  void *cal, *meta, *faul;
  unsigned seed = 1;
  int rc = 1, k;
  snprintf(path, sizeof path, "%s.raw", base);
  raw = load(path, &nr);
  snprintf(path, sizeof path, "%s.raw.cal", base);
  cal = load(path, &nc);
  snprintf(path, sizeof path, "%s.raw.txt", base);
  meta = load(path, &nm);
  snprintf(path, sizeof path, "%s.raw.faul", base);
  faul = load(path, &nf);
  if(!raw || !cal || !meta) {
    fprintf(stderr, "ftweb_cli: %s: files missing\n", base);
    goto out;
  }
  if(o->print && load_print(w, o->print)) goto out;
  if(o->is_sqrt1 && round_trip_sqrt1(w, raw, nr, cal, nc)) goto out;
  if(ftw_stream_begin(w, cal, nc, faul, nf, meta, nm, o->slide)) {
    fprintf(stderr, "ftweb_cli: %s\n", ftw_error(w));
    goto out;
  }
  row = (size_t)ftw_preview_px() * 6;
  while(at + row <= nr) {
    size_t n = (size_t)o->chunk;
    if(!n) {
      seed = seed * 1103515245u + 12345u;
      n = 1 + (seed >> 16) % 400;
    }
    n *= row;
    if(at + n > nr) n = (nr - at) / row * row;
    k = ftw_stream_feed(w, (const unsigned short*)(raw + at), n);
    if(k < 0) {
      fprintf(stderr, "ftweb_cli: %s\n", ftw_error(w));
      goto out;
    }
    at += n;
    if(k > 0)
      printf("feed %lu: %.*s\n", (unsigned long)(at / row), (int)ftw_out_len(w),
             (const char*)ftw_out(w));
  }
  if(ftw_stream_end(w) < 0) {
    fprintf(stderr, "ftweb_cli: %s\n", ftw_error(w));
    goto out;
  }
  printf("end: %.*s\n", (int)ftw_out_len(w), (const char*)ftw_out(w));
  if(ftw_job_text(w)) {
    fprintf(stderr, "ftweb_cli: %s\n", ftw_error(w));
    goto out;
  }
  printf("%.*s", (int)ftw_out_len(w), (const char*)ftw_out(w));
  if(o->strip_out && write_strip_print(w, o->strip_px, o->strip_out)) goto out;
  rc = 0;
out:
  free(raw);
  free(cal);
  free(meta);
  free(faul);
  return rc;
}

/* the error said, 1 */
static int said(ftw* w) {
  fprintf(stderr, "ftweb_cli: %s\n", ftw_error(w));
  return 1;
}

/* a quick JPEG being written: its file and how many pieces came */
typedef struct {
  int frame, handle, left;
  FILE* file;
  long pieces, bytes;
} quick_frame;

/* the engine's out onto the frame's file; 1 when it cannot be written */
static int quick_take(ftw* w, quick_frame* q) {
  size_t n = ftw_out_len(w);
  if(n && fwrite(ftw_out(w), 1, n, q->file) != n) return 1;
  q->pieces += n > 0;
  q->bytes += (long)n;
  return 0;
}

/* the frame's last bytes and its .txt; the file closed */
static int quick_end(ftw* w, quick_frame* q, const char* outdir) {
  char path[1024];
  int bad = ftw_jpeg_end(w, q->handle) < 0;
  if(bad) fprintf(stderr, "ftweb_cli: frame %d: %s\n", q->frame, ftw_error(w));
  bad = bad || quick_take(w, q);
  if(fclose(q->file)) bad = 1;
  q->file = NULL;
  if(bad) return 1;
  snprintf(path, sizeof path, "%s/quick_frame%02d.jpg.txt", outdir, q->frame);
  if(save(path, ftw_text(w), strlen(ftw_text(w)))) return 1;
  printf("quick %02d: %ld %ld\n", q->frame, q->pieces, q->bytes);
  return 0;
}

/* one window's frames, its lines fed chunk at a time */
static int quick_window(ftw* w, const char* win, int chunk,
                        const char* outdir) {
  char path[1024];
  quick_frame q[64];
  size_t nr, nc, nm, nfa = 0, at = 0, row;
  unsigned char* raw = load(win, &nr);
  void *cal, *meta, *faul;
  char* text = NULL;
  const char* t;
  unsigned seed = 1;
  int n = 0, i, rc = 1, px;
  snprintf(path, sizeof path, "%s.cal", win);
  cal = load(path, &nc);
  snprintf(path, sizeof path, "%s.txt", win);
  meta = load(path, &nm);
  snprintf(path, sizeof path, "%s.faul", win);
  faul = load(path, &nfa);
  if(!raw || !cal || !meta) {
    fprintf(stderr, "ftweb_cli: %s: cannot read\n", win);
    goto out;
  }
  /* the .txt's px= and share_frame= lines, read from a copy with a
   * newline before and a NUL after */
  text = malloc(nm + 2);
  if(!text) goto out;
  text[0] = '\n';
  memcpy(text + 1, meta, nm);
  text[nm + 1] = 0;
  t = strstr(text, "\npx=");
  px = t ? atoi(t + 4) : 0;
  row = (size_t)px * 6;
  for(t = text; (t = strstr(t, "\nshare_frame=")) != NULL && n < 64; t++) {
    q[n].frame = atoi(t + 13);
    q[n].pieces = q[n].bytes = 0;
    q[n].handle =
      ftw_jpeg_begin(w, q[n].frame, cal, nc, faul, nfa, meta, nm, NULL, 0);
    if(q[n].handle < 0) {
      said(w);
      goto out;
    }
    snprintf(path, sizeof path, "%s/quick_frame%02d.jpg", outdir, q[n].frame);
    q[n].file = fopen(path, "wb");
    q[n].left = 1;
    n++;
    if(!q[n - 1].file || quick_take(w, &q[n - 1])) {
      fprintf(stderr, "ftweb_cli: cannot write %s\n", path);
      goto out;
    }
  }
  while(row && at + row <= nr) {
    size_t k = (size_t)chunk;
    if(!k) {
      seed = seed * 1103515245u + 12345u;
      k = 1 + (seed >> 16) % 400;
    }
    k *= row;
    if(at + k > nr) k = (nr - at) / row * row;
    for(i = 0; i < n; i++) {
      if(!q[i].file) continue;
      q[i].left =
        ftw_jpeg_lines(w, q[i].handle, (const unsigned short*)(raw + at), k);
      if(q[i].left < 0) {
        said(w);
        goto out;
      }
      if(quick_take(w, &q[i])) goto out;
      if(q[i].left == 0 && quick_end(w, &q[i], outdir)) goto out;
    }
    at += k;
  }
  /* the scan ended: a frame still short fails its end */
  for(i = 0; i < n; i++) {
    if(q[i].file && quick_end(w, &q[i], outdir)) goto out;
  }
  rc = 0;
out:
  for(i = 0; i < n; i++) {
    if(q[i].file) fclose(q[i].file);
  }
  free(text);
  free(raw);
  free(cal);
  free(meta);
  free(faul);
  return rc;
}

/* --quick: the preview streamed (silently), then each window */
static int quick_scan(ftw* w, const char* base, int chunk, const char* outdir,
                      int nw, const char** wins) {
  char path[1024];
  size_t nr, nc, nm, nf = 0, row = (size_t)ftw_preview_px() * 6;
  unsigned char* raw;
  void *cal, *meta, *faul;
  int i, rc = 1;
  snprintf(path, sizeof path, "%s.raw", base);
  raw = load(path, &nr);
  snprintf(path, sizeof path, "%s.raw.cal", base);
  cal = load(path, &nc);
  snprintf(path, sizeof path, "%s.raw.txt", base);
  meta = load(path, &nm);
  snprintf(path, sizeof path, "%s.raw.faul", base);
  faul = load(path, &nf);
  if(!raw || !cal || !meta) {
    fprintf(stderr, "ftweb_cli: %s: files missing\n", base);
  } else if(ftw_stream_begin(w, cal, nc, faul, nf, meta, nm, 0) ||
            ftw_stream_feed(w, (const unsigned short*)raw, nr / row * row) <
              0 ||
            ftw_stream_end(w) < 0) {
    said(w);
  } else {
    rc = 0;
  }
  for(i = 0; rc == 0 && i < nw; i++)
    rc = quick_window(w, wins[i], chunk, outdir);
  free(raw);
  free(cal);
  free(meta);
  free(faul);
  return rc;
}

/* a frame DNG being written: its file and how many pieces came */
typedef struct {
  int frame, handle, left;
  FILE* file;
  long pieces, bytes;
  char box[64];
} dng_frame;

/* the engine's out onto the frame's file; 1 when it cannot be written */
static int dng_take(ftw* w, dng_frame* q) {
  size_t n = ftw_out_len(w);
  if(n && fwrite(ftw_out(w), 1, n, q->file) != n) return 1;
  q->pieces += n > 0;
  q->bytes += (long)n;
  return 0;
}

/* the frame's end checked, its file closed */
static int dng_end(ftw* w, dng_frame* q) {
  int bad = ftw_dng_end(w, q->handle) < 0;
  if(bad) fprintf(stderr, "ftweb_cli: frame %d: %s\n", q->frame, ftw_error(w));
  if(fclose(q->file)) bad = 1;
  q->file = NULL;
  if(bad) return 1;
  printf("dng %02d: %ld %ld %s\n", q->frame, q->pieces, q->bytes, q->box);
  return 0;
}

/* one window's frames (or only frame `only`, >= 0), its lines fed chunk
 * at a time */
static int dng_window(ftw* w, const char* win, int chunk, int only,
                      const char* outdir) {
  char path[1024], *desc = NULL, *date = "";
  dng_frame q[64];
  size_t nr, nc, nm, nfa = 0, nd = 0, at = 0, row;
  unsigned char* raw = load(win, &nr);
  void *cal, *meta, *faul;
  char* text = NULL;
  const char* t;
  unsigned seed = 1;
  int n = 0, i, rc = 1, px, frames[64], nf = 0;
  snprintf(path, sizeof path, "%s.cal", win);
  cal = load(path, &nc);
  snprintf(path, sizeof path, "%s.txt", win);
  meta = load(path, &nm);
  snprintf(path, sizeof path, "%s.faul", win);
  faul = load(path, &nfa);
  snprintf(path, sizeof path, "%s.desc", win);
  desc = load(path, &nd);
  if(!raw || !cal || !meta) {
    fprintf(stderr, "ftweb_cli: %s: cannot read\n", win);
    goto out;
  }
  /* .desc: the description line, then the date line (NUL-terminated
   * here: load's buffer is not) */
  if(desc) {
    char* nl;
    char* grown = realloc(desc, nd + 1);
    if(!grown) goto out;
    desc = grown;
    desc[nd] = 0;
    nl = memchr(desc, '\n', nd);
    if(nl) {
      *nl = 0;
      date = nl + 1;
      date[strcspn(date, "\n")] = 0;
    }
  }
  text = malloc(nm + 2);
  if(!text) goto out;
  text[0] = '\n';
  memcpy(text + 1, meta, nm);
  text[nm + 1] = 0;
  t = strstr(text, "\npx=");
  px = t ? atoi(t + 4) : 0;
  row = (size_t)px * 6;
  if(only >= 0) {
    frames[nf++] = only;
  } else {
    for(t = text; (t = strstr(t, "\nshare_frame=")) != NULL && nf < 64; t++)
      frames[nf++] = atoi(t + 13);
  }
  for(i = 0; i < nf; i++) {
    const char* d = desc ? desc : "";
    q[n].frame = frames[i];
    q[n].pieces = q[n].bytes = 0;
    q[n].handle = ftw_dng_begin(w, frames[i], cal, nc, faul, nfa, meta, nm, d,
                                strlen(d), date, strlen(date));
    if(q[n].handle < 0) {
      said(w);
      goto out;
    }
    snprintf(q[n].box, sizeof q[n].box, "%.*s", (int)strcspn(ftw_text(w), "\n"),
             ftw_text(w));
    snprintf(path, sizeof path, "%s/dng_frame%02d.dng", outdir, frames[i]);
    q[n].file = fopen(path, "wb");
    q[n].left = 1;
    n++;
    if(!q[n - 1].file || dng_take(w, &q[n - 1])) {
      fprintf(stderr, "ftweb_cli: cannot write %s\n", path);
      goto out;
    }
  }
  while(row && at + row <= nr) {
    size_t k = (size_t)chunk;
    if(!k) {
      seed = seed * 1103515245u + 12345u;
      k = 1 + (seed >> 16) % 400;
    }
    k *= row;
    if(at + k > nr) k = (nr - at) / row * row;
    for(i = 0; i < n; i++) {
      if(!q[i].file) continue;
      q[i].left =
        ftw_dng_lines(w, q[i].handle, (const unsigned short*)(raw + at), k);
      if(q[i].left < 0) {
        said(w);
        goto out;
      }
      if(dng_take(w, &q[i])) goto out;
      if(q[i].left == 0 && dng_end(w, &q[i])) goto out;
    }
    at += k;
  }
  /* the scan ended: a frame still short fails its end */
  for(i = 0; i < n; i++) {
    if(q[i].file && dng_end(w, &q[i])) goto out;
  }
  rc = 0;
out:
  for(i = 0; i < n; i++) {
    if(q[i].file) fclose(q[i].file);
  }
  free(text);
  free(raw);
  free(cal);
  free(meta);
  free(faul);
  free(desc);
  return rc;
}

/* a file's text into an engine call; 1 when it cannot be read */
static int load_into(ftw* w, const char* path,
                     int (*call)(ftw*, const char*, size_t)) {
  size_t n;
  char* t = load(path, &n);
  int rc;
  if(!t) {
    fprintf(stderr, "ftweb_cli: %s: cannot read\n", path);
    return 1;
  }
  rc = call(w, t, n);
  free(t);
  return rc < 0 ? said(w) : 0;
}

/* --tasks job strip lens map holder strip.focus px[:1]... */
static int tasks(ftw* w, int argc, char** argv) {
  double px[64];
  int peek[64], n = 0, i;
  if(argc < 7) return 2;
  if(strcmp(argv[2], "-") != 0 && load_into(w, argv[2], ftw_lens)) return 1;
  if(strcmp(argv[3], "-") != 0 && load_into(w, argv[3], ftw_focusmap_load)) {
    return 1;
  }
  if(ftw_focusmap_use(w, argv[4]) < 0) return said(w);
  if(strcmp(argv[5], "-") != 0 && load_into(w, argv[5], ftw_focus_strip_load)) {
    return 1;
  }
  if(load_into(w, argv[0], ftw_job_load)) return 1;
  for(i = 6; i < argc && n < 64; i++) {
    const char* colon = strchr(argv[i], ':');
    px[n] = atof(argv[i]);
    peek[n++] = colon != NULL && atoi(colon + 1) != 0;
  }
  if(ftw_plan(w, px, peek, n) < 0) return said(w);
  if(ftw_tasks(w, argv[1]) < 0) return said(w);
  printf("%.*s\n", (int)ftw_out_len(w), (const char*)ftw_out(w));
  return 0;
}

/* --keys job px frame... */
static int keys(ftw* w, int argc, char** argv) {
  int frames[64], n = 0, i;
  if(argc < 3) return 2;
  if(load_into(w, argv[0], ftw_job_load)) return 1;
  for(i = 2; i < argc && n < 64; i++) frames[n++] = atoi(argv[i]);
  if(ftw_share_keys(w, frames, n, atof(argv[1])) < 0) return said(w);
  printf("%.*s", (int)ftw_out_len(w), (const char*)ftw_out(w));
  return 0;
}

/* the crops items name scored into the engine (ftw_sweep_reset, then
 * each offset=score with ftw_sweep_point or offset@crop.raw with
 * ftw_sweep_add, whose {"sharp"} is printed); 0, 1 (unreadable), 2
 * (bad item) or the engine's error */
static int replay_crops(ftw* w, int count, char** items) {
  char path[1024];
  int i;
  ftw_sweep_reset(w);
  for(i = 0; i < count; i++) {
    char* at = strchr(items[i], '@');
    char* eq = strchr(items[i], '=');
    double offset = atof(items[i]);
    if(eq) {
      if(ftw_sweep_point(w, offset, atof(eq + 1)) < 0) return said(w);
    } else if(at) {
      size_t nr, nc, nm, nfa = 0;
      void *raw = load(at + 1, &nr), *cal, *meta, *faul;
      int rc;
      snprintf(path, sizeof path, "%s.cal", at + 1);
      cal = load(path, &nc);
      snprintf(path, sizeof path, "%s.txt", at + 1);
      meta = load(path, &nm);
      snprintf(path, sizeof path, "%s.faul", at + 1);
      faul = load(path, &nfa);
      rc = raw && cal && meta
             ? ftw_sweep_add(w, offset, raw, nr, cal, nc, faul, nfa, meta, nm)
             : -1;
      if(rc >= 0)
        printf("%.*s\n", (int)ftw_out_len(w), (const char*)ftw_out(w));
      free(raw);
      free(cal);
      free(meta);
      free(faul);
      if(rc < 0) {
        if(!raw || !cal || !meta) {
          fprintf(stderr, "ftweb_cli: %s: cannot read\n", at + 1);
          return 1;
        }
        return said(w);
      }
    } else {
      return 2;
    }
  }
  return 0;
}

/* --strip-focus strip.focus|- frame band bucket offset base top */
static int strip_focus(ftw* w, int argc, char** argv) {
  if(argc != 7) return 2;
  if(strcmp(argv[0], "-") != 0 && load_into(w, argv[0], ftw_focus_strip_load)) {
    return 1;
  }
  if(ftw_focus_strip_put(w, atoi(argv[1]), atof(argv[2]), atoi(argv[3]),
                         atof(argv[4]), atof(argv[5]), atof(argv[6])) < 0) {
    return said(w);
  }
  printf("%.*s", (int)ftw_out_len(w), (const char*)ftw_out(w));
  return 0;
}

/* --search ppi bin centre width reference typical lean item... */
static int search(ftw* w, int argc, char** argv) {
  int rc;
  if(argc < 7) return 2;
  if((rc = replay_crops(w, argc - 7, argv + 7)) != 0) return rc;
  if(ftw_search_decide(w, atof(argv[0]), atoi(argv[1]), atof(argv[2]),
                       atof(argv[3]), atof(argv[4]), atof(argv[5]),
                       atoi(argv[6])) < 0) {
    return said(w);
  }
  printf("%.*s\n", (int)ftw_out_len(w), (const char*)ftw_out(w));
  return 0;
}

/* --after ppi bin window_offset window_score item... */
static int after(ftw* w, int argc, char** argv) {
  int rc;
  if(argc < 4) return 2;
  if((rc = replay_crops(w, argc - 4, argv + 4)) != 0) return rc;
  if(ftw_search_after(w, atof(argv[0]), atoi(argv[1]), atof(argv[2]),
                      atof(argv[3])) < 0) {
    return said(w);
  }
  printf("%.*s\n", (int)ftw_out_len(w), (const char*)ftw_out(w));
  return 0;
}

/* --focusmap map holder op args... */
static int focusmap(ftw* w, int argc, char** argv) {
  int rc;
  size_t n;
  const char* out;
  if(argc < 3) return 2;
  if(strcmp(argv[0], "-") != 0 && load_into(w, argv[0], ftw_focusmap_load)) {
    return 1;
  }
  if(ftw_focusmap_use(w, argv[1]) < 0) return said(w);
  if(strcmp(argv[2], "unknown") == 0 && argc == 3) {
    rc = ftw_focusmap_unknown(w);
  } else if(strcmp(argv[2], "peak") == 0 && argc == 10) {
    rc = ftw_focusmap_peak(w, atoi(argv[3]), atof(argv[4]), atoi(argv[5]),
                           atof(argv[6]), atof(argv[7]), atof(argv[8]),
                           atoi(argv[9]));
  } else if(strcmp(argv[2], "sweep") == 0 && argc == 7) {
    rc = ftw_focusmap_sweep(w, atoi(argv[3]), atoi(argv[4]), atof(argv[5]),
                            atoi(argv[6]));
  } else if(strcmp(argv[2], "offset") == 0 && argc == 6) {
    rc = ftw_focusmap_offset(w, atoi(argv[3]), atof(argv[4]), atoi(argv[5]));
  } else if(strcmp(argv[2], "calib") == 0 && argc == 5) {
    rc = ftw_focus_calibration(w, atof(argv[3]), atoi(argv[4]));
  } else {
    return 2;
  }
  if(rc < 0) return said(w);
  n = ftw_out_len(w);
  out = (const char*)ftw_out(w);
  /* a cell's line ends in its own '\n' */
  printf("%.*s%s", (int)n, out, n > 0 && out[n - 1] == '\n' ? "" : "\n");
  return 0;
}

/* --edge map holder bucket along new window.raw */
static int edge(ftw* w, int argc, char** argv) {
  char path[1024];
  size_t nr, nc, nm;
  void *raw, *cal, *meta;
  int rc = -1;
  if(argc != 6) return 2;
  if(strcmp(argv[0], "-") != 0 && load_into(w, argv[0], ftw_focusmap_load)) {
    return 1;
  }
  if(ftw_focusmap_use(w, argv[1]) < 0) return said(w);
  raw = load(argv[5], &nr);
  snprintf(path, sizeof path, "%s.cal", argv[5]);
  cal = load(path, &nc);
  snprintf(path, sizeof path, "%s.txt", argv[5]);
  meta = load(path, &nm);
  if(raw &&
     cal &&
     meta &&
     ftw_edge_begin(w, atoi(argv[2]), cal, nc, meta, nm, atof(argv[3]), NULL,
                    0) == 0 &&
     ftw_edge_lines(w, raw, nr) >= 0) {
    printf("%.*s\n", (int)ftw_out_len(w), (const char*)ftw_out(w));
    rc = ftw_edge_end(w);
  }
  if(rc >= 0) {
    printf("%.*s\n", (int)ftw_out_len(w), (const char*)ftw_out(w));
    rc = ftw_edge_join(w, atoi(argv[4]));
  }
  if(rc >= 0) printf("%.*s", (int)ftw_out_len(w), (const char*)ftw_out(w));
  free(raw);
  free(cal);
  free(meta);
  if(!raw || !cal || !meta) {
    fprintf(stderr, "ftweb_cli: %s: cannot read\n", argv[5]);
    return 1;
  }
  return rc < 0 ? said(w) : 0;
}

/* --region x0 nx y0 ny window.raw (its .cal, .txt, .faul beside it) */
static int region(ftw* w, int argc, char** argv) {
  char path[1024];
  size_t nr, nc, nm, nfa = 0;
  void *raw, *cal, *meta, *faul;
  int rc;
  if(argc != 5) return 2;
  raw = load(argv[4], &nr);
  snprintf(path, sizeof path, "%s.cal", argv[4]);
  cal = load(path, &nc);
  snprintf(path, sizeof path, "%s.txt", argv[4]);
  meta = load(path, &nm);
  snprintf(path, sizeof path, "%s.faul", argv[4]);
  faul = load(path, &nfa);
  rc = raw && cal && meta
         ? ftw_region_sharpness(w, raw, nr, cal, nc, faul, nfa, meta, nm,
                                atoi(argv[0]), atoi(argv[1]), atoi(argv[2]),
                                atoi(argv[3]))
         : -2;
  if(rc >= 0) printf("%.*s\n", (int)ftw_out_len(w), (const char*)ftw_out(w));
  free(raw);
  free(cal);
  free(meta);
  free(faul);
  if(rc == -2) {
    fprintf(stderr, "ftweb_cli: %s: cannot read\n", argv[4]);
    return 1;
  }
  return rc < 0 ? said(w) : 0;
}

static void usage(void) {
  fprintf(stderr,
          "usage: ftweb_cli --print strip.print [--job strip.job]"
          " -o outdir [--display N px] window.raw...\n"
          "       ftweb_cli [--lens focus.txt] --dof95 scale"
          " bin\n"
          "       ftweb_cli --stream <base> [--chunk N] [--slide] [--sqrt1]"
          " [--print strip.print --strip-print N out.rgba]\n"
          "       ftweb_cli --quick <base> --print strip.print [--chunk N]"
          " -o outdir window.raw...\n"
          "       ftweb_cli --dng [--chunk N] [--frame N] [--print strip.print]"
          " -o outdir window.raw...\n"
          "       ftweb_cli --resolutions [--lens focus.txt]"
          " [--dmax dmax.txt] ppi...\n"
          "       ftweb_cli --dmax dmax.txt ppi\n"
          "       ftweb_cli --dmax-measure scan.raw taken [dmax.txt]\n"
          "       ftweb_cli --tasks job strip lens|- map|- holder"
          " strip.focus|- px[:1]...\n"
          "       ftweb_cli --keys job px frame...\n"
          "       ftweb_cli --search ppi bin centre width reference typical"
          " lean item...\n"
          "       ftweb_cli --after ppi bin window_offset window_score"
          " item...\n"
          "       ftweb_cli --strip-focus strip.focus|- frame band bucket"
          " offset base top\n"
          "       ftweb_cli --focusmap map|- holder unknown|sweep b k o d"
          "|offset b o d|calib ppi bin|peak b o c m w t d\n"
          "       ftweb_cli --edge map|- holder bucket along new window.raw\n"
          "       ftweb_cli --region x0 nx y0 ny window.raw\n"
          "       ftweb_cli --edit job meta add x y w h|split f at|"
          "merge f|set snapshot|box f x y w h|redetect old\n"
          "       ftweb_cli --version\n");
}

/* the crop's out is the job text: one JSON line {"text":...} of it */
static void print_text_json(const char* text, size_t n) {
  size_t i;
  printf("{\"text\":\"");
  for(i = 0; i < n; i++) {
    switch(text[i]) {
      case '"':
      case '\\':
        printf("\\%c", text[i]);
        break;
      case '\n':
        printf("\\n");
        break;
      default:
        putchar(text[i]);
        break;
    }
  }
  printf("\"}\n");
}

/* the frame ops: ftweb_cli --edit job.txt meta.txt add x y w h |
 * split frame at | merge frame | set snapshot.txt | box frame x y w h |
 * redetect old.txt (the loaded job is the fresh detection); one JSON line
 * per op, the op's out, and a refusal ends it with exit 1 */
static int edit(ftw* w, int argc, char** argv) {
  size_t nj, nm, ns;
  char* job = load(argv[0], &nj);
  char* meta = load(argv[1], &nm);
  int i, rc = 0;
  if(!job || !meta || ftw_job_load(w, job, nj)) {
    fprintf(stderr, "ftweb_cli: %s: %s\n", job ? argv[1] : argv[0],
            job && meta ? ftw_error(w) : "cannot read");
    free(job);
    free(meta);
    return 1;
  }
  free(job);
  for(i = 2; i < argc && rc == 0; i++) {
    const char* op = argv[i];
    int is_text = 0;
    if(strcmp(op, "add") == 0 && i + 4 < argc) {
      double box[4];
      box[0] = atof(argv[++i]);
      box[1] = atof(argv[++i]);
      box[2] = atof(argv[++i]);
      box[3] = atof(argv[++i]);
      rc = ftw_frame_add(w, box, meta, nm);
    } else if(strcmp(op, "split") == 0 && i + 2 < argc) {
      int frame = atoi(argv[++i]);
      double at = atof(argv[++i]);
      rc = ftw_frame_split(w, frame, at, meta, nm);
    } else if(strcmp(op, "merge") == 0 && i + 1 < argc) {
      rc = ftw_frame_merge(w, atoi(argv[++i]), meta, nm);
    } else if(strcmp(op, "set") == 0 && i + 1 < argc) {
      char* snapshot = load(argv[++i], &ns);
      if(snapshot) {
        rc = ftw_frames_set(w, snapshot, ns);
      } else {
        fprintf(stderr, "ftweb_cli: %s: cannot read\n", argv[i]);
        rc = 2;
      }
      free(snapshot);
    } else if(strcmp(op, "box") == 0 && i + 5 < argc) {
      int frame = atoi(argv[++i]);
      double box[4];
      box[0] = atof(argv[++i]);
      box[1] = atof(argv[++i]);
      box[2] = atof(argv[++i]);
      box[3] = atof(argv[++i]);
      rc = ftw_frame_box(w, frame, box, meta, nm);
      is_text = 1;
    } else if(strcmp(op, "redetect") == 0 && i + 1 < argc) {
      char* old = load(argv[++i], &ns);
      if(old) {
        rc = ftw_frames_redetect(w, old, ns, meta, nm);
      } else {
        fprintf(stderr, "ftweb_cli: %s: cannot read\n", argv[i]);
        rc = 2;
      }
      free(old);
    } else {
      /* 2: the command line is wrong (an error already said) */
      fprintf(stderr, "ftweb_cli: --edit: bad op %s\n", op);
      rc = 2;
    }
    if(rc < 0) {
      /* an op's refusal is -1: the message, and the exit code the tests
       * read (0 or 1) */
      fprintf(stderr, "ftweb_cli: %s\n", ftw_error(w));
      rc = 1;
    }
    if(rc == 0 && is_text) {
      print_text_json((const char*)ftw_out(w), ftw_out_len(w));
    } else if(rc == 0) {
      printf("%.*s\n", (int)ftw_out_len(w), (const char*)ftw_out(w));
    }
  }
  free(meta);
  return rc ? 1 : 0;
}

int main(int argc, char** argv) {
  const char *print = NULL, *job = NULL, *outdir = NULL, *lens = NULL;
  const char *strm = NULL, *quick = NULL;
  const char* strip_out = NULL;
  int chunk = 0, slide = 0;
  int dng = 0, dng_frame_only = -1;
  int is_sqrt1 = 0, strip_px = 0;
  double dof_scale = 0;
  int dof_bin = 0, dof = 0;
  const char* wins[64];
  char base[512], path[1024];
  int nw = 0, i, disp = 0, disp_px = 0, frames[64], nf, rc = 1;
  ftw* w;

  if(argc >= 2 && strcmp(argv[1], "--version") == 0) {
    printf("ftweb %s\n", FT_VERSION);
    return 0;
  }
  w = ftw_new();
  if(!w) return 1;
  if(argc == 4 && strcmp(argv[1], "--dmax") == 0) {
    static ft_dmax_table table;
    const ft_optics_limits lim = {FT_SCALE_MIN_PPI, FT_SCALE_MAX_PPI,
                                  &ft_lens_default, &table};
    double d;
    size_t n;
    char* t = load(argv[2], &n);
    ft_err e;
    ftw_free(w);
    if(!t || ft_parse_dmax_table(&table, t, n, &e)) {
      fprintf(stderr, "ftweb_cli: %s: %s\n", argv[2],
              t ? e.message : "cannot read");
      free(t);
      return 1;
    }
    free(t);
    if(ft_estimate_dmax(&lim, atof(argv[3]), &d, NULL))
      printf("%.6f\n", d);
    else
      printf("null\n");
    return 0;
  }
  if((argc == 4 || argc == 5) && strcmp(argv[1], "--dmax-measure") == 0) {
    char path[1024];
    size_t ncal = 0, nmeta = 0;
    unsigned char* cal;
    char* meta;
    if(argc == 5 && load_into(w, argv[4], ftw_dmax_load)) {
      ftw_free(w);
      return 1;
    }
    snprintf(path, sizeof path, "%s.cal", argv[2]);
    cal = load(path, &ncal);
    snprintf(path, sizeof path, "%s.txt", argv[2]);
    meta = load(path, &nmeta);
    rc = !cal || !meta ? 1
         : ftw_dmax_measure(w, cal, ncal, meta, nmeta, argv[3],
                            strlen(argv[3])) < 0
           ? said(w)
           : 0;
    if(!cal || !meta)
      fprintf(stderr, "ftweb_cli: %s: no .cal or .txt\n", argv[2]);
    if(rc == 0) fwrite(ftw_out(w), 1, ftw_out_len(w), stdout);
    free(cal);
    free(meta);
    ftw_free(w);
    return rc;
  }
  if(argc > 1 && (strcmp(argv[1], "--tasks") == 0 ||
                  strcmp(argv[1], "--keys") == 0 ||
                  strcmp(argv[1], "--strip-focus") == 0 ||
                  strcmp(argv[1], "--search") == 0 ||
                  strcmp(argv[1], "--after") == 0 ||
                  strcmp(argv[1], "--focusmap") == 0 ||
                  strcmp(argv[1], "--edge") == 0 ||
                  strcmp(argv[1], "--region") == 0)) {
    rc = strcmp(argv[1], "--tasks") == 0      ? tasks(w, argc - 2, argv + 2)
         : strcmp(argv[1], "--keys") == 0     ? keys(w, argc - 2, argv + 2)
         : strcmp(argv[1], "--focusmap") == 0 ? focusmap(w, argc - 2, argv + 2)
         : strcmp(argv[1], "--edge") == 0     ? edge(w, argc - 2, argv + 2)
         : strcmp(argv[1], "--region") == 0   ? region(w, argc - 2, argv + 2)
         : strcmp(argv[1], "--search") == 0   ? search(w, argc - 2, argv + 2)
         : strcmp(argv[1], "--after") == 0 ? after(w, argc - 2, argv + 2)
                                           : strip_focus(w, argc - 2, argv + 2);
    if(rc == 2) usage();
    ftw_free(w);
    return rc;
  }
  if(argc > 2 && strcmp(argv[1], "--resolutions") == 0) {
    double ppi[64];
    int n = 0;
    for(i = 2; i < argc && n < 64; i++) {
      int (*call)(ftw*, const char*, size_t) =
        strcmp(argv[i], "--lens") == 0   ? ftw_lens
        : strcmp(argv[i], "--dmax") == 0 ? ftw_dmax_load
                                         : NULL;
      if(call && i + 1 < argc) {
        if(load_into(w, argv[++i], call)) {
          ftw_free(w);
          return 1;
        }
        continue;
      }
      ppi[n++] = atof(argv[i]);
    }
    if(ftw_resolutions(w, ppi, n) < 0) {
      fprintf(stderr, "ftweb_cli: %s\n", ftw_error(w));
      ftw_free(w);
      return 1;
    }
    fwrite(ftw_out(w), 1, ftw_out_len(w), stdout);
    printf("\n");
    ftw_free(w);
    return 0;
  }
  if(argc > 3 && strcmp(argv[1], "--edit") == 0) {
    rc = edit(w, argc - 2, argv + 2);
    ftw_free(w);
    return rc;
  }
  for(i = 1; i < argc; i++) {
    if(strcmp(argv[i], "--print") == 0 && i + 1 < argc)
      print = argv[++i];
    else if(strcmp(argv[i], "--job") == 0 && i + 1 < argc)
      job = argv[++i];
    else if(strcmp(argv[i], "--lens") == 0 && i + 1 < argc)
      lens = argv[++i];
    else if(strcmp(argv[i], "--dof95") == 0 && i + 2 < argc) {
      dof = 1;
      dof_scale = atof(argv[++i]);
      dof_bin = atoi(argv[++i]);
    } else if(strcmp(argv[i], "--stream") == 0 && i + 1 < argc)
      strm = argv[++i];
    else if(strcmp(argv[i], "--quick") == 0 && i + 1 < argc)
      quick = argv[++i];
    else if(strcmp(argv[i], "--chunk") == 0 && i + 1 < argc)
      chunk = atoi(argv[++i]);
    else if(strcmp(argv[i], "--slide") == 0)
      slide = 1;
    else if(strcmp(argv[i], "-o") == 0 && i + 1 < argc)
      outdir = argv[++i];
    else if(strcmp(argv[i], "--display") == 0 && i + 2 < argc) {
      disp = atoi(argv[++i]);
      disp_px = atoi(argv[++i]);
    } else if(strcmp(argv[i], "--strip-print") == 0 && i + 2 < argc) {
      strip_px = atoi(argv[++i]);
      strip_out = argv[++i];
    } else if(strcmp(argv[i], "--sqrt1") == 0) {
      is_sqrt1 = 1;
    } else if(strcmp(argv[i], "--dng") == 0)
      dng = 1;
    else if(strcmp(argv[i], "--frame") == 0 && i + 1 < argc)
      dng_frame_only = atoi(argv[++i]);
    else if(argv[i][0] != '-' && nw < 64)
      wins[nw++] = argv[i];
    else {
      usage();
      return 2;
    }
  }
  if(lens) {
    size_t n;
    char* t = load(lens, &n);
    if(!t || ftw_lens(w, t, n)) {
      fprintf(stderr, "ftweb_cli: %s: %s\n", lens,
              t ? ftw_error(w) : "cannot read");
      free(t);
      goto out;
    }
    free(t);
  }
  if(strm) {
    stream_options o;
    o.chunk = chunk < 0 ? 0 : chunk;
    o.slide = slide;
    o.is_sqrt1 = is_sqrt1;
    o.print = print;
    o.strip_px = strip_px;
    o.strip_out = strip_out;
    rc = stream(w, strm, &o);
    goto out;
  }
  if(dof) {
    printf("%.6f\n", ftw_dof95(w, dof_scale, dof_bin));
    rc = 0;
    goto out;
  }
  if(dng) {
    if(!outdir || nw == 0) {
      usage();
      return 2;
    }
    if(print && load_into(w, print, ftw_print_load)) goto out;
    rc = 0;
    for(i = 0; rc == 0 && i < nw; i++)
      rc =
        dng_window(w, wins[i], chunk < 0 ? 0 : chunk, dng_frame_only, outdir);
    goto out;
  }
  if(!print || !outdir || nw == 0) {
    usage();
    return 2;
  }
  {
    size_t n;
    char* t = load(print, &n);
    if(!t || ftw_print_load(w, t, n)) {
      fprintf(stderr, "ftweb_cli: %s: %s\n", print,
              t ? ftw_error(w) : "cannot read");
      free(t);
      goto out;
    }
    free(t);
    if(job) {
      t = load(job, &n);
      if(!t || ftw_job_load(w, t, n)) {
        fprintf(stderr, "ftweb_cli: %s: %s\n", job,
                t ? ftw_error(w) : "cannot read");
        free(t);
        goto out;
      }
      free(t);
    }
  }
  if(quick) {
    rc = quick_scan(w, quick, chunk < 0 ? 0 : chunk, outdir, nw, wins);
    goto out;
  }
  for(i = 0; i < nw; i++) {
    size_t nr, nc, nm, nfa = 0;
    void *raw = load(wins[i], &nr), *cal, *meta, *faul;
    snprintf(path, sizeof path, "%s.cal", wins[i]);
    cal = load(path, &nc);
    snprintf(path, sizeof path, "%s.txt", wins[i]);
    meta = load(path, &nm);
    snprintf(path, sizeof path, "%s.faul", wins[i]);
    faul = load(path, &nfa);
    if(!raw ||
       !cal ||
       !meta ||
       ftw_cut(w, raw, nr, cal, nc, faul, nfa, meta, nm, NULL, 0) < 0) {
      fprintf(stderr, "ftweb_cli: %s: %s\n", wins[i],
              raw && cal && meta ? ftw_error(w) : "cannot read");
      free(raw);
      free(cal);
      free(meta);
      free(faul);
      goto out;
    }
    printf("%s: %.*s\n", wins[i], (int)ftw_out_len(w), (const char*)ftw_out(w));
    free(raw);
    free(cal);
    free(meta);
    free(faul);
  }
  /* the base name: ftdev cut's */
  {
    const char* s = strrchr(wins[0], '/');
    size_t l;
    snprintf(base, sizeof base, "%s", s ? s + 1 : wins[0]);
    l = strlen(base);
    if(l > 4 && strcmp(base + l - 4, ".raw") == 0) base[l -= 4] = 0;
    if(l > 6 &&
       strncmp(base + l - 6, "_win", 4) == 0 &&
       base[l - 2] >= '0' &&
       base[l - 2] <= '9' &&
       base[l - 1] >= '0' &&
       base[l - 1] <= '9')
      base[l - 6] = 0;
  }
  if(ftw_measure(w)) {
    fprintf(stderr, "ftweb_cli: %s\n", ftw_error(w));
    goto out;
  }
  fprintf(stderr, "%.*s", (int)ftw_out_len(w), (const char*)ftw_out(w));
  nf = ftw_frames(w, frames, 64);
  for(i = 0; i < nf; i++) {
    if(ftw_jpeg(w, frames[i])) {
      fprintf(stderr, "ftweb_cli: frame %d: %s\n", frames[i], ftw_error(w));
      goto out;
    }
    snprintf(path, sizeof path, "%s/%s_frame%02d.jpg", outdir, base, frames[i]);
    if(save(path, ftw_out(w), ftw_out_len(w))) goto out;
    strcat(path, ".txt");
    if(save(path, ftw_text(w), strlen(ftw_text(w)))) goto out;
    printf("%s\n", path);
  }
  if(ftw_zip(w, base)) {
    fprintf(stderr, "ftweb_cli: zip: %s\n", ftw_error(w));
    goto out;
  }
  snprintf(path, sizeof path, "%s/%s.zip", outdir, base);
  if(save(path, ftw_out(w), ftw_out_len(w))) goto out;
  if(disp) {
    int pw, ph;
    if(ftw_display(w, disp, disp_px, &pw, &ph)) {
      fprintf(stderr, "ftweb_cli: display: %s\n", ftw_error(w));
      goto out;
    }
    snprintf(path, sizeof path, "%s/display.rgba", outdir);
    if(save(path, ftw_out(w), ftw_out_len(w))) goto out;
    printf("display %dx%d\n", pw, ph);
  }
  rc = 0;
out:
  ftw_free(w);
  return rc;
}
