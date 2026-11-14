/* SPDX-License-Identifier: GPL-2.0-or-later */
/* outputs.h. The scan's files are ft's (ft/run_scan.c's sinks: the
 * same names, bytes and .txt), one scan at a time, so their state is
 * one static struct the executor alone touches. */
#include "outputs.h"

#include <errno.h>
#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <direct.h>
#endif

#include "ft_endian.h"
#include "ft_preview.h"
#include "ft_progress.h"
#include "http.h"
#include "task.h"

/* the descriptor's fields the .txt shows (ft/run_scan.c F_X .. F_LAMP) */
#define DESCRIPTOR_X 14
#define DESCRIPTOR_Y 18
#define DESCRIPTOR_BIN 51
#define DESCRIPTOR_LAMP 76
/* the sidecars beside a scan's .raw */
#define SUFFIX_CALIBRATION ".cal"
#define SUFFIX_FAULTY ".faul"
#define SUFFIX_METADATA ".txt"
/* a scan's files: the .raw and its three sidecars */
#define SCAN_FILES 4
/* a message's line at its longest (longer: cut) */
#define MESSAGE_LINE_MAX TASK_LINE_MAX
/* a scan's crops: 0 the window, 1..SC_FOCUS_CROPS_MAX the focus crops */
#define CROPS (SC_FOCUS_CROPS_MAX + 1)

/* A scan's file its sinks created, as a bit of scan_files.written. */
typedef enum {
  WROTE_RAW = 1u << 0,
  WROTE_CALIBRATION = 1u << 1,
  WROTE_FAULTY = 1u << 2,
  WROTE_METADATA = 1u << 3
} wrote_bit;

static outputs_config g_config;

/* the task scanning now (open to close); 0: none. Written by the
 * executor alone; read by the message function, which runs on the
 * executor, in main before the executor starts, or on the stop thread
 * after it was joined */
static uint32_t g_current_id;

/* One scan's files (ft's scan_files). */
typedef struct scan_files {
  /* the image file's path */
  char raw[OUTPUTS_PATH_MAX];
  /* a sidecar's path */
  char meta[OUTPUTS_PATH_MAX + 8];
  /* raw.cal and raw; NULL: not open */
  FILE *calibration, *image;
  /* the files this scan created (wrote_bit): close and discard remove
   * only these, never an earlier scan's of the same name */
  uint32_t written;
} scan_files;

static scan_files g_scan;

/* What the task scanning or waiting now wrote, kept from its open to
 * the next task's: discard removes these and nothing else. The
 * executor's (open, close); discard reads it on the executor, or on
 * the stop thread after the executor was joined. */
static struct {
  /* the task; 0: none */
  uint32_t id;
  /* per crop: the files its kept scan created (wrote_bit) */
  uint32_t written[CROPS];
} g_task_files;

void outputs_init(const outputs_config* config) { g_config = *config; }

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

/* <folder>/<name>.raw, or <name>_f<crop>.raw, into raw; is_made: the
 * folder made as needed (outputs_task_folder), else only named. 0, or
 * -1. */
static int32_t raw_path(const sc_task* task, uint32_t crop, bool is_made,
                        char raw[OUTPUTS_PATH_MAX]) {
  char folder[OUTPUTS_PATH_MAX];
  int32_t found =
    is_made ? outputs_task_folder(task, folder) : folder_path(task, folder);
  if(found != 0) return -1;
  int written =
    crop == 0 ? snprintf(raw, OUTPUTS_PATH_MAX, "%s/%s.raw", folder, task->name)
              : snprintf(raw, OUTPUTS_PATH_MAX, "%s/%s_f%" PRIu32 ".raw",
                         folder, task->name, crop);
  /* safe: written is not negative (checked first) */
  if(written < 0 ||
     (size_t)written + sizeof SUFFIX_FAULTY >= OUTPUTS_PATH_MAX) {
    return -1;
  }
  return 0;
}

