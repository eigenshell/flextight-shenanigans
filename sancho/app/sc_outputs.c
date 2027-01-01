/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "sc_outputs.h"

#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "ft_companding.h"
#include "ft_endian.h"
#include "ft_faulty_pixels.h"
#include "ft_geom.h"
#include "ft_holder_code.h"
#include "ft_preview.h"
#include "ft_progress.h"
#include "io_scsi.h"
#include "sc_window.h"

#define DESCRIPTOR_X_OFFSET 14
#define DESCRIPTOR_LAMP_OFFSET 76
#define MESSAGE_LINE_CAPACITY_BYTES SC_EVENTS_LINE_MAX
#define RECORD_TEXT_CAPACITY_BYTES 512
#define CCD_CENTRE_TEXT_BYTES 32
#define PPI_TEXT_BYTES 24
#define CALIBRATION_TEXT_BYTES 24
#define RESOLUTION_FIELD_PER_PPI ((uint32_t)FT_RESOLUTION_FIELD_PER_PPI)
#define RECORDS_BEFORE_CALIBRATION 2
#define RECORDS_BEFORE_IMAGE \
  (RECORDS_BEFORE_CALIBRATION + SC_RUN_CALIBRATION_LINES)
#define RGB_CHANNELS 3
#define COMPANDED_LINE_MAX_BYTES (FT_PREVIEW_PIXEL_COUNT * RGB_CHANNELS)
#define ENCODING_LINEAR "linear"
#define SCANNER_WAITS_FOR_THE_PAGE_AT_MOST_MS_IN_THE_CALIBRATION_BURST 2000u
#define SCANNER_WAITS_FOR_THE_PAGE_AT_MOST_MS_IN_THE_IMAGE 1000u
#define PAGE_FELL_BEHIND_TEXT \
  "this computer fell behind the scanner: this scan failed"

static sc_outputs_config g_config;

static sc_data g_data;

typedef struct scan_stream {
  uint32_t id, focus_crop_or_zero_for_the_window;
  const char* preset;
  bool is_broken;
  bool is_dropping_lines_the_page_fell_behind_on;
  int64_t next_record_index;
  int64_t first_image_record_index;
  bool is_companded;
  ft_companding_dark dark_from_calibration_lines;
  uint16_t dark_offsets_rgb[FT_COMPANDING_RGB_CHANNELS];
  bool has_dark_offsets;
  uint8_t* companded_line_or_null;
} scan_stream;

static scan_stream g_stream;

typedef struct scanners_faulty_pixels {
  ft_defects pixels;
  char scanner_id_or_empty[SC_SCANNER_ID_LENGTH + 1];
} scanners_faulty_pixels;

typedef struct stored_faulty_pixels {
  sc_lock lock;
  scanners_faulty_pixels for_the_next_task;
  scanners_faulty_pixels of_the_running_task;
  uint32_t running_task;
} stored_faulty_pixels;

static stored_faulty_pixels g_stored_faulty_pixels;

static size_t get_line_length(const char* text) {
  size_t length = 0;
  while(text[length] != 0 && text[length] != '\n') length++;
  return length;
}

static void send_each_nonempty_line_as_an_event(uint32_t id, const char* text) {
  const char* at = text;
  while(*at != 0) {
    size_t length = get_line_length(at);
    if(length > 0) {
      char line[MESSAGE_LINE_CAPACITY_BYTES];
      snprintf(line, sizeof line, "%.*s", (int)length, at);
      sc_events_line(g_config.progress_line_events, id, line);
    }
    at += length;
    if(*at == '\n') at++;
  }
}

static void log_each_nonempty_line(const char* text) {
  const char* at = text;
  while(*at != 0) {
    size_t length = get_line_length(at);
    if(length > 0) {
      char line[MESSAGE_LINE_CAPACITY_BYTES];
      snprintf(line, sizeof line, "%.*s", (int)length, at);
      g_config.platform->log(g_config.platform->context, line);
    }
    at += length;
    if(*at == '\n') at++;
  }
}

static void say_for_stream(const scan_stream* scanning,
                           sc_message_stream stream, const char* text) {
  (void)stream;
  log_each_nonempty_line(text);
  send_each_nonempty_line_as_an_event(scanning->id, text);
}

static void say_for_the_open_stream(void* scanning, sc_message_stream stream,
                                    const char* text) {
  say_for_stream(scanning, stream, text);
}

sc_message_target sc_outputs_message_target(void) {
  sc_message_target target = {say_for_the_open_stream, &g_stream};
  return target;
}

