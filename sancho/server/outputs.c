/* SPDX-License-Identifier: GPL-2.0-or-later */
/* outputs.h. A preview, share or focus scan writes no file: its records
 * go into the data ring (sc_data.h, the wire), one scan at a time, so
 * the state is static and the executor's alone. */
/* fdopen (the local DNG's O_EXCL open); the fake's row delay:
 * nanosleep (ftio's fake io_sleep_ms is virtual) */
#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
#include "outputs.h"

#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#ifdef _WIN32
#include <direct.h>
#include <io.h>
#else
#include <unistd.h>
#endif

#include "ft_companding.h"
#include "ft_endian.h"
#include "ft_preview.h"
#include "ft_progress.h"
#include "http.h"
#include "net.h"
#include "sc_archive.h"
#include "sc_window.h"
#include "strip_holder.h"
#include "target.h"
#include "task.h"

/* the descriptor's fields the HEADER shows (ft/run_scan.c F_X ..
 * F_LAMP) */
#define DESCRIPTOR_X 14
#define DESCRIPTOR_Y 18
#define DESCRIPTOR_BIN 51
#define DESCRIPTOR_LAMP 76
/* an archive task's one file */
#define SUFFIX_DNG ".dng"
/* a message's line at its longest (longer: cut) */
#define MESSAGE_LINE_MAX TASK_LINE_MAX
/* an upload's stall that counts as a failure (sc_upload_config) */
#define UPLOAD_IO_TIMEOUT_MS 10000
/* a segment's bytes, generated then written (the local writer) */
#define CHUNK_BYTES 65536
/* DateTime's text, "YYYY:MM:DD HH:MM:SS", NUL included */
#define DATE_TIME_MAX 20
/* a HEADER's or END's text at its longest, NUL included */
#define RECORD_TEXT_MAX 512
/* the records before a scan's first IMAGE: HEADER, FAUL, the CAL lines */
#define RECORDS_BEFORE_IMAGE (2 + SC_RUN_CALIBRATION_LINES)
/* a preview IMAGE line as it goes out at its longest: one byte a sample
 * (sqrt1), the standard preview's px x RGB */
#define COMPANDED_LINE_MAX (FT_PREVIEW_PIXEL_COUNT * 3)
/* the HEADER's encoding= of 16-bit lines, sent as the scanner gave them */
#define ENCODING_LINEAR "linear"

static outputs_config g_config;

/* the task scanning now (open to close); 0: none. Written by the
 * executor alone; read by the message function, which runs on the
 * executor, in main before the executor starts, or on the stop thread
 * after it was joined */
static uint32_t g_current_id;

/* every preview, share and focus scan's records, for the page */
static sc_data g_data;

/* The scan streaming now (the sinks' context). */
typedef struct scan_stream {
  /* its task and crop (0: the window, k: focus crop k) */
  uint32_t id, crop;
  /* "preview" or "crop" (ft's preset names) */
  const char* preset;
  /* its FAUL record went (pushed by the sink, or empty at the
   * calibration's start when the table's read failed) */
  bool has_faulty;
  /* a push failed (aborted, or the ring dropped): the scan stops */
  bool is_broken;
  /* the first IMAGE record's index (the HEADER's image_base) */
  int64_t image_base;
  /* its IMAGE lines go out as sqrt1 codes, one byte a sample (the
   * preview task's: notes/specs/2026-11-17-preview-8bit-design.md) */
  bool is_companded;
  /* the companded scan's dark offsets being found from its CAL lines
   * (ft_companding.h): both ends derive them from the same lines */
  ft_companding_dark dark;
  /* the dark offsets the IMAGE lines are encoded with (R, G, B), set at
   * the first IMAGE line */
  uint16_t dark_offsets[FT_COMPANDING_CHANNELS];
  /* dark_offsets are set (the first IMAGE line came) */
  bool has_offsets;
} scan_stream;

static scan_stream g_stream;
/* the preview line being sent, encoded (the executor's alone) */
static uint8_t g_companded_line[COMPANDED_LINE_MAX];

/* An archive task's file line: the target's path, or the local DNG */
static char g_file[OUTPUTS_PATH_MAX];
/* the archive scan's writer created its file */
static bool g_wrote_dng;

/* What the archive task scanning or waiting now wrote, kept from its
 * open to the next task's: discard removes it and nothing else. The
 * executor's (open, close); discard reads it on the executor, or on
 * the stop thread after the executor was joined. */
static struct {
  /* the task; 0: none */
  uint32_t id;
  /* its local DNG as written (a taken name: _2, ...); "": none */
  char dng[OUTPUTS_PATH_MAX];
} g_task_files;

/* An archive scan's core (dark, gain, the work line) at the widest
 * line; uint32_t for the 4-byte alignment sc_flatfield_init needs */
static uint32_t g_archive_core[SC_FLATFIELD_CORE_BYTES_MAX / 4];
/* Debian's side of the ring seam (spec gap 2): one static buffer for
 * every bin, the widest bin-1 ring. The RP2350's SRAM/PSRAM split does
 * not apply here */
