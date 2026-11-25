/* SPDX-License-Identifier: GPL-2.0-or-later */
/* outputs.h. A preview, share or focus scan writes no file: its records
 * go into the data ring (sc_data.h, the wire), one scan at a time, so
 * the state is static and the executor's alone. */
#include "outputs.h"

#include <errno.h>
#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "ft_companding.h"
#include "ft_endian.h"
#include "ft_preview.h"
#include "ft_progress.h"
#include "http.h"
#include "sc_window.h"
#include "strip_holder.h"
#include "task.h"

/* the descriptor's fields the HEADER shows (ft/run_scan.c F_X ..
 * F_LAMP) */
#define DESCRIPTOR_X 14
#define DESCRIPTOR_Y 18
#define DESCRIPTOR_BIN 51
#define DESCRIPTOR_LAMP 76
/* a message's line at its longest (longer: cut) */
#define MESSAGE_LINE_MAX TASK_LINE_MAX
/* a HEADER's or END's text at its longest, NUL included */
#define RECORD_TEXT_MAX 512
/* the records before a scan's first IMAGE: HEADER, FAUL, the CAL lines
 * (none when the scan reuses an earlier one's calibration) */
#define RECORDS_BEFORE_CALIBRATION 2
#define RECORDS_BEFORE_IMAGE \
  (RECORDS_BEFORE_CALIBRATION + SC_RUN_CALIBRATION_LINES)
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

void outputs_init(const outputs_config* config) {
  g_config = *config;
  sc_data_init(&g_data);
}

sc_data* outputs_data(void) { return &g_data; }

#ifdef FTWEBD_FAKE
/* tests only (never in ftwebd): FTWEBD_FAKE_AUTO_ACK=1 frees each
 * record as it is pushed, as a page that saves at once would */
static void fake_auto_ack(uint32_t id) {
  const char* auto_ack = getenv("FTWEBD_FAKE_AUTO_ACK");
  if(auto_ack != NULL && strcmp(auto_ack, "1") == 0) {
    sc_data_ack(&g_data, id, UINT32_MAX);
  }
}

/* tests only (never in ftwebd): FTWEBD_FAKE_SHORT_SCAN=K:N ends the
 * K-th scan streamed since the start (1 the first, whatever its task's
 * kind or its crop) after N image lines: the scan fails short, as one
 * the scanner stopped early (one-scan-path rule 9) */
static uint32_t g_fake_scan_count;
static uint64_t g_fake_image_lines;

static void fake_count_scan(void) {
  g_fake_scan_count++;
  g_fake_image_lines = 0;
}

static bool fake_is_cut_short(void) {
  const char* text = getenv("FTWEBD_FAKE_SHORT_SCAN");
  unsigned long scan = 0;
  unsigned long long lines = 0;
  if(text == NULL || sscanf(text, "%lu:%llu", &scan, &lines) != 2) {
    return false;
  }
  g_fake_image_lines++;
  return scan == g_fake_scan_count && g_fake_image_lines > lines;
}
#else
static void fake_auto_ack(uint32_t id) { (void)id; }
static void fake_count_scan(void) {}
static bool fake_is_cut_short(void) { return false; }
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
  /* a descriptor with no calibration (sc_run.h): no CAL lines, the
   * focus search's first crop's serve (cal_from=1) */
  uint32_t calibration_total =
    ((uint32_t)descriptor[SC_RUN_CALIBRATION_TOTAL_OFFSET] << 8) |
    descriptor[SC_RUN_CALIBRATION_TOTAL_OFFSET + 1];
  bool is_reused = calibration_total <= SC_RUN_NO_CALIBRATION_MOVING;
  int64_t before_image =
    is_reused ? RECORDS_BEFORE_CALIBRATION : RECORDS_BEFORE_IMAGE;
  char text[RECORD_TEXT_MAX];
  snprintf(text, sizeof text,
           "crop=%" PRIu32 "\npreset=%s\nppi=%" PRIu32 "\npx=%" PRIu32
           "\nx=%" PRIu32 "\nlines=%" PRId64 "\ny=%" PRIu32
           "\nbin=%u\nblklen=%u\ncal_lines=%d%s\nccd=%" PRIu32
           "\noptic=%" PRIu32 "\nlamp=%u\nbits=%" PRIu32
           "\nencoding=%s"
           "\nimage_base=%" PRId64 "\n",
           stream->crop, stream->preset, r->resolution / 10000, r->pixels,
           ft_read_big_endian32(descriptor, DESCRIPTOR_X), r->wanted_lines,
           ft_read_big_endian32(descriptor, DESCRIPTOR_Y),
           descriptor[DESCRIPTOR_BIN], r->block_length,
           is_reused ? 0 : SC_RUN_CALIBRATION_LINES,
           is_reused ? "\ncal_from=1" : "",
           ft_read_big_endian32(descriptor, FT_DESCRIPTOR_CCD_OFFSET),
           ft_read_big_endian32(descriptor, FT_DESCRIPTOR_LENS_OFFSET),
           descriptor[DESCRIPTOR_LAMP], bits, encoding, at + before_image);
  stream->image_base = at + before_image;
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
  /* a scan with no calibration (begin_calibration never ran): its FAUL
   * record still comes before the first IMAGE, empty when the table's
   * read failed */
  if(stream->has_faulty == false) {
    stream->has_faulty = true;
    if(push(stream, SC_DATA_FAUL, NULL, 0) != 0) return -1;
  }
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
  if(fake_is_cut_short()) return 1;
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
  fake_count_scan();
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
  return open_stream(id, task, crop, sinks);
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
  close_stream(id, crop, result, keep);
  g_current_id = 0;
}

/* An aborted task leaves nothing: its records dropped (the page gets
 * ERROR). Never waits (the queue's lock is held). */
static void discard_output(void* context, uint32_t id, const sc_task* task) {
  (void)context;
  (void)task;
  sc_data_fail(&g_data, id, "stopped");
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