void sc_outputs_init(const sc_outputs_config* config) {
  g_config = *config;
  sc_data_init(&g_data);
  memset(&g_stored_faulty_pixels, 0, sizeof g_stored_faulty_pixels);
  sc_lock_init(&g_stored_faulty_pixels.lock, "faulty pixels",
               SC_LOCK_HELD_ALONE);
}

void sc_outputs_change_faulty_pixels(const ft_defects* for_the_next_task,
                                     const char* scanner_id_or_empty) {
  stored_faulty_pixels* stored = &g_stored_faulty_pixels;
  sc_lock_take(&stored->lock);
  stored->for_the_next_task.pixels = *for_the_next_task;
  snprintf(stored->for_the_next_task.scanner_id_or_empty,
           sizeof stored->for_the_next_task.scanner_id_or_empty, "%s",
           scanner_id_or_empty);
  sc_lock_give(&stored->lock);
}

static void keep_the_faulty_pixels_through_every_crop_of(uint32_t task) {
  stored_faulty_pixels* stored = &g_stored_faulty_pixels;
  if(stored->running_task == task) return;
  stored->running_task = task;
  sc_lock_take(&stored->lock);
  stored->of_the_running_task = stored->for_the_next_task;
  sc_lock_give(&stored->lock);
}

sc_data* sc_outputs_data_ring(void) { return &g_data; }

#define WIDEST_LINE_BYTES ((size_t)FT_CCD_PIXELS_READ * RGB_CHANNELS * 2)
typedef char the_ring_holds_the_widest_line_beside_the_one_being_read
  [SC_DATA_RING_BYTES >=
       2 * WIDEST_LINE_BYTES + SC_DATA_HEAD_BYTES + SC_DATA_LENT_TAIL_ALIGNMENT
     ? 1
     : -1];

uint8_t* sc_borrow_line_or_null(uint16_t bytes) {
  return sc_data_borrow_tail_or_null(
    &g_data, bytes, g_config.running_scan_abort_flag,
    SCANNER_WAITS_FOR_THE_PAGE_AT_MOST_MS_IN_THE_CALIBRATION_BURST);
}

void sc_give_back_line(void) { sc_data_give_back_tail_lent_last(&g_data); }

static void fake_auto_ack(uint32_t id) {
  if(g_config.test_knobs.is_every_record_acked_at_once) {
    sc_data_ack(&g_data, id, UINT32_MAX);
  }
}

static uint32_t g_scan_count;
static uint64_t g_image_lines;

static void count_scan(void) {
  g_scan_count++;
  g_image_lines = 0;
}

static bool is_cut_short(void) {
  const sc_outputs_test_knobs* knobs = &g_config.test_knobs;
  if(knobs->scan_number_to_cut_short_or_zero == 0) return false;
  g_image_lines++;
  return knobs->scan_number_to_cut_short_or_zero == g_scan_count &&
         g_image_lines > knobs->image_lines_kept_in_the_cut_scan;
}

static uint32_t get_longest_wait_ms(sc_data_type type) {
  if(type == SC_DATA_IMAGE) {
    return SCANNER_WAITS_FOR_THE_PAGE_AT_MOST_MS_IN_THE_IMAGE;
  }
  return SCANNER_WAITS_FOR_THE_PAGE_AT_MOST_MS_IN_THE_CALIBRATION_BURST;
}

static void say_page_fell_behind(const scan_stream* stream, sc_data_type type) {
  char text[256];
  snprintf(text, sizeof text,
           "data: the page let the scanner wait %" PRIu32
           " ms at record %" PRId64
           ": failing this scan now, stopping the scanner\n",
           get_longest_wait_ms(type), stream->next_record_index);
  say_for_stream(stream, SC_MESSAGE_OUT, text);
}

static sc_atomic_flag g_is_the_stall_status_wished;

static void wish_core0_logs_the_status_as_the_page_fell_behind(void) {
  const sc_platform* platform = g_config.platform;
  sc_atomic_flag_set(&g_is_the_stall_status_wished);
  platform->wake(platform->context);
}

bool sc_outputs_take_the_stall_status_wish(void) {
  bool is_wished = sc_atomic_flag_is_set(&g_is_the_stall_status_wished);
  if(is_wished) sc_atomic_flag_clear(&g_is_the_stall_status_wished);
  return is_wished;
}