/* Of raw and its sidecars, those in written (wrote_bit) removed. */
static void remove_scan_files(const char* raw, uint32_t written) {
  static const char* const SUFFIXES[SCAN_FILES] = {
    "", SUFFIX_CALIBRATION, SUFFIX_FAULTY, SUFFIX_METADATA};
  static const uint32_t BITS[SCAN_FILES] = {WROTE_RAW, WROTE_CALIBRATION,
                                            WROTE_FAULTY, WROTE_METADATA};
  char path[OUTPUTS_PATH_MAX + 8];
  for(uint32_t index = 0; index < SCAN_FILES; index++) {
    if((written & BITS[index]) == 0) continue;
    snprintf(path, sizeof path, "%s%s", raw, SUFFIXES[index]);
    remove(path);
  }
}

/* ft's cli_save_faul: the Faul Pixs table as raw.faul */
static void save_faulty_pixels(void* context, const uint8_t* table,
                               uint32_t length) {
  scan_files* files = context;
  snprintf(files->meta, sizeof files->meta, "%s%s", files->raw, SUFFIX_FAULTY);
  FILE* file = fopen(files->meta, "wb");
  if(file == NULL) {
    fprintf(stderr, "%s: %s\n", files->meta, strerror(errno));
    return;
  }
  files->written |= WROTE_FAULTY;
  fwrite(table, 1, (size_t)length, file);
  fclose(file);
}

static int32_t open_calibration(void* context) {
  scan_files* files = context;
  snprintf(files->meta, sizeof files->meta, "%s%s", files->raw,
           SUFFIX_CALIBRATION);
  files->calibration = fopen(files->meta, "wb");
  if(files->calibration == NULL) {
    fprintf(stderr, "%s: %s\n", files->meta, strerror(errno));
    return -1;
  }
  files->written |= WROTE_CALIBRATION;
  return 0;
}

static int32_t keep_calibration_line(void* context, const uint8_t* line,
                                     uint32_t length) {
  scan_files* files = context;
  return fwrite(line, 1, length, files->calibration) != length ? 1 : 0;
}

static void close_calibration(void* context) {
  scan_files* files = context;
  if(files->calibration != NULL) fclose(files->calibration);
  files->calibration = NULL;
}

/* ft's start_detail without a detailed pass: nothing to start */
static int32_t start_nothing(void* context) {
  (void)context;
  return 0;
}

static int32_t open_image(void* context, int64_t lines, uint16_t block_length) {
  scan_files* files = context;
  (void)block_length;
  char text[OUTPUTS_PATH_MAX + 64];
  snprintf(text, sizeof text, "reading %" PRId64 " lines -> %s\n", lines,
           files->raw);
  outputs_message(SC_MESSAGE_OUT, text);
  files->image = fopen(files->raw, "wb");
  if(files->image == NULL) {
    fprintf(stderr, "%s: %s\n", files->raw, strerror(errno));
    return -1;
  }
  files->written |= WROTE_RAW;
  return 0;
}

static int32_t keep_image_line(void* context, const uint8_t* line,
                               uint32_t length) {
  scan_files* files = context;
  return fwrite(line, 1, length, files->image) != length ? 1 : 0;
}

static void close_image(void* context, int64_t kept, int64_t wanted,
                        uint16_t block_length) {
  scan_files* files = context;
  fclose(files->image);
  files->image = NULL;
  char text[OUTPUTS_PATH_MAX + 64];
  snprintf(text, sizeof text, "wrote %" PRId64 " x %u B -> %s%s\n", kept,
           block_length, files->raw, kept == wanted ? "" : " (INCOMPLETE)");
  outputs_message(SC_MESSAGE_OUT, text);
}

/* ft's write_metadata: raw.txt, the scan's geometry from the descriptor
 * as the scanner left it (resolution, pixels and lines from the one
 * sent), the same keys and format */
