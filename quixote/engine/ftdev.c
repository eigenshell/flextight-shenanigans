/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ft.h"
#include "ft_companding.h"
#include "ft_develop.h"
#include "ft_dmax.h"
#include "ft_dmax_text.h"
#include "ft_exposure.h"
#include "ft_version.h"
#include "ftweb.h"

enum { EXIT_FAILED = 1, EXIT_BAD_COMMAND_LINE = 2 };

static void* read_whole_file_or_null(const char* path, size_t* n) {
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
  if(bad) fprintf(stderr, "ftdev: cannot write %s\n", path);
  return bad;
}

static size_t next_chunk_count(int chunk_or_0_for_random, unsigned* seed,
                               unsigned random_most) {
  size_t count = (size_t)chunk_or_0_for_random;
  if(!count) {
    *seed = *seed * 1103515245u + 12345u;
    count = 1 + (*seed >> 16) % random_most;
  }
  return count;
}

typedef struct {
  int lines_per_call_or_0_for_random;
  int is_slide;
  int round_trip_sqrt1_first;
  const char* strip_print_path_or_null;
  int strip_print_px_along;
  const char* strip_rgba_path_or_null;
  const char* proxy_dng_path_or_null;
} stream_options;

static int round_trip_sqrt1_as_sancho_sends_and_page_widens(
  ftw* w, unsigned char* raw, size_t n, const unsigned char* cal, size_t nc) {
  size_t samples = n / 2, i;
  unsigned char table[FT_COMPANDING_CODES * 2];
  const unsigned char* o;
  uint16_t offsets[FT_COMPANDING_RGB_CHANNELS];
  int c;
  unsigned char* codes = malloc(samples ? samples : 1);
  if(!codes) {
    fprintf(stderr, "ftdev: out of memory\n");
    return 1;
  }
  if(ftw_decode_table(w, FT_COMPANDING_HEADER_ENCODING_SQRT1) ||
     ftw_out_len(w) != sizeof table) {
    fprintf(stderr, "ftdev: %s\n", ftw_error(w));
    free(codes);
    return 1;
  }
  memcpy(table, ftw_out(w), sizeof table);
  if(ftw_dark_offsets(w, cal, nc, ftw_preview_px() * 3) ||
     ftw_out_len(w) != FT_COMPANDING_RGB_CHANNELS * 2) {
    fprintf(stderr, "ftdev: %s\n", ftw_error(w));
    free(codes);
    return 1;
  }
  o = ftw_out(w);
  for(c = 0; c < FT_COMPANDING_RGB_CHANNELS; c++)
    offsets[c] = (uint16_t)(o[2 * c] | o[2 * c + 1] << 8);
  printf("dark %u %u %u\n", offsets[0], offsets[1], offsets[2]);
  ft_encode_sqrt1(raw, (uint32_t)samples, offsets, codes);
  for(i = 0; i < samples; i++) {
    const unsigned char* t = table + 2 * codes[i];
    unsigned v =
      (unsigned)(t[0] | t[1] << 8) + offsets[i % FT_COMPANDING_RGB_CHANNELS];
    if(v > 65535) v = 65535;
    raw[2 * i] = (unsigned char)(v & 0xff);
    raw[2 * i + 1] = (unsigned char)(v >> 8);
  }
  free(codes);
  return 0;
}

static char* read_image_description_then_date_time(const char* path,
                                                   const char** date_or_empty) {
  size_t n = 0;
  char* desc = read_whole_file_or_null(path, &n);
  char *desc_with_room_for_nul, *nl;
  *date_or_empty = "";
  if(!desc) return NULL;
  desc_with_room_for_nul = realloc(desc, n + 1);
  if(!desc_with_room_for_nul) {
    free(desc);
    return NULL;
  }
  desc = desc_with_room_for_nul;
  desc[n] = 0;
  nl = memchr(desc, '\n', n);
  if(nl) {
    *nl = 0;
    *date_or_empty = nl + 1;
    nl[1 + strcspn(nl + 1, "\n")] = 0;
  }
  return desc;
}

static int write_strip_proxy_dng(ftw* w, const char* base,
                                 const char* dng_path) {
  char desc_path[1024];
  const char* date;
  char* desc;
  unsigned width = 0, height = 0, ppi = 0;
  int rc;
  snprintf(desc_path, sizeof desc_path, "%s.raw.desc", base);
  desc = read_image_description_then_date_time(desc_path, &date);
  rc = ftw_strip_proxy(w, desc ? desc : "", desc ? strlen(desc) : 0, date,
                       strlen(date));
  free(desc);
  if(rc) {
    fprintf(stderr, "ftdev: %s\n", ftw_error(w));
    return 1;
  }
  if(save(dng_path, ftw_out(w), ftw_out_len(w))) return 1;
  sscanf(ftw_text(w), "proxy=%u %u\nppi=%u", &width, &height, &ppi);
  printf("proxy %u %u %u %lu\n", width, height, ppi,
         (unsigned long)ftw_out_len(w));
  return 0;
}

static int load_strip_print_into_engine(ftw* w, const char* print) {
  size_t n;
  char* t = read_whole_file_or_null(print, &n);
  int bad = !t || ftw_print_load(w, t, n);
  if(bad)
    fprintf(stderr, "ftdev: %s: %s\n", print, t ? ftw_error(w) : "cannot read");
  free(t);
  return bad;
}