static uint32_t g_archive_ring[SC_FLATFIELD_RING_BYTES_MAX / 4];
static bool g_is_ring_taken;
/* the archive being scanned (one scan at a time: the executor's) */
static sc_archive g_archive;
/* the task g_archive belongs to; 0: none */
static uint32_t g_archive_id;
/* the last task g_archive was set up for, kept after close (the
 * verdict's); 0: none */
static uint32_t g_last_archive_id;
static uint8_t g_chunk[CHUNK_BYTES];

/* The local writer: <archive>/<dir>/<name>.dng, or its first free
 * <name>_2.dng, _3, ... (never an existing file). */
typedef struct local_writer {
  /* <archive>/<dir>/<name>.dng */
  char wanted[OUTPUTS_PATH_MAX];
  /* the file written */
  char path[OUTPUTS_PATH_MAX];
  FILE* file;
} local_writer;

static local_writer g_local;

/* The upload writer: sc_upload to the target, <dir or strip>/<name>.dng
 * below its url. The target is copied at the open (a PUT of the
 * settings is refused during a job). */
static sc_upload g_upload;
static sc_target g_target_copy;
static sc_net_ops g_net_ops;
static sc_upload_config g_upload_config;
static char g_upload_path[OUTPUTS_PATH_MAX];
/* the archive task's writer is g_upload's */
static bool g_is_upload;
/* the archive's done note: "saved as <dir>/<name>_2.dng" when its name
 * was taken, else "" (give_verdict's) */
static char g_note[SC_REASON_MAX];

void outputs_init(const outputs_config* config) {
  g_config = *config;
  sc_data_init(&g_data);
}

sc_data* outputs_data(void) { return &g_data; }

static void* take_ring(void* context, size_t bytes, uint32_t bin) {
  (void)context;
  (void)bin;
  if(g_is_ring_taken || bytes > sizeof g_archive_ring) return NULL;
  g_is_ring_taken = true;
  return g_archive_ring;
}

static void give_ring(void* context, void* memory) {
  (void)context;
  (void)memory;
  g_is_ring_taken = false;
}

static const sc_ring_allocator RINGS = {NULL, take_ring, give_ring};

static int32_t make_folder(const char* path) {
#ifdef _WIN32
  int answer = _mkdir(path);
#else
  int answer = mkdir(path, 0777);
#endif
  if(answer != 0 && errno != EEXIST) return -1;
  return 0;
}

/* The folder of task's files into path; nothing made. 0, or -1 (too
 * long, or no archive folder). */
static int32_t folder_path(const sc_task* task, char path[OUTPUTS_PATH_MAX]) {
  int written;
  if(task->kind != SC_TASK_ARCHIVE) {
    written =
      snprintf(path, OUTPUTS_PATH_MAX, "%s/%s", g_config.strips, task->strip);
    /* safe: written is not negative (checked first) */
    return written < 0 || (size_t)written >= OUTPUTS_PATH_MAX ? -1 : 0;
  }
  if(g_config.archive == NULL) return -1;
  /* <archive>/<dir>, or <archive>/<strip> without a dir */
  const char* below = task->dir[0] != 0 ? task->dir : task->strip;
  written = snprintf(path, OUTPUTS_PATH_MAX, "%s/%s", g_config.archive, below);
  /* safe: as above */
  if(written < 0 || (size_t)written >= OUTPUTS_PATH_MAX) return -1;
  return 0;
}

int32_t outputs_task_folder(const sc_task* task, char path[OUTPUTS_PATH_MAX]) {
  if(folder_path(task, path) != 0) return -1;
  if(task->kind != SC_TASK_ARCHIVE) return 0;
  if(make_folder(g_config.archive) != 0) return -1;
  /* each '/' of dir: the folder up to it (dir's names are checked) */
  size_t base = strlen(g_config.archive) + 1;
  for(size_t index = base; path[index] != 0; index++) {
    if(path[index] != '/') continue;
    path[index] = 0;
    int32_t made = make_folder(path);
    path[index] = '/';
    if(made != 0) return -1;
  }
  return make_folder(path);
}

/* <folder>/<name>.dng into path; is_made: the folder made as needed
 * (outputs_task_folder), else only named. 0, or -1. */
static int32_t dng_path(const sc_task* task, bool is_made,
                        char path[OUTPUTS_PATH_MAX]) {
  char folder[OUTPUTS_PATH_MAX];
  int32_t found =
    is_made ? outputs_task_folder(task, folder) : folder_path(task, folder);
  if(found != 0) return -1;
  int written =
    snprintf(path, OUTPUTS_PATH_MAX, "%s/%s%s", folder, task->name, SUFFIX_DNG);
  /* safe: written is not negative (checked first) */
  return written < 0 || (size_t)written >= OUTPUTS_PATH_MAX ? -1 : 0;
}

#ifdef FTWEBD_FAKE
/* tests only (never in ftwebd): FTWEBD_FAKE_AUTO_ACK=1 frees each
 * record as it is pushed, as a page that saves at once would */
static void fake_auto_ack(uint32_t id) {
  const char* auto_ack = getenv("FTWEBD_FAKE_AUTO_ACK");
  if(auto_ack != NULL && strcmp(auto_ack, "1") == 0) {
    sc_data_ack(&g_data, id, UINT32_MAX);
  }
}
#else
static void fake_auto_ack(uint32_t id) { (void)id; }
#endif

