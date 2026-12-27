/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "sc_run.h"

#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "ft_endian.h"
#include "ft_preview.h"
#include "io_scsi.h"
#include "sc_commands.h"
#include "sc_internal.h"
#include "sc_motion.h"
#include "sc_safety.h"
#include "sc_scan.h"
#include "sc_stream.h"

static const uint8_t PREVIEW_SESSION5_SEQ73[] = {
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x4c, 0x00, 0x00, 0x00, 0x50,
  0x1b, 0xd0, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x02, 0x9a, 0x00, 0x00, 0x12, 0xbb, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x0c, 0x00, 0xe6, 0x00, 0x01, 0x00, 0x03, 0xe3, 0xd7,
  0x00, 0x0f, 0x52, 0xd6, 0x00, 0x00, 0x5f, 0xb4, 0x00, 0x00, 0x00, 0x02,
  0x00, 0x00, 0x1e, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0xb4,
};
typedef char
  PREVIEW_SESSION5_SEQ73_is_84[sizeof PREVIEW_SESSION5_SEQ73 == 84 ? 1 : -1];
static const uint8_t PREVIEW_END_SESSION5_SEQ64719[] = {
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x4c, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0xe6, 0x00, 0x01, 0x00, 0x03, 0xe3, 0xd7,
  0x00, 0x0f, 0x52, 0xd6, 0x00, 0x00, 0x5f, 0xb4, 0x00, 0x00, 0x00, 0x02,
  0x00, 0x00, 0x1e, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0xb4,
};
typedef char PREVIEW_END_SESSION5_SEQ64719_is_84
  [sizeof PREVIEW_END_SESSION5_SEQ64719 == 84 ? 1 : -1];
static const uint8_t CROP2000_SESSION6_SEQ64676[] = {
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x4c, 0x00, 0x00, 0x01, 0x31,
  0x2d, 0x00, 0x00, 0x00, 0x01, 0x9b, 0x00, 0x00, 0x24, 0x62, 0x00, 0x00,
  0x07, 0x1a, 0x00, 0x00, 0x0a, 0xf7, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x03, 0x00, 0xe6, 0x00, 0x04, 0x00, 0x04, 0x49, 0x6f,
  0x00, 0x0f, 0x37, 0xb0, 0x00, 0x00, 0x5f, 0xb4, 0x00, 0x00, 0x00, 0x02,
  0x00, 0x00, 0x1e, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0xb4,
};
typedef char CROP2000_SESSION6_SEQ64676_is_84
  [sizeof CROP2000_SESSION6_SEQ64676 == 84 ? 1 : -1];
static const uint8_t CROP2000_END_SESSION6_SEQ225610[] = {
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x4c, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0xe6, 0x00, 0x04, 0x00, 0x04, 0x49, 0x6f,
  0x00, 0x0f, 0x37, 0xb0, 0x00, 0x00, 0x5f, 0xb4, 0x00, 0x00, 0x00, 0x02,
  0x00, 0x00, 0x1e, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0xb4,
};
typedef char CROP2000_END_SESSION6_SEQ225610_is_84
  [sizeof CROP2000_END_SESSION6_SEQ225610 == 84 ? 1 : -1];
static const uint8_t CROP1000_SESSION6_SEQ225620[] = {
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x4c, 0x00, 0x00, 0x00, 0x98,
  0x96, 0x80, 0x00, 0x00, 0x00, 0x62, 0x00, 0x00, 0x17, 0xd1, 0x00, 0x00,
  0x04, 0x76, 0x00, 0x00, 0x05, 0xd2, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x06, 0x00, 0xe6, 0x00, 0x02, 0x00, 0x04, 0x49, 0x6f,
  0x00, 0x0f, 0x37, 0xb0, 0x00, 0x00, 0x5f, 0xb4, 0x00, 0x00, 0x00, 0x02,
  0x00, 0x00, 0x1e, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0xb4,
};
typedef char CROP1000_SESSION6_SEQ225620_is_84
  [sizeof CROP1000_SESSION6_SEQ225620 == 84 ? 1 : -1];
