/* SPDX-License-Identifier: GPL-2.0-or-later */
/* sc_window on ftio_fake. Each mode runs in a fresh process (sc_run's
 * first-scan hold and ftio_fake's virtual clock are per process), with
 * FTIO_FAKE_DEVS=micro-scan and FTIO_FAKE_LOG set by the Makefile:
 *   test_window pins             the um -> descriptor fields, refusals
 *   test_window refuse           a refused window sends nothing
 *   test_window share FIXTURE    ft's share job (scan --job share_pf.job)
 *   test_window detail FIXTURE   ft's detail job (scan --job detail.job)
 *   test_window preview FIXTURE  ft frames' standard preview
 *   test_window crop FIXTURE     ft crop 1000 5 5 5 5 -n 3 -h 0
 * A scan mode replays ft's run through sc_window with the windows in um
 * and then compares FTIO_FAKE_LOG with FIXTURE, the CDB log captured
 * from ft on the fake (the job runs before ft's job commands were
 * removed), byte for byte. The logs are not in the repository: a
 * FIXTURE that does not exist is skipped ("SKIP: no CDB fixture ..."),
 * the scan and its checks still run. */
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ft_focus.h"
#include "ft_geom.h"
#include "sancho.h"
#include "sc_safety.h"
#include "sc_window.h"
#include "test/ftest.h"

/* ft's job lamp level (its job code, since removed, set it: "the lamp level
 * persists") */
#define JOB_LAMP 255
/* ft's crop and focus-crop hold (ft_crop_request.hold of a job) */
#define JOB_HOLD_MS 3000
/* ft's default first hold (main.c g_first_hold) */
#define DEFAULT_FIRST_HOLD_MS 10000
#define MESSAGE_MAX 4096

/* the last error message (refusals) */
static char last_error[MESSAGE_MAX];

static void keep_message(sc_message_stream stream, const char* text) {
  if(stream == SC_MESSAGE_ERROR) {
    snprintf(last_error, sizeof last_error, "%s", text);
  }
}

static void ignore_table(void* context, const uint8_t* table, uint32_t length) {
  (void)context;
  (void)table;
  (void)length;
}

static int32_t go_on(void* context) {
  (void)context;
  return 0;
}

static int32_t ignore_line(void* context, const uint8_t* line,
                           uint32_t length) {
  (void)context;
  (void)line;
  (void)length;
  return 0;
}

static void ignore_close(void* context) { (void)context; }

static int32_t ignore_image_begin(void* context, int64_t lines,
                                  uint16_t block_length) {
  (void)context;
  (void)lines;
  (void)block_length;
  return 0;
}

static void ignore_image_end(void* context, int64_t kept, int64_t wanted,
                             uint16_t block_length) {
  (void)context;
  (void)kept;
  (void)wanted;
  (void)block_length;
}

static sc_scan_sinks g_sinks;
static volatile int g_abort;

/* A context as ft's job code had it: lamp, holds, the default curve. */
static sc_task_context make_context(int32_t lamp, uint32_t first_hold_ms) {
  sc_task_context context;
  memset(&g_sinks, 0, sizeof g_sinks);
  g_sinks.faulty_pixels = ignore_table;
  g_sinks.calibration_begin = go_on;
  g_sinks.calibration_line = ignore_line;
  g_sinks.calibration_end = ignore_close;
  g_sinks.calibration_done = go_on;
  g_sinks.image_begin = ignore_image_begin;
  g_sinks.image_line = ignore_line;
  g_sinks.image_end = ignore_image_end;
  memset(&context, 0, sizeof context);
  context.abort = &g_abort;
  context.lamp = lamp;
  context.first_hold_ms = first_hold_ms;
  context.image_hooks_on = true;
  context.lens = &ft_lens_default;
  context.sinks = &g_sinks;
  context.message = keep_message;
  return context;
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
  return window;
}

/* sc_plan_window's fields for window, which must pass */
static sc_window_fields plan(sc_window window) {
  sc_window_fields fields;
  memset(&fields, 0, sizeof fields);
  CHECK(sc_plan_window(&window, &ft_lens_default, &fields, keep_message) == 0);
  return fields;
}