static int write_strip_print(ftw* w, int px_along, const char* rgba_path) {
  int pw = 0, ph = 0;
  if(ftw_strip_print(w, px_along, &pw, &ph) < 0) {
    fprintf(stderr, "ftdev: %s\n", ftw_error(w));
    return 1;
  }
  if(save(rgba_path, ftw_out(w), ftw_out_len(w))) return 1;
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
  raw = read_whole_file_or_null(path, &nr);
  snprintf(path, sizeof path, "%s.raw.cal", base);
  cal = read_whole_file_or_null(path, &nc);
  snprintf(path, sizeof path, "%s.raw.txt", base);
  meta = read_whole_file_or_null(path, &nm);
  snprintf(path, sizeof path, "%s.raw.faul", base);
  faul = read_whole_file_or_null(path, &nf);
  if(!raw || !cal || !meta) {
    fprintf(stderr, "ftdev: %s: files missing\n", base);
    goto out;
  }
  if(o->strip_print_path_or_null &&
     load_strip_print_into_engine(w, o->strip_print_path_or_null))
    goto out;
  if(o->round_trip_sqrt1_first &&
     round_trip_sqrt1_as_sancho_sends_and_page_widens(w, raw, nr, cal, nc))
    goto out;
  if(ftw_stream_begin(w, cal, nc, faul, nf, meta, nm, o->is_slide)) {
    fprintf(stderr, "ftdev: %s\n", ftw_error(w));
    goto out;
  }
  row = (size_t)ftw_preview_px() * 6;
  while(at + row <= nr) {
    size_t n = next_chunk_count(o->lines_per_call_or_0_for_random, &seed, 400);
    n *= row;
    if(at + n > nr) n = (nr - at) / row * row;
    k = ftw_stream_feed(w, (const unsigned short*)(raw + at), n);
    if(k < 0) {
      fprintf(stderr, "ftdev: %s\n", ftw_error(w));
      goto out;
    }
    at += n;
    if(k > 0)
      printf("feed %lu: %.*s\n", (unsigned long)(at / row), (int)ftw_out_len(w),
             (const char*)ftw_out(w));
  }
  if(ftw_stream_end(w) < 0) {
    fprintf(stderr, "ftdev: %s\n", ftw_error(w));
    goto out;
  }
  printf("end: %.*s\n", (int)ftw_out_len(w), (const char*)ftw_out(w));
  if(ftw_job_text(w)) {
    fprintf(stderr, "ftdev: %s\n", ftw_error(w));
    goto out;
  }
  printf("%.*s", (int)ftw_out_len(w), (const char*)ftw_out(w));
  if(o->strip_rgba_path_or_null &&
     write_strip_print(w, o->strip_print_px_along, o->strip_rgba_path_or_null))
    goto out;
  if(o->proxy_dng_path_or_null &&
     write_strip_proxy_dng(w, base, o->proxy_dng_path_or_null))
    goto out;
  rc = 0;
out:
  free(raw);
  free(cal);
  free(meta);
  free(faul);
  return rc;
}

static int report_engine_error(ftw* w) {
  fprintf(stderr, "ftdev: %s\n", ftw_error(w));
  return 1;
}

typedef struct {
  int frame, handle, left;
  FILE* file;
  long pieces, bytes;
} quick_frame;

static int append_engine_out_to_quick_file(ftw* w, quick_frame* q) {
  size_t n = ftw_out_len(w);
  if(n && fwrite(ftw_out(w), 1, n, q->file) != n) return 1;
  q->pieces += n > 0;
  q->bytes += (long)n;
  return 0;
}

static int finish_quick_jpeg_txt_and_thumb(ftw* w, quick_frame* q,
                                           const char* outdir) {
  char path[1024];
  int jpeg_bytes = ftw_jpeg_end(w, q->handle);
  size_t n = jpeg_bytes < 0 ? 0 : (size_t)jpeg_bytes;
  int bad = jpeg_bytes < 0;
  if(bad) fprintf(stderr, "ftdev: frame %d: %s\n", q->frame, ftw_error(w));
  if(!bad && n && fwrite(ftw_out(w), 1, n, q->file) != n) bad = 1;
  q->pieces += n > 0;
  q->bytes += (long)n;
  if(fclose(q->file)) bad = 1;
  q->file = NULL;
  if(bad) return 1;
  snprintf(path, sizeof path, "%s/quick_frame%02d.jpg.txt", outdir, q->frame);
  if(save(path, ftw_text(w), strlen(ftw_text(w)))) return 1;
  printf("quick %02d: %ld %ld\n", q->frame, q->pieces, q->bytes);
  if(ftw_out_len(w) > n) {
    snprintf(path, sizeof path, "%s/quick_frame%02d.thumb.jpg", outdir,
             q->frame);
    if(save(path, ftw_out(w) + n, ftw_out_len(w) - n)) return 1;
    printf("thumb %02d: %lu\n", q->frame, (unsigned long)(ftw_out_len(w) - n));
  }
  return 0;
}

static char* copy_with_newline_before_and_nul_after(const void* text,
                                                    size_t length) {
  char* copy = malloc(length + 2);
  if(!copy) return NULL;
  copy[0] = '\n';
  memcpy(copy + 1, text, length);
  copy[length + 1] = 0;
  return copy;
}

