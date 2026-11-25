/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * ftio_fake.c — a scripted stand-in for io_scsi_posix.c and
 * io_host_posix.c (io_scsi.h and io_host.h in one file), so ft's
 * commands run without a scanner (tests/test_ft_posix.py). Builds
 * ft_fake.
 *
 *   FTIO_FAKE_DEVS  comma-separated personas of /dev/fake0, 1, ...:
 *                   none (absent), foreign (another vendor), dead (no
 *                   INQUIRY answer), loader ("SCSI Loader"), micro (the
 *                   microcode, "FlexTight II M333"), micro-empty (the
 *                   microcode, its polls come back empty), micro-scan
 *                   (the microcode, scanning: see below); for the
 *                   microcode upload: loader-up (the loader, then the
 *                   microcode once the upload's run trailer arrived),
 *                   loader-gone (the loader, then no answer at all) and
 *                   micro-late (no INQUIRY answer, then the microcode)
 *   FTIO_FAKE_LOG   every command, one line: "<dev> <dir> <len> <cdb hex>
 *                   [<data hex>]" (data for host -> device only)
 *   FTIO_FAKE_IMAGE micro-scan only, unset or empty = off: a file of image
 *                   lines (libft/test/strip_raw). Each scan (SetWindow)
 *                   then reads its first flood as dark lines (300), its
 *                   second as white (5000), and its image lines from the
 *                   file: line k is the read's length of bytes from k x
 *                   that length on, the file wrapping round. A
 *                   SetWindow whose drum position (@64) is below
 *                   FlexColor's 24500 starts on the holder's loading
 *                   end, as the scanner does (2026-11-18): 658 lines
 *                   per 12000 steps of the closed holder come first,
 *                   with its barcode on lines 38..121 of them (centred
 *                   at 313/666 of the line, cells of 0.786 mm at 525
 *                   ppi), then the file from its line 0.
 *   FTIO_FAKE_HOLDER_CODE  micro-scan with FTIO_FAKE_IMAGE: the code on
 *                   the holder, hex (unset: 770C, the 24x36x6), or none
 *                   (no barcode)
 *
 * Answers: INQUIRY by persona, ScannerReady 00 00 (idle), READ BUFFER
 * bytes i & 0xff, SetWindow accepted unchanged. The flood queue fails to
 * open, except for micro-scan: there the flood's reads alternate, as on
 * Linux, an empty read (an underrun bringing the 10 bytes ff ff ff ff ff
 * ff 00 00 00 00) and a full line (bytes 0x01, line k's first byte k &
 * 0x7f), and one ScannerReady after every SetWindow and every flood says
 * 08 00 (busy) so the settle and carriage waits go on. Time is virtual:
 * io_sleep_ms moves io_now_ms on.
 */
#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "io_host.h"
#include "io_scsi.h"

io_scanner_handle g_io_scanner = -1;
static const char* g_device;
static uint32_t g_now; /* virtual ms: io_sleep_ms moves it */
static int g_busy;     /* micro-scan: next poll is busy */
static long g_lines;   /* micro-scan: full lines so far */
static int g_uploaded; /* the upload's run trailer has arrived */
/* FTIO_FAKE_IMAGE: the file's bytes (NULL: off) and length */
static uint8_t* g_image;
static long g_image_size;
static int g_image_loaded; /* the file has been looked for */
static int g_floods;       /* floods since the last SetWindow */
static long g_image_lines; /* image lines since the last SetWindow */
/* the holder's lines before FlexColor's line 0 the last SetWindow asked
 * for (its drum position below 24500) */
static long g_lead_lines;
/* micro-scan's state (INQUIRY byte 0x35): idle (8) until a scan's
 * descriptor, scanning (36) from it, idle again from its end descriptor.
 * A scan with no calibration (@52 <= 10) homes and seeks its drum first
 * (FAKE_SEEK_MS, virtual): until then it reports the seek (32) and its
 * image floods get the ring's stale lines (STALE_BYTE); then it keeps
 * the firmware's lead lines (2 x 12 / bin, LEAD_BYTE) before its image
 * (notes/firmware/2026-10-19-firmware-walkthrough.md S32, S36) */
#define FAKE_STATE_IDLE 8
#define FAKE_STATE_SEEK 32
#define FAKE_STATE_SCANNING 36
#define FAKE_SEEK_MS 1500
#define STALE_BYTE 0xee
#define LEAD_BYTE 0xdd
static int g_state = FAKE_STATE_IDLE;
static int g_is_seeking; /* the last scan has no calibration */
static uint32_t g_window_ms;
static long g_kept_lead; /* its lead lines still to send */

/* micro-scan's state now */
static int scan_state(void) {
  if(g_state == FAKE_STATE_SCANNING &&
     g_is_seeking &&
     g_now - g_window_ms < FAKE_SEEK_MS)
    return FAKE_STATE_SEEK;
  return g_state;
}

/* the scanner's holder (2026-11-18): FlexColor's drum position, the
 * lead per drum steps, where the barcode lies in a 658-line lead and
 * across the line, its cell at 525 ppi (0.786 mm) */
#define STOCK_DRUM_STEPS 24500L
#define LEAD_LINES 658L
#define LEAD_DRUM_STEPS 12000L
#define CODE_FIRST_LINE 38L
#define CODE_END_LINE 122L
#define CODE_CENTRE_PER_666 313.0
#define CODE_CELL_PIXELS 16.25
#define CODE_CELLS 33

static const char* persona(int i) {
  static char buf[32];
  const char* s = getenv("FTIO_FAKE_DEVS");
  int k = 0;
  size_t n;
  if(!s) s = "micro";
  while(k < i && s) {
    s = strchr(s, ',');
    if(s) s++;
    k++;
  }
  if(!s) return NULL;
  n = strcspn(s, ",");
  if(n >= sizeof buf) n = sizeof buf - 1;
  memcpy(buf, s, n);
  buf[n] = 0;
  return buf;
}

/* What persona p answers as now: the upload personas change once the
 * run trailer has arrived. */
static const char* acting(const char* p) {
  if(!p) return NULL;
  if(strcmp(p, "loader-up") == 0) return g_uploaded ? "micro" : "loader";
  if(strcmp(p, "loader-gone") == 0) return g_uploaded ? "gone" : "loader";
  if(strcmp(p, "micro-late") == 0) return g_uploaded ? "micro" : "dead";
  return p;
}

int32_t io_scsi_init(io_text_function* say, void* context) {
  (void)say;
  (void)context;
  return 0;
}

void io_host_init(void) {}

void io_set_device_path(const char* path) { g_device = path; }

int32_t io_candidate_path(int32_t i, char* path, size_t cap) {
  if(g_device) {
    if(i > 0 || strlen(g_device) >= cap) return 0;
    strcpy(path, g_device);
    return 1;
  }
  if(!persona(i) || cap < 16) return 0;
  sprintf(path, "/dev/fake%d", (int)i);
  return 1;
}

static io_scanner_handle open_path(const char* path) {
  int i;
  const char* p;
  if(sscanf(path, "/dev/fake%d", &i) != 1 ||
     !(p = persona(i)) ||
     strcmp(p, "none") == 0)
    return -1;
  return i;
}

void io_close_scanner(io_scanner_handle device) { (void)device; }

/* one with --device, else one per persona */
uint32_t io_candidate_count(void) {
  uint32_t n = 0;
  if(g_device) return 1;
  while(persona((int)n)) n++;
  return n;
}

io_scanner_handle io_open_candidate(uint32_t index, io_text_function* say,
                                    void* context) {
  char path[IO_PATH_MAX + 1];
  (void)say;
  (void)context;
  if(io_candidate_path((int32_t)index, path, sizeof path) == 0) return -1;
  return open_path(path);
}

static void log_cmd(io_scanner_handle device, const uint8_t* cdb, int cdb_len,
                    uint8_t dir, const uint8_t* data, uint32_t len) {
  const char* path = getenv("FTIO_FAKE_LOG");
  FILE* f;
  uint32_t i;
  if(!path || !(f = fopen(path, "a"))) return;
  fprintf(f, "%d %02x %lu ", device, dir, (unsigned long)len);
  for(i = 0; i < (uint32_t)cdb_len; i++) fprintf(f, "%02x", cdb[i]);
  if(dir == IO_TO_DEVICE) {
    fputc(' ', f);
    for(i = 0; i < len; i++) fprintf(f, "%02x", data[i]);
  }
  fputc('\n', f);
  fclose(f);
}

int32_t io_send_command_to(io_scanner_handle device, const uint8_t* cdb,
                           int32_t cdb_len, uint8_t dir, uint8_t* data,
                           uint32_t data_len, uint32_t timeout_ms) {
  static const uint8_t head[8] = {0x06, 0x00, 0x02, 0x02, 0x1f, 0, 0, 0};
  const char* p = acting(persona(device));
  uint32_t i;
  (void)timeout_ms;
  log_cmd(device, cdb, cdb_len, dir, data, data_len);
  if(!p) return -1;
  if(strcmp(p, "gone") == 0) return -3;
  /* the upload's run trailer: WRITE BUFFER of the 10-byte header alone */
  if(cdb[0] == 0x3b &&
     dir == IO_TO_DEVICE &&
     data_len == 10 &&
     strcmp(p, "loader") == 0)
    g_uploaded = 1;
  if(cdb[0] == 0x12) {
    const char* id;
    if(strcmp(p, "dead") == 0) return -3;
    id = strcmp(p, "loader") == 0      ? "Imacon  SCSI Loader     L302"
         : strncmp(p, "micro", 5) == 0 ? "Imacon  FlexTight II    M333"
                                       : "ACME    Flatbed 9000    1.00";
    memset(data, 0, data_len);
    memcpy(data, head, 8);
    memcpy(data + 8, id, 28);
    /* micro-scan answers its state at byte 0x35 (sc_live.h) */
    if(strcmp(p, "micro-scan") == 0 && data_len > 0x35) {
      data[0x35] = (uint8_t)scan_state();
      return data_len < 96 ? (int)data_len : 96;
    }
    return 36;
  }
  if(dir == IO_FROM_DEVICE) {
    if(cdb[0] == 0xdf) {
      memset(data, 0, data_len);
      if(g_busy && data_len >= 1) {
        data[0] = 0x08;
        g_busy = 0;
      }
      return strcmp(p, "micro-empty") == 0 ? 0 : (int)data_len;
    }
    for(i = 0; i < data_len; i++) data[i] = (uint8_t)i;
    return (int)data_len;
  }
  if(cdb[0] == 0x24 && strcmp(p, "micro-scan") == 0) {
    g_busy = 1;
    /* a new scan: calibration floods first, the image from line 0; a
     * calibration total (@52, big-endian) of 10 or less: none, the
     * first flood is the image (the firmware's, notes/firmware/
     * 2026-10-19-firmware-walkthrough.md section 3) */
    g_floods = 0;
    g_image_lines = 0;
    g_lead_lines = 0;
    g_is_seeking = 0;
    g_kept_lead = 0;
    g_window_ms = g_now;
    /* an end descriptor: no pixels (@22) */
    g_state = data_len >= 26 && (data[22] | data[23] | data[24] | data[25]) == 0
                ? FAKE_STATE_IDLE
                : FAKE_STATE_SCANNING;
    if(g_state == FAKE_STATE_SCANNING &&
       data_len >= 54 &&
       (((unsigned)data[52] << 8) | data[53]) <= 10) {
      g_floods = 2;
      g_is_seeking = 1;
      g_kept_lead = data[51] == 0 ? 0 : 2 * (12 / data[51]);
    }
    if(data_len >= 68) {
      /* the drum position, big-endian at @64 */
      long drum = ((long)data[64] << 24) |
                  ((long)data[65] << 16) |
                  ((long)data[66] << 8) |
                  (long)data[67];
      if(drum < STOCK_DRUM_STEPS)
        g_lead_lines = (STOCK_DRUM_STEPS - drum) * LEAD_LINES / LEAD_DRUM_STEPS;
    }
  }
  return (int)data_len;
}

int32_t io_send_command(const uint8_t* cdb, int32_t cdb_len, uint8_t dir,
                        uint8_t* data, uint32_t data_len, uint32_t timeout_ms) {
  return io_send_command_to(g_io_scanner, cdb, cdb_len, dir, data, data_len,
                            timeout_ms);
}

const char* io_error_text(int32_t code) {
  static char buf[32];
  if(code == IO_SHORT_REPLY) return "short reply (underrun)";
  sprintf(buf, "fake code %d", (int)code);
  return buf;
}

/* FTIO_FAKE_IMAGE: a scan's floods, in the order they come after its
 * SetWindow */
typedef enum flood_kind {
  /* the first calibration flood: dark lines */
  FLOOD_DARK,
  /* the second calibration flood: white (open beam) lines */
  FLOOD_WHITE,
  /* every flood after: image lines from the file */
  FLOOD_IMAGE
} flood_kind;

/* What the n-th flood since the SetWindow holds. */
static flood_kind classify_flood(int n) {
  if(n == 0) return FLOOD_DARK;
  if(n == 1) return FLOOD_WHITE;
  return FLOOD_IMAGE;
}

/* the counts the calibration lines read (as libft/test/synth.c) */
#define DARK_COUNTS 300
#define WHITE_COUNTS 5000

struct io_read_queue {
  uint8_t* buf;
  uint16_t blklen;
  long seq;
  /* FTIO_FAKE_IMAGE: what this flood's full lines hold */
  flood_kind kind;
};

/* FTIO_FAKE_IMAGE, read once: NULL when unset, empty or unreadable */
static uint8_t* load_image_file(void) {
  const char* path = getenv("FTIO_FAKE_IMAGE");
  FILE* f;
  long n;
  if(g_image_loaded) return g_image;
  g_image_loaded = 1;
  if(!path || !*path || !(f = fopen(path, "rb"))) return NULL;
  if(fseek(f, 0, SEEK_END) == 0 &&
     (n = ftell(f)) > 0 &&
     fseek(f, 0, SEEK_SET) == 0 &&
     (g_image = malloc((size_t)n)) != NULL) {
    if(fread(g_image, 1, (size_t)n, f) == (size_t)n) {
      g_image_size = n;
    } else {
      free(g_image);
      g_image = NULL;
    }
  }
  fclose(f);
  return g_image;
}

/* Every 16-bit count of buf set to counts, little-endian: the low 8 bits
 * first. */
static void fill_counts(uint8_t* buf, uint16_t len, unsigned counts) {
  uint16_t i;
  for(i = 0; i + 1 < len; i += 2) {
    buf[i] = (uint8_t)(counts & 0xff);
    buf[i + 1] = (uint8_t)(counts >> 8);
  }
}

/* FTIO_FAKE_HOLDER_CODE: the holder's code, or -1 for none */
static long holder_code(void) {
  const char* text = getenv("FTIO_FAKE_HOLDER_CODE");
  if(!text || !*text) return 0x770C;
  if(strcmp(text, "none") == 0) return -1;
  return strtol(text, NULL, 16);
}

/* whether cell (0..32) of code is an open slot: start and stop are,
 * odd cells are not, cell 2..30 is bit 14..0 */
static int is_open_cell(long code, long cell) {
  if(cell == 0 || cell == CODE_CELLS - 1) return 1;
  if(cell % 2 == 1) return 0;
  return (int)((code >> (15 - cell / 2)) & 1);
}

/* lead line k: the closed holder (dark counts), with the barcode's open
 * slots (white counts) on its lines */
static void draw_lead_line(uint8_t* buf, uint16_t len, long k) {
  long code = holder_code();
  long pixels = len / 6, pixel;
  double origin =
    pixels * CODE_CENTRE_PER_666 / 666.0 - CODE_CELL_PIXELS * CODE_CELLS / 2;
  fill_counts(buf, len, DARK_COUNTS);
  if(code < 0 || k < CODE_FIRST_LINE || k >= CODE_END_LINE) return;
  for(pixel = 0; pixel < pixels; pixel++) {
    double at = (pixel + 0.5 - origin) / CODE_CELL_PIXELS;
    if(at >= 0 && at < CODE_CELLS && is_open_cell(code, (long)at))
      fill_counts(buf + pixel * 6, 6, WHITE_COUNTS);
  }
}

/* The next image line: the holder's lead first, then len bytes from the
 * file at line x len, wrapping round at its end. */
static void copy_image_line(uint8_t* buf, uint16_t len) {
  uint16_t i;
  long k = g_image_lines++;
  if(k < g_lead_lines) {
    draw_lead_line(buf, len, k);
    return;
  }
  long at = (long)(((k - g_lead_lines) * (long)len) % g_image_size);
  for(i = 0; i < len; i++) {
    buf[i] = g_image[at++];
    if(at == g_image_size) at = 0;
  }
}

/* One full line of FTIO_FAKE_IMAGE's scan into buf. */
static void image_line(flood_kind kind, uint8_t* buf, uint16_t len) {
  switch(kind) {
    case FLOOD_DARK:
      fill_counts(buf, len, DARK_COUNTS);
      break;
    case FLOOD_WHITE:
      fill_counts(buf, len, WHITE_COUNTS);
      break;
    case FLOOD_IMAGE:
      copy_image_line(buf, len);
      break;
  }
}

/* An image flood's line from the ring before its image (STALE_BYTE,
 * LEAD_BYTE: micro-scan's state above) into buf; 0 when the image's own
 * lines come now. */
static int ring_line(uint8_t* buf, uint16_t len) {
  if(g_is_seeking == 0) return 0;
  if(g_now - g_window_ms < FAKE_SEEK_MS) {
    memset(buf, STALE_BYTE, len);
    return 1;
  }
  if(g_kept_lead == 0) return 0;
  g_kept_lead--;
  memset(buf, LEAD_BYTE, len);
  return 1;
}

io_read_queue* io_read_queue_open(int32_t depth, const uint8_t cdb[10],
                                  uint16_t blklen, uint32_t timeout_ms,
                                  io_text_function* say, void* context) {
  const char* p = persona(g_io_scanner);
  io_read_queue* q;
  (void)depth;
  (void)timeout_ms;
  (void)say;
  (void)context;
  log_cmd(g_io_scanner, cdb, 10, IO_FROM_DEVICE, NULL, blklen);
  if(!p || strcmp(p, "micro-scan") != 0 || !(q = calloc(1, sizeof *q)))
    return NULL;
  q->blklen = blklen;
  q->kind = classify_flood(g_floods++);
  if(!(q->buf = malloc(blklen))) {
    free(q);
    return NULL;
  }
  return q;
}

uint8_t* io_read_queue_buffer(io_read_queue* q, int32_t slot) {
  (void)slot;
  return q->buf; /* one buffer: reaped before the next reap */
}

int32_t io_read_queue_issue(io_read_queue* q, int32_t slot, long seq) {
  (void)q;
  (void)slot;
  (void)seq;
  return 0;
}

io_read_result io_read_queue_wait(io_read_queue* q, int32_t slot, long seq,
                                  uint32_t timeout_ms, uint32_t* got) {
  static const uint8_t empty[10] = {0xff, 0xff, 0xff, 0xff, 0xff,
                                    0xff, 0,    0,    0,    0};
  (void)slot;
  (void)timeout_ms;
  if(seq % 2 == 0) {
    memcpy(q->buf, empty, sizeof empty);
    *got = sizeof empty;
    return IO_READ_SHORT;
  }
  if(q->kind == FLOOD_IMAGE && ring_line(q->buf, q->blklen)) {
    *got = q->blklen;
    return IO_READ_FULL;
  }
  if(load_image_file()) {
    image_line(q->kind, q->buf, q->blklen);
    *got = q->blklen;
    return IO_READ_FULL;
  }
  memset(q->buf, 0x01, q->blklen);
  q->buf[0] = (uint8_t)(g_lines++ & 0x7f);
  *got = q->blklen;
  return IO_READ_FULL;
}

void io_read_queue_close(io_read_queue* q, int32_t cancel) {
  (void)cancel;
  if(!q) return;
  g_busy = 1; /* the carriage moves after a batch */
  free(q->buf);
  free(q);
}

int32_t io_bus_reset(io_text_function* say, void* context) {
  if(say != NULL) say(context, "fake: no bus reset\n");
  return -1;
}

int32_t io_catch_ctrl_c(volatile int* flag) {
  (void)flag;
  return 0;
}

uint32_t io_now_ms(void) { return g_now; }

void io_sleep_ms(uint32_t ms) { g_now += ms; }

void io_own_exe_path(char exe[IO_PATH_MAX + 1]) { exe[0] = 0; }

int32_t io_replace_file(const char* tmp, const char* path) {
  return rename(tmp, path) ? -1 : 0;
}

int32_t io_disk_free_bytes(const char* dir, double* bytes) {
  (void)dir;
  *bytes = 1e12;
  return 0;
}

const char* io_os_error_text(void) { return "fake"; }