/* sc_plan_window refuses window with exactly this message */
static void refuse(sc_window window, const char* want) {
  sc_window_fields fields;
  last_error[0] = 0;
  CHECK(sc_plan_window(&window, &ft_lens_default, &fields, keep_message) == -1);
  if(strcmp(last_error, want) != 0) {
    fprintf(stderr, "got: %swant: %s", last_error, want);
  }
  CHECK(strcmp(last_error, want) == 0);
}

static void test_pins(void) {
  /* libft's first CCD pixel is sc_window's integer one */
  CHECK(FT_CCD_FIRST_PIXEL == 144.0);

  /* The window of ft's share job (fixture line 318: res 17290000
   * x 2848 y 136 px 2177 lines 13070, CCD/lens 378336/619301). By hand:
   * s = 1729 (1500..2000): effective 1729 x (1853875 + 7 x 1729) /
   * 1875000 = 1720.68, axis (5137625 + 19 x 1729) / 1250 = 4136.38;
   * ref = 10 x 30 / 127 + 144 = 146.362; cx = 4136.38 + (146.362 -
   * 4136.38) x 1720.68 / 6000 = 2992.12 -> 2848.12 past pixel 144 ->
   * 2848. Lines: 2000 x 1729 / 25400 = 136.14 -> 136; 31980 x 1729 /
   * 25400 = 2176.9 -> 2177; 192000 x 1729 / 25400 = 13069.6 -> 13070. */
  sc_window_fields fields =
    plan(make_window(10, 2000, 31980, 192000, 1729, 1, 0));
  CHECK(fields.resolution == 17290000);
  CHECK(fields.bin == 1);
  CHECK(fields.first_pixel == 2848);
  CHECK(fields.first_line == 136);
  CHECK(fields.pixels == 2177);
  CHECK(fields.lines == 13070);
  CHECK(fields.ccd == 378336);
  CHECK(fields.lens == 619301);

  /* its focus crops (fixture lines 8 and 163): x 1600 um -> ref
   * 521.953, cx - 144 = 2955.83 -> 2956; 21500 -> 1463.5.. -> 1464;
   * 59500 -> 4050.2 -> 4050; 24400 -> 1660.9 -> 1661; 1000 -> 68.07 ->
   * 68; offset -4300 on both: 378336 - 4300, 619301 - 4300 */
  fields = plan(make_window(1600, 21500, 24400, 1000, 1729, 1, -4300));
  CHECK(fields.first_pixel == 2956);
  CHECK(fields.first_line == 1464);
  CHECK(fields.pixels == 1661);
  CHECK(fields.lines == 68);
  CHECK(fields.ccd == 374036);
  CHECK(fields.lens == 615001);
  fields = plan(make_window(1600, 59500, 24400, 1000, 1729, 1, 4300));
  CHECK(fields.first_line == 4050);
  CHECK(fields.ccd == 382636);
  CHECK(fields.lens == 623601);

  /* the pass of ft's detail job (fixture line 8): 3150 nominal,
   * cx = 4118 + (146.362 - 4118) x 3150 / 6000 = 2032.89 -> 1888.89 ->
   * 1889; 1000 -> 124.02 -> 124; 31980 -> 3966.02 -> 3966; 80000 ->
   * 9921.26 -> 9921 */
  fields = plan(make_window(10, 1000, 31980, 80000, 3150, 1, 0));
  CHECK(fields.resolution == 31500000);
  CHECK(fields.first_pixel == 1889);
  CHECK(fields.first_line == 124);
  CHECK(fields.pixels == 3966);
  CHECK(fields.lines == 9921);
  CHECK(fields.ccd == 462680);
  CHECK(fields.lens == 860813);

  /* ft crop 1000 5 5 5 5: bin 0 -> 6 (1000 x 6 =
   * 6000, the reference scale): (5000 x 30 / 127) / 6 = 196.85 -> 197 */
  fields = plan(make_window(5000, 5000, 5000, 5000, 1000, 0, 0));
  CHECK(fields.resolution == 10000000);
  CHECK(fields.bin == 6);
  CHECK(fields.first_pixel == 197);
  CHECK(fields.first_line == 197);
  CHECK(fields.pixels == 197);
  CHECK(fields.lines == 197);
  CHECK(fields.ccd == 285187);
  CHECK(fields.lens == 998540);

  /* the spec's example task window: 3200 nominal, ref = 1200 x 30 /
   * 127 + 144 = 427.465, cx = 4118 + (427.465 - 4118) x 3200 / 6000 =
   * 2149.71 -> 2005.71 -> 2006; 38500 -> 4850.39 -> 4850; 24600 ->
   * 3099.21 -> 3099; 37000 -> 4661.42 -> 4661 */
  fields = plan(make_window(1200, 38500, 24600, 37000, 3200, 1, -1180));
  CHECK(fields.first_pixel == 2006);
  CHECK(fields.first_line == 4850);
  CHECK(fields.pixels == 3099);
  CHECK(fields.lines == 4661);

  /* 2000..3150, the second correction: s = 2500, effective 2500 x
   * 5737650 / 5750000 = 2494.63, axis 1900130 / 460 = 4130.72; ref =
   * 5000 x 30 / 127 + 144 = 1325.10; cx = 4130.72 + (1325.10 - 4130.72)
   * x 2494.63 / 6000 = 2964.22 -> 2820.22 -> 2820 */
  fields = plan(make_window(5000, 0, 1000, 1000, 2500, 1, 0));
  CHECK(fields.first_pixel == 2820);

  /* exact ties round up: 25781 um = 6090 px at 6000 (25781 x 30 =
   * 773430 = 127 x 6090), ref 6234, cx = 4118 + 2116 x 3750 / 6000 =
   * 5440.5 -> 5296.5 -> 5297 (libft's double lands on 5296.4999...);
   * 4095 um at 2540 ppi = 409.5 lines -> 410 */
  fields = plan(make_window(25781, 0, 1000, 1000, 3750, 1, 0));
  CHECK(fields.first_pixel == 5297);
  fields = plan(make_window(5000, 4095, 1000, 1000, 2540, 0, 0));
  CHECK(fields.bin == 2);
  CHECK(fields.first_line == 410);

  /* refusals, with sc_check_crop's order and words */
  refuse(make_window(5000, 5000, 5000, 5000, 524, 0, 0),
         "window: ppi 525..6300\n");
  refuse(make_window(0, 5000, 32001, 5000, 1000, 0, 0),
         "window: outside the holder area FlexColor scanned "
         "(x+w <= 32000 um, y+h <= 231000 um)\n");
  refuse(make_window(5000, 230000, 5000, 1001, 1000, 0, 0),
         "window: outside the holder area FlexColor scanned "
         "(x+w <= 32000 um, y+h <= 231000 um)\n");
  refuse(make_window(5000, 5000, 5000, 5000, 1000, 5, 0),
         "window: bin 5 not usable at 1000 ppi (the optics ppi x bin "
         "must be 1500..6300)\n");
  refuse(make_window(1600, 21500, 24400, 1000, 1729, 1, 2000000),
         "window: focus offset 2000000 out of range\n");
  refuse(make_window(1600, 21500, 24400, 1000, 1729, 1, 100000),
         "CCD/lens 478336/719301 outside the safe range (CCD "
         "56674..466453, lens 217000..1010000, lens - CCD >= 150000)\n");
  refuse(make_window(0, 5000, 31900, 5000, 6300, 0, 0),
         "window: runs off the CCD at this scale\n");

  /* ft's double mm path (sc_check_crop, before ft crop sends
   * anything): fields that round to 0, as ft crop rounds them */
  sc_crop_window crop;
  memset(&crop, 0, sizeof crop);
  crop.ppi = 1000;
  crop.x = 5;
  crop.y = 5;
  crop.w = 5;
  crop.h = 5;
  crop.ccd = -1;
  int64_t ccd = 0;
  int64_t lens = 0;
  CHECK(sc_check_crop(&crop, &ft_lens_default, &ccd, &lens, keep_message) == 0);
  /* 0.001 mm at 1000 ppi: 0.039 pixels -> 0 */
  crop.w = 0.001;
  last_error[0] = 0;
  CHECK(sc_check_crop(&crop, &ft_lens_default, &ccd, &lens, keep_message) ==
        -1);
  CHECK(strcmp(last_error,
               "crop: w 0.001 mm rounds to 0 pixels at 1000 "
               "ppi\n") == 0);
  /* 0.012 mm at 1000 ppi: 0.47 lines -> 0 */
  crop.w = 5;
  crop.h = 0.012;
  last_error[0] = 0;
  CHECK(sc_check_crop(&crop, &ft_lens_default, &ccd, &lens, keep_message) ==
        -1);
  CHECK(strcmp(last_error,
               "crop: h 0.012 mm rounds to 0 lines at 1000 "
               "ppi\n") == 0);
}