static int quick_window(ftw* w, const char* win,
                        int lines_per_call_or_0_for_random,
                        int thumb_long_side_px_or_0, const char* outdir) {
  char path[1024];
  quick_frame q[64];
  size_t nr, nc, nm, nfa = 0, at = 0, row;
  unsigned char* raw = read_whole_file_or_null(win, &nr);
  void *cal, *meta, *faul;
  char* text = NULL;
  const char* t;
  unsigned seed = 1;
  int n = 0, i, rc = 1, px;
  snprintf(path, sizeof path, "%s.cal", win);
  cal = read_whole_file_or_null(path, &nc);
  snprintf(path, sizeof path, "%s.txt", win);
  meta = read_whole_file_or_null(path, &nm);
  snprintf(path, sizeof path, "%s.faul", win);
  faul = read_whole_file_or_null(path, &nfa);
  if(!raw || !cal || !meta) {
    fprintf(stderr, "ftdev: %s: cannot read\n", win);
    goto out;
  }
  text = copy_with_newline_before_and_nul_after(meta, nm);
  if(!text) goto out;
  t = strstr(text, "\npx=");
  px = t ? atoi(t + 4) : 0;
  row = (size_t)px * 6;
  for(t = text; (t = strstr(t, "\nshare_frame=")) != NULL && n < 64; t++) {
    q[n].frame = atoi(t + 13);
    q[n].pieces = q[n].bytes = 0;
    q[n].handle = ftw_jpeg_begin(w, q[n].frame, cal, nc, faul, nfa, meta, nm,
                                 NULL, 0, thumb_long_side_px_or_0);
    if(q[n].handle < 0) {
      report_engine_error(w);
      goto out;
    }
    snprintf(path, sizeof path, "%s/quick_frame%02d.jpg", outdir, q[n].frame);
    q[n].file = fopen(path, "wb");
    q[n].left = 1;
    n++;
    if(!q[n - 1].file || append_engine_out_to_quick_file(w, &q[n - 1])) {
      fprintf(stderr, "ftdev: cannot write %s\n", path);
      goto out;
    }
  }
  while(row && at + row <= nr) {
    size_t k = next_chunk_count(lines_per_call_or_0_for_random, &seed, 400);
    k *= row;
    if(at + k > nr) k = (nr - at) / row * row;
    for(i = 0; i < n; i++) {
      if(!q[i].file) continue;
      q[i].left =
        ftw_jpeg_lines(w, q[i].handle, (const unsigned short*)(raw + at), k);
      if(q[i].left < 0) {
        report_engine_error(w);
        goto out;
      }
      if(append_engine_out_to_quick_file(w, &q[i])) goto out;
      if(q[i].left == 0 && finish_quick_jpeg_txt_and_thumb(w, &q[i], outdir))
        goto out;
    }
    at += k;
  }
  for(i = 0; i < n; i++) {
    if(q[i].file && finish_quick_jpeg_txt_and_thumb(w, &q[i], outdir)) goto out;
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

typedef struct {
  int lines_per_call_or_0_for_random;
  int thumb_long_side_px_or_0;
  const char* proxy_dng_path_or_null;
} quick_options;

static int quick_scan(ftw* w, const char* base, const quick_options* o,
                      const char* outdir, int nw, const char** wins) {
  char path[1024];
  size_t nr, nc, nm, nf = 0, np = 0, row = (size_t)ftw_preview_px() * 6;
  unsigned char *raw, *proxy = NULL;
  void *cal, *meta, *faul;
  int i, rc = 1;
  snprintf(path, sizeof path, "%s.raw", base);
  raw = read_whole_file_or_null(path, &nr);
  snprintf(path, sizeof path, "%s.raw.cal", base);
  cal = read_whole_file_or_null(path, &nc);
  snprintf(path, sizeof path, "%s.raw.txt", base);
  meta = read_whole_file_or_null(path, &nm);
  snprintf(path, sizeof path, "%s.raw.faul", base);
  faul = read_whole_file_or_null(path, &nf);
  if(!raw || !cal || !meta) {
    fprintf(stderr, "ftdev: %s: files missing\n", base);
  } else if(ftw_stream_begin(w, cal, nc, faul, nf, meta, nm, 0) ||
            ftw_stream_feed(w, (const unsigned short*)raw, nr / row * row) <
              0 ||
            ftw_stream_end(w) < 0) {
    report_engine_error(w);
  } else if(o->proxy_dng_path_or_null && !(proxy = read_whole_file_or_null(
                                             o->proxy_dng_path_or_null, &np))) {
    fprintf(stderr, "ftdev: %s: cannot read\n", o->proxy_dng_path_or_null);
  } else if(proxy && ftw_proxy_load(w, proxy, np)) {
    report_engine_error(w);
  } else {
    rc = 0;
  }
  for(i = 0; rc == 0 && i < nw; i++)
    rc = quick_window(w, wins[i], o->lines_per_call_or_0_for_random,
                      o->thumb_long_side_px_or_0, outdir);
  free(proxy);
  free(raw);
  free(cal);
  free(meta);
  free(faul);
  return rc;
}

typedef struct {
  int frame, handle, left;
  FILE* file;
  long pieces, bytes;
  char box[64];
} dng_frame;

static int append_engine_out_to_dng_file(ftw* w, dng_frame* q) {
  size_t n = ftw_out_len(w);
  if(n && fwrite(ftw_out(w), 1, n, q->file) != n) return 1;
  q->pieces += n > 0;
  q->bytes += (long)n;
  return 0;
}

static int finish_dng_and_print_its_digest(ftw* w, dng_frame* q) {
  int bad = ftw_dng_end(w, q->handle) < 0;
  if(bad) fprintf(stderr, "ftdev: frame %d: %s\n", q->frame, ftw_error(w));
  if(fclose(q->file)) bad = 1;
  q->file = NULL;
  if(bad) return 1;
  printf("dng %02d: %ld %ld %s %.*s\n", q->frame, q->pieces, q->bytes, q->box,
         (int)ftw_out_len(w), (const char*)ftw_out(w));
  return 0;
}

static int dng_window(ftw* w, const char* win,
                      int lines_per_call_or_0_for_random,
                      int only_frame_or_minus_1, const char* outdir) {
  char path[1024], *desc = NULL;
  const char* date = "";
  dng_frame q[64];
  size_t nr, nc, nm, nfa = 0, at = 0, row;
  unsigned char* raw = read_whole_file_or_null(win, &nr);
  void *cal, *meta, *faul;
  char* text = NULL;
  const char* t;
  unsigned seed = 1;
  int n = 0, i, rc = 1, px, frames[64], nf = 0;
  snprintf(path, sizeof path, "%s.cal", win);
  cal = read_whole_file_or_null(path, &nc);
  snprintf(path, sizeof path, "%s.txt", win);
  meta = read_whole_file_or_null(path, &nm);
  snprintf(path, sizeof path, "%s.faul", win);
  faul = read_whole_file_or_null(path, &nfa);
  snprintf(path, sizeof path, "%s.desc", win);
  desc = read_image_description_then_date_time(path, &date);
  if(!raw || !cal || !meta) {
    fprintf(stderr, "ftdev: %s: cannot read\n", win);
    goto out;
  }
  text = copy_with_newline_before_and_nul_after(meta, nm);
  if(!text) goto out;
  t = strstr(text, "\npx=");
  px = t ? atoi(t + 4) : 0;
  row = (size_t)px * 6;
  if(only_frame_or_minus_1 >= 0) {
    frames[nf++] = only_frame_or_minus_1;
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
      report_engine_error(w);
      goto out;
    }
    snprintf(q[n].box, sizeof q[n].box, "%.*s", (int)strcspn(ftw_text(w), "\n"),
             ftw_text(w));
    snprintf(path, sizeof path, "%s/dng_frame%02d.dng", outdir, frames[i]);
    q[n].file = fopen(path, "wb");
    q[n].left = 1;
    n++;
    if(!q[n - 1].file || append_engine_out_to_dng_file(w, &q[n - 1])) {
      fprintf(stderr, "ftdev: cannot write %s\n", path);
      goto out;
    }
  }
  while(row && at + row <= nr) {
    size_t k = next_chunk_count(lines_per_call_or_0_for_random, &seed, 400);
    k *= row;
    if(at + k > nr) k = (nr - at) / row * row;
    for(i = 0; i < n; i++) {
      if(!q[i].file) continue;
      q[i].left =
        ftw_dng_lines(w, q[i].handle, (const unsigned short*)(raw + at), k);
      if(q[i].left < 0) {
        report_engine_error(w);
        goto out;
      }
      if(append_engine_out_to_dng_file(w, &q[i])) goto out;
      if(q[i].left == 0 && finish_dng_and_print_its_digest(w, &q[i])) goto out;
    }
    at += k;
  }
  for(i = 0; i < n; i++) {
    if(q[i].file && finish_dng_and_print_its_digest(w, &q[i])) goto out;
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

static int pass_text_file_to(ftw* w, const char* path,
                             int (*call)(ftw*, const char*, size_t)) {
  size_t n;
  char* t = read_whole_file_or_null(path, &n);
  int rc;
  if(!t) {
    fprintf(stderr, "ftdev: %s: cannot read\n", path);
    return 1;
  }
  rc = call(w, t, n);
  free(t);
  return rc < 0 ? report_engine_error(w) : 0;
}

typedef struct {
  const char *strip_print_path, *proxy_dng_path_or_null, *job_path_or_null;
  int frame, rows_per_call_or_0_for_random, thumb_long_side_px_or_0;
} render_options;

static int pass_file_bytes_to(ftw* w, const char* path,
                              int (*call)(ftw*, const unsigned char*, size_t)) {
  size_t n;
  unsigned char* b = read_whole_file_or_null(path, &n);
  int rc;
  if(!b) {
    fprintf(stderr, "ftdev: %s: cannot read\n", path);
    return 1;
  }
  rc = call(w, b, n);
  free(b);
  return rc < 0 ? report_engine_error(w) : 0;
}

static int measure_balance_then_begin_jpeg(ftw* w, const unsigned char* b,
                                           size_t n, size_t data,
                                           size_t row_bytes,
                                           int rows_per_call_or_0_for_random,
                                           unsigned* seed) {
  int left = 1;
  size_t at;
  for(at = data; left > 0 && row_bytes && at + row_bytes <= n;) {
    size_t k = next_chunk_count(rows_per_call_or_0_for_random, seed, 400);
    k *= row_bytes;
    if(at + k > n) k = (n - at) / row_bytes * row_bytes;
    left = ftw_render_measure(w, b + at, k);
    if(left < 0) return left;
    at += k;
  }
  return left;
}

static int render(ftw* w, const char* raw, const render_options* o,
                  const char* outdir) {
  char path[1024];
  size_t n, head, data, row_bytes, at;
  unsigned char* b = read_whole_file_or_null(raw, &n);
  unsigned rows = 0, columns = 0, row_size = 0;
  unsigned long long data_at = 0;
  unsigned seed = 1;
  long pieces = 0, bytes = 0;
  FILE* f = NULL;
  int left = 1, jpeg_bytes, rc = 1;
  if(!b) {
    fprintf(stderr, "ftdev: %s: cannot read\n", raw);
    return 1;
  }
  if(load_strip_print_into_engine(w, o->strip_print_path) ||
     (o->job_path_or_null &&
      pass_text_file_to(w, o->job_path_or_null, ftw_job_load)) ||
     (o->proxy_dng_path_or_null &&
      pass_file_bytes_to(w, o->proxy_dng_path_or_null, ftw_proxy_load)))
    goto out;
  head = n < (size_t)ftw_dng_head_bytes() ? n : (size_t)ftw_dng_head_bytes();
  if(ftw_render_begin(w, o->frame, b, head, n, o->thumb_long_side_px_or_0)) {
    report_engine_error(w);
    goto out;
  }
  sscanf(ftw_text(w), "rows=%u\ncolumns=%u\ndata=%llu\nrow_bytes=%u", &rows,
         &columns, &data_at, &row_size);
  data = (size_t)data_at;
  row_bytes = row_size;
  snprintf(path, sizeof path, "%s/render_frame%02d.jpg", outdir, o->frame);
  f = fopen(path, "wb");
  if(!f) {
    fprintf(stderr, "ftdev: cannot write %s\n", path);
    goto out;
  }
  left = measure_balance_then_begin_jpeg(
    w, b, n, data, row_bytes, o->rows_per_call_or_0_for_random, &seed);
  if(left < 0) {
    report_engine_error(w);
    goto out;
  }
  if(fwrite(ftw_out(w), 1, ftw_out_len(w), f) != ftw_out_len(w)) goto out;
  pieces += ftw_out_len(w) > 0;
  bytes += (long)ftw_out_len(w);
  left = 1;
  for(at = data; left > 0 && row_bytes && at + row_bytes <= n;) {
    size_t k = next_chunk_count(o->rows_per_call_or_0_for_random, &seed, 400);
    k *= row_bytes;
    if(at + k > n) k = (n - at) / row_bytes * row_bytes;
    left = ftw_render_rows(w, b + at, k);
    if(left < 0) {
      report_engine_error(w);
      goto out;
    }
    if(ftw_out_len(w) &&
       fwrite(ftw_out(w), 1, ftw_out_len(w), f) != ftw_out_len(w))
      goto out;
    pieces += ftw_out_len(w) > 0;
    bytes += (long)ftw_out_len(w);
    at += k;
  }
  jpeg_bytes = ftw_render_end(w);
  if(jpeg_bytes < 0) {
    fprintf(stderr, "ftdev: frame %d: %s\n", o->frame, ftw_error(w));
    goto out;
  }
  if(jpeg_bytes &&
     fwrite(ftw_out(w), 1, (size_t)jpeg_bytes, f) != (size_t)jpeg_bytes)
    goto out;
  pieces += jpeg_bytes > 0;
  bytes += jpeg_bytes;
  if(fclose(f)) {
    f = NULL;
    goto out;
  }
  f = NULL;
  snprintf(path, sizeof path, "%s/render_frame%02d.jpg.txt", outdir, o->frame);
  if(save(path, ftw_text(w), strlen(ftw_text(w)))) goto out;
  printf("render %02d: %ld %ld\n", o->frame, pieces, bytes);
  if(ftw_out_len(w) > (size_t)jpeg_bytes) {
    size_t thumb = ftw_out_len(w) - (size_t)jpeg_bytes;
    snprintf(path, sizeof path, "%s/render_frame%02d.thumb.jpg", outdir,
             o->frame);
    if(save(path, ftw_out(w) + jpeg_bytes, thumb)) goto out;
    printf("thumb %02d: %lu\n", o->frame, (unsigned long)thumb);
  }
  rc = 0;
out:
  if(f) fclose(f);
  ftw_render_abort(w);
  free(b);
  return rc;
}

static int sha256(ftw* w, const char* path,
                  int bytes_per_call_or_0_for_random) {
  size_t n, at = 0;
  unsigned char* b = read_whole_file_or_null(path, &n);
  unsigned seed = 1;
  if(!b) {
    fprintf(stderr, "ftdev: %s: cannot read\n", path);
    return 1;
  }
  ftw_sha256_begin(w);
  while(at < n) {
    size_t k = next_chunk_count(bytes_per_call_or_0_for_random, &seed, 65536);
    if(k > n - at) k = n - at;
    if(ftw_sha256_update(w, b + at, k)) {
      free(b);
      return report_engine_error(w);
    }
    at += k;
  }
  free(b);
  if(ftw_sha256_end(w)) return report_engine_error(w);
  printf("%.*s\n", (int)ftw_out_len(w), (const char*)ftw_out(w));
  return 0;
}

static int tasks(ftw* w, int argc, char** argv) {
  double px[64];
  int peek[64], n = 0, i;
  if(argc < 7) return EXIT_BAD_COMMAND_LINE;
  if(strcmp(argv[2], "-") != 0 && pass_text_file_to(w, argv[2], ftw_lens))
    return 1;
  if(strcmp(argv[3], "-") != 0 &&
     pass_text_file_to(w, argv[3], ftw_focusmap_load)) {
    return 1;
  }
  if(ftw_focusmap_use(w, argv[4]) < 0) return report_engine_error(w);
  if(strcmp(argv[5], "-") != 0 &&
     pass_text_file_to(w, argv[5], ftw_focus_strip_load)) {
    return 1;
  }
  if(pass_text_file_to(w, argv[0], ftw_job_load)) return 1;
  for(i = 6; i < argc && n < 64; i++) {
    const char* colon = strchr(argv[i], ':');
    px[n] = atof(argv[i]);
    peek[n++] = colon != NULL && atoi(colon + 1) != 0;
  }
  if(ftw_plan(w, px, peek, n) < 0) return report_engine_error(w);
  if(ftw_tasks(w, argv[1]) < 0) return report_engine_error(w);
  printf("%.*s\n", (int)ftw_out_len(w), (const char*)ftw_out(w));
  return 0;
}

static int keys(ftw* w, int argc, char** argv) {
  int frames[64], n = 0, i;
  if(argc < 3) return EXIT_BAD_COMMAND_LINE;
  if(pass_text_file_to(w, argv[0], ftw_job_load)) return 1;
  for(i = 2; i < argc && n < 64; i++) frames[n++] = atoi(argv[i]);
  if(ftw_share_keys(w, frames, n, atof(argv[1])) < 0)
    return report_engine_error(w);
  printf("%.*s", (int)ftw_out_len(w), (const char*)ftw_out(w));
  return 0;
}

static int replay_crops(ftw* w, int count, char** items) {
  char path[1024];
  int i;
  ftw_sweep_reset(w);
  for(i = 0; i < count; i++) {
    char* at = strchr(items[i], '@');
    char* eq = strchr(items[i], '=');
    double offset = atof(items[i]);
    if(eq) {
      if(ftw_sweep_point(w, offset, atof(eq + 1)) < 0)
        return report_engine_error(w);
    } else if(at) {
      size_t nr, nc, nm, nfa = 0;
      void *raw = read_whole_file_or_null(at + 1, &nr), *cal, *meta, *faul;
      int rc;
      snprintf(path, sizeof path, "%s.cal", at + 1);
      cal = read_whole_file_or_null(path, &nc);
      snprintf(path, sizeof path, "%s.txt", at + 1);
      meta = read_whole_file_or_null(path, &nm);
      snprintf(path, sizeof path, "%s.faul", at + 1);
      faul = read_whole_file_or_null(path, &nfa);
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
          fprintf(stderr, "ftdev: %s: cannot read\n", at + 1);
          return 1;
        }
        return report_engine_error(w);
      }
    } else {
      return EXIT_BAD_COMMAND_LINE;
    }
  }
  return 0;
}

static int strip_focus(ftw* w, int argc, char** argv) {
  if(argc != 6) return EXIT_BAD_COMMAND_LINE;
  if(strcmp(argv[0], "-") != 0 &&
     pass_text_file_to(w, argv[0], ftw_focus_strip_load)) {
    return 1;
  }
  if(ftw_focus_strip_put(w, atoi(argv[1]), atof(argv[2]), atoi(argv[3]),
                         atof(argv[4]), atof(argv[5])) < 0) {
    return report_engine_error(w);
  }
  printf("%.*s", (int)ftw_out_len(w), (const char*)ftw_out(w));
  return 0;
}

static int search(ftw* w, int argc, char** argv) {
  int rc;
  if(argc < 7) return EXIT_BAD_COMMAND_LINE;
  if((rc = replay_crops(w, argc - 7, argv + 7)) != 0) return rc;
  if(ftw_search_decide(w, atof(argv[0]), atoi(argv[1]), atof(argv[2]),
                       atof(argv[3]), atof(argv[4]), atof(argv[5]),
                       atoi(argv[6])) < 0) {
    return report_engine_error(w);
  }
  printf("%.*s\n", (int)ftw_out_len(w), (const char*)ftw_out(w));
  return 0;
}

static int after(ftw* w, int argc, char** argv) {
  int rc;
  if(argc < 4) return EXIT_BAD_COMMAND_LINE;
  if((rc = replay_crops(w, argc - 4, argv + 4)) != 0) return rc;
  if(ftw_search_after(w, atof(argv[0]), atoi(argv[1]), atof(argv[2]),
                      atof(argv[3])) < 0) {
    return report_engine_error(w);
  }
  printf("%.*s\n", (int)ftw_out_len(w), (const char*)ftw_out(w));
  return 0;
}

static bool ends_in_newline(const char* text, size_t length) {
  return length > 0 && text[length - 1] == '\n';
}

static int focusmap(ftw* w, int argc, char** argv) {
  int rc;
  size_t n;
  const char* out;
  if(argc < 3) return EXIT_BAD_COMMAND_LINE;
  if(strcmp(argv[0], "-") != 0 &&
     pass_text_file_to(w, argv[0], ftw_focusmap_load)) {
    return 1;
  }
  if(ftw_focusmap_use(w, argv[1]) < 0) return report_engine_error(w);
  if(strcmp(argv[2], "unknown") == 0 && argc == 3) {
    rc = ftw_focusmap_unknown(w);
  } else if(strcmp(argv[2], "peak") == 0 && argc == 10) {
    rc = ftw_focusmap_peak(w, atoi(argv[3]), atof(argv[4]), atoi(argv[5]),
                           atof(argv[6]), atof(argv[7]), atof(argv[8]),
                           atoi(argv[9]));
  } else if(strcmp(argv[2], "calib") == 0 && argc == 5) {
    rc = ftw_focus_calibration(w, atof(argv[3]), atoi(argv[4]));
  } else {
    return EXIT_BAD_COMMAND_LINE;
  }
  if(rc < 0) return report_engine_error(w);
  n = ftw_out_len(w);
  out = (const char*)ftw_out(w);
  printf("%.*s%s", (int)n, out, ends_in_newline(out, n) ? "" : "\n");
  return 0;
}

static int edge(ftw* w, int argc, char** argv) {
  char path[1024];
  size_t nr, nc, nm;
  void *raw, *cal, *meta;
  int rc = -1;
  if(argc != 6) return EXIT_BAD_COMMAND_LINE;
  if(strcmp(argv[0], "-") != 0 &&
     pass_text_file_to(w, argv[0], ftw_focusmap_load)) {
    return 1;
  }
  if(ftw_focusmap_use(w, argv[1]) < 0) return report_engine_error(w);
  raw = read_whole_file_or_null(argv[5], &nr);
  snprintf(path, sizeof path, "%s.cal", argv[5]);
  cal = read_whole_file_or_null(path, &nc);
  snprintf(path, sizeof path, "%s.txt", argv[5]);
  meta = read_whole_file_or_null(path, &nm);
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
    fprintf(stderr, "ftdev: %s: cannot read\n", argv[5]);
    return 1;
  }
  return rc < 0 ? report_engine_error(w) : 0;
}