/* One record of the scan into the ring (waits while it is full). 0, or
 * -1: the scan stops. */
static int32_t push(scan_stream* stream, sc_data_type type,
                    const uint8_t* bytes, uint32_t length) {
  if(stream->is_broken) return -1;
  if(sc_data_push(&g_data, stream->id, type, bytes, length, g_config.abort) <
     0) {
    stream->is_broken = true;
    return -1;
  }
  fake_auto_ack(stream->id);
  return 0;
}

static int32_t push_text(scan_stream* stream, sc_data_type type,
                         const char* text) {
  /* safe: the texts are under RECORD_TEXT_MAX */
  return push(stream, type, (const uint8_t*)text, (uint32_t)strlen(text));
}

/* the HEADER: the scan's geometry from the descriptor as it goes out
 * (ft's .raw.txt keys; lines: the image lines expected), how its IMAGE
 * lines are encoded (bits, encoding) and the index of its first IMAGE */
static int32_t begin_scan(void* context, const uint8_t* descriptor,
                          const sc_scan_result* r) {
  scan_stream* stream = context;
  /* the executor alone pushes: the HEADER takes this index */
  int64_t at = sc_data_next_index(&g_data, stream->id);
  if(at < 0) {
    stream->is_broken = true;
    return -1;
  }
  uint32_t bits = stream->is_companded ? 8 : 16;
  const char* encoding =
    stream->is_companded ? FT_COMPANDING_SQRT1 : ENCODING_LINEAR;
  char text[RECORD_TEXT_MAX];
  snprintf(
    text, sizeof text,
    "crop=%" PRIu32 "\npreset=%s\nppi=%" PRIu32 "\npx=%" PRIu32 "\nx=%" PRIu32
    "\nlines=%" PRId64 "\ny=%" PRIu32
    "\nbin=%u\nblklen=%u\ncal_lines=%d\nccd=%" PRIu32 "\noptic=%" PRIu32
    "\nlamp=%u\nbits=%" PRIu32
    "\nencoding=%s"
    "\nimage_base=%" PRId64 "\n",
    stream->crop, stream->preset, r->resolution / 10000, r->pixels,
    ft_read_big_endian32(descriptor, DESCRIPTOR_X), r->wanted_lines,
    ft_read_big_endian32(descriptor, DESCRIPTOR_Y), descriptor[DESCRIPTOR_BIN],
    r->block_length, SC_RUN_CALIBRATION_LINES,
    ft_read_big_endian32(descriptor, FT_DESCRIPTOR_CCD_OFFSET),
    ft_read_big_endian32(descriptor, FT_DESCRIPTOR_LENS_OFFSET),
    descriptor[DESCRIPTOR_LAMP], bits, encoding, at + RECORDS_BEFORE_IMAGE);
  stream->image_base = at + RECORDS_BEFORE_IMAGE;
  return push_text(stream, SC_DATA_HEADER, text);
}

/* ft's cli_save_faul: the Faul Pixs table, as the FAUL record */
static void take_faulty_pixels(void* context, const uint8_t* table,
                               uint32_t length) {
  scan_stream* stream = context;
  stream->has_faulty = true;
  push(stream, SC_DATA_FAUL, table, length);
}

/* the FAUL record always comes before the CAL lines: empty when the
 * table's read failed */
static int32_t begin_calibration(void* context) {
  scan_stream* stream = context;
  if(stream->has_faulty == false) {
    stream->has_faulty = true;
    return push(stream, SC_DATA_FAUL, NULL, 0);
  }
  return stream->is_broken ? -1 : 0;
}

/* a CAL line into the ring; a companded scan's also feeds its dark
 * offsets */
static int32_t take_calibration_line(void* context, const uint8_t* line,
                                     uint32_t length) {
  scan_stream* stream = context;
  if(stream->is_companded) {
    ft_companding_dark_take_line(&stream->dark, line, length / 2);
  }
  return push(stream, SC_DATA_CAL, line, length) != 0 ? 1 : 0;
}

/* the calibration's end and ft's start_detail without a detailed pass:
 * nothing to do */
static void end_nothing(void* context) { (void)context; }

static int32_t start_nothing(void* context) {
  (void)context;
  return 0;
}

static int32_t begin_image(void* context, int64_t lines,
                           uint16_t block_length) {
  scan_stream* stream = context;
  char text[128];
  snprintf(text, sizeof text, "reading %" PRId64 " lines of %u B\n", lines,
           block_length);
  outputs_message(SC_MESSAGE_OUT, text);
  return stream->is_broken ? -1 : 0;
}

/* An image line into the ring: as the scanner gave it, or (the preview)
 * each 2-byte sample as its 1-byte sqrt1 code above its channel's dark
 * offset */
static int32_t take_image_line(void* context, const uint8_t* line,
                               uint32_t length) {
  scan_stream* stream = context;
  if(stream->is_companded == false) {
    return push(stream, SC_DATA_IMAGE, line, length) != 0 ? 1 : 0;
  }
  uint32_t sample_count = length / 2;
  if(length % 2 != 0 || sample_count > sizeof g_companded_line) {
    fprintf(stderr,
            "ftwebd: task %" PRIu32 ": a %" PRIu32
            " B preview line does not fit the encoder\n",
            stream->id, length);
    stream->is_broken = true;
    return 1;
  }
  /* the CAL lines all came before: the offsets are final */
  if(stream->has_offsets == false) {
    ft_companding_dark_offsets(&stream->dark, stream->dark_offsets);
    stream->has_offsets = true;
  }
  ft_encode_sqrt1(line, sample_count, stream->dark_offsets, g_companded_line);
  return push(stream, SC_DATA_IMAGE, g_companded_line, sample_count) != 0 ? 1
                                                                          : 0;
}