/* the whole of path, or NULL; *length its bytes */
static char* read_file(const char* path, long* length);

/* FTIO_FAKE_LOG holds the INQUIRY only: one line, nothing sent since */
static void check_nothing_sent(void) {
  long length = 0;
  char* log = read_file(getenv("FTIO_FAKE_LOG"), &length);
  CHECK(log != NULL);
  CHECK(log != NULL && length > 0 && strchr(log, '\n') == log + length - 1);
  free(log);
}

/* last_error is exactly want */
static void check_said(const char* want) {
  if(strcmp(last_error, want) != 0) {
    fprintf(stderr, "got: %swant: %s", last_error, want);
  }
  CHECK(strcmp(last_error, want) == 0);
}

/* sc_scan_window refuses window, says want and sends nothing */
static void refuse_scan(sc_window window, const char* want) {
  sc_task_context context = make_context(JOB_LAMP, 0);
  sc_scan_result result;
  last_error[0] = 0;
  CHECK(sc_scan_window(&window, 0, JOB_HOLD_MS, &context, &result) ==
        SC_WINDOW_REFUSED);
  CHECK(result.image_read == false);
  check_said(want);
  check_nothing_sent();
}

/* sc_scan_fields refuses fields, says want and sends nothing */
static void refuse_fields(sc_window_fields fields, const char* want) {
  sc_task_context context = make_context(JOB_LAMP, 0);
  sc_scan_result result;
  sc_fields_scan scan;
  memset(&scan, 0, sizeof scan);
  scan.name = "crop";
  scan.what = "synthesized crop";
  scan.fields = fields;
  scan.hold_ms = JOB_HOLD_MS;
  last_error[0] = 0;
  CHECK(sc_scan_fields(&scan, &context, &result) == -1);
  CHECK(result.image_read == false);
  check_said(want);
  check_nothing_sent();
}