static int region(ftw* w, int argc, char** argv) {
  char path[1024];
  size_t nr, nc, nm, nfa = 0;
  void *raw, *cal, *meta, *faul;
  int rc;
  if(argc != 3) return EXIT_BAD_COMMAND_LINE;
  raw = read_whole_file_or_null(argv[2], &nr);
  snprintf(path, sizeof path, "%s.cal", argv[2]);
  cal = read_whole_file_or_null(path, &nc);
  snprintf(path, sizeof path, "%s.txt", argv[2]);
  meta = read_whole_file_or_null(path, &nm);
  snprintf(path, sizeof path, "%s.faul", argv[2]);
  faul = read_whole_file_or_null(path, &nfa);
  rc = raw && cal && meta
         ? ftw_region_sharpness(w, raw, nr, cal, nc, faul, nfa, meta, nm,
                                atoi(argv[0]), atoi(argv[1]))
         : -2;
  if(rc >= 0) printf("%.*s\n", (int)ftw_out_len(w), (const char*)ftw_out(w));
  free(raw);
  free(cal);
  free(meta);
  free(faul);
  if(rc == -2) {
    fprintf(stderr, "ftdev: %s: cannot read\n", argv[2]);
    return 1;
  }
  return rc < 0 ? report_engine_error(w) : 0;
}