static void fail_the_scan_the_page_fell_behind_on(scan_stream* stream,
                                                  sc_data_type type) {
  stream->is_dropping_lines_the_page_fell_behind_on = true;
  sc_atomic_flag_set(g_config.running_scan_abort_flag);
  say_page_fell_behind(stream, type);
  wish_core0_logs_the_status_as_the_page_fell_behind();
  char text[RECORD_TEXT_CAPACITY_BYTES];
  snprintf(text, sizeof text, "crop %" PRIu32 ": %s",
           stream->focus_crop_or_zero_for_the_window, PAGE_FELL_BEHIND_TEXT);
  sc_data_fail(&g_data, stream->id, text);
}

static int32_t push_waiting_while_full(scan_stream* stream, sc_data_type type,
                                       const uint8_t* bytes, uint32_t length) {
  if(stream->is_broken) return -1;
  if(stream->is_dropping_lines_the_page_fell_behind_on) return 0;
  int64_t pushed = sc_data_push_or_give_up(
    &g_data, stream->id, type, bytes, length, g_config.running_scan_abort_flag,
    get_longest_wait_ms(type));
  if(pushed == SC_DATA_PUSH_GAVE_UP) {
    fail_the_scan_the_page_fell_behind_on(stream, type);
    return 0;
  }
  if(pushed != stream->next_record_index) {
    stream->is_broken = true;
    return -1;
  }
  stream->next_record_index++;
  fake_auto_ack(stream->id);
  return 0;
}

static int32_t push_text(scan_stream* stream, sc_data_type type,
                         const char text[RECORD_TEXT_CAPACITY_BYTES]) {
  size_t length = strlen(text);
  if(length >= RECORD_TEXT_CAPACITY_BYTES) return -1;
  return push_waiting_while_full(stream, type, (const uint8_t*)text,
                                 (uint32_t)length);
}

static void write_ppi(uint32_t resolution_field_ppi_x10000,
                      char text[PPI_TEXT_BYTES]) {
  uint32_t whole = resolution_field_ppi_x10000 / RESOLUTION_FIELD_PER_PPI;
  if(resolution_field_ppi_x10000 % RESOLUTION_FIELD_PER_PPI == 0) {
    snprintf(text, PPI_TEXT_BYTES, "%" PRIu32, whole);
    return;
  }
  snprintf(text, PPI_TEXT_BYTES, "%" PRIu32 ".%04" PRIu32, whole,
           resolution_field_ppi_x10000 % RESOLUTION_FIELD_PER_PPI);
}

static int32_t push_header_record(void* context, const uint8_t* descriptor,
                                  const sc_scan_result* r) {
  scan_stream* stream = context;
  int64_t at = stream->next_record_index;
  uint32_t bits = stream->is_companded ? 8 : 16;
  const char* encoding = stream->is_companded
                           ? FT_COMPANDING_HEADER_ENCODING_SQRT1
                           : ENCODING_LINEAR;
  bool is_calibration_reused = r->is_calibration_reused;
  int64_t before_image =
    is_calibration_reused ? RECORDS_BEFORE_CALIBRATION : RECORDS_BEFORE_IMAGE;
  char calibration[CALIBRATION_TEXT_BYTES] = "";
  if(r->calibrated_by_task_or_0_for_this_one != 0) {
    snprintf(calibration, sizeof calibration, "\ncal_task=%" PRIu32,
             r->calibrated_by_task_or_0_for_this_one);
  } else if(is_calibration_reused) {
    snprintf(calibration, sizeof calibration, "\ncal_from=1");
  }
  char centre[CCD_CENTRE_TEXT_BYTES] = "";
  if(r->ccd_centre_pixel_or_0 != 0) {
    snprintf(centre, sizeof centre, "\n" FT_CCD_CENTRE_KEY "=%" PRId32,
             r->ccd_centre_pixel_or_0);
  }
  char ppi[PPI_TEXT_BYTES];
  write_ppi(r->resolution_ppi_x10000, ppi);
  const char* holder = r->previewed_holder_id_or_null;
  char text[RECORD_TEXT_CAPACITY_BYTES];
  snprintf(
    text, sizeof text,
    "crop=%" PRIu32 "\npreset=%s\nppi=%s\npx=%" PRIu32 "\nx=%" PRIu32
    "\nlines=%" PRId64 "\ny=%" PRIu32
    "\nbin=%u\nline_period=%u\nblklen=%u\ncal_lines=%d%s%s\nccd=%" PRIu32
    "\noptic=%" PRIu32 "\nlamp=%u\nbits=%" PRIu32
    "\nencoding=%s"
    "\nimage_base=%" PRId64 "\n%s%s%s",
    stream->focus_crop_or_zero_for_the_window, stream->preset, ppi,
    r->pixels_per_line, ft_read_big_endian32(descriptor, DESCRIPTOR_X_OFFSET),
    r->wanted_lines_after_cap, r->first_line, descriptor[SC_RUN_BIN_OFFSET],
    r->line_period_byte, r->line_bytes,
    is_calibration_reused ? 0 : SC_RUN_CALIBRATION_LINES, calibration, centre,
    ft_read_big_endian32(descriptor, FT_SET_WINDOW_CCD_BE32_OFFSET),
    ft_read_big_endian32(descriptor, FT_SET_WINDOW_LENS_BE32_OFFSET),
    descriptor[DESCRIPTOR_LAMP_OFFSET], bits, encoding, at + before_image,
    holder != NULL ? "holder=" : "", holder != NULL ? holder : "",
    holder != NULL ? "\n" : "");
  stream->first_image_record_index = at + before_image;
  return push_text(stream, SC_DATA_HEADER, text);
}