#define HOLDER_REFUSAL                                 \
  "window: outside the holder area FlexColor scanned " \
  "(x+w <= 32000 um, y+h <= 231000 um)\n"
#define SAFE_RANGE                               \
  " outside the safe range (CCD 56674..466453, " \
  "lens 217000..1010000, lens - CCD >= 150000)\n"

/* A refused window sends nothing: the log keeps only the INQUIRY. */
static void test_refuse(void) {
  refuse_scan(make_window(1600, 21500, 24400, 1000, 1729, 1, 100000),
              "CCD/lens 478336/719301" SAFE_RANGE);
  refuse_scan(make_window(0, 5000, 31900, 5000, 6300, 0, 0),
              "window: runs off the CCD at this scale\n");

  /* the um entry's input checks */
  refuse_scan(make_window(-1, 5000, 5000, 5000, 1000, 0, 0), HOLDER_REFUSAL);
  refuse_scan(make_window(5000, -1, 5000, 5000, 1000, 0, 0), HOLDER_REFUSAL);
  refuse_scan(make_window(5000, 5000, 0, 5000, 1000, 0, 0), HOLDER_REFUSAL);
  refuse_scan(make_window(5000, 5000, -5, 5000, 1000, 0, 0), HOLDER_REFUSAL);
  refuse_scan(make_window(5000, 5000, 5000, 0, 1000, 0, 0), HOLDER_REFUSAL);
  refuse_scan(make_window(5000, 5000, 5000, -5, 1000, 0, 0), HOLDER_REFUSAL);
  /* 24 um at 525 ppi: 24 x 525 / 25400 = 0.496 lines -> 0 */
  refuse_scan(make_window(5000, 5000, 5000, 24, 525, 0, 0),
              "window: h 24 um rounds to 0 lines at 525 ppi\n");
  /* 1 um at 1000 ppi: 0.039 pixels -> 0 (once sent as @22 = 0) */
  refuse_scan(make_window(5000, 5000, 1, 5000, 1000, 0, 0),
              "window: w 1 um rounds to 0 pixels at 1000 ppi\n");
  refuse_scan(make_window(5000, 5000, 5000, 5000, 6301, 0, 0),
              "window: ppi 525..6300\n");
  refuse_scan(make_window(5000, 5000, 5000, 5000, 524, 0, 0),
              "window: ppi 525..6300\n");
  refuse_scan(make_window(5000, 5000, 5000, 5000, 1000, -1, 0),
              "window: bin -1 not usable at 1000 ppi (the optics ppi x bin "
              "must be 1500..6300)\n");
  refuse_scan(make_window(5000, 5000, 5000, 5000, 1000, 5, 0),
              "window: bin 5 not usable at 1000 ppi (the optics ppi x bin "
              "must be 1500..6300)\n");
  /* FOCUS_OFFSET_MAX = FT_LENS_MAX_STEPS = 1010000 (sancho/sc_window.c:49,
   * libft/core/ft_focus.h:92): at the limit the offset passes and the
   * pair (285187/998540 on the curve) is refused; one beyond, the offset */
  refuse_scan(make_window(5000, 5000, 5000, 5000, 1000, 0, 1010000),
              "CCD/lens 1295187/2008540" SAFE_RANGE);
  refuse_scan(make_window(5000, 5000, 5000, 5000, 1000, 0, -1010000),
              "CCD/lens -724813/-11460" SAFE_RANGE);
  refuse_scan(make_window(5000, 5000, 5000, 5000, 1000, 0, 1010001),
              "window: focus offset 1010001 out of range\n");
  refuse_scan(make_window(5000, 5000, 5000, 5000, 1000, 0, -1010001),
              "window: focus offset -1010001 out of range\n");

  /* the fields entry checks what it sends (ft crop 1000 5 5 5 5's fields) */
  sc_window_fields good = plan(make_window(5000, 5000, 5000, 5000, 1000, 0, 0));
  sc_window_fields fields = good;
  fields.bin = 0;
  refuse_fields(fields, "crop: bin 0 is not one of 1, 2, 3, 4, 6, 12\n");
  fields.bin = 5;
  refuse_fields(fields, "crop: bin 5 is not one of 1, 2, 3, 4, 6, 12\n");
  fields.bin = 24;
  refuse_fields(fields, "crop: bin 24 is not one of 1, 2, 3, 4, 6, 12\n");
  fields = good;
  fields.pixels = 0;
  refuse_fields(fields, "crop: 0 pixels per line\n");
  fields = good;
  fields.lines = 0;
  refuse_fields(fields, "crop: 0 lines\n");
  fields = good;
  /* 10001 x 6 bytes > 60000, one ReadExt */
  fields.pixels = 10001;
  refuse_fields(fields, "crop: line too long for one ReadExt\n");
  /* sc_safety.h:21: CCD past the lens, the calibration never came */
  fields = good;
  fields.ccd = 1020000;
  fields.lens = 997296;
  refuse_fields(fields, "CCD/lens 1020000/997296" SAFE_RANGE);
  /* a negative CCD would be written wrapped: never "keep" here */
  fields = good;
  fields.ccd = -1;
  refuse_fields(fields, "CCD/lens -1/998540" SAFE_RANGE);

  /* a lamp above 255 (one byte; 0 there keeps the level) is refused at
   * every entry that scans with a context */
  sc_task_context context = make_context(256, 0);
  sc_scan_result result;
  sc_window window = make_window(5000, 5000, 5000, 5000, 1000, 0, 0);
  const char* lamp_refusal = "lamp 256 outside 0..255 (< 0 keeps it)\n";
  last_error[0] = 0;
  CHECK(sc_scan_window(&window, 0, JOB_HOLD_MS, &context, &result) ==
        SC_WINDOW_REFUSED);
  check_said(lamp_refusal);
  check_nothing_sent();
  last_error[0] = 0;
  CHECK(sc_scan_preview(0, 0, &context, &result) == SC_WINDOW_REFUSED);
  check_said(lamp_refusal);
  check_nothing_sent();
  sc_fields_scan scan;
  memset(&scan, 0, sizeof scan);
  scan.name = "crop";
  scan.what = "synthesized crop";
  scan.fields = good;
  last_error[0] = 0;
  CHECK(sc_scan_fields(&scan, &context, &result) == -1);
  check_said(lamp_refusal);
  check_nothing_sent();
  uint8_t descriptor[SC_WINDOW_LENGTH];
  uint8_t end[SC_WINDOW_LENGTH];
  sc_copy_scan_template(SC_TEMPLATE_2000, descriptor, end);
  sc_scan_request request;
  memset(&request, 0, sizeof request);
  request.name = "crop";
  request.what = "synthesized crop";
  request.scan = descriptor;
  request.end = end;
  request.ccd = -1;
  request.start_line = -1;
  last_error[0] = 0;
  CHECK(sc_scan_descriptor(&request, &context, &result) == -1);
  check_said(lamp_refusal);
  check_nothing_sent();
}

