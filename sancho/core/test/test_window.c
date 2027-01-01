/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ft_endian.h"
#include "ft_focus.h"
#include "ft_geom.h"
#include "ft_holder.h"
#include "ft_line_period.h"
#include "ft_plan.h"
#include "ft_preview.h"
#include "ft_upload.h"
#include "sancho.h"
#include "sc_commands.h"
#include "sc_drum.h"
#include "sc_holder_code.h"
#include "sc_microcode_upload.h"
#include "sc_motion.h"
#include "sc_run.h"
#include "sc_safety.h"
#include "sc_window.h"
#include "test/ftest.h"
#include "test/holders_from_repo.h"

#define JOB_LAMP 255
#define JOB_HOLD_MS 3000
#define DEFAULT_FIRST_HOLD_MS 10000
#define MESSAGE_MAX 4096
#define STOCK_PREVIEW_LINES 4795
#define PREVIEW_LINES_WITH_BARCODE_LEAD 5453
#define EXACT_TIE_TOLERANCE 1e-6
#define EDGE_WINDOW_UM 1000
#define SLOWED_DRUM_PASSES_THE_HOLDER_END_BY_MM_MOST 0.01
#define STANDARD_HOLDER "24x217"
#define MEDIUM_HOLDER "3x6x6"
#define MEDIUM_END_LINES_AT_525 3896
#define MEDIUM_PREVIEW_LINES 1979
#define MEDIUM_PREVIEW_LEAD_LINES 334
#define MEDIUM_PREVIEW_RESOLUTION_FIELD 0x0028b0ab
#define PREVIEW_DRUM_STEPS_WITH_THE_LEAD 12500

#define FAULTY_TABLE_FILE "core/test/test_faulty_table.bin"
#define FAULTY_TABLE_HEADER_BYTES 22
#define FAULTY_TABLE_OF_27_ENTRIES_BYTES 318
#define FAULTY_TABLE_OF_192_ENTRIES_BYTES 1968
#define FAULTY_TABLE_TEST_BYTES_MAX 4096

static char last_error[MESSAGE_MAX];
static char g_faulty_pixels_said[MESSAGE_MAX];
static char last_hold_said[MESSAGE_MAX];

static void keep_message(void* context, sc_message_stream stream,
                         const char* text) {
  (void)context;
  if(stream == SC_MESSAGE_ERROR) {
    snprintf(last_error, sizeof last_error, "%s", text);
  }
  if(stream == SC_MESSAGE_OUT && strncmp(text, "holding ", 8) == 0) {
    snprintf(last_hold_said, sizeof last_hold_said, "%s", text);
  }
  if(strncmp(text, "Faul Pixs", 9) == 0) {
    snprintf(g_faulty_pixels_said, sizeof g_faulty_pixels_said, "%s", text);
  }
}

static const sc_message_target KEEP_MESSAGE = {keep_message, NULL};

static char g_sink_trace[512];
static const char* g_last_sink;
static uint32_t g_last_sink_count;

static void flush_sink_trace(void) {
  if(g_last_sink == NULL) return;
  size_t length = strlen(g_sink_trace);
  if(g_last_sink_count == 1) {
    snprintf(g_sink_trace + length, sizeof g_sink_trace - length, "%s ",
             g_last_sink);
  } else {
    snprintf(g_sink_trace + length, sizeof g_sink_trace - length, "%s*%u ",
             g_last_sink, (unsigned)g_last_sink_count);
  }
  g_last_sink = NULL;
  g_last_sink_count = 0;
}

static void note_sink(const char* name) {
  if(g_last_sink != NULL && strcmp(g_last_sink, name) == 0) {
    g_last_sink_count++;
    return;
  }
  flush_sink_trace();
  g_last_sink = name;
  g_last_sink_count = 1;
}

static uint8_t g_table_delivered[FAULTY_TABLE_TEST_BYTES_MAX];
static uint32_t g_table_delivered_bytes;
static bool g_is_table_delivered_null;

static void note_table(void* context, const uint8_t* table, uint32_t length) {
  (void)context;
  CHECK(length <= sizeof g_table_delivered);
  g_is_table_delivered_null = table == NULL;
  g_table_delivered_bytes = length;
  if(table != NULL) memcpy(g_table_delivered, table, length);
  note_sink("faulty_pixels");
}

static int32_t note_calibration_begin(void* context) {
  (void)context;
  note_sink("calibration_begin");
  return 0;
}

static int32_t note_calibration_line(void* context, const uint8_t* line,
                                     uint32_t length) {
  (void)context;
  (void)line;
  (void)length;
  note_sink("calibration_line");
  return 0;
}

static void note_calibration_end(void* context) {
  (void)context;
  note_sink("calibration_end");
}

static int32_t note_image_begin(void* context, int64_t lines,
                                uint16_t block_length) {
  (void)context;
  (void)lines;
  (void)block_length;
  note_sink("image_begin");
  return 0;
}

static int32_t note_image_line(void* context, const uint8_t* line,
                               uint32_t length) {
  (void)context;
  (void)line;
  (void)length;
  note_sink("image_line");
  return 0;
}

static void note_image_end(void* context, int64_t kept, int64_t wanted,
                           uint16_t block_length) {
  (void)context;
  (void)kept;
  (void)wanted;
  (void)block_length;
  note_sink("image_end");
}

static int32_t refuse_scan_begin(void* context, const uint8_t* descriptor,
                                 const sc_scan_result* result) {
  (void)context;
  (void)descriptor;
  (void)result;
  return -1;
}

static sc_scan_sinks g_sinks;
static sc_holder_code_filter g_preview_memory;
static uint8_t g_packet[SC_UPLOAD_PACKET_BYTES];
static io_scanner_handle g_scanner = IO_NO_SCANNER;
static sc_atomic_flag g_abort;

static sc_task_context make_context(int32_t lamp, uint32_t first_hold_ms) {
  sc_task_context context;
  memset(&g_sinks, 0, sizeof g_sinks);
  g_sinks.preview_memory_or_null = &g_preview_memory;
  g_sinks.faulty_pixels = note_table;
  g_sinks.calibration_begin = note_calibration_begin;
  g_sinks.calibration_line = note_calibration_line;
  g_sinks.calibration_end = note_calibration_end;
  g_sinks.image_begin = note_image_begin;
  g_sinks.image_line = note_image_line;
  g_sinks.image_end = note_image_end;
  g_sink_trace[0] = 0;
  g_last_sink = NULL;
  g_last_sink_count = 0;
  memset(&context, 0, sizeof context);
  context.abort_flag_or_null = &g_abort;
  context.lamp_level_or_keep = lamp;
  context.first_hold_ms = first_hold_ms;
  context.lens = &ft_lens_default;
  context.sinks = &g_sinks;
  context.message = &KEEP_MESSAGE;
  context.holder_id = STANDARD_HOLDER;
  return context;
}

static const ft_holder* standard_holder(void) {
  return ft_find_holder(STANDARD_HOLDER);
}

static sc_window make_window(int32_t x_um, int32_t y_um, int32_t w_um,
                             int32_t h_um, int32_t ppi, int32_t bin,
                             int64_t focus_offset) {
  sc_window window;
  window.x_um = x_um;
  window.y_um = y_um;
  window.w_um = w_um;
  window.h_um = h_um;
  window.ppi = ppi;
  window.bin = bin;
  window.focus_offset = focus_offset;
  window.exposure_x100_or_0_for_stock = 0;
  return window;
}

static sc_window with_exposure(sc_window window, int32_t exposure_x100) {
  window.exposure_x100_or_0_for_stock = exposure_x100;
  return window;
}

static sc_window_fields plan(sc_window window) {
  sc_window_fields fields;
  memset(&fields, 0, sizeof fields);
  CHECK(sc_plan_window(&window, &ft_lens_default, standard_holder(), &fields,
                       &KEEP_MESSAGE) == 0);
  return fields;
}

static void expect_plan_refusal_on(const ft_holder* holder, sc_window window,
                                   const char* want) {
  sc_window_fields fields;
  last_error[0] = 0;
  CHECK(sc_plan_window(&window, &ft_lens_default, holder, &fields,
                       &KEEP_MESSAGE) == -1);
  if(strcmp(last_error, want) != 0) {
    fprintf(stderr, "got: %swant: %s", last_error, want);
  }
  CHECK(strcmp(last_error, want) == 0);
}

static void expect_plan_refusal(sc_window window, const char* want) {
  expect_plan_refusal_on(standard_holder(), window, want);
}

static uint32_t compare_first_pixels_with_libft(const ft_holder* holder,
                                                int32_t x_um_most,
                                                int32_t ccd_centre_pixel) {
  ft_lens lens = ft_lens_default;
  lens.ccd_centre_pixel = ccd_centre_pixel;
  static const int32_t BINS[] = {1, 2, 3, 4, 6, 12};
  uint32_t compared = 0;
  for(uint32_t b = 0; b < sizeof BINS / sizeof BINS[0]; b++) {
    for(int32_t scale = 1500; scale <= 6300; scale += 37) {
      if(scale % BINS[b] != 0) continue;
      int32_t ppi = scale / BINS[b];
      if(ppi < SC_WINDOW_PPI_MIN) continue;
      for(int32_t x_um = 0; x_um <= x_um_most; x_um += 613) {
        sc_window window = make_window(x_um, 0, 1000, 1000, ppi, BINS[b], 0);
        sc_window_fields fields;
        if(sc_plan_window(&window, &lens, holder, &fields, NULL) != 0) {
          continue;
        }
        double cx = ft_get_ccd_pixel_from_holder_mm(holder, x_um / 1000.0,
                                                    scale, ccd_centre_pixel);
        double exact = (cx - FT_CCD_PIXEL_AT_WINDOW_X_0) / BINS[b];
        if(fabs(exact - floor(exact) - 0.5) < EXACT_TIE_TOLERANCE) continue;
        CHECK((int64_t)fields.first_pixel == (int64_t)(exact + 0.5));
        compared++;
      }
    }
  }
  return compared;
}

static void check_first_pixel_matches_libft_but_ties_round_up(void) {
  static const int32_t CENTRES[] = {3900, 3995, 4000, 4100};
  for(uint32_t i = 0; i < sizeof CENTRES / sizeof CENTRES[0]; i++) {
    CHECK(compare_first_pixels_with_libft(standard_holder(), 30000,
                                          CENTRES[i]) > 1000);
    CHECK(compare_first_pixels_with_libft(ft_find_holder(MEDIUM_HOLDER), 56000,
                                          CENTRES[i]) > 1000);
  }
}

static double get_window_column_from_libft(const ft_holder* holder,
                                           int32_t x_um, int32_t scale) {
  return ft_get_ccd_pixel_from_holder_mm(holder, x_um / 1000.0, scale,
                                         FT_DEFAULT_CCD_CENTRE_PIXEL) -
         FT_CCD_PIXEL_AT_WINDOW_X_0;
}

static int64_t plan_first_pixel(const ft_holder* holder, int32_t x_um,
                                int32_t w_um, int32_t scale) {
  sc_window window = make_window(x_um, 0, w_um, 1000, scale, 1, 0);
  sc_window_fields fields;
  CHECK(sc_plan_window(&window, &ft_lens_default, holder, &fields, NULL) == 0);
  CHECK(fields.first_pixel + fields.pixels <= FT_CCD_PIXELS_READ);
  return fields.first_pixel;
}

static void check_edges_agree_with_libft(const ft_holder* holder, int32_t scale,
                                         int32_t x_um) {
  double first_mm = 0;
  double last_mm = 0;
  ft_get_holder_ccd_reach_mm(holder, scale, 1, FT_DEFAULT_CCD_CENTRE_PIXEL,
                             &first_mm, &last_mm);
  int32_t reach_first_um = (int32_t)ceil(first_mm * 1000);
  int32_t reach_last_um = (int32_t)floor(last_mm * 1000);
  int32_t from_um = x_um > reach_first_um ? x_um : reach_first_um;
  int32_t width_um = ft_get_holder_width_um(holder);
  int32_t to_um = width_um < reach_last_um ? width_um : reach_last_um;
  int32_t last_um = to_um - EDGE_WINDOW_UM;
  plan_first_pixel(holder, from_um, to_um - from_um, scale);
  CHECK(fabs(plan_first_pixel(holder, from_um, EDGE_WINDOW_UM, scale) -
             get_window_column_from_libft(holder, from_um, scale)) <= 1);
  CHECK(fabs(plan_first_pixel(holder, last_um, EDGE_WINDOW_UM, scale) -
             get_window_column_from_libft(holder, last_um, scale)) <= 1);
}

static void check_both_mappings_agree_at_the_3x6x6_edges(void) {
  const ft_holder* medium = ft_find_holder(MEDIUM_HOLDER);
  check_edges_agree_with_libft(medium, 1500, 0);
  check_edges_agree_with_libft(medium, 2000, 0);
  check_edges_agree_with_libft(medium, 3000, 0);
  check_edges_agree_with_libft(medium, 3460, 460);
  check_edges_agree_with_libft(standard_holder(), 1500, 0);
  check_edges_agree_with_libft(standard_holder(), 2000, 0);
  check_edges_agree_with_libft(standard_holder(), 3150, 0);
  check_edges_agree_with_libft(standard_holder(), 6300, 0);
}

static void check_3x6x6_windows_are_refused_with_the_holder_named(void) {
  const ft_holder* medium = ft_find_holder(MEDIUM_HOLDER);
  expect_plan_refusal_on(medium,
                         make_window(1000, 5000, 57000, 1000, 1000, 0, 0),
                         "window: x+w 58000 um past 3x6x6's 57600 um\n");
  expect_plan_refusal_on(medium,
                         make_window(5000, 5000, 2000, 1000, 4000, 1, 0),
                         "window: optical scale 4000 over 3x6x6's 3524\n");
  expect_plan_refusal_on(medium,
                         make_window(5000, 5000, 2000, 1000, 4000, 0, 0),
                         "window: optical scale 4000 over 3x6x6's 3524\n");
  expect_plan_refusal_on(medium,
                         make_window(5000, 5000, 2000, 1000, 2000, 2, 0),
                         "window: optical scale 4000 over 3x6x6's 3524\n");
  expect_plan_refusal_on(medium,
                         make_window(5000, 5000, 2000, 1000, 1000, 5, 0),
                         "window: bin 5 not usable at 1000 ppi (the optics ppi "
                         "x bin must be 1500..3524)\n");
  expect_plan_refusal_on(medium, make_window(5000, -1, 2000, 1000, 1000, 0, 0),
                         "window: outside the holder area FlexColor scanned "
                         "(x+w <= 57600 um, y+h <= 232000 um)\n");
}

static int32_t check_crop_of_1_mm(const ft_holder* holder, double output_ppi,
                                  double x_across_mm) {
  sc_crop_window crop;
  memset(&crop, 0, sizeof crop);
  crop.output_ppi = output_ppi;
  crop.x_across_mm = x_across_mm;
  crop.y_along_mm = 5;
  crop.w_mm = 1;
  crop.h_mm = 5;
  crop.ccd_steps_or_curve = -1;
  int64_t ccd = 0;
  int64_t lens = 0;
  last_error[0] = 0;
  return sc_check_crop(&crop, &ft_lens_default, holder, &ccd, &lens,
                       &KEEP_MESSAGE);
}