/* The scan's waits on a full ring (the page read too slowly), for
 * troubleshooting: the count and time, then the long ones by image
 * line ("cal" while calibrating). */
static void say_stalls(const scan_stream* stream) {
  sc_data_stalls st = sc_data_get_stalls(&g_data);
  char text[160];
  snprintf(text, sizeof text,
           "data: scanner waited for the page %" PRIu32 "x, %" PRIu32
           " ms in all, longest %" PRIu32 " ms\n",
           st.count, st.total_ms, st.longest_ms);
  outputs_message(SC_MESSAGE_OUT, text);
  for(uint32_t i = 0; i < st.kept_count; i++) {
    int64_t line = (int64_t)st.kept[i].record - stream->image_base;
    if(line < 0) {
      snprintf(text, sizeof text, "  wait %" PRIu32 " ms at cal\n",
               st.kept[i].ms);
    } else {
      snprintf(text, sizeof text, "  wait %" PRIu32 " ms at line %" PRId64 "\n",
               st.kept[i].ms, line);
    }
    outputs_message(SC_MESSAGE_OUT, text);
  }
}

static void end_image(void* context, int64_t kept, int64_t wanted,
                      uint16_t block_length) {
  char text[128];
  snprintf(text, sizeof text, "read %" PRId64 " x %u B%s\n", kept, block_length,
           kept == wanted ? "" : " (INCOMPLETE)");
  outputs_message(SC_MESSAGE_OUT, text);
  say_stalls(context);
}

/* path created for writing, never over an existing file (O_EXCL);
 * NULL with errno */
static FILE* create_new(const char* path) {
#ifdef _WIN32
  int fd = _open(path, _O_WRONLY | _O_CREAT | _O_EXCL | _O_BINARY,
                 _S_IREAD | _S_IWRITE);
  if(fd < 0) return NULL;
  FILE* file = _fdopen(fd, "wb");
  if(file == NULL) _close(fd);
#else
  int fd = open(path, O_WRONLY | O_CREAT | O_EXCL, 0644);
  if(fd < 0) return NULL;
  FILE* file = fdopen(fd, "wb");
  if(file == NULL) close(fd);
#endif
  if(file == NULL) remove(path);
  return file;
}

/* the local writer's begin: the first free name of wanted, _2, _3, ...
 * (sc_suffixed_name), created atomically; never overwrites */
static sc_upload_result local_begin(void* context, uint64_t total,
                                    char reason[SC_REASON_MAX]) {
  local_writer* writer = context;
  (void)total;
  for(uint32_t n = 1; n <= SC_UPLOAD_SUFFIX_MAX; n++) {
    if(sc_suffixed_name(writer->wanted, n, writer->path, sizeof writer->path) !=
       0) {
      snprintf(reason, SC_REASON_MAX, "local: %.200s: too long",
               writer->wanted);
      return SC_UPLOAD_FAILED;
    }
    writer->file = create_new(writer->path);
    if(writer->file == NULL && errno == EEXIST) continue;
    if(writer->file == NULL) {
      snprintf(reason, SC_REASON_MAX, "local: %.200s: %s", writer->path,
               strerror(errno));
      return SC_UPLOAD_FAILED;
    }
    g_wrote_dng = true;
    return SC_UPLOAD_OK;
  }
  snprintf(reason, SC_REASON_MAX, "local: %.200s: _2 to _%d taken too",
           writer->wanted, SC_UPLOAD_SUFFIX_MAX);
  return SC_UPLOAD_FAILED;
}

#ifdef FTWEBD_FAKE
/* tests only (never in ftwebd): FTWEBD_FAKE_ROW_DELAY_MS=M sleeps M ms
 * before each DNG row segment, so a job outlives the session's life */
static void fake_row_delay(uint64_t length) {
  const char* delay = getenv("FTWEBD_FAKE_ROW_DELAY_MS");
  if(delay == NULL || length != g_archive.dng.row_bytes) return;
  long ms = strtol(delay, NULL, 10);
  if(ms <= 0 || ms > 60000) return;
  struct timespec wait = {ms / 1000, (ms % 1000) * 1000000L};
  while(nanosleep(&wait, &wait) != 0 && errno == EINTR) continue;
}
#else
static void fake_row_delay(uint64_t length) { (void)length; }
#endif

static sc_upload_result local_segment(void* context, uint64_t length,
                                      sc_upload_source* source,
                                      void* source_context,
                                      char reason[SC_REASON_MAX]) {
  local_writer* writer = context;
  fake_row_delay(length);
  for(uint64_t at = 0; at < length; at += CHUNK_BYTES) {
    size_t count =
      length - at < CHUNK_BYTES ? (size_t)(length - at) : CHUNK_BYTES;
    source(source_context, at, g_chunk, count);
    if(fwrite(g_chunk, 1, count, writer->file) != count) {
      snprintf(reason, SC_REASON_MAX, "local: %.200s: %s", writer->path,
               strerror(errno));
      return SC_UPLOAD_FAILED;
    }
  }
  return SC_UPLOAD_OK;
}