/* ft's share job: two 5-crop brackets (1 mm bands at 21.5 and 59.5 mm,
 * offsets -4300..+4300 step 2150), then the window at offset 0 */
static void test_share(void) {
  static const int64_t OFFSETS[] = {-4300, -2150, 0, 2150, 4300};
  static const int32_t BANDS_UM[] = {21500, 59500};
  sc_task_context context = make_context(JOB_LAMP, 0);
  sc_scan_result result;
  for(uint32_t band = 0; band < 2; band++) {
    for(uint32_t index = 0; index < 5; index++) {
      sc_window crop =
        make_window(1600, BANDS_UM[band], 24400, 1000, 1729, 1, OFFSETS[index]);
      CHECK(sc_scan_window(&crop, 0, JOB_HOLD_MS, &context, &result) ==
            SC_WINDOW_SCANNED);
    }
  }
  sc_window window = make_window(10, 2000, 31980, 192000, 1729, 1, 0);
  CHECK(sc_scan_window(&window, 0, JOB_HOLD_MS, &context, &result) ==
        SC_WINDOW_SCANNED);
  CHECK(result.kept_lines == 13070);
}

/* ft's detail job: one detailed pass at 3150 ppi, bin 1 */
static void test_detail(void) {
  sc_task_context context = make_context(JOB_LAMP, 0);
  sc_scan_result result;
  sc_window window = make_window(10, 1000, 31980, 80000, 3150, 1, 0);
  CHECK(sc_scan_window(&window, 0, JOB_HOLD_MS, &context, &result) ==
        SC_WINDOW_SCANNED);
  CHECK(result.kept_lines == 9921);
}