static void write_metadata(const char* preset, const sc_scan_result* r,
                           scan_files* files) {
  const uint8_t* desc = r->window;
  snprintf(files->meta, sizeof files->meta, "%s%s", files->raw,
           SUFFIX_METADATA);
  FILE* f = fopen(files->meta, "w");
  if(f == NULL) return;
  files->written |= WROTE_METADATA;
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
          ft_read_big_endian32(desc, DESCRIPTOR_X), r->window_lines,
          ft_read_big_endian32(desc, DESCRIPTOR_Y), desc[DESCRIPTOR_BIN],
          r->block_length, (long)r->kept_lines,
          ft_read_big_endian32(desc, FT_DESCRIPTOR_CCD_OFFSET),
          ft_read_big_endian32(desc, FT_DESCRIPTOR_LENS_OFFSET),
          desc[DESCRIPTOR_LAMP]);
  fclose(f);
}

static int32_t open_output(void* context, uint32_t id, const sc_task* task,
                           uint32_t crop, sc_scan_sinks* sinks) {
  (void)context;
  memset(&g_scan, 0, sizeof g_scan);
  /* a new task: what the last one wrote is no longer discardable */
  if(g_task_files.id != id) {
    memset(&g_task_files, 0, sizeof g_task_files);
    g_task_files.id = id;
  }
  if(raw_path(task, crop, true, g_scan.raw) != 0) {
    fprintf(stderr, "ftwebd: task %" PRIu32 ": no folder for its files\n", id);
    return -1;
  }
  g_current_id = id;
  sinks->context = &g_scan;
  sinks->faulty_pixels = save_faulty_pixels;
  sinks->calibration_begin = open_calibration;
  sinks->calibration_line = keep_calibration_line;
  sinks->calibration_end = close_calibration;
  sinks->calibration_done = start_nothing;
  sinks->image_begin = open_image;
  sinks->image_line = keep_image_line;
  sinks->image_end = close_image;
  return 0;
}

/* ft's preset names: "preview" for the standard preview, "crop" for a
 * synthesized window (sc_scan_window's) */
static const char* preset_name(const sc_task* task) {
  return task->kind == SC_TASK_PREVIEW ? "preview" : "crop";
}

static void close_output(void* context, uint32_t id, const sc_task* task,
                         uint32_t crop, const sc_scan_result* result,
                         bool keep) {
  (void)context;
  /* a scan that stopped early may leave a file open */
  close_calibration(&g_scan);
  if(g_scan.image != NULL) {
    fclose(g_scan.image);
    g_scan.image = NULL;
  }
  if(keep == false) {
    remove_scan_files(g_scan.raw, g_scan.written);
    g_current_id = 0;
    return;
  }
  if(result->image_read) write_metadata(preset_name(task), result, &g_scan);
  if(g_task_files.id == id && crop < CROPS) {
    g_task_files.written[crop] = g_scan.written;
  }
  ft_progress event;
  memset(&event, 0, sizeof event);
  event.type = FT_PROGRESS_FILE;
  size_t raw_length = strlen(g_scan.raw);
  char line[TASK_LINE_MAX];
  /* a path longer than the line can carry: no file line */
  if(raw_length < sizeof event.path) {
    memcpy(event.path, g_scan.raw, raw_length + 1);
  }
  if(raw_length < sizeof event.path &&
     ft_format_progress(&event, line, sizeof line) < sizeof line) {
    line[strcspn(line, "\n")] = 0;
    task_event_line(id, line);
  }
  g_current_id = 0;
}

/* Removes the files task id's kept scans created, and only those (an
 * earlier scan's of the same name stay); no folder is made. */
static void discard_output(void* context, uint32_t id, const sc_task* task) {
  (void)context;
  if(g_task_files.id != id) return;
  char raw[OUTPUTS_PATH_MAX];
  for(uint32_t crop = 0; crop < CROPS; crop++) {
    if(g_task_files.written[crop] == 0) continue;
    if(raw_path(task, crop, false, raw) == 0) {
      remove_scan_files(raw, g_task_files.written[crop]);
    }
  }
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

sc_queue_outputs outputs_for_queue(void) {
  sc_queue_outputs outputs;
  memset(&outputs, 0, sizeof outputs);
  outputs.open = open_output;
  outputs.close = close_output;
  outputs.discard = discard_output;
  outputs.write_resume = write_resume;
  outputs.progress = report_progress;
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