static sc_upload_result local_end(void* context, char reason[SC_REASON_MAX]) {
  local_writer* writer = context;
  int closed = fclose(writer->file);
  writer->file = NULL;
  if(closed != 0) {
    snprintf(reason, SC_REASON_MAX, "local: %.200s: %s", writer->path,
             strerror(errno));
    return SC_UPLOAD_FAILED;
  }
  return SC_UPLOAD_OK;
}

/* after a failure or an abort: the partial file removed */
static void local_cancel(void* context) {
  local_writer* writer = context;
  if(writer->file != NULL) fclose(writer->file);
  writer->file = NULL;
  remove(writer->path);
}

/* the upload's lines ("reconnecting to target (2s)") as line events of
 * the task scanning */
static void upload_report(void* context, const char* line) {
  (void)context;
  task_event_line(g_current_id, line);
}

static sc_upload_result upload_begin(void* context, uint64_t total,
                                     char reason[SC_REASON_MAX]) {
  (void)context;
  return sc_upload_begin(&g_upload, &g_upload_config, g_upload_path, total,
                         reason);
}

static sc_upload_result upload_segment(void* context, uint64_t length,
                                       sc_upload_source* source,
                                       void* source_context,
                                       char reason[SC_REASON_MAX]) {
  (void)context;
  fake_row_delay(length);
  return sc_upload_segment(&g_upload, length, source, source_context, reason);
}

static sc_upload_result upload_end(void* context, char reason[SC_REASON_MAX]) {
  (void)context;
  return sc_upload_end(&g_upload, reason);
}

static void upload_cancel(void* context) {
  (void)context;
  sc_upload_cancel(&g_upload);
}

/* after each upload: the credentials do not stay in the statics */
static void forget_upload(void) {
  volatile uint8_t* upload = (volatile uint8_t*)&g_upload;
  for(size_t i = 0; i < sizeof g_upload; i++) upload[i] = 0;
  volatile uint8_t* target = (volatile uint8_t*)&g_target_copy;
  for(size_t i = 0; i < sizeof g_target_copy; i++) target[i] = 0;
}

/* The upload writer set up for task: the connection's target as it is
 * now, the path <dir or strip>/<name>.dng. 0, or -1 (no such connection,
 * or the path too long). */
static int32_t open_upload(const sc_task* task) {
  if(target_connection_get(task->connection, &g_target_copy) != 0) {
    return -1;
  }
  g_net_ops = net_posix_ops(g_config.ca_file);
  memset(&g_upload_config, 0, sizeof g_upload_config);
  g_upload_config.target = &g_target_copy;
  g_upload_config.net = &g_net_ops;
  g_upload_config.abort = g_config.abort;
  g_upload_config.give_up_ms = g_config.give_up_ms;
  g_upload_config.io_timeout_ms = UPLOAD_IO_TIMEOUT_MS;
  g_upload_config.report = upload_report;
  const char* below = task->dir[0] != 0 ? task->dir : task->strip;
  int written = snprintf(g_upload_path, sizeof g_upload_path, "%s/%s%s", below,
                         task->name, SUFFIX_DNG);
  /* safe: written is not negative (checked first) */
  if(written < 0 || (size_t)written >= sizeof g_upload_path) return -1;
  return 0;
}

/* key's value in strip's strip.scan ("key = value" lines) into value;
 * "" when absent */
static void scan_value(const char* strip, const char* key, char* value,
                       size_t capacity) {
  char path[OUTPUTS_PATH_MAX];
  char line[256];
  value[0] = 0;
  snprintf(path, sizeof path, "%s/%s/strip.scan", g_config.strips, strip);
  FILE* file = http_fopen_read(path);
  if(file == NULL) return;
  size_t key_length = strlen(key);
  while(fgets(line, sizeof line, file) != NULL) {
    if(strncmp(line, key, key_length) != 0 ||
       strncmp(line + key_length, " = ", 3) != 0) {
      continue;
    }
    snprintf(value, capacity, "%s", line + key_length + 3);
    value[strcspn(value, "\r\n")] = 0;
    break;
  }
  fclose(file);
}

/* ImageDescription (plan decision (h)): the holder, film, ppi, bin,
 * strip and emulsion, then the task's note */
static void describe(const sc_task* task, char* text, size_t capacity) {
  char id[64], type[64], film[16], emulsion[64];
  scan_value(task->strip, "holder_id", id, sizeof id);
  scan_value(task->strip, "holder", type, sizeof type);
  scan_value(task->strip, "film", film, sizeof film);
  scan_value(task->strip, "emulsion", emulsion, sizeof emulsion);
  snprintf(text, capacity,
           "holder=%s holder_type=%s film=%s ppi=%" PRId32 " bin=%" PRId32
           " strip=%s emulsion=%s%s%s",
           id, type, film, task->window.ppi, task->window.bin, task->strip,
           emulsion, task->note[0] != 0 ? " " : "", task->note);
}