static void check_crop_starts_on_the_first_ccd_pixel_to_the_um(void) {
  static const char* off_the_ccd =
    "crop: window runs off the CCD at this scale\n";
  const ft_holder* medium = ft_find_holder(MEDIUM_HOLDER);
  CHECK(check_crop_of_1_mm(standard_holder(), 6300, 0.807) == 0);
  CHECK(check_crop_of_1_mm(standard_holder(), 6300, 0.806) == -1);
  CHECK(strcmp(last_error, off_the_ccd) == 0);
  CHECK(check_crop_of_1_mm(medium, 3500, 0.705) == 0);
  CHECK(check_crop_of_1_mm(medium, 3500, 0.704) == -1);
  CHECK(strcmp(last_error, off_the_ccd) == 0);
}

static void check_refused_plan_leaves_fields_untouched(void) {
  sc_window_fields fields;
  memset(&fields, 0xAB, sizeof fields);
  sc_window_fields before = fields;
  sc_window window = make_window(0, 5000, 31900, 5000, 6300, 0, 0);
  CHECK(sc_plan_window(&window, &ft_lens_default, standard_holder(), &fields,
                       NULL) == -1);
  CHECK(memcmp(&fields, &before, sizeof fields) == 0);
}

static void pin_ft_scan_window_of_scan_cdb_line_318(void) {
  sc_window_fields fields =
    plan(make_window(10, 2000, 31980, 192000, 1729, 1, 0));
  CHECK(fields.resolution == 17290000);
  CHECK(fields.bin == 1);
  CHECK(fields.first_pixel == 2854);
  CHECK(fields.first_line == 136);
  CHECK(fields.pixels == 2177);
  CHECK(fields.lines == 13070);
  CHECK(fields.ccd == 378336);
  CHECK(fields.lens == 619301);
}

static void pin_ft_scan_focus_crops_of_scan_cdb_lines_8_and_163(void) {
  sc_window_fields fields =
    plan(make_window(1600, 21500, 24400, 1000, 1729, 1, -4300));
  CHECK(fields.first_pixel == 2961);
  CHECK(fields.first_line == 1464);
  CHECK(fields.pixels == 1661);
  CHECK(fields.lines == 68);
  CHECK(fields.ccd == 374036);
  CHECK(fields.lens == 615001);
  fields = plan(make_window(1600, 59500, 24400, 1000, 1729, 1, 4300));
  CHECK(fields.first_line == 4050);
  CHECK(fields.ccd == 382636);
  CHECK(fields.lens == 623601);
}

static void pin_ft_detail_pass_of_detail_cdb_line_8(void) {
  sc_window_fields fields =
    plan(make_window(10, 1000, 31980, 80000, 3150, 1, 0));
  CHECK(fields.resolution == 31500000);
  CHECK(fields.first_pixel == 1901);
  CHECK(fields.first_line == 124);
  CHECK(fields.pixels == 3966);
  CHECK(fields.lines == 9921);
  CHECK(fields.ccd == 462680);
  CHECK(fields.lens == 860813);
}

static uint32_t read_big_endian16(const uint8_t* buffer, uint32_t offset) {
  return ((uint32_t)buffer[offset] << 8) | buffer[offset + 1];
}

static void check_every_flexcolor_template_calibrates_230_lines(void) {
  static const sc_scan_template TEMPLATES[] = {
    SC_TEMPLATE_PREVIEW, SC_TEMPLATE_2000, SC_TEMPLATE_1000, SC_TEMPLATE_3F};
  for(uint32_t index = 0; index < sizeof TEMPLATES / sizeof TEMPLATES[0];
      index++) {
    uint8_t scan[SC_SET_WINDOW_DESCRIPTOR_BYTES];
    uint8_t end[SC_SET_WINDOW_DESCRIPTOR_BYTES];
    sc_copy_scan_template(TEMPLATES[index], scan, end);
    CHECK(read_big_endian16(scan, SC_RUN_CALIBRATION_TOTAL_BE16_OFFSET) ==
          SC_RUN_FLEXCOLOR_CALIBRATION_TOTAL);
  }
}

static void check_every_flexcolor_template_has_bin_times_divider_12(void) {
  static const sc_scan_template TEMPLATES[] = {
    SC_TEMPLATE_PREVIEW, SC_TEMPLATE_2000, SC_TEMPLATE_1000, SC_TEMPLATE_3F};
  for(uint32_t index = 0; index < sizeof TEMPLATES / sizeof TEMPLATES[0];
      index++) {
    uint8_t scan[SC_SET_WINDOW_DESCRIPTOR_BYTES];
    uint8_t end[SC_SET_WINDOW_DESCRIPTOR_BYTES];
    sc_copy_scan_template(TEMPLATES[index], scan, end);
    CHECK(scan[SC_RUN_BIN_OFFSET] * scan[SC_RUN_BIN_DIVIDER_OFFSET] ==
          SC_RUN_BIN_TIMES_BIN_DIVIDER);
  }
}

static void check_idle_window_is_flexcolor_heartbeat_at_9000000(void) {
  uint8_t idle[SC_SET_WINDOW_DESCRIPTOR_BYTES];
  sc_copy_idle_window(idle);
  CHECK(ft_read_big_endian32(idle, SC_RESOLUTION_FIELD_BE32_OFFSET) == 9000000);
}

static void check_cap_lines_never_reads_past_the_window(void) {
  CHECK(sc_cap_lines(0, 100) == 100);
  CHECK(sc_cap_lines(-5, 100) == 100);
  CHECK(sc_cap_lines(101, 100) == 100);
  CHECK(sc_cap_lines(99, 100) == 99);
}

#define PREVIEW_PIXELS 666
#define CROP_2000_PIXELS 630
#define PRESET_2000_PIXELS 1818
#define PREVIEW_BIN 12
#define DMAX_BIN 1

static ft_line_period_setting preview(uint32_t pixels_per_line) {
  ft_line_period_setting setting = {PREVIEW_BIN, pixels_per_line};
  return setting;
}

static bool is_within(uint32_t got, uint32_t want, uint32_t tolerance) {
  return got + tolerance >= want && got <= want + tolerance;
}

static void check_line_period_stretch_follows_the_measured_line_time(void) {
  CHECK(sc_get_line_period_stretch_x10000(0, preview(PREVIEW_PIXELS)) == 10000);
  CHECK(sc_get_line_period_stretch_x10000(2, preview(PREVIEW_PIXELS)) == 10000);
  CHECK(is_within(
    sc_get_line_period_stretch_x10000(64, preview(PREVIEW_PIXELS)), 13057, 30));
  CHECK(
    is_within(sc_get_line_period_stretch_x10000(128, preview(PREVIEW_PIXELS)),
              16250, 30));
  CHECK(
    is_within(sc_get_line_period_stretch_x10000(255, preview(PREVIEW_PIXELS)),
              22463, 70));
  CHECK(
    is_within(sc_get_line_period_stretch_x10000(7, preview(CROP_2000_PIXELS)),
              10240, 10));
}

static void check_line_period_stretch_bound_covers_the_model(void) {
  CHECK(sc_get_line_period_stretch_bound_x10000(
          2, preview(PRESET_2000_PIXELS)) == 10000);
  CHECK(sc_get_line_period_stretch_bound_x10000(3, preview(1)) == 10051);
  for(uint32_t pixels = 1; pixels <= 10000; pixels += 37) {
    for(uint32_t byte = 3; byte <= 255; byte++) {
      uint32_t bound =
        sc_get_line_period_stretch_bound_x10000((uint8_t)byte, preview(pixels));
      CHECK(bound >=
            sc_get_line_period_stretch_x10000((uint8_t)byte, preview(pixels)));
      CHECK(bound >= 10000 + (byte - 2) * 51);
    }
  }
  CHECK(sc_get_line_period_stretch_bound_x10000(255, preview(PREVIEW_PIXELS)) >=
        22700);
  CHECK(sc_get_line_period_stretch_x10000(255, preview(PRESET_2000_PIXELS)) >
        40000);
}

static void check_exposure_finds_the_line_period_byte_for_the_width(void) {
  uint8_t byte = 0;
  CHECK(sc_find_line_period_byte_for_exposure(0, preview(PREVIEW_PIXELS),
                                              &byte) == 0);
  CHECK(byte == 2);
  CHECK(sc_find_line_period_byte_for_exposure(100, preview(PREVIEW_PIXELS),
                                              &byte) == 0);
  CHECK(byte == 2);
  CHECK(sc_find_line_period_byte_for_exposure(200, preview(PRESET_2000_PIXELS),
                                              &byte) == 0);
  CHECK(is_within(
    sc_get_line_period_stretch_x10000(byte, preview(PRESET_2000_PIXELS)), 20000,
    70));
  CHECK(sc_find_line_period_byte_for_exposure(225, preview(PREVIEW_PIXELS),
                                              &byte) == 0);
  CHECK(
    is_within(sc_get_line_period_stretch_x10000(byte, preview(PREVIEW_PIXELS)),
              22500, 70));
  CHECK(sc_find_line_period_byte_for_exposure(226, preview(PRESET_2000_PIXELS),
                                              &byte) == -1);
  CHECK(sc_find_line_period_byte_for_exposure(225, preview(100), &byte) == -1);
}

static sc_drum_travel preview_travel(uint8_t line_period_byte) {
  sc_drum_travel travel;
  travel.first_line = 0;
  travel.lines_the_drum_starts_before_line_0 = 658;
  travel.window_lines = PREVIEW_LINES_WITH_BARCODE_LEAD;
  travel.line_period_setting = preview(PREVIEW_PIXELS);
  travel.resolution_field_ppi_x10000 = 5250000;
  travel.line_period_byte = line_period_byte;
  travel.holder_end_lines = STOCK_PREVIEW_LINES;
  travel.lines_the_slowed_fields_may_round_past_the_end = 0;
  return travel;
}

static void check_holder_fit_stops_at_the_3x6x6_end(void) {
  uint32_t lines = 0;
  sc_drum_travel travel = preview_travel(2);
  travel.lines_the_drum_starts_before_line_0 = 0;
  travel.holder_end_lines =
    ft_get_holder_end_lines(ft_find_holder(MEDIUM_HOLDER), 5250000);
  CHECK(travel.holder_end_lines == MEDIUM_END_LINES_AT_525);
  travel.window_lines = MEDIUM_END_LINES_AT_525;
  CHECK(sc_fit_window_in_holder(&travel, &lines, NULL) == 0);
  CHECK(lines == MEDIUM_END_LINES_AT_525);
  travel.window_lines = MEDIUM_END_LINES_AT_525 + 1;
  CHECK(sc_fit_window_in_holder(&travel, &lines, NULL) == -1);
}

static void check_window_past_the_3x6x6_end_is_refused(void) {
  const ft_holder* medium = ft_find_holder(MEDIUM_HOLDER);
  sc_window past = make_window(5000, 150000, 5000, 39000, 1000, 0, 0);
  sc_window_fields fields;
  last_error[0] = 0;
  CHECK(sc_plan_window(&past, &ft_lens_default, medium, &fields,
                       &KEEP_MESSAGE) == -1);
  CHECK(strcmp(last_error,
               "window: lines 5906..7441 past the holder end (7421 lines at "
               "1000 ppi)\n") == 0);
  CHECK(sc_plan_window(&past, &ft_lens_default, standard_holder(), &fields,
                       &KEEP_MESSAGE) == 0);
}

static bool plan_a_box(const ft_holder* holder, int32_t y_um, int32_t end_um,
                       int32_t ppi, sc_window_fields* fields) {
  sc_window box = make_window(5000, y_um, 5000, end_um - y_um, ppi, 0, 0);
  last_error[0] = 0;
  return sc_plan_window(&box, &ft_lens_default, holder, fields,
                        &KEEP_MESSAGE) == 0;
}

static void check_boxes_at_the_holder_end_reach_its_last_line(
  const ft_holder* holder) {
  int32_t end_um = ft_get_holder_end_um(holder);
  int32_t ppi_most = (int32_t)ft_get_holder_scale_ceiling_ppi(holder);
  for(int32_t ppi = SC_WINDOW_PPI_MIN; ppi <= ppi_most; ppi++) {
    int64_t last_line = ft_get_holder_end_lines(
      holder, (uint32_t)ppi * FT_RESOLUTION_FIELD_PER_PPI);
    for(int32_t y_um = 0; y_um < end_um - 1000; y_um += 7919) {
      sc_window_fields fields;
      CHECK(plan_a_box(holder, y_um, end_um, ppi, &fields));
      CHECK((int64_t)fields.first_line + fields.lines == last_line);
    }
  }
}

static void check_a_box_at_the_holder_end_scans_at_every_ppi(void) {
  check_boxes_at_the_holder_end_reach_its_last_line(standard_holder());
  check_boxes_at_the_holder_end_reach_its_last_line(
    ft_find_holder(MEDIUM_HOLDER));
  sc_window_fields whole;
  CHECK(plan_a_box(ft_find_holder(MEDIUM_HOLDER), 0, 188500, 3461, &whole));
  CHECK(whole.first_line == 0);
  CHECK(whole.lines == 25684);
}

static void check_a_box_just_past_the_holder_end_is_not_trimmed(void) {
  const ft_holder* medium = ft_find_holder(MEDIUM_HOLDER);
  sc_window_fields fields;
  CHECK(plan_a_box(medium, 0, 188501, 3461, &fields) == false);
  CHECK(strcmp(last_error,
               "window: lines 0..25685 past the holder end (25684 lines at "
               "3461 ppi)\n") == 0);
}

static void check_a_sliver_on_the_holder_end_rounds_to_no_lines(void) {
  sc_window_fields fields;
  CHECK(plan_a_box(ft_find_holder(MEDIUM_HOLDER), 188496, 188500, 3461,
                   &fields) == false);
  CHECK(strcmp(last_error, "window: h 4 um rounds to 0 lines at 3461 ppi\n") ==
        0);
}

static void check_holder_fit_caps_a_stretched_window(void) {
  uint32_t lines = 0;
  sc_drum_travel travel = preview_travel(2);
  CHECK(sc_fit_window_in_holder(&travel, &lines, NULL) == 0);
  CHECK(lines == PREVIEW_LINES_WITH_BARCODE_LEAD);
  travel = preview_travel(255);
  CHECK(sc_fit_window_in_holder(&travel, &lines, NULL) == 0);
  uint32_t bound =
    sc_get_line_period_stretch_bound_x10000(255, preview(PREVIEW_PIXELS));
  CHECK(lines == PREVIEW_LINES_WITH_BARCODE_LEAD * 10000ull / bound);
  CHECK(lines < 2380);
  travel.line_period_setting = preview(PRESET_2000_PIXELS);
  CHECK(sc_fit_window_in_holder(&travel, &lines, NULL) == 0);
  CHECK(lines < 1300);
  travel = preview_travel(2);
  travel.first_line = 1;
  CHECK(sc_fit_window_in_holder(&travel, &lines, NULL) == -1);
  travel = preview_travel(2);
  travel.lines_the_drum_starts_before_line_0 = 0;
  CHECK(sc_fit_window_in_holder(&travel, &lines, NULL) == -1);
}