static long meta_number_or_minus1(const char* meta, size_t n, const char* key) {
  size_t key_length = strlen(key);
  for(size_t at = 0; at + key_length + 1 < n; at++) {
    bool is_line_start = at == 0 || meta[at - 1] == '\n';
    if(is_line_start &&
       strncmp(meta + at, key, key_length) == 0 &&
       meta[at + key_length] == '=') {
      return strtol(meta + at + key_length + 1, NULL, 10);
    }
  }
  return -1;
}

static int print_exposure_advice(const ft_exposure_advice* a) {
  printf("floor_density=%.3f %.3f %.3f\n", a->floor_density[0],
         a->floor_density[1], a->floor_density[2]);
  printf("share_below_snr_%.0f=%.4f %.4f %.4f\n", FT_EXPOSURE_SNR_WANTED,
         a->share_below_wanted_snr[0], a->share_below_wanted_snr[1],
         a->share_below_wanted_snr[2]);
  printf("thinnest_transmittance=%.4f %.4f %.4f\n",
         a->thinnest_transmittance[0], a->thinnest_transmittance[1],
         a->thinnest_transmittance[2]);
  printf("clip_safe_exposure=%u\nexposure=%u\n", a->clip_safe_exposure_x100,
         a->exposure_x100);
  return 0;
}