/* g_archive set up for task's window with writer, its sinks into
 * sinks. 0, or -1 (said on stderr). */
static int32_t open_archive(uint32_t id, const sc_task* task,
                            const sc_archive_writer* writer,
                            sc_scan_sinks* sinks) {
  sc_window window = task->window;
  window.focus_offset = task->focus.offset;
  sc_window_fields fields;
  if(sc_plan_window(&window, g_config.lens, &fields, NULL) != 0) {
    fprintf(stderr, "ftwebd: task %" PRIu32 ": the window is refused\n", id);
    return -1;
  }
  char description[SC_DNG_DESCRIPTION_MAX];
  char stamp[DATE_TIME_MAX] = "";
  describe(task, description, sizeof description);
  struct tm local;
  if(task_local_time(time(NULL), &local) == 0) {
    strftime(stamp, sizeof stamp, "%Y:%m:%d %H:%M:%S", &local);
  }
  /* safe: first_pixel is under the CCD's width, far below 2^31 */
  if(sc_archive_init(&g_archive, g_archive_core, sizeof g_archive_core, &RINGS,
                     fields.pixels, fields.bin, (int32_t)fields.first_pixel,
                     (uint32_t)task->window.ppi, description, stamp,
                     writer) != 0) {
    fprintf(stderr, "ftwebd: task %" PRIu32 ": %s\n", id, g_archive.reason);
    return -1;
  }
  g_archive_id = id;
  g_last_archive_id = id;
  sc_archive_sinks(&g_archive, sinks);
  return 0;
}

/* ft's preset names: "preview" for the standard preview, "crop" for a
 * synthesized window (sc_scan_window's) */
static const char* preset_name(const sc_task* task) {
  return task->kind == SC_TASK_PREVIEW ? "preview" : "crop";
}

/* A preview, share or focus scan: its records into the ring, which
 * becomes task id's (waiting for the page to take an earlier task's
 * records). 0, or -1 (aborted meanwhile). */
static int32_t open_stream(uint32_t id, const sc_task* task, uint32_t crop,
                           sc_scan_sinks* sinks) {
  memset(&g_stream, 0, sizeof g_stream);
  g_stream.id = id;
  g_stream.crop = crop;
  g_stream.preset = preset_name(task);
  /* only the preview task's lines go out 8-bit (spec rule 1) */
  g_stream.is_companded = task->kind == SC_TASK_PREVIEW;
  ft_companding_dark_begin(&g_stream.dark);
  g_current_id = id;
  if(sc_data_begin(&g_data, id, g_config.abort) != 0) {
    g_current_id = 0;
    fprintf(stderr, "ftwebd: task %" PRIu32 ": stopped before its scan\n", id);
    return -1;
  }
  sinks->context = &g_stream;
  sinks->scan_begin = begin_scan;
  sinks->faulty_pixels = take_faulty_pixels;
  sinks->calibration_begin = begin_calibration;
  sinks->calibration_line = take_calibration_line;
  sinks->calibration_end = end_nothing;
  sinks->calibration_done = start_nothing;
  sinks->image_begin = begin_image;
  sinks->image_line = take_image_line;
  sinks->image_end = end_image;
  return 0;
}

static int32_t open_output(void* context, uint32_t id, const sc_task* task,
                           uint32_t crop, sc_scan_sinks* sinks) {
  (void)context;
  g_file[0] = 0;
  g_wrote_dng = false;
  g_note[0] = 0;
  g_is_upload = false;
  /* a new task: what the last one wrote is no longer discardable */
  if(g_task_files.id != id) {
    memset(&g_task_files, 0, sizeof g_task_files);
    g_task_files.id = id;
  }
  if(task->kind != SC_TASK_ARCHIVE) return open_stream(id, task, crop, sinks);
  /* an archive task: one DNG of its window (decision 8); a focus crop
   * of it has no file to go to (the focus kind sweeps instead) */
  if(task->output == SC_OUTPUT_UNSET) {
    fprintf(stderr, "ftwebd: task %" PRIu32 ": no destination\n", id);
    return -1;
  }
  if(task->output == SC_OUTPUT_CONNECTION) {
    if(crop != 0 || open_upload(task) != 0) {
      forget_upload();
      fprintf(stderr, "ftwebd: task %" PRIu32 ": no path for its DNG\n", id);
      return -1;
    }
    /* the file line names the target's path (the final one at close) */
    snprintf(g_file, sizeof g_file, "%s", g_upload_path);
    g_current_id = id;
    g_is_upload = true;
    sc_archive_writer writer = {NULL, upload_begin, upload_segment, upload_end,
                                upload_cancel};
    int32_t opened = open_archive(id, task, &writer, sinks);
    if(opened != 0) forget_upload();
    return opened;
  }
  if(crop != 0 || dng_path(task, true, g_local.wanted) != 0) {
    fprintf(stderr, "ftwebd: task %" PRIu32 ": no file for its DNG\n", id);
    return -1;
  }
  memcpy(g_local.path, g_local.wanted, sizeof g_local.path);
  memcpy(g_file, g_local.path, sizeof g_file);
  g_current_id = id;
  sc_archive_writer writer = {&g_local, local_begin, local_segment, local_end,
                              local_cancel};
  return open_archive(id, task, &writer, sinks);
}