static const uint8_t CROP1000_END_SESSION6_SEQ265797[] = {
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x4c, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0xe6, 0x00, 0x02, 0x00, 0x04, 0x49, 0x6f,
  0x00, 0x0f, 0x37, 0xb0, 0x00, 0x00, 0x5f, 0xb4, 0x00, 0x00, 0x00, 0x02,
  0x00, 0x00, 0x1e, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0xb4,
};
typedef char CROP1000_END_SESSION6_SEQ265797_is_84
  [sizeof CROP1000_END_SESSION6_SEQ265797 == 84 ? 1 : -1];
static const uint8_t FRAME3F_SESSION6_SEQ265806[] = {
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x4c, 0x00, 0x00, 0x00, 0x60,
  0x21, 0x60, 0x00, 0x00, 0x01, 0x56, 0x00, 0x00, 0x00, 0x32, 0x00, 0x00,
  0x02, 0x8f, 0x00, 0x00, 0x03, 0xe0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x06, 0x00, 0xe6, 0x00, 0x02, 0x00, 0x06, 0xb2, 0x06,
  0x00, 0x0d, 0xe6, 0xca, 0x00, 0x00, 0x5f, 0xb4, 0x00, 0x00, 0x00, 0x02,
  0x00, 0x00, 0x1e, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0xb4,
};
typedef char FRAME3F_SESSION6_SEQ265806_is_84
  [sizeof FRAME3F_SESSION6_SEQ265806 == 84 ? 1 : -1];
static const uint8_t FRAME3F_END_SESSION6_SEQ296339[] = {
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x4c, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0xe6, 0x00, 0x02, 0x00, 0x06, 0xb2, 0x06,
  0x00, 0x0d, 0xe6, 0xca, 0x00, 0x00, 0x5f, 0xb4, 0x00, 0x00, 0x00, 0x02,
  0x00, 0x00, 0x1e, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0xb4,
};
typedef char FRAME3F_END_SESSION6_SEQ296339_is_84
  [sizeof FRAME3F_END_SESSION6_SEQ296339 == 84 ? 1 : -1];

#define FIRST_PIXEL_BE32_OFFSET 14
#define FIRST_LINE_BE32_OFFSET 18
#define PIXELS_BE32_OFFSET 22
#define LINES_BE32_OFFSET 26
#define CCD_BE32_OFFSET 56
#define LENS_BE32_OFFSET 60
#define FIRMWARE_LEAD_REPEATS 2
#define LEAD_LINES_UNBINNED 12
#define CALIBRATION_TOTAL_MAX_KEEPING_THE_LEAD 20
#define SEEK_POLL_MS 100
#define INQUIRY_MICROCODE_SCAN_STATE_OFFSET 0x35
#define SCAN_STATE_RING_SERVES_IMAGE_LINES 36
#define BYTES_PER_PIXEL 6

#define PAGE_BUFFER_LENGTH 1024
#define STORED_LIST_ONLY "; only the stored faulty pixels are repaired\n"
#define SETTLE_TIMEOUT_MS 120000
#define BATCH_MOVE_MIN_MS 1000
#define BATCH_MOVE_TIMEOUT_MS 30000
#define STATUS_DATA_READY 0x1060
#define STATUS_IDLE 0x0000

void sc_copy_scan_template(sc_scan_template which,
                           uint8_t scan[SC_SET_WINDOW_DESCRIPTOR_BYTES],
                           uint8_t end[SC_SET_WINDOW_DESCRIPTOR_BYTES]) {
  switch(which) {
    case SC_TEMPLATE_PREVIEW:
      memcpy(scan, PREVIEW_SESSION5_SEQ73, sizeof PREVIEW_SESSION5_SEQ73);
      memcpy(end, PREVIEW_END_SESSION5_SEQ64719,
             sizeof PREVIEW_END_SESSION5_SEQ64719);
      break;
    case SC_TEMPLATE_2000:
      memcpy(scan, CROP2000_SESSION6_SEQ64676,
             sizeof CROP2000_SESSION6_SEQ64676);
      memcpy(end, CROP2000_END_SESSION6_SEQ225610,
             sizeof CROP2000_END_SESSION6_SEQ225610);
      break;
    case SC_TEMPLATE_1000:
      memcpy(scan, CROP1000_SESSION6_SEQ225620,
             sizeof CROP1000_SESSION6_SEQ225620);
      memcpy(end, CROP1000_END_SESSION6_SEQ265797,
             sizeof CROP1000_END_SESSION6_SEQ265797);
      break;
    case SC_TEMPLATE_3F:
      memcpy(scan, FRAME3F_SESSION6_SEQ265806,
             sizeof FRAME3F_SESSION6_SEQ265806);
      memcpy(end, FRAME3F_END_SESSION6_SEQ296339,
             sizeof FRAME3F_END_SESSION6_SEQ296339);
      break;
  }
}