static void check_bin_rule_takes_only_divisors_of_12(void) {
  CHECK(sc_is_bin_dividing_12(12));
  CHECK(sc_is_bin_dividing_12(6));
  CHECK(sc_is_bin_dividing_12(5) == false);
  CHECK(sc_is_bin_dividing_12(8) == false);
  CHECK(sc_is_bin_dividing_12(0) == false);
}

static void check_exposure_plans_a_slower_drum(void) {
  sc_window stock = make_window(5000, 60000, 24000, 36000, 2000, DMAX_BIN, 0);
  sc_window_fields at_stock = plan(stock);
  CHECK(at_stock.line_period_byte_or_0_to_leave_it == 0);
  CHECK(at_stock.is_drum_slowed_to_the_line_period == false);
  sc_window_fields at_100 = plan(with_exposure(stock, 100));
  CHECK(at_100.is_drum_slowed_to_the_line_period == false);
  sc_window_fields longer = plan(with_exposure(stock, 200));
  CHECK(longer.is_drum_slowed_to_the_line_period);
  CHECK(longer.line_period_byte_or_0_to_leave_it > 2);
  CHECK(longer.resolution == at_stock.resolution);
  CHECK(longer.first_line == at_stock.first_line);
  CHECK(longer.lines == at_stock.lines);
  CHECK(longer.pixels == at_stock.pixels);
  expect_plan_refusal(with_exposure(stock, 99),
                      "window: exposure x0.99 is outside the measured line "
                      "times (x1.00..x2.25 at bin 1, 1889..7992 px; this "
                      "window: bin 1, 1890 px)\n");
  expect_plan_refusal(with_exposure(stock, 223),
                      "window: exposure x2.23 is outside the measured line "
                      "times (x1.00..x2.25 at bin 1, 1889..7992 px; this "
                      "window: bin 1, 1890 px)\n");
  expect_plan_refusal(
    with_exposure(make_window(5000, 60000, 24000, 36000, 2000, 3, 0), 150),
    "window: exposure x1.50 is outside the measured line times "
    "(x1.00..x2.25 at bin 1, 1889..7992 px; this window: bin 3, 1890 px)\n");
  sc_window fine = make_window(5000, 60000, 16000, 36000, 3150, DMAX_BIN, 0);
  expect_plan_refusal(with_exposure(fine, 222),
                      "window: a x2.2210 slower drum needs 6996 ppi in the "
                      "resolution field, past the 6300 ppi the firmware was "
                      "ever given\n");
}

static sc_window with_most_exposure_up_to(sc_window window,
                                          int32_t exposure_x100) {
  sc_window_fields stock = plan(window);
  int32_t reach = (int32_t)ft_find_exposure_reach_x100(
    (uint32_t)window.ppi, sc_get_window_line_period_setting(&stock));
  return with_exposure(window, reach < exposure_x100 ? reach : exposure_x100);
}

static double get_mm_the_slowed_drum_passes_the_holder_end(
  const ft_holder* holder, const sc_window_fields* fields) {
  uint32_t stretch = sc_get_line_period_stretch_x10000(
    fields->line_period_byte_or_0_to_leave_it,
    sc_get_window_line_period_setting(fields));
  double lines =
    ft_get_stretched_drum_field(fields->first_line, stretch) +
    fields->lines * (stretch / (double)SC_LINE_PERIOD_STRETCH_ONE_X10000);
  double ppi = ft_get_stretched_drum_field(fields->resolution, stretch) /
               (double)FT_RESOLUTION_FIELD_PER_PPI;
  return lines / ppi * 25.4 - holder->end_mm;
}

static void check_a_slowed_box_at_the_holder_end_keeps_every_line(void) {
  static const int32_t EXPOSURES[] = {120, 145, 170, 222};
  const ft_holder* holder = standard_holder();
  int32_t end_um = ft_get_holder_end_um(holder);
  uint32_t slowed_count = 0;
  double furthest_mm = 0;
  for(int32_t ppi = 2000; ppi <= SC_WINDOW_PPI_MAX; ppi += 7) {
    int64_t last_line = ft_get_holder_end_lines(
      holder, (uint32_t)ppi * FT_RESOLUTION_FIELD_PER_PPI);
    for(int32_t y_um = 0; y_um < end_um - 1000; y_um += 7919) {
      for(uint32_t index = 0; index < sizeof EXPOSURES / sizeof EXPOSURES[0];
          index++) {
        sc_window_fields fields = plan(with_most_exposure_up_to(
          make_window(4000, y_um, 24100, end_um - y_um, ppi, DMAX_BIN, 0),
          EXPOSURES[index]));
        CHECK((int64_t)fields.first_line + fields.lines == last_line);
        if(fields.is_drum_slowed_to_the_line_period == false) continue;
        slowed_count++;
        double passed_mm =
          get_mm_the_slowed_drum_passes_the_holder_end(holder, &fields);
        if(passed_mm > furthest_mm) furthest_mm = passed_mm;
      }
    }
  }
  CHECK(slowed_count > 10000);
  CHECK(furthest_mm < SLOWED_DRUM_PASSES_THE_HOLDER_END_BY_MM_MOST);
}

static void check_a_slowed_box_past_the_holder_end_is_refused(void) {
  expect_plan_refusal_on(
    ft_find_holder(MEDIUM_HOLDER),
    with_exposure(make_window(460, 131493, 57130, 57008, 3461, DMAX_BIN, 0),
                  170),
    "window: lines 17917..25685 past the holder end (25684 lines at 3461 "
    "ppi)\n");
}

static void check_a_longer_line_on_an_unslowed_drum_is_capped(void) {
  ft_line_period_setting dmax = {DMAX_BIN, 7784};
  uint32_t stretch = sc_get_line_period_stretch_x10000(254, dmax);
  CHECK(is_within(stretch, 22200, 100));
  sc_drum_travel travel = preview_travel(254);
  travel.lines_the_drum_starts_before_line_0 = 0;
  travel.line_period_setting = dmax;
  travel.resolution_field_ppi_x10000 = 34610000;
  travel.holder_end_lines = 25684;
  travel.window_lines = 25684;
  uint32_t lines = 0;
  CHECK(sc_fit_window_in_holder(&travel, &lines, NULL) == 0);
  CHECK(lines == 25684ull * 10000 / stretch);
  travel.window_lines = lines + 1;
  CHECK(sc_fit_window_in_holder(&travel, &lines, NULL) == 0);
  CHECK(lines == travel.window_lines - 1);
}

static void test_pins(void) {
  CHECK(FT_CCD_PIXEL_AT_WINDOW_X_0 == 144.0);
  pin_ft_scan_window_of_scan_cdb_line_318();
  pin_ft_scan_focus_crops_of_scan_cdb_lines_8_and_163();
  pin_ft_detail_pass_of_detail_cdb_line_8();
  check_every_flexcolor_template_calibrates_230_lines();
  check_every_flexcolor_template_has_bin_times_divider_12();
  check_idle_window_is_flexcolor_heartbeat_at_9000000();
  check_cap_lines_never_reads_past_the_window();
  check_line_period_stretch_follows_the_measured_line_time();
  check_line_period_stretch_bound_covers_the_model();
  check_exposure_finds_the_line_period_byte_for_the_width();
  check_exposure_plans_a_slower_drum();
  check_a_slowed_box_at_the_holder_end_keeps_every_line();
  check_a_slowed_box_past_the_holder_end_is_refused();
  check_a_longer_line_on_an_unslowed_drum_is_capped();
  check_holder_fit_caps_a_stretched_window();
  check_holder_fit_stops_at_the_3x6x6_end();
  check_window_past_the_3x6x6_end_is_refused();
  check_a_box_at_the_holder_end_scans_at_every_ppi();
  check_a_box_just_past_the_holder_end_is_not_trimmed();
  check_a_sliver_on_the_holder_end_rounds_to_no_lines();
  check_bin_rule_takes_only_divisors_of_12();

  sc_window_fields fields =
    plan(make_window(5000, 5000, 5000, 5000, 1000, 0, 0));
  CHECK(fields.resolution == 10000000);
  CHECK(fields.bin == 6);
  CHECK(fields.first_pixel == 197);
  CHECK(fields.first_line == 197);
  CHECK(fields.pixels == 197);
  CHECK(fields.lines == 197);
  CHECK(fields.ccd == 285187);
  CHECK(fields.lens == 998540);

  fields = plan(make_window(1200, 38500, 24600, 37000, 3200, 1, -1180));
  CHECK(fields.first_pixel == 2018);
  CHECK(fields.first_line == 4850);
  CHECK(fields.pixels == 3099);
  CHECK(fields.lines == 4661);

  fields = plan(make_window(5000, 0, 1000, 1000, 2500, 1, 0));
  CHECK(fields.first_pixel == 2828);

  fields = plan(make_window(25781, 0, 1000, 1000, 3750, 1, 0));
  CHECK(fields.first_pixel == 5306);
  fields = plan(make_window(5000, 4095, 1000, 1000, 2540, 0, 0));
  CHECK(fields.bin == 2);
  CHECK(fields.first_line == 410);

  check_first_pixel_matches_libft_but_ties_round_up();
  check_both_mappings_agree_at_the_3x6x6_edges();
  check_3x6x6_windows_are_refused_with_the_holder_named();
  check_refused_plan_leaves_fields_untouched();
  check_crop_starts_on_the_first_ccd_pixel_to_the_um();

  expect_plan_refusal(make_window(5000, 5000, 5000, 5000, 524, 0, 0),
                      "window: ppi 525..6300\n");
  expect_plan_refusal(make_window(0, 5000, 32001, 5000, 1000, 0, 0),
                      "window: x+w 32001 um past 24x217's 32000 um\n");
  expect_plan_refusal(make_window(5000, 231000, 5000, 1001, 1000, 0, 0),
                      "window: outside the holder area FlexColor scanned "
                      "(x+w <= 32000 um, y+h <= 232000 um)\n");
  expect_plan_refusal(make_window(5000, 5000, 5000, 5000, 1000, 5, 0),
                      "window: bin 5 not usable at 1000 ppi (the optics ppi x "
                      "bin must be 1500..6300)\n");
  expect_plan_refusal(make_window(1600, 21500, 24400, 1000, 1729, 1, 2000000),
                      "window: focus offset 2000000 out of range\n");
  expect_plan_refusal(make_window(1600, 21500, 24400, 1000, 1729, 1, 100000),
                      "CCD/lens 478336/719301 outside the safe range (CCD "
                      "56674..476000, lens 217000..1018000, lens - CCD >= "
                      "150000)\n");
  expect_plan_refusal(make_window(0, 5000, 31900, 5000, 6300, 0, 0),
                      "window: runs off the CCD at this scale\n");

  sc_crop_window crop;
  memset(&crop, 0, sizeof crop);
  crop.output_ppi = 1000;
  crop.x_across_mm = 5;
  crop.y_along_mm = 5;
  crop.w_mm = 5;
  crop.h_mm = 5;
  crop.ccd_steps_or_curve = -1;
  int64_t ccd = 0;
  int64_t lens = 0;
  CHECK(sc_check_crop(&crop, &ft_lens_default, standard_holder(), &ccd, &lens,
                      &KEEP_MESSAGE) == 0);
  crop.w_mm = 0.001;
  last_error[0] = 0;
  CHECK(sc_check_crop(&crop, &ft_lens_default, standard_holder(), &ccd, &lens,
                      &KEEP_MESSAGE) == -1);
  CHECK(strcmp(last_error,
               "crop: w 0.001 mm rounds to 0 pixels at 1000 "
               "ppi\n") == 0);
  crop.w_mm = 5;
  crop.h_mm = 0.012;
  last_error[0] = 0;
  CHECK(sc_check_crop(&crop, &ft_lens_default, standard_holder(), &ccd, &lens,
                      &KEEP_MESSAGE) == -1);
  CHECK(strcmp(last_error,
               "crop: h 0.012 mm rounds to 0 lines at 1000 "
               "ppi\n") == 0);
  crop.h_mm = 5;
  crop.x_across_mm = 50;
  crop.w_mm = 7;
  const ft_holder* medium = ft_find_holder(MEDIUM_HOLDER);
  CHECK(sc_check_crop(&crop, &ft_lens_default, medium, &ccd, &lens,
                      &KEEP_MESSAGE) == 0);
  crop.x_across_mm = 51;
  CHECK(sc_check_crop(&crop, &ft_lens_default, medium, &ccd, &lens,
                      &KEEP_MESSAGE) == -1);
}

static char* read_file(const char* path, long* length);

static void check_only_the_inquiry_was_sent(void) {
  long length = 0;
  char* log = read_file(getenv("FTIO_FAKE_LOG"), &length);
  CHECK(log != NULL);
  CHECK(log != NULL && length > 0 && strchr(log, '\n') == log + length - 1);
  free(log);
}

static void check_said(const char* want) {
  if(strcmp(last_error, want) != 0) {
    fprintf(stderr, "got: %swant: %s", last_error, want);
  }
  CHECK(strcmp(last_error, want) == 0);
}

static void expect_window_refused_unsent(sc_window window, const char* want) {
  sc_task_context context = make_context(JOB_LAMP, 0);
  sc_scan_result result;
  last_error[0] = 0;
  CHECK(sc_scan_window(g_scanner, &window, 0, JOB_HOLD_MS, &context, &result) ==
        SC_WINDOW_REFUSED);
  CHECK(result.has_image_flood_run == false);
  check_said(want);
  check_only_the_inquiry_was_sent();
}

static void expect_fields_refused_unsent(sc_window_fields fields,
                                         const char* want) {
  sc_task_context context = make_context(JOB_LAMP, 0);
  sc_scan_result result;
  sc_fields_scan scan;
  memset(&scan, 0, sizeof scan);
  scan.name = "crop";
  scan.what = "synthesized crop";
  scan.fields = fields;
  scan.hold_ms = JOB_HOLD_MS;
  last_error[0] = 0;
  CHECK(sc_scan_fields(g_scanner, &scan, &context, &result) == -1);
  CHECK(result.has_image_flood_run == false);
  check_said(want);
  check_only_the_inquiry_was_sent();
}

#define HOLDER_REFUSAL                                 \
  "window: outside the holder area FlexColor scanned " \
  "(x+w <= 32000 um, y+h <= 232000 um)\n"
#define SAFE_RANGE                               \
  " outside the safe range (CCD 56674..476000, " \
  "lens 217000..1018000, lens - CCD >= 150000)\n"