static int exposure_advice(int argc, char** argv) {
  static ft_dmax_table table;
  char path[1024];
  size_t n_table = 0, n_raw = 0, n_cal = 0, n_meta = 0;
  ft_err e;
  int rc = EXIT_FAILED;
  if(argc != 3 && argc != 7) return EXIT_BAD_COMMAND_LINE;
  char* text = read_whole_file_or_null(argv[0], &n_table);
  uint16_t* raw = read_whole_file_or_null(argv[2], &n_raw);
  snprintf(path, sizeof path, "%s.cal", argv[2]);
  uint16_t* cal = read_whole_file_or_null(path, &n_cal);
  snprintf(path, sizeof path, "%s.txt", argv[2]);
  char* meta = read_whole_file_or_null(path, &n_meta);
  float* transmittance = NULL;
  long px = meta ? meta_number_or_minus1(meta, n_meta, "px") : -1;
  long first_pixel = meta ? meta_number_or_minus1(meta, n_meta, "x") : -1;
  long bin = meta ? meta_number_or_minus1(meta, n_meta, "bin") : -1;
  if(!text || !raw || !cal || !meta || px < 1 || first_pixel < 0 || bin < 1) {
    fprintf(stderr, "ftdev: %s: cannot read it, its .cal or its .txt\n",
            argv[2]);
    goto done;
  }
  if(ft_parse_dmax_table(&table, text, n_table, &e)) {
    fprintf(stderr, "ftdev: %s: %s\n", argv[0], e.message);
    goto done;
  }
  size_t line_bytes = (size_t)px * 3 * sizeof(uint16_t);
  ft_develop_options options;
  memset(&options, 0, sizeof options);
  options.window_first_pixel = (int32_t)first_pixel;
  options.bin = (int32_t)bin;
  uint32_t lines = 0;
  transmittance = ft_develop_transmittance_before_crop(
    raw, (uint32_t)(n_raw / line_bytes), (uint32_t)px, cal,
    (uint32_t)(n_cal / line_bytes), NULL, 0, &options, &lines, &e);
  if(!transmittance) {
    fprintf(stderr, "ftdev: %s: %s\n", argv[2], e.message);
    goto done;
  }
  ft_preview_frame frame = {transmittance, (uint32_t)px, lines, 0, 0,
                            (uint32_t)px,  lines};
  if(argc == 7) {
    frame.x = (uint32_t)strtoul(argv[3], NULL, 10);
    frame.y = (uint32_t)strtoul(argv[4], NULL, 10);
    frame.width = (uint32_t)strtoul(argv[5], NULL, 10);
    frame.height = (uint32_t)strtoul(argv[6], NULL, 10);
  }
  ft_exposure_advice advice;
  if(ft_advise_exposure(&frame, &table, &ft_lens_default, atof(argv[1]),
                        &advice, &e)) {
    fprintf(stderr, "ftdev: %s\n", e.message);
    goto done;
  }
  rc = print_exposure_advice(&advice);
done:
  free(text);
  free(raw);
  free(cal);
  free(meta);
  free(transmittance);
  return rc;
}