static SC_NOT_INLINED_SO_ITS_BUFFERS_LEAVE_THE_STACK_WITH_IT int32_t
read_page_keeping_a_scanner_id(io_scanner_handle scanner,
                               const sc_read_buffer_page* page) {
  uint8_t buffer[PAGE_BUFFER_LENGTH];
  int32_t response = sc_read_page(scanner, page, buffer);
  if(page->offset == SC_SCANNER_ID_FLASH_OFFSET &&
     response >= SC_SCANNER_ID_LENGTH) {
    sc_keep_scanner_id_from_flash(buffer);
  }
  return response;
}

static void read_page_burst(io_scanner_handle scanner,
                            const sc_message_target* message) {
  for(uint32_t i = 0; i < SC_FLEXCOLOR_PAGE_BURST_COUNT; i++) {
    const sc_read_buffer_page* page = &sc_flexcolor_page_burst[i];
    int32_t response = read_page_keeping_a_scanner_id(scanner, page);
    if(response < 0) {
      sc_say(message, SC_MESSAGE_OUT, "%s: %s\n", page->name,
             io_describe_last_failure(response));
    }
  }
}

static uint8_t g_faulty_pixels_table_too_long_for_the_scan_threads_stack
  [SC_FAULTY_PIXELS_TABLE_MAX_BYTES];

static uint16_t find_faulty_pixels_table_bytes_or_0(
  io_scanner_handle scanner, const sc_message_target* message) {
  uint8_t header[SC_FAULTY_PIXELS_HEADER_BYTES];
  int32_t response = sc_read_faulty_pixels(scanner, header, sizeof header);
  if(response < 0) {
    sc_say(message, SC_MESSAGE_OUT, "Faul Pixs header: %s" STORED_LIST_ONLY,
           io_describe_last_failure(response));
    return 0;
  }
  uint16_t table_bytes = 0;
  switch(sc_classify_faulty_pixels_header(header, &table_bytes)) {
    case SC_FAULTY_PIXELS_TABLE_FOLLOWS:
      break;
    case SC_FAULTY_PIXELS_MARKER_MISSING:
      sc_say(message, SC_MESSAGE_OUT,
             "Faul Pixs: the scanner has no table" STORED_LIST_ONLY);
      break;
    case SC_FAULTY_PIXELS_COUNTS_SENSELESS:
      sc_say(message, SC_MESSAGE_OUT,
             "Faul Pixs: the counts are damaged or add up to over "
             "%d" STORED_LIST_ONLY,
             SC_FAULTY_PIXELS_ENTRIES_MAX);
      break;
  }
  return table_bytes;
}

static void read_faulty_pixels(io_scanner_handle scanner,
                               const sc_scan_sinks* sinks,
                               const sc_message_target* message) {
  uint16_t table_bytes = find_faulty_pixels_table_bytes_or_0(scanner, message);
  if(table_bytes == 0) {
    sinks->faulty_pixels(sinks->context, NULL, 0);
    return;
  }
  uint8_t* table = g_faulty_pixels_table_too_long_for_the_scan_threads_stack;
  int32_t response = sc_read_faulty_pixels(scanner, table, table_bytes);
  if(response < 0) {
    sc_say(message, SC_MESSAGE_OUT, "Faul Pixs: %s" STORED_LIST_ONLY,
           io_describe_last_failure(response));
    sinks->faulty_pixels(sinks->context, NULL, 0);
    return;
  }
  if(response < table_bytes) {
    sc_say(message, SC_MESSAGE_OUT,
           "Faul Pixs: only %" PRId32 " of %u bytes came\n", response,
           (unsigned)table_bytes);
  }
  sinks->faulty_pixels(sinks->context, table, (uint32_t)response);
}