static void check_lamp_above_255_is_refused_at_every_entry(
  const sc_window_fields* good) {
  sc_task_context context = make_context(256, 0);
  sc_scan_result result;
  sc_window window = make_window(5000, 5000, 5000, 5000, 1000, 0, 0);
  const char* lamp_refusal = "lamp 256 outside 0..255 (< 0 keeps it)\n";
  last_error[0] = 0;
  CHECK(sc_scan_window(g_scanner, &window, 0, JOB_HOLD_MS, &context, &result) ==
        SC_WINDOW_REFUSED);
  check_said(lamp_refusal);
  check_only_the_inquiry_was_sent();
  last_error[0] = 0;
  CHECK(sc_scan_preview(g_scanner, 0, 0, &context, &result) ==
        SC_WINDOW_REFUSED);
  check_said(lamp_refusal);
  check_only_the_inquiry_was_sent();
  sc_fields_scan scan;
  memset(&scan, 0, sizeof scan);
  scan.name = "crop";
  scan.what = "synthesized crop";
  scan.fields = *good;
  last_error[0] = 0;
  CHECK(sc_scan_fields(g_scanner, &scan, &context, &result) == -1);
  check_said(lamp_refusal);
  check_only_the_inquiry_was_sent();
  uint8_t descriptor[SC_SET_WINDOW_DESCRIPTOR_BYTES];
  uint8_t end[SC_SET_WINDOW_DESCRIPTOR_BYTES];
  sc_copy_scan_template(SC_TEMPLATE_2000, descriptor, end);
  sc_scan_request request;
  memset(&request, 0, sizeof request);
  request.name = "crop";
  request.what = "synthesized crop";
  request.scan_descriptor = descriptor;
  request.end_descriptor = end;
  request.ccd_steps_or_keep = SC_RUN_KEEP_DESCRIPTOR_VALUE;
  request.start_line_or_keep = SC_RUN_KEEP_DESCRIPTOR_VALUE;
  last_error[0] = 0;
  CHECK(sc_scan_unchecked_descriptor(g_scanner, &request, &context, &result) ==
        -1);
  check_said(lamp_refusal);
  check_only_the_inquiry_was_sent();
}

static void check_aborted_task_starts_no_scan(void) {
  sc_task_context context = make_context(JOB_LAMP, 0);
  sc_scan_result result;
  sc_window window = make_window(5000, 5000, 5000, 5000, 1000, 0, 0);
  sc_atomic_flag_set(&g_abort);
  CHECK(sc_scan_window(g_scanner, &window, 0, JOB_HOLD_MS, &context, &result) ==
        SC_WINDOW_FAILED);
  sc_atomic_flag_clear(&g_abort);
  check_only_the_inquiry_was_sent();
}

static void check_refusing_scan_begin_sends_nothing(void) {
  sc_task_context context = make_context(JOB_LAMP, 0);
  sc_scan_result result;
  sc_window window = make_window(5000, 5000, 5000, 5000, 1000, 0, 0);
  g_sinks.scan_begin = refuse_scan_begin;
  CHECK(sc_scan_window(g_scanner, &window, 0, JOB_HOLD_MS, &context, &result) ==
        SC_WINDOW_FAILED);
  check_only_the_inquiry_was_sent();
}

static void expect_raw_bin_byte_refused_unsent(uint8_t bin, const char* want) {
  sc_task_context context = make_context(JOB_LAMP, 0);
  sc_scan_result result;
  uint8_t scan[SC_SET_WINDOW_DESCRIPTOR_BYTES];
  uint8_t end[SC_SET_WINDOW_DESCRIPTOR_BYTES];
  sc_copy_scan_template(SC_TEMPLATE_2000, scan, end);
  scan[SC_RUN_BIN_OFFSET] = bin;
  sc_scan_request request;
  memset(&request, 0, sizeof request);
  request.name = "raw";
  request.what = "patched bin byte";
  request.scan_descriptor = scan;
  request.end_descriptor = end;
  request.ccd_steps_or_keep = SC_RUN_KEEP_DESCRIPTOR_VALUE;
  request.lamp_level_or_keep = SC_RUN_KEEP_DESCRIPTOR_VALUE;
  request.start_line_or_keep = SC_RUN_KEEP_DESCRIPTOR_VALUE;
  last_error[0] = 0;
  CHECK(sc_scan_unchecked_descriptor(g_scanner, &request, &context, &result) ==
        -1);
  check_said(want);
  check_only_the_inquiry_was_sent();
}

static void load_holders_with_a_broken_3x6x6(void) {
  static const char BROKEN[] =
    "{\"label\": \"3x6x6\", \"ppi\": 266.6667, \"end_mm\": 1890, "
    "\"width_mm\": 57.6}";
  ft_holder_file files[2];
  files[0].name = STANDARD_HOLDER ".json";
  files[0].bytes = ft_get_holder_text(STANDARD_HOLDER, &files[0].length);
  files[1].name = MEDIUM_HOLDER ".json";
  files[1].bytes = (const uint8_t*)BROKEN;
  files[1].length = sizeof BROKEN - 1;
  CHECK(files[0].bytes != NULL);
  CHECK(ft_load_holders(files, 2) == 0);
}

static void check_invalid_holder_definition_sends_nothing(void) {
  sc_task_context context = make_context(JOB_LAMP, 0);
  context.holder_id = MEDIUM_HOLDER;
  sc_scan_result result;
  sc_window window = make_window(5000, 5000, 5000, 5000, 1000, 0, 0);
  load_holders_with_a_broken_3x6x6();
  last_error[0] = 0;
  CHECK(sc_scan_preview(g_scanner, 0, 0, &context, &result) ==
        SC_WINDOW_INVALID_HOLDER);
  check_said("holder definition 3x6x6: end_mm 1890 over 232\n");
  check_only_the_inquiry_was_sent();
  last_error[0] = 0;
  CHECK(sc_scan_window(g_scanner, &window, 0, JOB_HOLD_MS, &context, &result) ==
        SC_WINDOW_INVALID_HOLDER);
  check_said("holder definition 3x6x6: end_mm 1890 over 232\n");
  check_only_the_inquiry_was_sent();
  context.holder_id = "nope";
  last_error[0] = 0;
  CHECK(sc_scan_window(g_scanner, &window, 0, JOB_HOLD_MS, &context, &result) ==
        SC_WINDOW_INVALID_HOLDER);
  check_said("holder definition nope: unknown\n");
  check_only_the_inquiry_was_sent();
  load_repo_holders();
}

static void test_refused_window_sends_nothing(void) {
  expect_window_refused_unsent(
    make_window(1600, 21500, 24400, 1000, 1729, 1, 100000),
    "CCD/lens 478336/719301" SAFE_RANGE);
  check_invalid_holder_definition_sends_nothing();
  expect_window_refused_unsent(make_window(0, 5000, 31900, 5000, 6300, 0, 0),
                               "window: runs off the CCD at this scale\n");

  expect_window_refused_unsent(make_window(-1, 5000, 5000, 5000, 1000, 0, 0),
                               HOLDER_REFUSAL);
  expect_window_refused_unsent(make_window(5000, -1, 5000, 5000, 1000, 0, 0),
                               HOLDER_REFUSAL);
  expect_window_refused_unsent(make_window(5000, 5000, 0, 5000, 1000, 0, 0),
                               HOLDER_REFUSAL);
  expect_window_refused_unsent(make_window(5000, 5000, -5, 5000, 1000, 0, 0),
                               HOLDER_REFUSAL);
  expect_window_refused_unsent(make_window(5000, 5000, 5000, 0, 1000, 0, 0),
                               HOLDER_REFUSAL);
  expect_window_refused_unsent(make_window(5000, 5000, 5000, -5, 1000, 0, 0),
                               HOLDER_REFUSAL);
  expect_window_refused_unsent(
    make_window(5000, 5000, 5000, 24, 525, 0, 0),
    "window: h 24 um rounds to 0 lines at 525 ppi\n");
  expect_window_refused_unsent(
    make_window(5000, 5000, 1, 5000, 1000, 0, 0),
    "window: w 1 um rounds to 0 pixels at 1000 ppi\n");
  expect_window_refused_unsent(make_window(5000, 5000, 5000, 5000, 6301, 0, 0),
                               "window: ppi 525..6300\n");
  expect_window_refused_unsent(make_window(5000, 5000, 5000, 5000, 524, 0, 0),
                               "window: ppi 525..6300\n");
  expect_window_refused_unsent(
    make_window(5000, 5000, 5000, 5000, 1000, -1, 0),
    "window: bin -1 not usable at 1000 ppi (the optics ppi x bin "
    "must be 1500..6300)\n");
  expect_window_refused_unsent(
    make_window(5000, 5000, 5000, 5000, 1000, 5, 0),
    "window: bin 5 not usable at 1000 ppi (the optics ppi x bin "
    "must be 1500..6300)\n");
  expect_window_refused_unsent(
    make_window(5000, 5000, 5000, 5000, 1000, 0, 1018000),
    "CCD/lens 1303187/2016540" SAFE_RANGE);
  expect_window_refused_unsent(
    make_window(5000, 5000, 5000, 5000, 1000, 0, -1018000),
    "CCD/lens -732813/-19460" SAFE_RANGE);
  expect_window_refused_unsent(
    make_window(5000, 5000, 5000, 5000, 1000, 0, 1018001),
    "window: focus offset 1018001 out of range\n");
  expect_window_refused_unsent(
    make_window(5000, 5000, 5000, 5000, 1000, 0, -1018001),
    "window: focus offset -1018001 out of range\n");

  sc_window_fields good = plan(make_window(5000, 5000, 5000, 5000, 1000, 0, 0));
  sc_window_fields fields = good;
  fields.bin = 0;
  expect_fields_refused_unsent(fields,
                               "crop: bin 0 is not one of 1, 2, 3, 4, 6, 12\n");
  fields.bin = 5;
  expect_fields_refused_unsent(fields,
                               "crop: bin 5 is not one of 1, 2, 3, 4, 6, 12\n");
  fields.bin = 24;
  expect_fields_refused_unsent(
    fields, "crop: bin 24 is not one of 1, 2, 3, 4, 6, 12\n");
  fields = good;
  fields.pixels = 0;
  expect_fields_refused_unsent(fields, "crop: 0 pixels per line\n");
  fields = good;
  fields.lines = 0;
  expect_fields_refused_unsent(fields, "crop: 0 lines\n");
  fields = good;
  fields.pixels = 10001;
  expect_fields_refused_unsent(fields, "crop: line too long for one ReadExt\n");
  fields = good;
  fields.ccd = 1020000;
  fields.lens = 997296;
  expect_fields_refused_unsent(fields, "CCD/lens 1020000/997296" SAFE_RANGE);
  fields = good;
  fields.ccd = -1;
  expect_fields_refused_unsent(fields, "CCD/lens -1/998540" SAFE_RANGE);

  check_lamp_above_255_is_refused_at_every_entry(&good);
  check_aborted_task_starts_no_scan();
  check_refusing_scan_begin_sends_nothing();
  expect_raw_bin_byte_refused_unsent(
    8, "raw: bin byte 8 is not one of 1, 2, 3, 4, 6, 12\n");
  expect_raw_bin_byte_refused_unsent(
    5, "raw: bin byte 5 is not one of 1, 2, 3, 4, 6, 12\n");
}

static void test_scan(void) {
  static const int64_t OFFSETS[] = {-4300, -2150, 0, 2150, 4300};
  static const int32_t BANDS_UM[] = {21500, 59500};
  sc_task_context context = make_context(JOB_LAMP, 0);
  sc_scan_result result;
  for(uint32_t band = 0; band < 2; band++) {
    for(uint32_t index = 0; index < 5; index++) {
      sc_window crop =
        make_window(1600, BANDS_UM[band], 24400, 1000, 1729, 1, OFFSETS[index]);
      CHECK(sc_scan_window(g_scanner, &crop, 0, JOB_HOLD_MS, &context,
                           &result) == SC_WINDOW_SCANNED);
    }
  }
  sc_window window = make_window(10, 2000, 31980, 192000, 1729, 1, 0);
  CHECK(sc_scan_window(g_scanner, &window, 0, JOB_HOLD_MS, &context, &result) ==
        SC_WINDOW_SCANNED);
  CHECK(result.kept_lines == 13070);
}

static void check_only_the_preview_tries_a_holder_code(
  const sc_scan_result* window_scan) {
  CHECK(window_scan->holder_code_outcome == FT_HOLDER_CODE_NOT_TRIED);
}

static void test_detail(void) {
  sc_task_context context = make_context(JOB_LAMP, 0);
  sc_scan_result result;
  sc_window window = make_window(10, 1000, 31980, 80000, 3150, 1, 0);
  CHECK(sc_scan_window(g_scanner, &window, 0, JOB_HOLD_MS, &context, &result) ==
        SC_WINDOW_SCANNED);
  CHECK(result.kept_lines == 9921);
  check_only_the_preview_tries_a_holder_code(&result);
}

#define EVENTS_MAX 256
static ft_progress g_events[EVENTS_MAX];
static uint32_t g_event_count;

static void keep_progress(void* context, const ft_progress* event) {
  (void)context;
  if(g_event_count < EVENTS_MAX) g_events[g_event_count] = *event;
  g_event_count++;
}

static void check_calibration_then_image_progress(
  const int64_t (*calibration)[2], uint32_t calibration_count,
  int64_t image_total) {
  CHECK(g_event_count > calibration_count && g_event_count <= EVENTS_MAX);
  for(uint32_t i = 0; i < calibration_count && i < g_event_count; i++) {
    CHECK(g_events[i].type == FT_PROGRESS_CALIBRATION);
    CHECK(g_events[i].step == calibration[i][0]);
    CHECK(g_events[i].total == calibration[i][1]);
  }
  for(uint32_t i = calibration_count; i < g_event_count && i < EVENTS_MAX;
      i++) {
    CHECK(g_events[i].type == FT_PROGRESS_LINES);
    CHECK(g_events[i].total == image_total);
  }
  if(g_event_count <= EVENTS_MAX) {
    CHECK(g_events[g_event_count - 1].step == image_total);
  }
}

static const int64_t CALIBRATION_EVENTS_EVERY_50_OF_200_THEN_50[][2] = {
  {50, 200}, {100, 200}, {150, 200}, {200, 200}, {50, 50}};
#define CALIBRATION_EVENT_COUNT                        \
  (sizeof CALIBRATION_EVENTS_EVERY_50_OF_200_THEN_50 / \
   sizeof CALIBRATION_EVENTS_EVERY_50_OF_200_THEN_50[0])

static void test_a_preview_without_its_memory_is_refused_unsent(void) {
  sc_task_context context = make_context(JOB_LAMP, 0);
  sc_scan_result result;
  g_sinks.preview_memory_or_null = NULL;
  last_error[0] = 0;
  CHECK(sc_scan_preview(g_scanner, 0, 0, &context, &result) ==
        SC_WINDOW_REFUSED);
  check_said("preview: no memory to read the holder code\n");
}