/* the progress events of one scan, in order */
#define EVENTS_MAX 256
static ft_progress g_events[EVENTS_MAX];
static uint32_t g_event_count;

static void keep_progress(void* context, const ft_progress* event) {
  (void)context;
  if(g_event_count < EVENTS_MAX) g_events[g_event_count] = *event;
  g_event_count++;
}

/* g_events is every calibration_events line count (step/total) tagged
 * FT_PROGRESS_CALIBRATION, then lines tagged FT_PROGRESS_LINES, ending at
 * image_total/image_total */
static void check_progress(const int64_t (*calibration)[2],
                           uint32_t calibration_count, int64_t image_total) {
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

/* the calibration floods' events: every 50 lines of 200, then of 50 */
static const int64_t CALIBRATION_EVENTS[][2] = {
  {50, 200}, {100, 200}, {150, 200}, {200, 200}, {50, 50}};
#define CALIBRATION_EVENT_COUNT \
  (sizeof CALIBRATION_EVENTS / sizeof CALIBRATION_EVENTS[0])

/* ft frames' standard preview (frames -h 0: hold 0); its progress, the
 * calibration floods tagged apart from the image's */
static void test_preview(void) {
  sc_task_context context = make_context(JOB_LAMP, 0);
  sc_scan_result result;
  g_event_count = 0;
  context.progress = keep_progress;
  CHECK(sc_scan_preview(0, 0, &context, &result) == SC_WINDOW_SCANNED);
  /* the result is the stock preview's; the progress counts the
   * barcode's lead too (it takes the time): 50, .., 5450, then 5453 */
  CHECK(result.kept_lines == 4795);
  CHECK(result.window_lines == 4795);
  CHECK(g_event_count == CALIBRATION_EVENT_COUNT + 5453 / 50 + 1);
  check_progress(CALIBRATION_EVENTS, CALIBRATION_EVENT_COUNT, 5453);
}

/* ft crop 1000 5 5 5 5 -n 3 -h 0 (lamp kept, hold 0,
 * the default first hold) */
static void test_crop(void) {
  sc_task_context context = make_context(-1, DEFAULT_FIRST_HOLD_MS);
  sc_scan_result result;
  sc_window window = make_window(5000, 5000, 5000, 5000, 1000, 0, 0);
  g_event_count = 0;
  context.progress = keep_progress;
  CHECK(sc_scan_window(&window, 3, 0, &context, &result) == SC_WINDOW_SCANNED);
  CHECK(result.kept_lines == 3);
  /* an image flood shorter than a calibration one is still lines */
  CHECK(g_event_count == CALIBRATION_EVENT_COUNT + 1);
  check_progress(CALIBRATION_EVENTS, CALIBRATION_EVENT_COUNT, 3);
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

/* FTIO_FAKE_LOG equals fixture byte for byte; else the first line that
 * differs is named. A fixture that does not exist is skipped (said). */
static void compare_log(const char* mode_word, const char* fixture) {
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

/* What one run of this program tests. */
typedef enum {
  MODE_PINS,
  MODE_REFUSE,
  MODE_SHARE,
  MODE_DETAIL,
  MODE_PREVIEW,
  MODE_CROP,
  MODE_UNKNOWN
} test_mode;

static test_mode classify_mode(const char* word) {
  static const struct {
    const char* word;
    test_mode mode;
  } MODES[] = {
    {"pins", MODE_PINS},     {"refuse", MODE_REFUSE},   {"share", MODE_SHARE},
    {"detail", MODE_DETAIL}, {"preview", MODE_PREVIEW}, {"crop", MODE_CROP},
  };
  for(uint32_t index = 0; index < sizeof MODES / sizeof MODES[0]; index++) {
    if(strcmp(MODES[index].word, word) == 0) return MODES[index].mode;
  }
  return MODE_UNKNOWN;
}

/* the INQUIRY sc_find_and_open_scanner sends is every log's first line */
static void open_scanner(void) {
  scanner_info scanner =
    sc_find_and_open_scanner(SC_PREFER_MICROCODE, NULL, keep_message);
  CHECK(scanner.device_handle != IO_NO_SCANNER);
}

int main(int argc, char** argv) {
  CHECK(argc >= 2);
  test_mode mode = classify_mode(argv[1]);
  /* a scan mode names its fixture */
  bool has_fixture = argc == 3;
  switch(mode) {
    case MODE_PINS:
      test_pins();
      break;
    case MODE_REFUSE: {
      open_scanner();
      check_nothing_sent();
      test_refuse();
      break;
    }
    case MODE_SHARE:
      CHECK(has_fixture);
      open_scanner();
      test_share();
      compare_log(argv[1], argv[2]);
      break;
    case MODE_DETAIL:
      CHECK(has_fixture);
      open_scanner();
      test_detail();
      compare_log(argv[1], argv[2]);
      break;
    case MODE_PREVIEW:
      CHECK(has_fixture);
      open_scanner();
      test_preview();
      compare_log(argv[1], argv[2]);
      break;
    case MODE_CROP:
      CHECK(has_fixture);
      open_scanner();
      test_crop();
      compare_log(argv[1], argv[2]);
      break;
    case MODE_UNKNOWN:
      CHECK(mode != MODE_UNKNOWN);
      break;
  }
  return TEST_DONE();
}