/* the archive's DNG (g_file) as a file line of task id */
static void say_file(uint32_t id) {
  ft_progress event;
  memset(&event, 0, sizeof event);
  event.type = FT_PROGRESS_FILE;
  size_t length = strlen(g_file);
  char line[TASK_LINE_MAX];
  /* a path longer than the line can carry: no file line */
  if(length >= sizeof event.path) return;
  memcpy(event.path, g_file, length + 1);
  if(ft_format_progress(&event, line, sizeof line) < sizeof line) {
    line[strcspn(line, "\n")] = 0;
    task_event_line(id, line);
  }
}

/* g_note for a DNG saved under another name than planned: the folder
 * of planned (its last component) and final's own name */
static void note_final_name(const char* planned, const char* final) {
  if(strcmp(planned, final) == 0) return;
  const char* name = strrchr(final, '/');
  name = name != NULL ? name + 1 : final;
  const char* slash = strrchr(planned, '/');
  /* safe: slash, when there, is in planned */
  size_t end = slash != NULL ? (size_t)(slash - planned) : 0;
  size_t start = end;
  while(start > 0 && planned[start - 1] != '/') start--;
  snprintf(g_note, sizeof g_note, "saved as %.*s%s%.200s", (int)(end - start),
           planned + start, end > start ? "/" : "", name);
}

/* An archive scan's end: kept, the DNG stays (unless its writer failed
 * at the end: then it goes too, said on stderr, and give_verdict fails
 * the task); else the writer is cancelled. The ring is given back. A
 * DNG saved under a free name (_2, ...): the file line and the note
 * name it. The upload's credentials are wiped. */
static void close_archive(uint32_t id, bool keep) {
  char reason[SC_REASON_MAX];
  bool is_whole = sc_archive_result(&g_archive, reason) == SC_UPLOAD_OK;
  if(keep && is_whole == false) {
    fprintf(stderr, "ftwebd: task %" PRIu32 ": %s\n", id, reason);
  }
  if(keep == false || is_whole == false) {
    sc_archive_abandon(&g_archive);
    g_wrote_dng = false;
  }
  sc_archive_release(&g_archive);
  if(keep && is_whole && g_is_upload) {
    snprintf(g_file, sizeof g_file, "%s", g_upload.path);
    note_final_name(g_upload.wanted, g_upload.path);
  } else if(keep && is_whole) {
    memcpy(g_file, g_local.path, sizeof g_file);
    note_final_name(g_local.wanted, g_local.path);
  }
  if(keep && is_whole) {
    if(g_is_upload == false && g_wrote_dng) {
      memcpy(g_task_files.dng, g_local.path, sizeof g_task_files.dng);
    }
    say_file(id);
  }
  if(g_is_upload) forget_upload();
  g_is_upload = false;
  g_archive_id = 0;
  g_current_id = 0;
}

/* A streamed scan's end: whole, its END record; else the task leaves no
 * data (ERROR). */
static void close_stream(uint32_t id, uint32_t crop,
                         const sc_scan_result* result, bool keep) {
  char text[RECORD_TEXT_MAX];
  if(keep && g_stream.is_broken == false) {
    snprintf(text, sizeof text,
             "crop=%" PRIu32 " kept=%" PRId64 " wanted=%" PRId64, crop,
             result->kept_lines, result->wanted_lines);
    push_text(&g_stream, SC_DATA_END, text);
  } else {
    snprintf(text, sizeof text, "crop %" PRIu32 ": the scan failed", crop);
    sc_data_fail(&g_data, id, text);
  }
  sc_data_close(&g_data, id);
  g_current_id = 0;
}

static void close_output(void* context, uint32_t id, const sc_task* task,
                         uint32_t crop, const sc_scan_result* result,
                         bool keep) {
  (void)context;
  /* the holder's barcode into strip.scan before the END goes out: the
   * page reads strip.scan when the preview ends */
  if(task->kind == SC_TASK_PREVIEW && keep) {
    char path[OUTPUTS_PATH_MAX];
    snprintf(path, sizeof path, "%s/%s/strip.scan", g_config.strips,
             task->strip);
    if(strip_holder_record(path, result) != 0 &&
       result->holder_code_outcome != FT_HOLDER_CODE_NOT_READ) {
      fprintf(stderr, "outputs: %s: the holder's barcode not recorded\n", path);
    }
  }
  if(task->kind != SC_TASK_ARCHIVE) {
    close_stream(id, crop, result, keep);
    return;
  }
  if(g_archive_id != 0 && g_archive_id == id) close_archive(id, keep);
  g_current_id = 0;
}

/* An aborted task leaves nothing: an archive task's DNG as written
 * (never a taken name's) removed; any other task's records dropped (the
 * page gets ERROR). Never waits (the queue's lock is held). */
static void discard_output(void* context, uint32_t id, const sc_task* task) {
  (void)context;
  if(task->kind != SC_TASK_ARCHIVE) {
    sc_data_fail(&g_data, id, "stopped");
    return;
  }
  if(g_task_files.id != id) return;
  if(g_task_files.dng[0] != 0) remove(g_task_files.dng);
  memset(&g_task_files, 0, sizeof g_task_files);
}