static void test_preview(void) {
  sc_task_context context = make_context(JOB_LAMP, 0);
  sc_scan_result result;
  g_event_count = 0;
  context.progress = keep_progress;
  CHECK(sc_scan_preview(g_scanner, 0, 0, &context, &result) ==
        SC_WINDOW_SCANNED);
  CHECK(result.kept_lines == STOCK_PREVIEW_LINES);
  CHECK(result.window_lines == STOCK_PREVIEW_LINES);
  CHECK(g_event_count ==
        CALIBRATION_EVENT_COUNT + PREVIEW_LINES_WITH_BARCODE_LEAD / 50 + 1);
  check_calibration_then_image_progress(
    CALIBRATION_EVENTS_EVERY_50_OF_200_THEN_50, CALIBRATION_EVENT_COUNT,
    PREVIEW_LINES_WITH_BARCODE_LEAD);
}

static void test_crop(void) {
  sc_task_context context = make_context(-1, DEFAULT_FIRST_HOLD_MS);
  sc_scan_result result;
  sc_window window = make_window(5000, 5000, 5000, 5000, 1000, 0, 0);
  g_event_count = 0;
  last_hold_said[0] = 0;
  context.progress = keep_progress;
  CHECK(sc_scan_window(g_scanner, &window, 3, 0, &context, &result) ==
        SC_WINDOW_SCANNED);
  CHECK(result.kept_lines == 3);
  CHECK(g_event_count == CALIBRATION_EVENT_COUNT + 1);
  check_calibration_then_image_progress(
    CALIBRATION_EVENTS_EVERY_50_OF_200_THEN_50, CALIBRATION_EVENT_COUNT, 3);
  flush_sink_trace();
  CHECK(strcmp(g_sink_trace,
               "faulty_pixels calibration_begin calibration_line*250 "
               "calibration_end image_begin image_line*3 image_end ") == 0);
  CHECK(strcmp(last_hold_said, "holding 10000 ms before calibration\n") == 0);
}

static char* read_file(const char* path, long* length) {
  FILE* file = fopen(path, "rb");
  if(file == NULL) return NULL;
  char* text = NULL;
  if(fseek(file, 0, SEEK_END) == 0) {
    *length = ftell(file);
    if(*length >= 0 && fseek(file, 0, SEEK_SET) == 0) {
      text = malloc((size_t)*length + 1);
      if(text != NULL &&
         fread(text, 1, (size_t)*length, file) != (size_t)*length) {
        free(text);
        text = NULL;
      }
      if(text != NULL) text[*length] = 0;
    }
  }
  fclose(file);
  return text;
}

static void compare_log_with_fixture_or_skip(const char* mode_word,
                                             const char* fixture) {
  FILE* probe = fopen(fixture, "rb");
  if(probe == NULL && errno == ENOENT) {
    printf("SKIP: no CDB fixture %s\n", fixture);
    return;
  }
  if(probe != NULL) fclose(probe);
  const char* log_path = getenv("FTIO_FAKE_LOG");
  long log_length = 0;
  long fixture_length = 0;
  CHECK(log_path != NULL);
  char* log = read_file(log_path, &log_length);
  char* want = read_file(fixture, &fixture_length);
  CHECK(log != NULL && want != NULL);
  long line = 1;
  long index = 0;
  while(
    index < log_length && index < fixture_length && log[index] == want[index]) {
    if(log[index] == '\n') line++;
    index++;
  }
  bool is_identical = log_length == fixture_length && index == log_length;
  if(is_identical) {
    printf("test_window %s: CDB log identical to %s\n", mode_word, fixture);
  } else {
    fprintf(stderr, "%s: the CDB log differs from line %ld\n", fixture, line);
  }
  CHECK(is_identical);
  free(log);
  free(want);
}

typedef enum {
  MODE_PINS,
  MODE_REFUSE,
  MODE_WINDOWS,
  MODE_UNPLUG,
  MODE_UNKNOWN
} test_mode;

static test_mode classify_mode(const char* word) {
  static const struct {
    const char* word;
    test_mode mode;
  } MODES[] = {
    {"pins", MODE_PINS},
    {"refuse", MODE_REFUSE},
    {"windows", MODE_WINDOWS},
    {"unplug", MODE_UNPLUG},
  };
  for(uint32_t index = 0; index < sizeof MODES / sizeof MODES[0]; index++) {
    if(strcmp(MODES[index].word, word) == 0) return MODES[index].mode;
  }
  return MODE_UNKNOWN;
}

static void open_scanner(void) {
  g_scanner = sc_find_and_open_scanner(SC_PREFER_MICROCODE, NULL, &KEEP_MESSAGE)
                .device_handle;
  CHECK(g_scanner != IO_NO_SCANNER);
}

static void open_scanner_in_a_fresh_session(void) {
  const char* log_path = getenv("FTIO_FAKE_LOG");
  CHECK(log_path != NULL);
  remove(log_path);
  sc_run_reset_session();
  open_scanner();
}

static const struct {
  const char* word;
  void (*run)(void);
} WINDOW_CASES[] = {
  {"scan", test_scan},
  {"detail", test_detail},
  {"preview", test_preview},
  {"crop", test_crop},
};

static void test_every_window_case_in_one_process(const char* fixture_dir) {
  for(uint32_t index = 0; index < sizeof WINDOW_CASES / sizeof WINDOW_CASES[0];
      index++) {
    char fixture[MESSAGE_MAX];
    snprintf(fixture, sizeof fixture, "%s/%s.cdb", fixture_dir,
             WINDOW_CASES[index].word);
    open_scanner_in_a_fresh_session();
    WINDOW_CASES[index].run();
    compare_log_with_fixture_or_skip(WINDOW_CASES[index].word, fixture);
  }
}

static void test_preview_when_the_move_ends_before_the_first_poll(void) {
  setenv("FTIO_FAKE_MOVE_ENDS_BEFORE_THE_FIRST_POLL", "1", 1);
  open_scanner_in_a_fresh_session();
  sc_task_context context = make_context(JOB_LAMP, 0);
  sc_scan_result result;
  CHECK(sc_scan_preview(g_scanner, 0, 0, &context, &result) ==
        SC_WINDOW_SCANNED);
  CHECK(result.kept_lines == STOCK_PREVIEW_LINES);
  unsetenv("FTIO_FAKE_MOVE_ENDS_BEFORE_THE_FIRST_POLL");
}

static void test_set_window_sends_a_read_only_template_as_it_stands(void) {
  static const uint8_t READ_ONLY_END_TEMPLATE[SC_SET_WINDOW_DESCRIPTOR_BYTES] =
    {[SC_SET_WINDOW_DESCRIPTOR_BYTES - 1] = 0xb4};
  const char* log_path = getenv("FTIO_FAKE_LOG");
  CHECK(log_path != NULL);
  remove(log_path);
  CHECK(sc_send_window(g_scanner, READ_ONLY_END_TEMPLATE) ==
        SC_SET_WINDOW_DESCRIPTOR_BYTES);
  char want[2 * SC_SET_WINDOW_DESCRIPTOR_BYTES + 64];
  int at = snprintf(want, sizeof want, "0 80 %d 24000000000000540000 ",
                    SC_SET_WINDOW_DESCRIPTOR_BYTES);
  for(uint32_t i = 0; i < SC_SET_WINDOW_DESCRIPTOR_BYTES; i++) {
    at += snprintf(want + at, sizeof want - (size_t)at, "%02x",
                   READ_ONLY_END_TEMPLATE[i]);
  }
  snprintf(want + at, sizeof want - (size_t)at, "\n");
  long length = 0;
  char* log = read_file(log_path, &length);
  CHECK(log != NULL && strcmp(log, want) == 0);
  free(log);
}

static const char* crop_and_tell_the_hold(void) {
  sc_task_context context = make_context(-1, DEFAULT_FIRST_HOLD_MS);
  sc_scan_result result;
  sc_window window = make_window(5000, 5000, 5000, 5000, 1000, 0, 0);
  last_hold_said[0] = 0;
  CHECK(sc_scan_window(g_scanner, &window, 3, 0, &context, &result) ==
        SC_WINDOW_SCANNED);
  return last_hold_said;
}

static void test_first_scan_after_a_microcode_upload_holds_the_first_hold_again(
  void) {
  static const char FIRST_HOLD[] = "holding 10000 ms before calibration\n";
  static uint8_t image[FT_UPLOAD_CHUNK_BYTES * FT_UPLOAD_CHUNK_COUNT];
  sc_run_reset_session();
  open_scanner();
  CHECK(strcmp(crop_and_tell_the_hold(), FIRST_HOLD) == 0);
  CHECK(strcmp(crop_and_tell_the_hold(), "holding 0 ms before calibration\n") ==
        0);
  CHECK(setenv("FTIO_FAKE_DEVS", "loader-up-scan", 1) == 0);
  open_scanner();
  CHECK(sc_upload_microcode(&g_scanner, image, sizeof image, g_packet, NULL,
                            NULL) == SC_UPLOAD_DONE);
  CHECK(strcmp(crop_and_tell_the_hold(), FIRST_HOLD) == 0);
}

static const char* after_line(const char* from, const char* needle) {
  const char* found = strstr(from, needle);
  CHECK(found != NULL);
  return found != NULL ? found + strlen(needle) : from;
}

#define MOTION_TRACE_MAX 4096
#define FRAME_Y_UM 100000
#define FRAME_H_UM 36000
#define FRAME_PPI 3460
#define FRAME_FOCUS_Y_UM (FRAME_Y_UM + FRAME_H_UM / 2)
#define DMAX_EXPOSURE_X100 170
#define DRUM_ZERO_UNITS 73500
#define STOPPED_HOME_TRACE "stop\nspeed 16\nend\nend\n"
#define GENTLE_MOVE "speed 4\ndrum %u\nseek\nhold\nspeed 16\n"

static char g_motion[MOTION_TRACE_MAX];

static uint32_t read_hex(const char* digits, uint32_t count) {
  char text[9];
  CHECK(count < sizeof text);
  memcpy(text, digits, count);
  text[count] = 0;
  return (uint32_t)strtoul(text, NULL, 16);
}

static uint32_t read_hex_little_endian32(const char* digits) {
  return read_hex(digits, 2) |
         (read_hex(digits + 2, 2) << 8) |
         (read_hex(digits + 4, 2) << 16) |
         (read_hex(digits + 6, 2) << 24);
}

static void add_motion(const char* format, uint32_t value) {
  size_t length = strlen(g_motion);
  snprintf(g_motion + length, sizeof g_motion - length, format,
           (unsigned)value);
}

static void add_poked_motion(const char* packet) {
  static const struct {
    const char* address;
    const char* format;
  } POKES[] = {
    {"8ed4", "drum %u\n"}, {"8edc", "ccd %u\n"}, {"8ee4", "lens %u\n"}};
  const char* address = packet + 6;
  const char* value = packet + 20;
  if(strncmp(packet, "014000", 6) != 0) {
    add_motion("line period %u\n", read_hex(packet + 20, 2));
    return;
  }
  if(strncmp(address, "7632", 4) == 0) add_motion("flush\n", 0);
  if(strncmp(address, "8ece", 4) == 0)
    add_motion("speed %u\n", read_hex(value, 2));
  if(strncmp(address, "7557", 4) == 0) {
    static const char* const MODES[] = {"stop\n", "run\n", "hold\n", "seek\n"};
    add_motion(MODES[read_hex(value, 2) * 2 + read_hex(value + 2, 2)], 0);
  }
  for(uint32_t poke = 0; poke < sizeof POKES / sizeof POKES[0]; poke++) {
    if(strncmp(address, POKES[poke].address, 4) == 0)
      add_motion(POKES[poke].format, read_hex_little_endian32(value));
  }
}

static const char* read_motion_then_forget_it(void) {
  const char* log_path = getenv("FTIO_FAKE_LOG");
  long length = 0;
  char* log = read_file(log_path, &length);
  CHECK(log != NULL);
  g_motion[0] = 0;
  for(char* line = strtok(log, "\n"); line != NULL; line = strtok(NULL, "\n")) {
    const char* cdb = strchr(strchr(strchr(line, ' ') + 1, ' ') + 1, ' ') + 1;
    const char* data = strchr(cdb, ' ');
    if(strncmp(cdb, "28", 2) == 0) add_motion("lines\n", 0);
    if(data == NULL) continue;
    data++;
    if(strncmp(cdb, "3b01", 4) == 0) add_poked_motion(data);
    if(strncmp(cdb, "24", 2) != 0) continue;
    uint32_t pixels = read_hex(data + FT_SET_WINDOW_PIXELS_BE32_OFFSET * 2, 8);
    if(pixels == 0) {
      add_motion("end\n", 0);
      continue;
    }
    add_motion("window from %u", read_hex(data + 18 * 2, 8));
    add_motion(" of %u\n", read_hex(data + 26 * 2, 8));
  }
  free(log);
  remove(log_path);
  return g_motion;
}

static void expect_motion(const char* want) {
  const char* got = read_motion_then_forget_it();
  if(strcmp(got, want) != 0) {
    fprintf(stderr, "motion:\n%s--- want:\n%s---\n", got, want);
  }
  CHECK(strcmp(got, want) == 0);
}

static sc_task_context make_single_pass_context(void) {
  sc_task_context context = make_context(JOB_LAMP, 0);
  context.is_single_pass = true;
  return context;
}

static sc_window make_frame_window(int64_t focus_offset) {
  return make_window(4500, FRAME_Y_UM, 24000, FRAME_H_UM, FRAME_PPI, 1,
                     focus_offset);
}

static sc_window_outcome read_frame_focus(const sc_window* window,
                                          const sc_task_context* context,
                                          sc_scan_result* result) {
  return sc_read_window_focus(g_scanner, window, FRAME_FOCUS_Y_UM, 0, context,
                              result);
}

static void check_sinks_saw(const char* want) {
  flush_sink_trace();
  if(strcmp(g_sink_trace, want) != 0) {
    fprintf(stderr, "sinks: %s\nwant: %s\n", g_sink_trace, want);
  }
  CHECK(strcmp(g_sink_trace, want) == 0);
  g_sink_trace[0] = 0;
}

static uint32_t get_units_of_line(uint32_t line, uint32_t ppi) {
  return (uint32_t)(DRUM_ZERO_UNITS + (int64_t)line * 288008 / (ppi * 10));
}