static int32_t send_end_once(io_scanner_handle scanner, const uint8_t* end,
                             const sc_message_target* message) {
  int32_t response = sc_send_window(scanner, end);
  if(response < 0) {
    sc_say(message, SC_MESSAGE_OUT, "SetWindow (end): %s\n",
           io_describe_last_failure(response));
    return -1;
  }
  return 0;
}

static void send_end_twice_as_flexcolor_does(io_scanner_handle scanner,
                                             const char* name,
                                             const uint8_t* end,
                                             const sc_message_target* message) {
  sc_say(message, SC_MESSAGE_OUT, "end of scan (%s end descriptor x2)\n", name);
  if(send_end_once(scanner, end, message) != 0) return;
  send_end_once(scanner, end, message);
}

typedef struct flood_progress {
  const sc_scan_request* request;
  ft_progress_type type;
} flood_progress;

static void report_progress(void* context, int64_t kept, int64_t total,
                            bool failed, bool is_full_line) {
  const flood_progress* progress = context;
  const sc_scan_request* request = progress->request;
  if(failed ||
     is_full_line == false ||
     (kept % SC_RUN_PROGRESS_LINES != 0 && kept != total)) {
    return;
  }
  ft_progress event;
  memset(&event, 0, sizeof event);
  event.type = progress->type;
  event.step = kept;
  event.total = total;
  request->progress(request->progress_context, &event);
}

static int64_t read_lines(io_scanner_handle scanner, int64_t total,
                          uint16_t block_length, sc_line_sink* sink,
                          ft_progress_type type, sc_flood_hook* hook,
                          const sc_scan_request* request,
                          const sc_scan_sinks* sinks,
                          const sc_message_target* message) {
  flood_progress progress;
  progress.request = request;
  progress.type = type;
  sc_flood flood;
  memset(&flood, 0, sizeof flood);
  flood.sink = sink;
  flood.sink_context = sinks->context;
  flood.report = request->progress != NULL ? report_progress : NULL;
  flood.report_context = &progress;
  flood.hook = hook;
  flood.abort = request->abort;
  flood.message = message;
  return sc_read_flood(scanner, total, block_length, &flood);
}

static int32_t drop_line(void* context, const uint8_t* line, uint32_t length) {
  (void)context;
  (void)line;
  (void)length;
  return 0;
}

static uint32_t read_big_endian16(const uint8_t* buffer, uint32_t offset) {
  return ((uint32_t)buffer[offset] << 8) | buffer[offset + 1];
}

static int64_t kept_lead_lines(const uint8_t* descriptor) {
  uint32_t total =
    read_big_endian16(descriptor, SC_RUN_CALIBRATION_TOTAL_BE16_OFFSET);
  uint8_t bin = descriptor[SC_RUN_BIN_OFFSET];
  if(total > CALIBRATION_TOTAL_MAX_KEEPING_THE_LEAD || bin == 0) return 0;
  return FIRMWARE_LEAD_REPEATS * (LEAD_LINES_UNBINNED / bin);
}

static int32_t read_image(io_scanner_handle scanner, int64_t lead,
                          const sc_scan_request* request,
                          const sc_scan_sinks* sinks, sc_scan_result* result,
                          const sc_message_target* message) {
  uint16_t block_length = result->line_bytes;
  int64_t wanted = result->wanted_lines_after_cap;
  if(sinks->image_begin(sinks->context, wanted, block_length) != 0) return -1;
  result->kept_lines = 0;
  if(lead > 0) {
    sc_say(message, SC_MESSAGE_OUT, "dropping %" PRId64 " lead lines\n", lead);
  }
  if(lead == 0 ||
     read_lines(scanner, lead, block_length, drop_line, FT_PROGRESS_CALIBRATION,
                NULL, request, sinks, message) == lead) {
    result->kept_lines =
      read_lines(scanner, wanted, block_length, sinks->image_line,
                 FT_PROGRESS_LINES, sinks->hook, request, sinks, message);
  }
  result->has_image_flood_run = true;
  sinks->image_end(sinks->context, result->kept_lines, wanted, block_length);
  return 0;
}