static void usage(void) {
  fprintf(stderr,
          "usage: ftdev --stream <base> [--chunk N] [--slide] [--sqrt1]"
          " [--print strip.print --strip-print N out.rgba]"
          " [--proxy out.dng]\n"
          "       ftdev --quick <base> --print strip.print [--chunk N]"
          " [--thumb N] [--proxy strip.dng] -o outdir window.raw...\n"
          "       ftdev --dng [--chunk N] [--frame N] [--print strip.print]"
          " -o outdir window.raw...\n"
          "       ftdev --dng [--chunk N] --frame 0 -o outdir window.raw\n"
          "       ftdev --render [--proxy strip.dng] --print strip.print"
          " --frame N [--job job.txt] [--thumb N] [--chunk N] -o outdir"
          " raw.dng\n"
          "       ftdev --sha256 [--chunk N] file\n"
          "       ftdev --resolutions [--lens focus.txt]"
          " [--dmax dmax.txt] ppi...\n"
          "       ftdev --dmax dmax.txt ppi\n"
          "       ftdev --exposure-advice dmax.txt optical_scale_ppi"
          " preview.raw [x y w h]\n"
          "       ftdev --dmax-measure scan.raw taken|- [dmax.txt]"
          "\n             (more scans: a call each, its stdout the next"
          " one's dmax.txt)\n"
          "       ftdev --tasks job strip lens|- map|- holder"
          " strip.focus|- px[:1]...\n"
          "       ftdev --keys job px frame...\n"
          "       ftdev --search ppi bin centre width reference typical"
          " lean item...\n"
          "       ftdev --after ppi bin window_offset window_score"
          " item...\n"
          "       ftdev --strip-focus strip.focus|- frame band bucket"
          " offset top\n"
          "       ftdev --focusmap map|- holder unknown"
          "|calib ppi bin|peak b o c m w t d\n"
          "       ftdev --edge map|- holder bucket along new window.raw\n"
          "       ftdev --region x0 nx window.raw\n"
          "       ftdev --edit job meta add x y w h|split f at|"
          "merge f|set snapshot|box f x y w h|redetect old\n"
          "       ftdev --version\n");
}