static void test_a_frame_is_focused_and_scanned_in_one_held_window(void) {
  open_scanner_in_a_fresh_session();
  sc_task_context context = make_single_pass_context();
  sc_scan_result result;
  sc_window window = make_frame_window(900);
  sc_window_fields base = plan(make_frame_window(0));
  uint32_t ccd = (uint32_t)base.ccd;
  uint32_t lens = (uint32_t)base.lens;
  uint32_t focus_line =
    (uint32_t)lround(FRAME_FOCUS_Y_UM / 25400.0 * FRAME_PPI);
  char want[1024];

  read_motion_then_forget_it();
  CHECK(read_frame_focus(&window, &context, &result) == SC_WINDOW_SCANNED);
  CHECK(sc_run_is_window_held());
  CHECK(result.kept_lines == SC_RUN_FOCUS_READING_LINES);
  CHECK(result.is_calibration_reused == false);
  CHECK(result.first_line == focus_line);
  check_sinks_saw(
    "faulty_pixels calibration_begin calibration_line*250 "
    "calibration_end image_begin image_line*4 image_end ");
  snprintf(want, sizeof want,
           "window from %u of 200000\nlines\nlines\nstop\n"
           "ccd %u\nlens %u\nccd %u\nlens %u\nflush\nlines\nlines\n",
           (unsigned)focus_line, (unsigned)(ccd + 2400),
           (unsigned)(lens + 2400), (unsigned)(ccd + 900),
           (unsigned)(lens + 900));
  expect_motion(want);

  window.focus_offset = -900;
  CHECK(read_frame_focus(&window, &context, &result) == SC_WINDOW_SCANNED);
  CHECK(result.is_calibration_reused);
  CHECK(result.kept_lines == SC_RUN_FOCUS_READING_LINES);
  check_sinks_saw("faulty_pixels image_begin image_line*4 image_end ");
  snprintf(want, sizeof want, "ccd %u\nlens %u\nflush\nlines\nlines\n",
           (unsigned)(ccd - 900), (unsigned)(lens - 900));
  expect_motion(want);

  window.focus_offset = 100;
  CHECK(sc_scan_window(g_scanner, &window, SC_WINDOW_ALL_LINES, 0, &context,
                       &result) == SC_WINDOW_SCANNED);
  CHECK(sc_run_is_window_held());
  CHECK(result.is_calibration_reused);
  CHECK(result.kept_lines == base.lines);
  CHECK(result.first_line == base.first_line);
  uint32_t start = get_units_of_line(base.first_line, FRAME_PPI);
  snprintf(want, sizeof want,
           "ccd %u\nlens %u\nccd %u\nlens %u\n" GENTLE_MOVE GENTLE_MOVE
           "flush\nrun\nlines\nstop\n",
           (unsigned)(ccd + 1600), (unsigned)(lens + 1600),
           (unsigned)(ccd + 100), (unsigned)(lens + 100),
           (unsigned)(start - SC_DRUM_ROLL_BACK_UNITS), (unsigned)start);
  expect_motion(want);
  sc_run_end_held_window(g_scanner, &KEEP_MESSAGE);
  expect_motion(STOPPED_HOME_TRACE);
}

#define STRIP_TASK 7
#define NEXT_TASK 8
#define NEXT_FRAME_Y_UM 140000
#define EARLIER_FRAME_Y_UM 60000

static sc_task_context make_strip_context(uint32_t task_id,
                                          uint32_t calibration_held) {
  sc_task_context context = make_single_pass_context();
  context.strip_label_or_null = "strip";
  context.task_id = task_id;
  context.client_keeps_calibrations_from_task_or_0 = calibration_held;
  return context;
}

static sc_window_outcome focus_and_scan(const sc_window* window,
                                        const sc_task_context* context,
                                        sc_scan_result* focus_result) {
  sc_scan_result result;
  sc_window_outcome read =
    sc_read_window_focus(g_scanner, window, window->y_um + window->h_um / 2, 0,
                         context, focus_result);
  if(read != SC_WINDOW_SCANNED) return read;
  return sc_scan_window(g_scanner, window, SC_WINDOW_ALL_LINES, 0, context,
                        &result);
}

static uint32_t count_in(const char* text, const char* needle) {
  uint32_t count = 0;
  for(const char* at = strstr(text, needle); at != NULL;
      at = strstr(at + strlen(needle), needle)) {
    count++;
  }
  return count;
}

static void scan_the_strips_first_frame(void) {
  open_scanner_in_a_fresh_session();
  sc_task_context context = make_strip_context(STRIP_TASK, 0);
  sc_scan_result result;
  sc_window window = make_frame_window(0);
  CHECK(focus_and_scan(&window, &context, &result) == SC_WINDOW_SCANNED);
  CHECK(result.is_calibration_reused == false);
  CHECK(sc_run_is_window_held());
  read_motion_then_forget_it();
}

static void expect_next_frame(const sc_window* window,
                              const sc_task_context* context,
                              bool is_window_reused) {
  sc_scan_result result;
  CHECK(focus_and_scan(window, context, &result) == SC_WINDOW_SCANNED);
  CHECK(result.is_calibration_reused == is_window_reused);
  CHECK(result.calibrated_by_task_or_0_for_this_one ==
        (is_window_reused ? STRIP_TASK : NEXT_TASK));
  const char* motion = read_motion_then_forget_it();
  CHECK(count_in(motion, "window from") == (is_window_reused ? 0 : 1));
  CHECK(count_in(motion, "end\n") == (is_window_reused ? 0 : 2));
}

static void test_the_next_frame_joins_the_held_window(void) {
  scan_the_strips_first_frame();
  sc_task_context next = make_strip_context(NEXT_TASK, STRIP_TASK);
  sc_window window = make_frame_window(0);
  window.y_um = NEXT_FRAME_Y_UM;
  expect_next_frame(&window, &next, true);
  sc_run_end_held_window(g_scanner, &KEEP_MESSAGE);
  expect_motion(STOPPED_HOME_TRACE);
}

static void test_an_earlier_frame_is_reached_forward_in_the_held_window(void) {
  scan_the_strips_first_frame();
  sc_task_context next = make_strip_context(NEXT_TASK, STRIP_TASK);
  sc_window window = make_frame_window(0);
  window.y_um = EARLIER_FRAME_Y_UM;
  sc_scan_result result;
  CHECK(sc_read_window_focus(g_scanner, &window, window.y_um + window.h_um / 2,
                             0, &next, &result) == SC_WINDOW_SCANNED);
  uint32_t middle = get_units_of_line(result.first_line, FRAME_PPI);
  char want[256];
  snprintf(want, sizeof want, GENTLE_MOVE GENTLE_MOVE,
           (unsigned)(middle - SC_DRUM_ROLL_BACK_UNITS), (unsigned)middle);
  const char* motion = read_motion_then_forget_it();
  CHECK(strncmp(motion, want, strlen(want)) == 0);
  CHECK(count_in(motion, "end\n") == 0);
  sc_run_end_held_window(g_scanner, &KEEP_MESSAGE);
}

static void test_a_frame_the_held_window_does_not_fit_gets_its_own(void) {
  sc_task_context next = make_strip_context(NEXT_TASK, STRIP_TASK);
  sc_window next_frame = make_frame_window(0);
  next_frame.y_um = NEXT_FRAME_Y_UM;
  sc_window windows[] = {next_frame, next_frame, next_frame,
                         with_exposure(next_frame, DMAX_EXPOSURE_X100)};
  windows[0].ppi = 1730;
  windows[1].w_um -= 1000;
  windows[2].x_um += 1000;
  for(uint32_t at = 0; at < sizeof windows / sizeof windows[0]; at++) {
    scan_the_strips_first_frame();
    expect_next_frame(&windows[at], &next, false);
    sc_run_end_held_window(g_scanner, &KEEP_MESSAGE);
  }
  sc_task_context another_strip = next;
  another_strip.strip_label_or_null = "another";
  sc_task_context calibration_lost = make_strip_context(NEXT_TASK, 0);
  sc_task_context another_page = make_strip_context(NEXT_TASK, NEXT_TASK);
  sc_task_context* contexts[] = {&another_strip, &calibration_lost,
                                 &another_page};
  for(uint32_t at = 0; at < 3; at++) {
    scan_the_strips_first_frame();
    expect_next_frame(&next_frame, contexts[at], false);
    sc_run_end_held_window(g_scanner, &KEEP_MESSAGE);
  }
}

static void test_a_frame_up_to_the_holder_end_is_scanned_by_its_own_window(
  void) {
  open_scanner_in_a_fresh_session();
  sc_task_context context = make_strip_context(STRIP_TASK, 0);
  sc_window window = make_frame_window(0);
  window.y_um = SC_WINDOW_Y_MAX_UM - window.h_um;
  sc_window_fields fields = plan(window);
  sc_scan_result result;
  read_motion_then_forget_it();
  CHECK(focus_and_scan(&window, &context, &result) == SC_WINDOW_SCANNED);
  CHECK(sc_run_is_window_held() == false);
  char want[64];
  snprintf(want, sizeof want, "window from %u of %u\n",
           (unsigned)fields.first_line, (unsigned)fields.lines);
  const char* motion = read_motion_then_forget_it();
  CHECK(count_in(motion, want) == 1);
  CHECK(count_in(motion, "run\n") == 0);
}

static void test_a_focus_place_the_drum_could_run_from_past_the_end_is_not_held(
  void) {
  open_scanner_in_a_fresh_session();
  sc_task_context context = make_strip_context(STRIP_TASK, 0);
  sc_window window = make_frame_window(0);
  window.y_um = SC_WINDOW_Y_MAX_UM - window.h_um;
  sc_window_fields fields = plan(window);
  uint32_t holder_lines = fields.first_line + fields.lines;
  uint32_t last_line_held =
    holder_lines - SC_RUN_RING_LINES_PER_BIN - SC_RUN_FOCUS_READING_LINES;
  for(uint32_t is_too_late = 0; is_too_late < 2; is_too_late++) {
    uint32_t focus_line = last_line_held + is_too_late;
    int32_t focus_y_um = (int32_t)lround(focus_line * 25400.0 / FRAME_PPI);
    sc_scan_result result;
    read_motion_then_forget_it();
    CHECK(sc_read_window_focus(g_scanner, &window, focus_y_um, 0, &context,
                               &result) == SC_WINDOW_SCANNED);
    CHECK(result.first_line == focus_line);
    CHECK(sc_run_is_window_held() == (is_too_late == 0));
    uint32_t first_line = 0;
    uint32_t lines = 0;
    CHECK(sscanf(read_motion_then_forget_it(), "window from %u of %u",
                 &first_line, &lines) == 2);
    CHECK(first_line == focus_line);
    if(is_too_late) {
      CHECK(first_line + lines <= holder_lines);
      CHECK(result.kept_lines == lines);
    }
    sc_run_end_held_window(g_scanner, &KEEP_MESSAGE);
  }
}

static void test_a_task_without_single_pass_closes_the_held_window_first(void) {
  scan_the_strips_first_frame();
  sc_task_context plain = make_strip_context(NEXT_TASK, STRIP_TASK);
  plain.is_single_pass = false;
  sc_window window = make_frame_window(0);
  window.y_um = NEXT_FRAME_Y_UM;
  sc_scan_result result;
  CHECK(sc_scan_window(g_scanner, &window, SC_WINDOW_ALL_LINES, 0, &plain,
                       &result) == SC_WINDOW_SCANNED);
  CHECK(result.is_calibration_reused == false);
  CHECK(sc_run_is_window_held() == false);
  const char* motion = read_motion_then_forget_it();
  static const char CLOSED_THEN_OPENED[] = STOPPED_HOME_TRACE "window from";
  CHECK(strncmp(motion, CLOSED_THEN_OPENED, sizeof CLOSED_THEN_OPENED - 1) ==
        0);
  CHECK(count_in(motion, "window from") == 1);
  CHECK(count_in(motion, "run\n") == 0);
}

static void test_a_frame_without_a_focus_reading_opens_the_held_window(void) {
  open_scanner_in_a_fresh_session();
  sc_task_context context = make_strip_context(STRIP_TASK, 0);
  sc_window window = make_frame_window(0);
  sc_window_fields fields = plan(window);
  sc_scan_result result;
  read_motion_then_forget_it();
  CHECK(sc_scan_window(g_scanner, &window, SC_WINDOW_ALL_LINES, 0, &context,
                       &result) == SC_WINDOW_SCANNED);
  CHECK(sc_run_is_window_held());
  CHECK(result.is_calibration_reused == false);
  CHECK(result.kept_lines == fields.lines);
  CHECK(result.first_line == fields.first_line);
  const char* motion = read_motion_then_forget_it();
  CHECK(count_in(motion, "window from") == 1);
  CHECK(count_in(motion, "end\n") == 0);
  sc_task_context next = make_strip_context(NEXT_TASK, STRIP_TASK);
  window.y_um = NEXT_FRAME_Y_UM;
  CHECK(sc_scan_window(g_scanner, &window, SC_WINDOW_ALL_LINES, 0, &next,
                       &result) == SC_WINDOW_SCANNED);
  CHECK(result.calibrated_by_task_or_0_for_this_one == STRIP_TASK);
  motion = read_motion_then_forget_it();
  CHECK(count_in(motion, "window from") == 0);
  sc_run_end_held_window(g_scanner, &KEEP_MESSAGE);
  expect_motion(STOPPED_HOME_TRACE);
}

static void test_a_held_dmax_window_reads_and_scans_at_its_line_time(void) {
  open_scanner_in_a_fresh_session();
  sc_task_context context = make_single_pass_context();
  sc_scan_result result;
  sc_window window = with_exposure(make_frame_window(0), DMAX_EXPOSURE_X100);
  sc_window_fields fields = plan(window);
  uint8_t line_period_byte = fields.line_period_byte_or_0_to_leave_it;
  CHECK(line_period_byte > SC_LINE_PERIOD_BYTE_STOCK);
  read_motion_then_forget_it();
  CHECK(read_frame_focus(&window, &context, &result) == SC_WINDOW_SCANNED);
  CHECK(result.line_period_byte == line_period_byte);
  const char* motion = read_motion_then_forget_it();
  uint32_t line_period = 0;
  uint32_t first_line_field = 0;
  CHECK(sscanf(motion, "line period %u\nwindow from %u", &line_period,
               &first_line_field) == 2);
  CHECK(line_period == line_period_byte);
  uint32_t focus_line = result.first_line;
  uint32_t stretch = sc_get_line_period_stretch_x10000(
    line_period_byte, sc_get_window_line_period_setting(&fields));
  CHECK(first_line_field == ft_get_stretched_drum_field(focus_line, stretch));
  CHECK(sc_scan_window(g_scanner, &window, SC_WINDOW_ALL_LINES, 0, &context,
                       &result) == SC_WINDOW_SCANNED);
  CHECK(result.kept_lines == fields.lines);
  CHECK(result.line_period_byte == line_period_byte);
  motion = read_motion_then_forget_it();
  char start[64];
  snprintf(start, sizeof start, GENTLE_MOVE "flush\nrun\n",
           (unsigned)get_units_of_line(fields.first_line, FRAME_PPI));
  CHECK(strstr(motion, start) != NULL);
  sc_run_end_held_window(g_scanner, &KEEP_MESSAGE);
  motion = read_motion_then_forget_it();
  static const char ENDING[] = STOPPED_HOME_TRACE "line period 2\n";
  CHECK(strlen(motion) >= strlen(ENDING));
  CHECK(strcmp(motion + strlen(motion) - strlen(ENDING), ENDING) == 0);
}