static int32_t read_scan_state(io_scanner_handle scanner) {
  uint8_t response[SC_INQUIRY_LENGTH];
  int32_t length = sc_send_inquiry(scanner, response);
  if(length <= INQUIRY_MICROCODE_SCAN_STATE_OFFSET) return -1;
  return response[INQUIRY_MICROCODE_SCAN_STATE_OFFSET];
}

static int32_t wait_scanning(io_scanner_handle scanner,
                             const sc_scan_request* request,
                             const sc_message_target* message) {
  uint32_t start_ms = io_monotonic_ms();
  int32_t last = -2;
  for(;;) {
    if(sc_atomic_flag_is_set(request->abort)) {
      sc_say(message, SC_MESSAGE_OUT, "\ninterrupted\n");
      return -1;
    }
    int32_t state = read_scan_state(scanner);
    if(state != last) {
      sc_say(message, SC_MESSAGE_OUT, "  ... state %" PRId32 " (%lu ms)\n",
             state, (unsigned long)(io_monotonic_ms() - start_ms));
    }
    last = state;
    if(state == SCAN_STATE_RING_SERVES_IMAGE_LINES) return 0;
    if(io_monotonic_ms() - start_ms > SC_RUN_SEEK_TIMEOUT_MS) {
      sc_say(message, SC_MESSAGE_OUT,
             "the scanner did not start scanning in %u ms (state %" PRId32
             ")\n",
             (unsigned)SC_RUN_SEEK_TIMEOUT_MS, state);
      return -1;
    }
    io_sleep_ms(SEEK_POLL_MS);
  }
}

static int32_t run_reusing_calibration(io_scanner_handle scanner, int64_t lead,
                                       const sc_scan_request* request,
                                       const sc_scan_sinks* sinks,
                                       sc_scan_result* result,
                                       const sc_message_target* message) {
  sc_say(message, SC_MESSAGE_OUT,
         "calibration reused: no hold, no calibration lines\n");
  if(wait_scanning(scanner, request, message) != 0) return -1;
  return read_image(scanner, lead, request, sinks, result, message);
}

static int32_t wait_out_the_move_between_batches_without_reading(
  io_scanner_handle scanner, const sc_message_target* message) {
  return sc_wait_move(scanner, BATCH_MOVE_MIN_MS, BATCH_MOVE_TIMEOUT_MS,
                      "between calibration batches", message);
}

static int32_t read_calibration(io_scanner_handle scanner,
                                uint16_t block_length,
                                const sc_scan_request* request,
                                const sc_scan_sinks* sinks,
                                const sc_message_target* message) {
  if(sinks->calibration_begin(sinks->context) != 0) return -1;
  sc_say(message, SC_MESSAGE_OUT, "calibration: 200 lines\n");
  int64_t got = read_lines(scanner, SC_RUN_DARK_LINES, block_length,
                           sinks->calibration_line, FT_PROGRESS_CALIBRATION,
                           NULL, request, sinks, message);
  if(got < SC_RUN_DARK_LINES) {
    sc_say(message, SC_MESSAGE_OUT,
           "calibration got %" PRId64 "/200 lines; stopping\n", got);
    sinks->calibration_end(sinks->context);
    return -1;
  }
  if(wait_out_the_move_between_batches_without_reading(scanner, message) != 0) {
    sinks->calibration_end(sinks->context);
    return -1;
  }
  sc_say(message, SC_MESSAGE_OUT, "calibration: 50 lines\n");
  got = read_lines(scanner, SC_RUN_WHITE_LINES, block_length,
                   sinks->calibration_line, FT_PROGRESS_CALIBRATION, NULL,
                   request, sinks, message);
  sinks->calibration_end(sinks->context);
  if(got < SC_RUN_WHITE_LINES) {
    sc_say(message, SC_MESSAGE_OUT,
           "calibration got %" PRId64 "/50 lines; stopping\n", got);
    return -1;
  }
  return 0;
}