typedef char the_longest_table_read_fills_every_channel
  [SC_FAULTY_PIXELS_ENTRIES_MAX ==
       RGB_CHANNELS * FT_FAULTY_PIXELS_PER_CHANNEL_MAX
     ? 1
     : -1];

static void say_the_scanners_pixels_a_channel_has_no_room_for(
  const scan_stream* stream, const uint8_t* table, uint32_t length) {
  uint32_t without_room =
    ft_count_faulty_pixels_without_room((const char*)table, length);
  if(without_room == 0) return;
  char text[128];
  snprintf(text, sizeof text,
           "Faul Pixs: %" PRIu32 " left out: a channel holds %d\n",
           without_room, FT_FAULTY_PIXELS_PER_CHANNEL_MAX);
  say_for_stream(stream, SC_MESSAGE_OUT, text);
}

static bool is_the_stored_list_of_another_scanner(const scan_stream* stream) {
  const scanners_faulty_pixels* stored =
    &g_stored_faulty_pixels.of_the_running_task;
  char connected[SC_SCANNER_ID_LENGTH + 1];
  if(stored->pixels.count == 0 ||
     sc_is_another_scanner_connected(stored->scanner_id_or_empty, connected) ==
       false) {
    return false;
  }
  char text[128];
  snprintf(text, sizeof text, SC_OF_ANOTHER_SCANNER_FORMAT "\n", "faulty.txt",
           stored->scanner_id_or_empty, connected);
  say_for_stream(stream, SC_MESSAGE_OUT, text);
  return true;
}

static void push_faulty_pixels_record(void* context, const uint8_t* table,
                                      uint32_t length) {
  scan_stream* stream = context;
  say_the_scanners_pixels_a_channel_has_no_room_for(stream, table, length);
  const ft_defects* stored = &g_stored_faulty_pixels.of_the_running_task.pixels;
  if(stored->count == 0 ||
     is_the_stored_list_of_another_scanner(stream) ||
     stream->is_broken ||
     stream->is_dropping_lines_the_page_fell_behind_on) {
    push_waiting_while_full(stream, SC_DATA_FAUL, table, length);
    return;
  }
  uint8_t* joined = sc_data_borrow_tail_or_null(
    &g_data, length + FT_FAULTY_TABLE_GROWS_AT_MOST_BYTES,
    g_config.running_scan_abort_flag, get_longest_wait_ms(SC_DATA_FAUL));
  if(joined == NULL) {
    if(sc_atomic_flag_is_set(g_config.running_scan_abort_flag)) {
      push_waiting_while_full(stream, SC_DATA_FAUL, table, length);
    } else {
      fail_the_scan_the_page_fell_behind_on(stream, SC_DATA_FAUL);
    }
    return;
  }
  size_t joined_length = 0;
  uint32_t without_room = ft_add_defects_to_faulty_table(
    (const char*)table, length, stored, (char*)joined, &joined_length);
  push_waiting_while_full(stream, SC_DATA_FAUL, joined,
                          (uint32_t)joined_length);
  sc_data_give_back_tail_lent_last(&g_data);
  if(without_room > 0) {
    char text[128];
    snprintf(text, sizeof text,
             "faulty.txt: %" PRIu32
             " left out: a channel holds %d with the scanner's own\n",
             without_room, FT_FAULTY_PIXELS_PER_CHANNEL_MAX);
    say_for_stream(stream, SC_MESSAGE_OUT, text);
  }
}