static void test_a_held_window_never_leaves_the_drum_range(void) {
  open_scanner_in_a_fresh_session();
  sc_task_context context = make_single_pass_context();
  sc_scan_result result;
  sc_window window = make_window(4500, 0, 24000, FRAME_H_UM, FRAME_PPI, 1, 0);
  CHECK(sc_read_window_focus(g_scanner, &window, FRAME_H_UM / 2, 0, &context,
                             &result) == SC_WINDOW_SCANNED);
  CHECK(sc_scan_window(g_scanner, &window, SC_WINDOW_ALL_LINES, 0, &context,
                       &result) == SC_WINDOW_SCANNED);
  sc_run_end_held_window(g_scanner, &KEEP_MESSAGE);
  CHECK(sc_drum_go_to_and_hold(g_scanner, 1, &g_abort, &KEEP_MESSAGE) == -1);
  CHECK(sc_drum_go_to_and_hold(g_scanner, 0, &g_abort, &KEEP_MESSAGE) == -1);
  CHECK(sc_drum_go_to_and_hold(g_scanner, SC_DRUM_HIGHEST_TARGET + 1, &g_abort,
                               &KEEP_MESSAGE) == -1);
}

static void test_optics_near_their_limit_are_approached_from_as_far_as_is_safe(
  void) {
  open_scanner_in_a_fresh_session();
  sc_task_context context = make_single_pass_context();
  sc_scan_result result;
  sc_window window = make_window(4500, 5000, 20000, 5000, 3000, 1, 10500);
  uint32_t ccd = (uint32_t)plan(window).ccd;
  CHECK(ccd + SC_OPTICS_APPROACH_STEPS > FT_SCAN_CCD_MAX_STEPS);
  read_motion_then_forget_it();
  CHECK(sc_read_window_focus(g_scanner, &window, 7000, 0, &context, &result) ==
        SC_WINDOW_SCANNED);
  char want[64];
  snprintf(want, sizeof want, "stop\nccd %u\n",
           (unsigned)FT_SCAN_CCD_MAX_STEPS);
  CHECK(strstr(read_motion_then_forget_it(), want) != NULL);
  sc_run_end_held_window(g_scanner, &KEEP_MESSAGE);
}

static void test_a_scanner_on_flexcolors_default_curve_scans_at_6300(void) {
  static const ft_lens CURVE_THROUGH_FLEXCOLORS_DEFAULT_POINTS = {
    .film_steps = 1475167.9,
    .image_distance_offset_steps = 254973.4,
    .focal_length_steps = 318646.4,
    .pixel_pitch_inches = 0.0009 / 2.54,
    .ccd_focal_length_steps_or_0_same_as_lens = 316023.9,
  };
  open_scanner_in_a_fresh_session();
  sc_task_context context = make_single_pass_context();
  context.lens = &CURVE_THROUGH_FLEXCOLORS_DEFAULT_POINTS;
  sc_scan_result result;
  CHECK(sc_scan_preview(g_scanner, 0, 0, &context, &result) ==
        SC_WINDOW_SCANNED);
  sc_window window = make_window(8000, 5000, 10000, 5000, 6300, 1,
                                 FT_TANDEM_BRACKET_MAX_FROM_CURVE_STEPS);
  read_motion_then_forget_it();
  CHECK(sc_read_window_focus(g_scanner, &window, 7000, 0, &context, &result) ==
        SC_WINDOW_SCANNED);
  char want[64];
  snprintf(want, sizeof want, "lens %u\n", (unsigned)FT_SCAN_LENS_MAX_STEPS);
  CHECK(strstr(read_motion_then_forget_it(), want) != NULL);
  CHECK(sc_scan_window(g_scanner, &window, 3, 0, &context, &result) ==
        SC_WINDOW_SCANNED);
  sc_run_end_held_window(g_scanner, &KEEP_MESSAGE);
}

static int32_t abort_on_an_image_line(void* context, const uint8_t* line,
                                      uint32_t length) {
  (void)context;
  (void)line;
  (void)length;
  sc_atomic_flag_set(&g_abort);
  return 0;
}

static void check_motion_ends_home(void) {
  const char* motion = read_motion_then_forget_it();
  static const char ENDING[] = STOPPED_HOME_TRACE;
  CHECK(strlen(motion) >= strlen(ENDING));
  CHECK(strcmp(motion + strlen(motion) - strlen(ENDING), ENDING) == 0);
  CHECK(sc_run_is_window_held() == false);
  sc_atomic_flag_clear(&g_abort);
}

static void test_a_cancel_at_any_step_of_a_held_window_brings_it_home(void) {
  open_scanner_in_a_fresh_session();
  sc_task_context context = make_single_pass_context();
  sc_scan_result result;
  sc_window window = make_frame_window(0);
  g_sinks.image_line = abort_on_an_image_line;
  CHECK(read_frame_focus(&window, &context, &result) == SC_WINDOW_FAILED);
  check_motion_ends_home();

  g_sinks.image_line = note_image_line;
  CHECK(read_frame_focus(&window, &context, &result) == SC_WINDOW_SCANNED);
  g_sinks.image_line = abort_on_an_image_line;
  CHECK(read_frame_focus(&window, &context, &result) == SC_WINDOW_FAILED);
  check_motion_ends_home();

  g_sinks.image_line = note_image_line;
  CHECK(read_frame_focus(&window, &context, &result) == SC_WINDOW_SCANNED);
  g_sinks.image_line = abort_on_an_image_line;
  CHECK(sc_scan_window(g_scanner, &window, SC_WINDOW_ALL_LINES, 0, &context,
                       &result) == SC_WINDOW_FAILED);
  check_motion_ends_home();

  g_sinks.image_line = note_image_line;
  CHECK(read_frame_focus(&window, &context, &result) == SC_WINDOW_SCANNED);
  read_motion_then_forget_it();
  sc_atomic_flag_set(&g_abort);
  CHECK(sc_drum_go_to_and_hold(g_scanner, DRUM_ZERO_UNITS, &g_abort,
                               &KEEP_MESSAGE) == -1);
  char aborted[128];
  snprintf(aborted, sizeof aborted, "speed 4\ndrum %u\nseek\nstop\nspeed 16\n",
           (unsigned)DRUM_ZERO_UNITS);
  expect_motion(aborted);
  sc_run_end_held_window(g_scanner, &KEEP_MESSAGE);
  check_motion_ends_home();
  sc_run_end_held_window(g_scanner, &KEEP_MESSAGE);
  CHECK(fopen(getenv("FTIO_FAKE_LOG"), "rb") == NULL);
}

static void test_line_period_byte_is_set_capped_and_restored_in_one_scan(void) {
  static const char WRITE_255[] =
    "3b010000000000000b00 01034200000000000005ff\n";
  static const char WRITE_STOCK[] =
    "3b010000000000000b00 0103420000000000000502\n";
  const char* log_path = getenv("FTIO_FAKE_LOG");
  CHECK(log_path != NULL);
  open_scanner_in_a_fresh_session();
  remove(log_path);
  sc_task_context context = make_context(JOB_LAMP, 0);
  sc_scan_result result;
  sc_fields_scan scan;
  memset(&scan, 0, sizeof scan);
  scan.name = "crop";
  scan.what = "stretched crop";
  scan.fields = plan(make_window(5000, 5000, 5000, 200000, 1000, 0, 0));
  scan.keep_lines = 3;
  scan.fields.line_period_byte_or_0_to_leave_it = 255;
  scan.hold_ms = JOB_HOLD_MS;
  uint32_t lines_left = 9133 - scan.fields.first_line;
  CHECK(scan.fields.lines > lines_left * 10000 / 22903);
  CHECK(sc_scan_fields(g_scanner, &scan, &context, &result) == 0);
  CHECK(result.window_lines == lines_left * 10000 / 22903);
  long length = 0;
  char* log = read_file(log_path, &length);
  CHECK(log != NULL);
  const char* after_write = after_line(log, WRITE_255);
  const char* after_scan = after_line(after_write, "24000000000000540000");
  after_line(after_scan, WRITE_STOCK);
  free(log);
}

typedef struct faulty_table {
  char bytes[FAULTY_TABLE_TEST_BYTES_MAX];
  uint32_t length;
} faulty_table;

static const char RECORDED_FAULTY_TABLE[] =
  "Faul Pixs\0  7\n  6\n 14\n"
  "100\t  0\n 125\t+999\n1884\t+999\n5679\t+999\n 122\t+999\n1178\t+999\n"
  "1905\t+999\n3135\t+999\n"
  "100\t  0\n1885\t+999\n5679\t+999\n 123\t+999\n3977\t-105\n4694\t+999\n"
  "5676\t+999\n"
  "100\t  0\n  98\t-48\n\0 127\t+999\n 741\t+999\n1885\t+999\n1913\t+999\n"
  "3661\t-55\n\0004916\t-77\n\0005679\t+999\n6786\t+999\n3541\t-106\n"
  "3867\t+999\n4694\t+999\n5676\t+999\n6973\t-80\n\0001\n";
typedef char the_recorded_faulty_table_has_the_scanners_length
  [sizeof RECORDED_FAULTY_TABLE - 1 == FAULTY_TABLE_OF_27_ENTRIES_BYTES ? 1
                                                                        : -1];

static faulty_table get_recorded_faulty_table(void) {
  faulty_table table;
  table.length = sizeof RECORDED_FAULTY_TABLE - 1;
  memcpy(table.bytes, RECORDED_FAULTY_TABLE, table.length);
  return table;
}

static faulty_table make_faulty_table(int32_t red, int32_t green,
                                      int32_t blue) {
  const int32_t counts[3] = {red, green, blue};
  faulty_table table;
  size_t used = (size_t)snprintf(table.bytes, sizeof table.bytes,
                                 "Faul Pixs%c%3d\n%3d\n%3d\n", 0, (int)red,
                                 (int)green, (int)blue);
  for(int32_t channel = 0; channel < 3; channel++) {
    used += (size_t)snprintf(table.bytes + used, sizeof table.bytes - used,
                             "100\t  0\n");
    for(int32_t entry = 0; entry < counts[channel]; entry++) {
      used += (size_t)snprintf(table.bytes + used, sizeof table.bytes - used,
                               "%4d\t+999\n", (int)(200 + entry));
    }
  }
  used +=
    (size_t)snprintf(table.bytes + used, sizeof table.bytes - used, "1\n");
  CHECK(used < sizeof table.bytes);
  table.length = (uint32_t)used;
  return table;
}

static faulty_table turn_into_the_factory_form(faulty_table table) {
  static const char FLEXCOLOR_CHANNEL[] = "100\t  0\n";
  static const char FACTORY_CHANNEL[] = "1000\t  0";
  size_t channel_bytes = sizeof FLEXCOLOR_CHANNEL - 1;
  for(uint32_t at = 0; at < table.length; at++) {
    if(table.length - at >= channel_bytes &&
       memcmp(table.bytes + at, FLEXCOLOR_CHANNEL, channel_bytes) == 0) {
      memcpy(table.bytes + at, FACTORY_CHANNEL, channel_bytes);
    }
    if(table.bytes[at] == '\n') table.bytes[at] = '\r';
  }
  return table;
}

static uint32_t find_longest_read_of_the_faulty_table_after_the_page_burst(
  void) {
  static const char LAST_PAGE_OF_THE_BURST[] = "3c00e000000000040000";
  static const char READ_AT_THE_TABLE[] = "3c00e0000400";
  long length = 0;
  char* log = read_file(getenv("FTIO_FAKE_LOG"), &length);
  CHECK(log != NULL);
  const char* at = after_line(log, LAST_PAGE_OF_THE_BURST);
  uint32_t longest = 0;
  while((at = strstr(at, READ_AT_THE_TABLE)) != NULL) {
    char digits[5];
    at += strlen(READ_AT_THE_TABLE) + 2;
    memcpy(digits, at, 4);
    digits[4] = 0;
    uint32_t bytes = (uint32_t)strtoul(digits, NULL, 16);
    if(bytes > longest) longest = bytes;
  }
  free(log);
  return longest;
}

static uint32_t scan_with_faulty_table(const faulty_table* table) {
  FILE* file = fopen(FAULTY_TABLE_FILE, "wb");
  CHECK(file != NULL);
  CHECK(fwrite(table->bytes, 1, table->length, file) == table->length);
  CHECK(fclose(file) == 0);
  CHECK(setenv("FTIO_FAKE_FAULTY_TABLE", FAULTY_TABLE_FILE, 1) == 0);
  open_scanner_in_a_fresh_session();
  sc_task_context context = make_context(JOB_LAMP, 0);
  sc_scan_result result;
  sc_window window = make_window(5000, 5000, 5000, 5000, 1000, 0, 0);
  g_faulty_pixels_said[0] = 0;
  g_table_delivered_bytes = 0;
  CHECK(sc_scan_window(g_scanner, &window, 3, 0, &context, &result) ==
        SC_WINDOW_SCANNED);
  CHECK(result.kept_lines == 3);
  flush_sink_trace();
  CHECK(strncmp(g_sink_trace, "faulty_pixels calibration_begin ", 32) == 0);
  CHECK(unsetenv("FTIO_FAKE_FAULTY_TABLE") == 0);
  remove(FAULTY_TABLE_FILE);
  return find_longest_read_of_the_faulty_table_after_the_page_burst();
}

static void check_table_delivered_whole(faulty_table table) {
  CHECK(scan_with_faulty_table(&table) == table.length);
  CHECK(g_is_table_delivered_null == false);
  CHECK(g_table_delivered_bytes == table.length);
  CHECK(memcmp(g_table_delivered, table.bytes, table.length) == 0);
  CHECK(strcmp(g_faulty_pixels_said, "") == 0);
}

static void check_no_table(const faulty_table* table, uint32_t longest_read,
                           const char* said) {
  CHECK(scan_with_faulty_table(table) == longest_read);
  CHECK(g_is_table_delivered_null);
  CHECK(g_table_delivered_bytes == 0);
  if(strcmp(g_faulty_pixels_said, said) != 0) {
    fprintf(stderr, "got: %swant: %s", g_faulty_pixels_said, said);
  }
  CHECK(strcmp(g_faulty_pixels_said, said) == 0);
}

static void test_a_faulty_table_is_read_at_the_length_its_counts_give(void) {
  check_table_delivered_whole(get_recorded_faulty_table());
  check_table_delivered_whole(make_faulty_table(0, 0, 0));
  check_table_delivered_whole(make_faulty_table(7, 6, 15));
  check_table_delivered_whole(make_faulty_table(12, 40, 0));
  check_table_delivered_whole(make_faulty_table(64, 0, 0));
  check_table_delivered_whole(make_faulty_table(3, 70, 5));
  faulty_table longest = make_faulty_table(64, 64, 64);
  CHECK(longest.length == FAULTY_TABLE_OF_192_ENTRIES_BYTES);
  check_table_delivered_whole(longest);
  check_table_delivered_whole(
    turn_into_the_factory_form(make_faulty_table(12, 0, 3)));
}

static void check_damaged_counts(const char counts[13]) {
  faulty_table table = get_recorded_faulty_table();
  memcpy(table.bytes + sizeof "Faul Pixs", counts, 12);
  check_no_table(&table, FAULTY_TABLE_HEADER_BYTES,
                 "Faul Pixs: the counts are damaged or add up to over 192; "
                 "only the stored faulty pixels are repaired\n");
}