static int32_t run_after_descriptor(
  io_scanner_handle scanner, uint32_t start_ms, uint32_t hold_ms, int64_t lead,
  const sc_scan_request* request, const sc_scan_sinks* sinks,
  sc_scan_result* result, const sc_message_target* message) {
  uint16_t block_length = result->line_bytes;
  if(sc_wait_settled(scanner, SETTLE_TIMEOUT_MS, message) != 0) {
    sc_say(message, SC_MESSAGE_OUT, "device never settled; stopping\n");
    return -1;
  }
  sc_say(message, SC_MESSAGE_OUT, "holding %lu ms before calibration\n",
         (unsigned long)hold_ms);
  if(sc_hold(scanner, start_ms, hold_ms, message) != 0) return -1;
  if(read_calibration(scanner, block_length, request, sinks, message) != 0)
    return -1;

  sc_say(message, SC_MESSAGE_OUT,
         "waiting for carriage at the start line (up to 90 s)\n");
  int32_t status = sc_wait_start_line(scanner, message);
  if(status != STATUS_DATA_READY && status != STATUS_IDLE) {
    sc_say(message, SC_MESSAGE_OUT,
           "carriage never reached the start line (%" PRId32 "); stopping\n",
           status);
    return -1;
  }
  return read_image(scanner, lead, request, sinks, result, message);
}

static bool is_end_made_from_the_scan_descriptor(
  const sc_scan_request* request) {
  return request->ccd_steps_or_keep >= 0 || request->lamp_level_or_keep >= 0;
}

static uint16_t line_bytes_for_the_16_bit_read_length(uint32_t pixels) {
  return (uint16_t)(pixels * BYTES_PER_PIXEL);
}

static uint8_t line_period_byte_on_the_scanner = SC_LINE_PERIOD_BYTE_STOCK;

void sc_run_reset_session(void) {
  sc_has_sent_scan_descriptor_since_the_microcode_started = false;
  line_period_byte_on_the_scanner = SC_LINE_PERIOD_BYTE_STOCK;
}

static uint8_t longer_line_period_byte(uint8_t a, uint8_t b) {
  return a > b ? a : b;
}

static uint8_t line_period_byte_for(const sc_scan_request* request) {
  if(request->line_period_byte_or_0_to_leave_it == 0)
    return line_period_byte_on_the_scanner;
  return longer_line_period_byte(request->line_period_byte_or_0_to_leave_it,
                                 line_period_byte_on_the_scanner);
}

static int32_t set_line_period_byte(io_scanner_handle scanner, uint8_t value,
                                    const sc_message_target* message) {
  sc_say(message, SC_MESSAGE_OUT, "line-period byte %u\n", (unsigned)value);
  if(sc_wait_settled(scanner, SETTLE_TIMEOUT_MS, message) != 0) {
    sc_say(message, SC_MESSAGE_ERROR,
           "line-period byte %u: scanner never settled, not written\n",
           (unsigned)value);
    return -1;
  }
  line_period_byte_on_the_scanner =
    longer_line_period_byte(line_period_byte_on_the_scanner, value);
  int32_t response = sc_write_line_period_byte(scanner, value);
  if(response < 0 ||
     sc_wait_settled(scanner, SETTLE_TIMEOUT_MS, message) != 0) {
    sc_say(message, SC_MESSAGE_ERROR,
           "line-period byte %u: write not confirmed (%s); scans stay capped "
           "for byte %u until the microcode restarts\n",
           (unsigned)value,
           response < 0 ? io_describe_last_failure(response) : "not idle",
           (unsigned)line_period_byte_on_the_scanner);
    return -1;
  }
  line_period_byte_on_the_scanner = value;
  return 0;
}