static void write_resume(void* context, const char* strip, const char* text,
                         size_t length) {
  (void)context;
  char path[OUTPUTS_PATH_MAX];
  int written =
    snprintf(path, sizeof path, "%s/%s/strip.resume", g_config.strips, strip);
  /* safe: written is not negative (checked first) */
  if(written < 0 ||
     (size_t)written >= sizeof path ||
     task_append_file(path, text, length) != 0) {
    fprintf(stderr, "ftwebd: cannot write %s\n", path);
  }
}

static void report_progress(void* context, uint32_t id,
                            const ft_progress* event) {
  (void)context;
  char line[TASK_LINE_MAX];
  if(ft_format_progress(event, line, sizeof line) >= sizeof line) return;
  line[strcspn(line, "\n")] = 0;
  task_event_line(id, line);
}

/* The queue's verdict on task id's scan: its archive's own failure
 * (the writer's: a refused, failed or fatal upload or local file);
 * none for other tasks, an open that failed before its archive was set
 * up, or a scan that merely stopped (the queue's reason stands). */
static sc_verdict give_verdict(void* context, uint32_t id, const sc_task* task,
                               char reason[SC_REASON_MAX]) {
  (void)context;
  (void)task;
  if(g_last_archive_id != id) return SC_VERDICT_NONE;
  sc_upload_result result = sc_archive_result(&g_archive, reason);
  if(strcmp(reason, SC_ARCHIVE_STOPPED) == 0) {
    reason[0] = 0;
    return SC_VERDICT_NONE;
  }
  switch(result) {
    case SC_UPLOAD_OK:
      /* the done task's note: its DNG's final name, when not planned */
      snprintf(reason, SC_REASON_MAX, "%s", g_note);
      return SC_VERDICT_NONE;
    case SC_UPLOAD_FAILED:
      return SC_VERDICT_TASK;
    case SC_UPLOAD_FATAL:
      return SC_VERDICT_JOB;
  }
  return SC_VERDICT_NONE;
}

sc_queue_outputs outputs_for_queue(void) {
  sc_queue_outputs outputs;
  memset(&outputs, 0, sizeof outputs);
  outputs.open = open_output;
  outputs.close = close_output;
  outputs.discard = discard_output;
  outputs.write_resume = write_resume;
  outputs.progress = report_progress;
  outputs.verdict = give_verdict;
  return outputs;
}

int32_t outputs_store_ledger(void* context, const char* text, size_t length) {
  (void)context;
  if(task_write_file(g_config.ledger, text, length) != 0) {
    fprintf(stderr, "ftwebd: cannot write %s\n", g_config.ledger);
    return -1;
  }
  return 0;
}

/* The ledger's file could not be read: said; -1. */
static int32_t refuse_ledger(const char* why) {
  fprintf(stderr,
          "ftwebd: cannot read %s (%s); not started: a store would lose its "
          "history\n",
          g_config.ledger, why);
  return -1;
}

int32_t outputs_load_ledger(sc_ledger* ledger, uint32_t* kept) {
  *kept = 0;
  struct stat status;
  /* none yet: an empty ledger; anything else must be read */
  if(stat(g_config.ledger, &status) != 0 && errno == ENOENT) return 0;
  FILE* file = http_fopen_read(g_config.ledger);
  if(file == NULL) return refuse_ledger(strerror(errno));
  /* the ledger at its longest, and one byte to see a longer file */
  size_t capacity = SC_LEDGER_LINES * SC_LEDGER_LINE_MAX + 1;
  char* text = malloc(capacity);
  if(text == NULL) {
    fclose(file);
    return refuse_ledger("out of memory");
  }
  size_t length = fread(text, 1, capacity, file);
  bool is_failed = ferror(file) != 0;
  /* a longer file: its last lines are the ones kept */
  if(is_failed == false && length == capacity) {
    /* safe: capacity is a few hundred kB */
    is_failed = fseek(file, -(long)(capacity - 1), SEEK_END) != 0;
    if(is_failed == false) {
      length = fread(text, 1, capacity - 1, file);
      is_failed = ferror(file) != 0;
    }
    if(is_failed == false) {
      /* the first line may be cut: from after its '\n' on */
      char* after = memchr(text, '\n', length);
      size_t skipped = after == NULL ? length : (size_t)(after + 1 - text);
      memmove(text, text + skipped, length - skipped);
      length -= skipped;
    }
  }
  int saved_errno = errno;
  fclose(file);
  if(is_failed) {
    free(text);
    return refuse_ledger(strerror(saved_errno));
  }
  *kept = sc_ledger_load(ledger, text, length);
  free(text);
  return 0;
}

void outputs_message(sc_message_stream stream, const char* text) {
  FILE* log = stream == SC_MESSAGE_ERROR ? stderr : stdout;
  fputs(text, log);
  fflush(log);
  /* each line (an empty one dropped) as an event */
  const char* at = text;
  while(*at != 0) {
    size_t length = strcspn(at, "\n");
    if(length > 0) {
      char line[MESSAGE_LINE_MAX];
      snprintf(line, sizeof line, "%.*s", (int)length, at);
      task_event_line(g_current_id, line);
    }
    at += length;
    if(*at == '\n') at++;
  }
}