static void test_a_faulty_table_with_a_bad_header_is_no_table(void) {
  faulty_table table = get_recorded_faulty_table();
  table.bytes[0] = 'f';
  check_no_table(&table, FAULTY_TABLE_HEADER_BYTES,
                 "Faul Pixs: the scanner has no table; only the stored faulty "
                 "pixels are repaired\n");
  check_damaged_counts("  7\n  6\n999\n");
  check_damaged_counts(" 64\n 65\n 64\n");
  check_damaged_counts("  7\n -6\n 14\n");
  check_damaged_counts("  7\n   \n 14\n");
  check_damaged_counts("  7\n1 6\n 14\n");
  check_damaged_counts("  7\n  6 \n14\n");
  check_damaged_counts("\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff");
}

static void test_a_failed_read_of_the_faulty_table_is_no_table(void) {
  faulty_table table = get_recorded_faulty_table();
  CHECK(setenv("FTIO_FAKE_FAULTY_TABLE_LONGER_READS_FAIL", "0", 1) == 0);
  check_no_table(&table, FAULTY_TABLE_HEADER_BYTES,
                 "Faul Pixs header: fake code -3; only the stored faulty "
                 "pixels are repaired\n");
  CHECK(setenv("FTIO_FAKE_FAULTY_TABLE_LONGER_READS_FAIL", "22", 1) == 0);
  check_no_table(&table, FAULTY_TABLE_OF_27_ENTRIES_BYTES,
                 "Faul Pixs: fake code -3; only the stored faulty pixels are "
                 "repaired\n");
  CHECK(unsetenv("FTIO_FAKE_FAULTY_TABLE_LONGER_READS_FAIL") == 0);
}

static void test_a_faulty_table_that_comes_short_is_used_and_said(void) {
  faulty_table table = get_recorded_faulty_table();
  CHECK(setenv("FTIO_FAKE_FAULTY_TABLE_REPLIES_AT_MOST", "100", 1) == 0);
  CHECK(scan_with_faulty_table(&table) == FAULTY_TABLE_OF_27_ENTRIES_BYTES);
  CHECK(unsetenv("FTIO_FAKE_FAULTY_TABLE_REPLIES_AT_MOST") == 0);
  CHECK(g_table_delivered_bytes == 100);
  CHECK(memcmp(g_table_delivered, table.bytes, 100) == 0);
  CHECK(strcmp(g_faulty_pixels_said,
               "Faul Pixs: only 100 of 318 bytes came\n") == 0);
}

static int32_t unplug_the_scanner_on_an_image_line(void* context,
                                                   const uint8_t* line,
                                                   uint32_t length) {
  note_image_line(context, line, length);
  CHECK(setenv("FTIO_FAKE_DEVS", "gone", 1) == 0);
  return 0;
}

static sc_fields_scan stretched_crop(uint8_t line_period_byte_or_0) {
  sc_fields_scan scan;
  memset(&scan, 0, sizeof scan);
  scan.name = "crop";
  scan.what = "stretched crop";
  scan.fields = plan(make_window(5000, 5000, 5000, 200000, 1000, 0, 0));
  scan.keep_lines = 3;
  scan.fields.line_period_byte_or_0_to_leave_it = line_period_byte_or_0;
  scan.hold_ms = JOB_HOLD_MS;
  return scan;
}

static void test_a_microcode_upload_forgets_a_line_period_byte_left_unrestored(
  void) {
  static uint8_t image[FT_UPLOAD_CHUNK_BYTES * FT_UPLOAD_CHUNK_COUNT];
  open_scanner();
  sc_task_context context = make_context(JOB_LAMP, 0);
  g_sinks.image_line = unplug_the_scanner_on_an_image_line;
  sc_scan_result result;
  sc_fields_scan slowed = stretched_crop(255);
  CHECK(sc_scan_fields(g_scanner, &slowed, &context, &result) != 0);
  CHECK(strstr(last_error, "line-period byte 2:") != NULL);
  CHECK(setenv("FTIO_FAKE_DEVS", "loader-up-scan", 1) == 0);
  open_scanner();
  CHECK(sc_upload_microcode(&g_scanner, image, sizeof image, g_packet, NULL,
                            NULL) == SC_UPLOAD_DONE);
  context = make_context(JOB_LAMP, 0);
  sc_fields_scan stock = stretched_crop(0);
  CHECK(sc_scan_fields(g_scanner, &stock, &context, &result) == 0);
  CHECK(result.window_lines == stock.fields.lines);
}

static uint32_t descriptor_field(const char* set_window_line, uint32_t at) {
  const char* hex = strstr(set_window_line, "24000000000000540000 ");
  CHECK(hex != NULL);
  hex += strlen("24000000000000540000 ");
  char word[9];
  memcpy(word, hex + 2 * at, 8);
  word[8] = 0;
  return (uint32_t)strtoul(word, NULL, 16);
}

static void test_exposure_slows_the_drum_in_the_descriptor(void) {
  const char* log_path = getenv("FTIO_FAKE_LOG");
  CHECK(log_path != NULL);
  open_scanner_in_a_fresh_session();
  sc_window window = with_exposure(
    make_window(5000, 60000, 24000, 3000, 2000, DMAX_BIN, 0), 200);
  sc_window_fields fields = plan(window);
  uint32_t stretch = sc_get_line_period_stretch_x10000(
    fields.line_period_byte_or_0_to_leave_it,
    sc_get_window_line_period_setting(&fields));
  sc_task_context context = make_context(JOB_LAMP, 0);
  sc_scan_result result;
  CHECK(sc_scan_window(g_scanner, &window, 3, JOB_HOLD_MS, &context, &result) ==
        SC_WINDOW_SCANNED);
  CHECK(result.resolution_ppi_x10000 == 20000000);
  long length = 0;
  char* log = read_file(log_path, &length);
  CHECK(log != NULL);
  const char* set_window = strstr(log, "0 80 84 24000000000000540000 ");
  CHECK(set_window != NULL);
  CHECK(descriptor_field(set_window, 10) ==
        (uint32_t)((20000000ull * stretch + 5000) / 10000));
  CHECK(descriptor_field(set_window, 18) ==
        (uint32_t)(((uint64_t)fields.first_line * stretch + 5000) / 10000));
  CHECK(descriptor_field(set_window, 26) == fields.lines);
  char write_byte[64];
  snprintf(write_byte, sizeof write_byte,
           "3b010000000000000b00 01034200000000000005%02x\n",
           (unsigned)fields.line_period_byte_or_0_to_leave_it);
  const char* after_write = after_line(log, write_byte);
  after_line(after_write, "3b010000000000000b00 0103420000000000000502\n");
  free(log);
}

typedef struct frame_along {
  int32_t start_um;
  int32_t length_um;
} frame_along;

static const frame_along LAST_6X6_FRAMES_OF_KEPT_STRIPS[] = {
  {123434, 57464}, {127145, 56611}, {125911, 57655}, {126482, 57343},
  {124192, 57559}, {126001, 57369}, {124482, 57464}, {124477, 57655},
  {119339, 57655}, {124482, 57941}, {121952, 48006}, {122668, 57845},
  {125525, 57845}, {122668, 57750}, {133493, 55007},
};

static sc_window make_last_6x6_window(frame_along frame) {
  int32_t holder_end_um = ft_get_holder_end_um(ft_find_holder(MEDIUM_HOLDER));
  int32_t start_um = frame.start_um - 2000;
  int32_t end_um = frame.start_um + frame.length_um + 2000;
  if(end_um > holder_end_um) end_um = holder_end_um;
  return make_window(460, start_um, 57130, end_um - start_um, 3461, DMAX_BIN,
                     0);
}

static void test_the_last_6x6_frames_scan_whole_on_a_slowed_drum(void) {
  open_scanner_in_a_fresh_session();
  for(uint32_t index = 0; index < sizeof LAST_6X6_FRAMES_OF_KEPT_STRIPS /
                                    sizeof LAST_6X6_FRAMES_OF_KEPT_STRIPS[0];
      index++) {
    sc_window window =
      make_last_6x6_window(LAST_6X6_FRAMES_OF_KEPT_STRIPS[index]);
    sc_window_fields stock;
    CHECK(sc_plan_window(&window, &ft_lens_default,
                         ft_find_holder(MEDIUM_HOLDER), &stock, NULL) == 0);
    sc_task_context context = make_context(JOB_LAMP, 0);
    context.holder_id = MEDIUM_HOLDER;
    sc_scan_result result;
    window = with_exposure(window, 170);
    CHECK(sc_scan_window(g_scanner, &window, 3, 0, &context, &result) ==
          SC_WINDOW_SCANNED);
    CHECK(result.line_period_byte > SC_LINE_PERIOD_BYTE_STOCK);
    CHECK(result.window_lines == stock.lines);
  }
}

static sc_fields_scan dmax_scan_to_the_24x217_end(void) {
  sc_fields_scan scan;
  memset(&scan, 0, sizeof scan);
  scan.name = "crop";
  scan.what = "crop to the holder end";
  scan.keep_lines = 3;
  scan.fields = plan(with_exposure(
    make_window(4000, 172225, 24100, 59775, 2057, DMAX_BIN, 0), 222));
  return scan;
}

static void test_an_unslowed_drum_is_capped_by_the_full_stretch(void) {
  open_scanner_in_a_fresh_session();
  sc_fields_scan scan = dmax_scan_to_the_24x217_end();
  scan.fields.is_drum_slowed_to_the_line_period = false;
  scan.fields.line_period_byte_or_0_to_leave_it = 254;
  uint32_t stretch = sc_get_line_period_stretch_x10000(
    254, sc_get_window_line_period_setting(&scan.fields));
  sc_task_context context = make_context(JOB_LAMP, 0);
  sc_scan_result result;
  CHECK(sc_scan_fields(g_scanner, &scan, &context, &result) == 0);
  CHECK(result.window_lines == scan.fields.lines * 10000ull / stretch);
  long length = 0;
  char* log = read_file(getenv("FTIO_FAKE_LOG"), &length);
  CHECK(log != NULL);
  const char* set_window = NULL;
  for(const char* line = strstr(log, "0 80 84 24000000000000540000 ");
      line != NULL; line = strstr(line + 1, "0 80 84 24000000000000540000 ")) {
    if(descriptor_field(line, 10) != 0) set_window = line;
  }
  CHECK(set_window != NULL);
  CHECK(result.window_lines < scan.fields.lines);
  CHECK(descriptor_field(set_window, 26) == result.window_lines);
  free(log);
}

static void test_a_slowed_scan_one_line_too_long_is_capped(void) {
  open_scanner_in_a_fresh_session();
  sc_fields_scan scan = dmax_scan_to_the_24x217_end();
  uint32_t lines_to_the_end = scan.fields.lines;
  sc_task_context context = make_context(JOB_LAMP, 0);
  sc_scan_result result;
  CHECK(sc_scan_fields(g_scanner, &scan, &context, &result) == 0);
  CHECK(result.window_lines == lines_to_the_end);
  scan.fields.lines = lines_to_the_end + 1;
  CHECK(sc_scan_fields(g_scanner, &scan, &context, &result) == 0);
  CHECK(result.window_lines <= lines_to_the_end);
}

static void test_preview_on_3x6x6_runs_its_ppi_and_length(void) {
  const char* log_path = getenv("FTIO_FAKE_LOG");
  CHECK(log_path != NULL);
  open_scanner_in_a_fresh_session();
  sc_task_context context = make_context(JOB_LAMP, 0);
  context.holder_id = MEDIUM_HOLDER;
  sc_scan_result result;
  CHECK(sc_scan_preview(g_scanner, 0, 0, &context, &result) ==
        SC_WINDOW_SCANNED);
  CHECK(result.window_lines == MEDIUM_PREVIEW_LINES);
  CHECK(result.kept_lines == MEDIUM_PREVIEW_LINES);
  CHECK(result.resolution_ppi_x10000 == MEDIUM_PREVIEW_RESOLUTION_FIELD);
  long length = 0;
  char* log = read_file(log_path, &length);
  CHECK(log != NULL);
  const char* set_window = strstr(log, "0 80 84 24000000000000540000 ");
  CHECK(set_window != NULL);
  CHECK(descriptor_field(set_window, 10) == MEDIUM_PREVIEW_RESOLUTION_FIELD);
  CHECK(descriptor_field(set_window, 26) ==
        MEDIUM_PREVIEW_LINES + MEDIUM_PREVIEW_LEAD_LINES);
  CHECK(descriptor_field(set_window, 64) == PREVIEW_DRUM_STEPS_WITH_THE_LEAD);
  free(log);
}

int main(int argc, char** argv) {
  CHECK(argc >= 2);
  load_repo_holders();
  test_mode mode = classify_mode(argv[1]);
  bool has_fixture_path = argc == 3;
  switch(mode) {
    case MODE_PINS:
      test_pins();
      break;
    case MODE_REFUSE: {
      open_scanner();
      check_only_the_inquiry_was_sent();
      test_refused_window_sends_nothing();
      test_a_preview_without_its_memory_is_refused_unsent();
      break;
    }
    case MODE_WINDOWS:
      CHECK(has_fixture_path);
      test_every_window_case_in_one_process(argv[2]);
      test_set_window_sends_a_read_only_template_as_it_stands();
      test_first_scan_after_a_microcode_upload_holds_the_first_hold_again();
      test_preview_when_the_move_ends_before_the_first_poll();
      test_preview_on_3x6x6_runs_its_ppi_and_length();
      test_a_frame_is_focused_and_scanned_in_one_held_window();
      test_the_next_frame_joins_the_held_window();
      test_an_earlier_frame_is_reached_forward_in_the_held_window();
      test_a_frame_the_held_window_does_not_fit_gets_its_own();
      test_a_frame_up_to_the_holder_end_is_scanned_by_its_own_window();
      test_a_focus_place_the_drum_could_run_from_past_the_end_is_not_held();
      test_a_task_without_single_pass_closes_the_held_window_first();
      test_a_frame_without_a_focus_reading_opens_the_held_window();
      test_a_held_dmax_window_reads_and_scans_at_its_line_time();
      test_a_held_window_never_leaves_the_drum_range();
      test_optics_near_their_limit_are_approached_from_as_far_as_is_safe();
      test_a_scanner_on_flexcolors_default_curve_scans_at_6300();
      test_a_cancel_at_any_step_of_a_held_window_brings_it_home();
      test_line_period_byte_is_set_capped_and_restored_in_one_scan();
      test_exposure_slows_the_drum_in_the_descriptor();
      test_the_last_6x6_frames_scan_whole_on_a_slowed_drum();
      test_an_unslowed_drum_is_capped_by_the_full_stretch();
      test_a_slowed_scan_one_line_too_long_is_capped();
      test_a_faulty_table_is_read_at_the_length_its_counts_give();
      test_a_faulty_table_with_a_bad_header_is_no_table();
      test_a_failed_read_of_the_faulty_table_is_no_table();
      test_a_faulty_table_that_comes_short_is_used_and_said();
      break;
    case MODE_UNPLUG:
      test_a_microcode_upload_forgets_a_line_period_byte_left_unrestored();
      break;
    case MODE_UNKNOWN:
      CHECK(mode != MODE_UNKNOWN);
      break;
  }
  return TEST_DONE();
}