static int32_t begin_calibration(void* context) {
  scan_stream* stream = context;
  return stream->is_broken ? -1 : 0;
}

static int32_t take_calibration_line(void* context, const uint8_t* line,
                                     uint32_t length) {
  scan_stream* stream = context;
  if(stream->is_companded) {
    ft_companding_dark_take_line(&stream->dark_from_calibration_lines, line,
                                 length / 2);
  }
  return push_waiting_while_full(stream, SC_DATA_CAL, line, length) != 0 ? 1
                                                                         : 0;
}

static void end_calibration_doing_nothing(void* context) { (void)context; }

static int32_t begin_image(void* context, int64_t lines,
                           uint16_t block_length) {
  scan_stream* stream = context;
  char text[128];
  snprintf(text, sizeof text, "reading %" PRId64 " lines of %u B\n", lines,
           block_length);
  say_for_stream(stream, SC_MESSAGE_OUT, text);
  return stream->is_broken ? -1 : 0;
}

static void settle_dark_offsets_after_the_last_calibration_line(
  scan_stream* stream) {
  if(stream->has_dark_offsets == false) {
    ft_companding_dark_offsets(&stream->dark_from_calibration_lines,
                               stream->dark_offsets_rgb);
    stream->has_dark_offsets = true;
  }
}

static int32_t take_image_line(void* context, const uint8_t* line,
                               uint32_t length) {
  scan_stream* stream = context;
  if(is_cut_short()) return 1;
  if(stream->is_companded == false) {
    return push_waiting_while_full(stream, SC_DATA_IMAGE, line, length) != 0
             ? 1
             : 0;
  }
  uint32_t sample_count = length / 2;
  if(length % 2 != 0 || sample_count > COMPANDED_LINE_MAX_BYTES) {
    char text[128];
    snprintf(text, sizeof text,
             "task %" PRIu32 ": a %" PRIu32
             " B preview line does not fit the encoder\n",
             stream->id, length);
    log_each_nonempty_line(text);
    stream->is_broken = true;
    return 1;
  }
  settle_dark_offsets_after_the_last_calibration_line(stream);
  ft_encode_sqrt1(line, sample_count, stream->dark_offsets_rgb,
                  stream->companded_line_or_null);
  return push_waiting_while_full(stream, SC_DATA_IMAGE,
                                 stream->companded_line_or_null,
                                 sample_count) != 0
           ? 1
           : 0;
}

static void say_waits_on_a_full_ring(const scan_stream* stream) {
  sc_data_stalls st = sc_data_get_stalls(&g_data);
  char text[160];
  snprintf(text, sizeof text,
           "data: scanner waited for the page %" PRIu32 "x, %" PRIu32
           " ms in all, longest %" PRIu32 " ms\n",
           st.count, st.total_ms, st.longest_ms);
  say_for_stream(stream, SC_MESSAGE_OUT, text);
  for(uint32_t i = 0; i < st.kept_count; i++) {
    int64_t line =
      (int64_t)st.kept[i].record - stream->first_image_record_index;
    if(line < 0) {
      snprintf(text, sizeof text, "  wait %" PRIu32 " ms at cal\n",
               st.kept[i].ms);
    } else {
      snprintf(text, sizeof text, "  wait %" PRIu32 " ms at line %" PRId64 "\n",
               st.kept[i].ms, line);
    }
    say_for_stream(stream, SC_MESSAGE_OUT, text);
  }
}

static void end_image(void* context, int64_t kept, int64_t wanted,
                      uint16_t block_length) {
  char text[128];
  snprintf(text, sizeof text, "read %" PRId64 " x %u B%s\n", kept, block_length,
           kept == wanted ? "" : " (INCOMPLETE)");
  say_for_stream(context, SC_MESSAGE_OUT, text);
  say_waits_on_a_full_ring(context);
}

static const char* preset_name(const sc_task* task) {
  return task->kind == SC_TASK_PREVIEW ? "preview" : "crop";
}

static uint8_t* borrow_from_the_ring_a_preview_leaves_nearly_empty(void) {
  return sc_data_borrow_tail_or_null(
    &g_data, sc_get_preview_memory_bytes() + COMPANDED_LINE_MAX_BYTES,
    g_config.running_scan_abort_flag,
    SCANNER_WAITS_FOR_THE_PAGE_AT_MOST_MS_IN_THE_CALIBRATION_BURST);
}