static bool is_bin_byte_dividing_12(const uint8_t* descriptor,
                                    const sc_scan_request* request,
                                    const sc_message_target* message) {
  uint8_t bin = descriptor[SC_RUN_BIN_OFFSET];
  if(sc_is_bin_dividing_12(bin)) return true;
  sc_say(message, SC_MESSAGE_ERROR,
         "%s: bin byte %u is not one of 1, 2, 3, 4, 6, 12\n", request->name,
         (unsigned)bin);
  return false;
}

static int32_t send_window_and_run(io_scanner_handle scanner,
                                   const uint8_t* descriptor,
                                   const uint8_t* end, uint32_t hold_ms,
                                   int64_t lead, const sc_scan_request* request,
                                   const sc_scan_sinks* sinks,
                                   sc_scan_result* result,
                                   const sc_message_target* message) {
  sc_say(message, SC_MESSAGE_OUT, "page burst\n");
  read_page_burst(scanner, message);
  read_faulty_pixels(scanner, sinks, message);
  sc_say(message, SC_MESSAGE_OUT, "scan descriptor\n");
  int32_t response = sc_send_window(scanner, descriptor);
  if(response < 0) {
    sc_say(message, SC_MESSAGE_OUT, "SetWindow (scan): %s\n",
           io_describe_last_failure(response));
    return -1;
  }
  sc_has_sent_scan_descriptor_since_the_microcode_started = true;
  memcpy(result->descriptor_after_set_window, descriptor,
         sizeof result->descriptor_after_set_window);

  uint32_t start_ms = io_monotonic_ms();
  int32_t ran =
    request->is_calibration_reused
      ? run_reusing_calibration(scanner, lead, request, sinks, result, message)
      : run_after_descriptor(scanner, start_ms, hold_ms, lead, request, sinks,
                             result, message);
  send_end_twice_as_flexcolor_does(scanner, request->name, end, message);
  return ran;
}