static void print_job_text_as_json_line(const char* text, size_t n) {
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

static int edit(ftw* w, int argc, char** argv) {
  size_t nj, nm, ns;
  char* job = read_whole_file_or_null(argv[0], &nj);
  char* meta = read_whole_file_or_null(argv[1], &nm);
  int i, rc = 0;
  if(!job || !meta || ftw_job_load(w, job, nj)) {
    fprintf(stderr, "ftdev: %s: %s\n", job ? argv[1] : argv[0],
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
      char* snapshot = read_whole_file_or_null(argv[++i], &ns);
      if(snapshot) {
        rc = ftw_frames_set(w, snapshot, ns);
      } else {
        fprintf(stderr, "ftdev: %s: cannot read\n", argv[i]);
        rc = EXIT_BAD_COMMAND_LINE;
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
      char* old_job_text = read_whole_file_or_null(argv[++i], &ns);
      if(old_job_text) {
        rc = ftw_frames_redetect(w, old_job_text, ns, meta, nm);
      } else {
        fprintf(stderr, "ftdev: %s: cannot read\n", argv[i]);
        rc = EXIT_BAD_COMMAND_LINE;
      }
      free(old_job_text);
    } else {
      fprintf(stderr, "ftdev: --edit: bad op %s\n", op);
      rc = EXIT_BAD_COMMAND_LINE;
    }
    if(rc < 0) {
      fprintf(stderr, "ftdev: %s\n", ftw_error(w));
      rc = EXIT_FAILED;
    }
    if(rc == 0 && is_text) {
      print_job_text_as_json_line((const char*)ftw_out(w), ftw_out_len(w));
    } else if(rc == 0) {
      printf("%.*s\n", (int)ftw_out_len(w), (const char*)ftw_out(w));
    }
  }
  free(meta);
  return rc ? 1 : 0;
}

int main(int argc, char** argv) {
  const char *print = NULL, *outdir = NULL;
  const char *strm = NULL, *quick = NULL;
  const char *strip_out = NULL, *proxy = NULL, *job = NULL;
  int chunk = 0, slide = 0, thumb = 0;
  int dng = 0, dng_frame_only = -1, is_render = 0, is_sha256 = 0;
  int is_sqrt1 = 0, strip_px = 0;
  const char* wins[64];
  int nw = 0, i, rc = 1;
  ftw* w;

  if(argc >= 2 && strcmp(argv[1], "--version") == 0) {
    printf("ftdev %s\n", FT_VERSION);
    return 0;
  }
  w = ftw_new();
  if(!w) return 1;
  if(argc == 4 && strcmp(argv[1], "--dmax") == 0) {
    static ft_dmax_table table;
    const ft_optics_limits lim = {FT_CURVE_TRUSTED_MIN_SCALE_PPI,
                                  FT_SCALE_MAX_PPI, &ft_lens_default, &table};
    double d;
    size_t n;
    char* t = read_whole_file_or_null(argv[2], &n);
    ft_err e;
    ftw_free(w);
    if(!t || ft_parse_dmax_table(&table, t, n, &e)) {
      fprintf(stderr, "ftdev: %s: %s\n", argv[2],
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
    if(argc == 5 && pass_text_file_to(w, argv[4], ftw_dmax_load)) {
      ftw_free(w);
      return 1;
    }
    snprintf(path, sizeof path, "%s.cal", argv[2]);
    cal = read_whole_file_or_null(path, &ncal);
    snprintf(path, sizeof path, "%s.txt", argv[2]);
    meta = read_whole_file_or_null(path, &nmeta);
    rc = !cal || !meta ? 1
         : ftw_dmax_measure(w, cal, ncal, meta, nmeta, argv[3],
                            strlen(argv[3])) < 0
           ? report_engine_error(w)
           : 0;
    if(!cal || !meta) fprintf(stderr, "ftdev: %s: no .cal or .txt\n", argv[2]);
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
                  strcmp(argv[1], "--exposure-advice") == 0 ||
                  strcmp(argv[1], "--region") == 0)) {
    rc = strcmp(argv[1], "--tasks") == 0      ? tasks(w, argc - 2, argv + 2)
         : strcmp(argv[1], "--keys") == 0     ? keys(w, argc - 2, argv + 2)
         : strcmp(argv[1], "--focusmap") == 0 ? focusmap(w, argc - 2, argv + 2)
         : strcmp(argv[1], "--edge") == 0     ? edge(w, argc - 2, argv + 2)
         : strcmp(argv[1], "--region") == 0   ? region(w, argc - 2, argv + 2)
         : strcmp(argv[1], "--exposure-advice") == 0
           ? exposure_advice(argc - 2, argv + 2)
         : strcmp(argv[1], "--search") == 0 ? search(w, argc - 2, argv + 2)
         : strcmp(argv[1], "--after") == 0 ? after(w, argc - 2, argv + 2)
                                           : strip_focus(w, argc - 2, argv + 2);
    if(rc == EXIT_BAD_COMMAND_LINE) usage();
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
        if(pass_text_file_to(w, argv[++i], call)) {
          ftw_free(w);
          return 1;
        }
        continue;
      }
      ppi[n++] = atof(argv[i]);
    }
    if(ftw_resolutions(w, ppi, n) < 0) {
      fprintf(stderr, "ftdev: %s\n", ftw_error(w));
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
    else if(strcmp(argv[i], "--stream") == 0 && i + 1 < argc)
      strm = argv[++i];
    else if(strcmp(argv[i], "--quick") == 0 && i + 1 < argc)
      quick = argv[++i];
    else if(strcmp(argv[i], "--chunk") == 0 && i + 1 < argc)
      chunk = atoi(argv[++i]);
    else if(strcmp(argv[i], "--slide") == 0)
      slide = 1;
    else if(strcmp(argv[i], "-o") == 0 && i + 1 < argc)
      outdir = argv[++i];
    else if(strcmp(argv[i], "--strip-print") == 0 && i + 2 < argc) {
      strip_px = atoi(argv[++i]);
      strip_out = argv[++i];
    } else if(strcmp(argv[i], "--sqrt1") == 0) {
      is_sqrt1 = 1;
    } else if(strcmp(argv[i], "--dng") == 0)
      dng = 1;
    else if(strcmp(argv[i], "--render") == 0)
      is_render = 1;
    else if(strcmp(argv[i], "--sha256") == 0)
      is_sha256 = 1;
    else if(strcmp(argv[i], "--job") == 0 && i + 1 < argc)
      job = argv[++i];
    else if(strcmp(argv[i], "--frame") == 0 && i + 1 < argc)
      dng_frame_only = atoi(argv[++i]);
    else if(strcmp(argv[i], "--proxy") == 0 && i + 1 < argc)
      proxy = argv[++i];
    else if(strcmp(argv[i], "--thumb") == 0 && i + 1 < argc)
      thumb = atoi(argv[++i]);
    else if(argv[i][0] != '-' && nw < 64)
      wins[nw++] = argv[i];
    else {
      usage();
      return EXIT_BAD_COMMAND_LINE;
    }
  }
  if(strm) {
    stream_options o;
    o.lines_per_call_or_0_for_random = chunk < 0 ? 0 : chunk;
    o.is_slide = slide;
    o.round_trip_sqrt1_first = is_sqrt1;
    o.strip_print_path_or_null = print;
    o.strip_print_px_along = strip_px;
    o.strip_rgba_path_or_null = strip_out;
    o.proxy_dng_path_or_null = proxy;
    rc = stream(w, strm, &o);
    goto out;
  }
  if(is_sha256) {
    if(nw != 1) {
      usage();
      return EXIT_BAD_COMMAND_LINE;
    }
    rc = sha256(w, wins[0], chunk < 0 ? 0 : chunk);
    goto out;
  }
  if(is_render) {
    render_options o;
    if(!outdir || nw != 1 || !print || dng_frame_only < 1) {
      usage();
      return EXIT_BAD_COMMAND_LINE;
    }
    o.strip_print_path = print;
    o.proxy_dng_path_or_null = proxy;
    o.job_path_or_null = job;
    o.frame = dng_frame_only;
    o.rows_per_call_or_0_for_random = chunk < 0 ? 0 : chunk;
    o.thumb_long_side_px_or_0 = thumb;
    rc = render(w, wins[0], &o, outdir);
    goto out;
  }
  if(dng) {
    bool is_whole_window_of_several = dng_frame_only == 0 && nw > 1;
    if(!outdir || nw == 0 || is_whole_window_of_several) {
      usage();
      return EXIT_BAD_COMMAND_LINE;
    }
    if(print && pass_text_file_to(w, print, ftw_print_load)) goto out;
    rc = 0;
    for(i = 0; rc == 0 && i < nw; i++)
      rc =
        dng_window(w, wins[i], chunk < 0 ? 0 : chunk, dng_frame_only, outdir);
    goto out;
  }
  if(!quick || !print || !outdir || nw == 0) {
    usage();
    return EXIT_BAD_COMMAND_LINE;
  }
  if(pass_text_file_to(w, print, ftw_print_load)) goto out;
  {
    quick_options o;
    o.lines_per_call_or_0_for_random = chunk < 0 ? 0 : chunk;
    o.thumb_long_side_px_or_0 = thumb;
    o.proxy_dng_path_or_null = proxy;
    rc = quick_scan(w, quick, &o, outdir, nw, wins);
  }
out:
  ftw_free(w);
  return rc;
}