static int32_t open_stream(uint32_t id, const sc_task* task, uint32_t crop,
                           sc_scan_sinks* sinks) {
  memset(&g_stream, 0, sizeof g_stream);
  count_scan();
  keep_the_faulty_pixels_through_every_crop_of(id);
  g_stream.id = id;
  g_stream.focus_crop_or_zero_for_the_window = crop;
  g_stream.preset = preset_name(task);
  g_stream.is_companded = task->kind == SC_TASK_PREVIEW;
  ft_companding_dark_begin(&g_stream.dark_from_calibration_lines);
  g_stream.next_record_index =
    sc_data_begin(&g_data, id, g_config.running_scan_abort_flag);
  if(g_stream.next_record_index >= 0 && g_stream.is_companded) {
    uint8_t* memory = borrow_from_the_ring_a_preview_leaves_nearly_empty();
    if(memory == NULL) {
      sc_data_close(&g_data, id);
      g_stream.next_record_index = -1;
    } else {
      sinks->preview_memory_or_null = memory;
      g_stream.companded_line_or_null = memory + sc_get_preview_memory_bytes();
    }
  }
  if(g_stream.next_record_index < 0) {
    g_stream.id = 0;
    char text[64];
    snprintf(text, sizeof text, "task %" PRIu32 ": stopped before its scan\n",
             id);
    log_each_nonempty_line(text);
    return -1;
  }
  sinks->context = &g_stream;
  sinks->scan_begin = push_header_record;
  sinks->faulty_pixels = push_faulty_pixels_record;
  sinks->calibration_begin = begin_calibration;
  sinks->calibration_line = take_calibration_line;
  sinks->calibration_end = end_calibration_doing_nothing;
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

static void write_end_or_failure(uint32_t id, uint32_t crop,
                                 const sc_scan_result* result, bool keep) {
  char text[RECORD_TEXT_CAPACITY_BYTES];
  if(keep && g_stream.is_broken == false) {
    char code[FT_HOLDER_CODE_TEXT_BYTES];
    ft_format_holder_code(result->holder_code_outcome, result->holder_code_or_0,
                          code);
    const char* holder = result->previewed_holder_id_or_null;
    snprintf(text, sizeof text,
             "crop=%" PRIu32 " kept=%" PRId64 " wanted=%" PRId64 "%s%s%s%s",
             crop, result->kept_lines, result->wanted_lines_after_cap,
             code[0] != 0 ? " holder_code=" : "", code,
             holder != NULL ? " holder=" : "", holder != NULL ? holder : "");
    push_text(&g_stream, SC_DATA_END, text);
  } else {
    snprintf(text, sizeof text, "crop %" PRIu32 ": the scan failed", crop);
    sc_data_fail(&g_data, id, text);
  }
}

static sc_output_kept close_stream(uint32_t id, uint32_t crop,
                                   const sc_scan_result* result, bool keep) {
  if(g_stream.is_dropping_lines_the_page_fell_behind_on == false) {
    write_end_or_failure(id, crop, result, keep);
  }
  bool is_dropped = g_stream.is_dropping_lines_the_page_fell_behind_on;
  if(g_stream.companded_line_or_null != NULL)
    sc_data_give_back_tail_lent_last(&g_data);
  g_stream.companded_line_or_null = NULL;
  sc_data_close(&g_data, id);
  g_stream.id = 0;
  if(is_dropped) return SC_OUTPUT_DROPPED_THE_PAGE_FELL_BEHIND;
  return SC_OUTPUT_KEPT;
}

static sc_output_kept close_output(void* context, uint32_t id,
                                   const sc_task* task, uint32_t crop,
                                   const sc_scan_result* result, bool keep) {
  (void)context;
  (void)task;
  return close_stream(id, crop, result, keep);
}

static void discard_output(void* context, uint32_t id) {
  (void)context;
  sc_data_fail(&g_data, id, "stopped");
}

static void report_progress(void* context, uint32_t id,
                            const ft_progress* event) {
  (void)context;
  char line[SC_EVENTS_LINE_MAX];
  if(ft_format_progress(event, line, sizeof line) >= sizeof line) return;
  line[get_line_length(line)] = 0;
  sc_events_line(g_config.progress_line_events, id, line);
}

sc_queue_outputs sc_outputs_for_queue(void) {
  sc_queue_outputs outputs;
  memset(&outputs, 0, sizeof outputs);
  outputs.open = open_output;
  outputs.close = close_output;
  outputs.discard = discard_output;
  outputs.progress = report_progress;
  return outputs;
}