int32_t sc_run_scan(io_scanner_handle scanner, const sc_scan_request* request,
                    const sc_scan_sinks* sinks, sc_scan_result* result,
                    const sc_message_target* message) {
  memset(result, 0, sizeof *result);

  uint8_t scan[SC_SET_WINDOW_DESCRIPTOR_BYTES];
  uint8_t end[SC_SET_WINDOW_DESCRIPTOR_BYTES];
  if(is_end_made_from_the_scan_descriptor(request)) {
    sc_apply_scan_overrides(request->scan_descriptor,
                            request->ccd_steps_or_keep, request->lens_steps,
                            request->lamp_level_or_keep, scan, end);
  } else {
    memcpy(scan, request->scan_descriptor, sizeof scan);
    memcpy(end, request->end_descriptor, sizeof end);
  }

  uint8_t descriptor[SC_SET_WINDOW_DESCRIPTOR_BYTES];
  memcpy(descriptor, scan, sizeof descriptor);
  uint32_t resolution =
    ft_read_big_endian32(descriptor, SC_RESOLUTION_FIELD_BE32_OFFSET);
  uint32_t pixels = ft_read_big_endian32(descriptor, PIXELS_BE32_OFFSET);
  uint32_t lines = ft_read_big_endian32(descriptor, LINES_BE32_OFFSET);
  if(is_bin_byte_dividing_12(descriptor, request, message) == false) return -1;
  sc_drum_travel travel;
  travel.first_line =
    request->start_line_or_keep >= 0
      ? request->start_line_or_keep
      : ft_read_big_endian32(descriptor, FIRST_LINE_BE32_OFFSET);
  travel.lines_the_drum_starts_before_line_0 =
    request->lines_the_drum_starts_before_line_0;
  travel.window_lines = lines;
  travel.line_period_setting.bin = descriptor[SC_RUN_BIN_OFFSET];
  travel.line_period_setting.pixels_per_line = pixels;
  travel.resolution_field_ppi_x10000 = resolution;
  travel.line_period_byte = line_period_byte_for(request);
  if(request->holder == NULL) {
    sc_say(message, SC_MESSAGE_ERROR, "%s: no holder to end the scan at\n",
           request->name);
    return -1;
  }
  travel.holder_end_lines =
    ft_get_holder_end_lines(request->holder, resolution);
  sc_unslowed_window unslowed = {
    request->resolution_before_the_drum_slowed_or_0,
    request->first_line_before_the_drum_slowed, lines};
  travel.lines_the_slowed_fields_may_round_past_the_end =
    sc_get_lines_the_slowed_fields_may_round_past_the_end(&unslowed,
                                                          request->holder);
  if(sc_fit_window_in_holder(&travel, &lines, message) != 0) return -1;
  ft_write_big_endian32(descriptor, LINES_BE32_OFFSET, lines);
  if(request->start_line_or_keep >= 0) {
    uint32_t start_line_inside_holder = (uint32_t)request->start_line_or_keep;
    ft_write_big_endian32(descriptor, FIRST_LINE_BE32_OFFSET,
                          start_line_inside_holder);
  }
  if(request->is_calibration_reused) {
    ft_write_big_endian16(descriptor, SC_RUN_CALIBRATION_TOTAL_BE16_OFFSET,
                          SC_RUN_NO_CALIBRATION_MOVING);
  }
  int64_t wanted = sc_cap_lines(request->wanted_lines_or_0_for_window, lines);
  uint32_t hold_ms = request->hold_before_calibration_ms;
  if(sc_has_sent_scan_descriptor_since_the_microcode_started == false &&
     hold_ms < request->first_hold_ms) {
    hold_ms = request->first_hold_ms;
  }
  uint16_t block_length = line_bytes_for_the_16_bit_read_length(pixels);
  bool is_drum_slowed = request->resolution_before_the_drum_slowed_or_0 != 0;
  result->resolution_ppi_x10000 =
    is_drum_slowed ? request->resolution_before_the_drum_slowed_or_0
                   : resolution;
  result->first_line =
    is_drum_slowed ? request->first_line_before_the_drum_slowed
                   : ft_read_big_endian32(descriptor, FIRST_LINE_BE32_OFFSET);
  result->pixels_per_line = pixels;
  result->window_lines = lines;
  result->line_bytes = block_length;
  result->wanted_lines_after_cap = wanted;
  result->is_calibration_reused = request->is_calibration_reused;
  result->line_period_byte = travel.line_period_byte;
  int64_t lead = kept_lead_lines(descriptor);
  sc_say(message, SC_MESSAGE_OUT,
         "%s: %s\n  %" PRIu32 " ppi, %" PRIu32 " px from %" PRIu32 " x %" PRIu32
         " lines from %" PRIu32 ", %u-byte lines; keeping %" PRId64
         "; CCD/lens %" PRIu32 "/%" PRIu32 ", lamp %u\n",
         request->name, request->what, resolution / 10000, pixels,
         ft_read_big_endian32(descriptor, FIRST_PIXEL_BE32_OFFSET), lines,
         ft_read_big_endian32(descriptor, FIRST_LINE_BE32_OFFSET),
         (unsigned)block_length, wanted,
         ft_read_big_endian32(descriptor, CCD_BE32_OFFSET),
         ft_read_big_endian32(descriptor, LENS_BE32_OFFSET),
         (unsigned)descriptor[SC_LAMP_LEVEL_BYTE_OFFSET]);

  if(sinks->scan_begin != NULL &&
     sinks->scan_begin(sinks->context, descriptor, result) != 0) {
    return -1;
  }
  uint8_t line_period_byte = request->line_period_byte_or_0_to_leave_it;
  bool is_line_period_set_for_this_scan = line_period_byte != 0;
  if(is_line_period_set_for_this_scan &&
     set_line_period_byte(scanner, line_period_byte, message) != 0) {
    set_line_period_byte(scanner, SC_LINE_PERIOD_BYTE_STOCK, message);
    return -1;
  }
  int32_t ran = send_window_and_run(scanner, descriptor, end, hold_ms, lead,
                                    request, sinks, result, message);
  bool is_line_period_stock_again =
    is_line_period_set_for_this_scan == false ||
    set_line_period_byte(scanner, SC_LINE_PERIOD_BYTE_STOCK, message) == 0;
  if(ran != 0 || is_line_period_stock_again == false) return -1;
  if(result->kept_lines != wanted) return -1;
  return 0;
}
