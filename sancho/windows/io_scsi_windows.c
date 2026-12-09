/* SPDX-License-Identifier: GPL-2.0-or-later */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <ntddscsi.h>
#include <winioctl.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "io_scsi.h"

#define SCANNER_CANDIDATES 16
#define SCANNER_PATH_BYTES 24
#define IOCTL_SCSISCAN_SEND_SRB 0x190012
#define SRB_BYTES_SENT 44
#define SRB_BUFFER_BYTES 0x70
#define SRB_HEADER_LENGTH_OFFSET 0x04
#define SRB_DIRECTION_OFFSET 0x08
#define SRB_CDB_LENGTH_OFFSET 0x0c
#define SRB_SENSE_LENGTH_OFFSET 0x0d
#define SRB_DATA_LENGTH_OFFSET 0x10
#define SRB_CDB_OFFSET 0x14
#define SRB_CDB_CAPACITY_BYTES 16
#define SRB_STATUS_POINTER_OFFSET 0x24
#define SRB_SENSE_POINTER_OFFSET 0x28
#define SRB_STATUS_OFFSET 0x2c
#define SRB_DATA_POINTER_OFFSET 0x30
#define SRB_SENSE_OFFSET 0x34
#define SRB_EVENT_OFFSET 0x68
#define SENSE_BYTES 14
#define SENSE_KEY_OFFSET 2
#define SENSE_KEY_MASK 0x0f
#define SENSE_ASC_OFFSET 12
#define SENSE_ASCQ_OFFSET 13
#define SRB_STATUS_MASK 0x3f
#define SRB_STATUS_DATA_OVERRUN_ALSO_MEANING_UNDERRUN 0x12
#define READ_CDB_BYTES 10
#define SCSI_PORTS_TO_LOOK_AT 8
#define SCSI_PORT_PATH_BYTES 24
#define INQUIRY_LIST_BYTES 16384
#define INQUIRY_VENDOR_OFFSET 8
#define INQUIRY_PRODUCT_OFFSET 16
#define INQUIRY_DEVICE_TYPE_MASK 0x1f
#define INQUIRY_BYTES_READ 32
#define IMACON_VENDOR "Imacon"
#define FAILURE_TEXT_BYTES 192

typedef char srb_pointers_are_32_bit_as_flexcolor_sends_them
  [sizeof(void*) == sizeof(DWORD) ? 1 : -1];
typedef char the_sense_fits_before_the_event
  [SRB_SENSE_OFFSET + SENSE_BYTES <= SRB_EVENT_OFFSET ? 1 : -1];

static HANDLE g_open_scanners[SCANNER_CANDIDATES];
static HANDLE g_command_done;
static DWORD g_last_windows_error;
static uint8_t g_last_srb_status;
static uint8_t g_last_sense[SENSE_BYTES];

static void tell(io_failure_lines_function* say, void* context,
                 const char* format, ...) {
  char text[FAILURE_TEXT_BYTES + SCANNER_PATH_BYTES];
  va_list arguments;
  if(say == NULL) return;
  va_start(arguments, format);
  vsnprintf(text, sizeof text, format, arguments);
  va_end(arguments);
  say(context, text);
}

static HANDLE windows_handle_of(io_scanner_handle scanner) {
  if(scanner < 0 || scanner >= SCANNER_CANDIDATES) return INVALID_HANDLE_VALUE;
  return g_open_scanners[scanner];
}

static void put_dword(uint8_t* srb, uint32_t offset, DWORD value) {
  memcpy(srb + offset, &value, sizeof value);
}

static DWORD dword_of_pointer(const void* pointer) {
  return (DWORD)(ULONG_PTR)pointer;
}

static void fill_srb(uint8_t srb[SRB_BUFFER_BYTES], const uint8_t* cdb,
                     int32_t cdb_length, uint8_t direction, uint8_t* data,
                     uint32_t data_length_bytes, HANDLE done_or_null) {
  memset(srb, 0, SRB_BUFFER_BYTES);
  put_dword(srb, SRB_HEADER_LENGTH_OFFSET, SRB_BYTES_SENT);
  srb[SRB_DIRECTION_OFFSET] = direction;
  srb[SRB_CDB_LENGTH_OFFSET] = (uint8_t)cdb_length;
  srb[SRB_SENSE_LENGTH_OFFSET] = SENSE_BYTES;
  put_dword(srb, SRB_DATA_LENGTH_OFFSET, data_length_bytes);
  memcpy(srb + SRB_CDB_OFFSET, cdb, (size_t)cdb_length);
  put_dword(srb, SRB_STATUS_POINTER_OFFSET,
            dword_of_pointer(srb + SRB_STATUS_OFFSET));
  put_dword(srb, SRB_SENSE_POINTER_OFFSET,
            dword_of_pointer(srb + SRB_SENSE_OFFSET));
  put_dword(srb, SRB_DATA_POINTER_OFFSET, dword_of_pointer(data));
  put_dword(srb, SRB_EVENT_OFFSET, dword_of_pointer(done_or_null));
}

static void keep_the_failure_of(const uint8_t srb[SRB_BUFFER_BYTES],
                                DWORD windows_error) {
  g_last_windows_error = windows_error;
  g_last_srb_status = srb[SRB_STATUS_OFFSET];
  memcpy(g_last_sense, srb + SRB_SENSE_OFFSET, sizeof g_last_sense);
}

static bool wait_until_the_driver_is_done(HANDLE device, OVERLAPPED* request,
                                          DWORD* moved_bytes) {
  return GetOverlappedResult(device, request, moved_bytes, TRUE) != FALSE;
}

static void cancel_and_wait_until_the_driver_lets_go(HANDLE device,
                                                     OVERLAPPED* request) {
  DWORD ignored_moved_bytes = 0;
  CancelIoEx(device, request);
  wait_until_the_driver_is_done(device, request, &ignored_moved_bytes);
}

int32_t io_scsi_init(io_failure_lines_function* say, void* context) {
  for(uint32_t i = 0; i < SCANNER_CANDIDATES; i++)
    g_open_scanners[i] = INVALID_HANDLE_VALUE;
  g_command_done = CreateEventA(NULL, TRUE, FALSE, NULL);
  if(g_command_done == NULL) {
    tell(say, context, "CreateEvent failed (Windows error %lu)\n",
         (unsigned long)GetLastError());
    return -1;
  }
  return 0;
}

uint32_t io_candidate_count(void) { return SCANNER_CANDIDATES; }

static bool is_simply_absent(DWORD windows_error) {
  return windows_error == ERROR_FILE_NOT_FOUND ||
         windows_error == ERROR_PATH_NOT_FOUND;
}

io_scanner_handle io_open_candidate(uint32_t candidate_index,
                                    io_failure_lines_function* say,
                                    void* context) {
  if(candidate_index >= SCANNER_CANDIDATES) return IO_NO_SCANNER;
  char path[SCANNER_PATH_BYTES];
  snprintf(path, sizeof path, "\\\\.\\Scanner%u", (unsigned)candidate_index);
  HANDLE device = CreateFileA(path, GENERIC_READ | GENERIC_WRITE,
                              FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                              OPEN_EXISTING, FILE_FLAG_OVERLAPPED, NULL);
  if(device == INVALID_HANDLE_VALUE) {
    DWORD windows_error = GetLastError();
    if(is_simply_absent(windows_error) == false)
      tell(
        say, context, "%s: Windows error %lu%s\n", path,
        (unsigned long)windows_error,
        windows_error == ERROR_ACCESS_DENIED ? " (FlexColor may hold it)" : "");
    return IO_NO_SCANNER;
  }
  if(g_open_scanners[candidate_index] != INVALID_HANDLE_VALUE)
    CloseHandle(g_open_scanners[candidate_index]);
  g_open_scanners[candidate_index] = device;
  return (io_scanner_handle)candidate_index;
}

void io_close_scanner(io_scanner_handle device) {
  HANDLE windows_handle = windows_handle_of(device);
  if(windows_handle == INVALID_HANDLE_VALUE) return;
  CloseHandle(windows_handle);
  g_open_scanners[device] = INVALID_HANDLE_VALUE;
}

io_bytes_transferred_or_command_failure io_send_command(
  io_scanner_handle scanner, const uint8_t* cdb, int32_t cdb_length,
  uint8_t direction_or_zero_for_no_data, uint8_t* data,
  uint32_t data_length_bytes, uint32_t timeout_ms) {
  HANDLE device = windows_handle_of(scanner);
  if(device == INVALID_HANDLE_VALUE ||
     cdb_length <= 0 ||
     cdb_length > SRB_CDB_CAPACITY_BYTES) {
    g_last_windows_error = ERROR_INVALID_PARAMETER;
    return IO_REJECTED_BY_OS;
  }
  uint8_t srb[SRB_BUFFER_BYTES];
  fill_srb(srb, cdb, cdb_length, direction_or_zero_for_no_data, data,
           data_length_bytes, g_command_done);
  OVERLAPPED request;
  memset(&request, 0, sizeof request);
  request.hEvent = g_command_done;
  ResetEvent(g_command_done);
  DWORD moved_bytes = 0;
  if(DeviceIoControl(device, IOCTL_SCSISCAN_SEND_SRB, srb, SRB_BYTES_SENT, data,
                     data_length_bytes, &moved_bytes, &request) != FALSE)
    return (int32_t)moved_bytes;
  if(GetLastError() != ERROR_IO_PENDING) {
    g_last_windows_error = GetLastError();
    return IO_REJECTED_BY_OS;
  }
  if(WaitForSingleObject(g_command_done, timeout_ms) != WAIT_OBJECT_0) {
    cancel_and_wait_until_the_driver_lets_go(device, &request);
    return IO_TIMED_OUT;
  }
  if(wait_until_the_driver_is_done(device, &request, &moved_bytes) == false) {
    keep_the_failure_of(srb, GetLastError());
    return IO_COMPLETED_WITH_ERROR_STATUS;
  }
  return (int32_t)moved_bytes;
}

const char* io_describe_last_failure(int32_t negative_io_command_failure) {
  static char text[FAILURE_TEXT_BYTES];
  switch(negative_io_command_failure) {
    case IO_REJECTED_BY_OS:
      snprintf(text, sizeof text,
               "DeviceIoControl rejected (Windows error %lu)",
               (unsigned long)g_last_windows_error);
      break;
    case IO_TIMED_OUT:
      snprintf(text, sizeof text, "timed out after wait");
      break;
    case IO_SHORT_REPLY_FOUND_BY_CALLER:
      snprintf(text, sizeof text, "short reply (underrun)");
      break;
    case IO_COMPLETED_WITH_ERROR_STATUS:
      snprintf(text, sizeof text,
               "I/O completed with error (Windows error %lu) srb=%02x "
               "sense key=%x asc=%02x ascq=%02x",
               (unsigned long)g_last_windows_error, g_last_srb_status,
               g_last_sense[SENSE_KEY_OFFSET] & SENSE_KEY_MASK,
               g_last_sense[SENSE_ASC_OFFSET], g_last_sense[SENSE_ASCQ_OFFSET]);
      break;
    default:
      snprintf(text, sizeof text, "code %d", (int)negative_io_command_failure);
      break;
  }
  return text;
}

typedef struct read_slot {
  uint8_t srb[SRB_BUFFER_BYTES];
  OVERLAPPED request;
  uint8_t* line;
  bool is_in_flight;
  long sequence_number;
} read_slot;

struct io_read_queue {
  HANDLE device;
  read_slot* slots;
  int32_t depth;
  uint8_t read_cdb[READ_CDB_BYTES];
  uint16_t block_length_bytes;
  uint32_t timeout_ms;
  io_failure_lines_function* say_every_failure;
  void* context;
};

io_read_queue* io_read_queue_open(
  io_scanner_handle scanner, int32_t commands_in_flight,
  const uint8_t read_cdb[10], uint16_t block_length_bytes, uint32_t timeout_ms,
  io_failure_lines_function* say_every_failure, void* context) {
  if(windows_handle_of(scanner) == INVALID_HANDLE_VALUE ||
     commands_in_flight <= 0)
    return NULL;
  io_read_queue* queue = calloc(1, sizeof *queue);
  if(queue == NULL) return NULL;
  queue->slots = calloc((size_t)commands_in_flight, sizeof *queue->slots);
  if(queue->slots == NULL) {
    free(queue);
    return NULL;
  }
  queue->device = windows_handle_of(scanner);
  queue->depth = commands_in_flight;
  memcpy(queue->read_cdb, read_cdb, READ_CDB_BYTES);
  queue->block_length_bytes = block_length_bytes;
  queue->timeout_ms = timeout_ms;
  queue->say_every_failure = say_every_failure;
  queue->context = context;
  for(int32_t i = 0; i < commands_in_flight; i++) {
    queue->slots[i].line = malloc(block_length_bytes);
    queue->slots[i].request.hEvent = CreateEventA(NULL, TRUE, FALSE, NULL);
    if(queue->slots[i].line == NULL || queue->slots[i].request.hEvent == NULL) {
      io_read_queue_close(queue, 0);
      return NULL;
    }
  }
  return queue;
}

uint8_t* io_read_queue_buffer(io_read_queue* queue,
                              int32_t sequence_modulo_depth) {
  return queue->slots[sequence_modulo_depth].line;
}

int32_t io_read_queue_issue(io_read_queue* queue, int32_t sequence_modulo_depth,
                            long sequence_number) {
  read_slot* slot = &queue->slots[sequence_modulo_depth];
  fill_srb(slot->srb, queue->read_cdb, READ_CDB_BYTES, IO_FROM_DEVICE,
           slot->line, queue->block_length_bytes, NULL);
  HANDLE done = slot->request.hEvent;
  memset(&slot->request, 0, sizeof slot->request);
  slot->request.hEvent = done;
  ResetEvent(done);
  if(DeviceIoControl(queue->device, IOCTL_SCSISCAN_SEND_SRB, slot->srb,
                     SRB_BYTES_SENT, slot->line, queue->block_length_bytes,
                     NULL, &slot->request) == FALSE &&
     GetLastError() != ERROR_IO_PENDING) {
    tell(queue->say_every_failure, queue->context,
         "\nflood issue %ld: Windows error %lu\n", sequence_number,
         (unsigned long)GetLastError());
    return -1;
  }
  slot->is_in_flight = true;
  slot->sequence_number = sequence_number;
  return 0;
}

static bool is_an_underrun(DWORD windows_error, const read_slot* slot) {
  return windows_error == ERROR_MORE_DATA &&
         (slot->srb[SRB_STATUS_OFFSET] & SRB_STATUS_MASK) ==
           SRB_STATUS_DATA_OVERRUN_ALSO_MEANING_UNDERRUN;
}

io_read_result io_read_queue_wait(
  io_read_queue* queue, int32_t sequence_modulo_depth, long sequence_number,
  uint32_t timeout_ms, uint32_t* received_bytes_no_line_on_underrun) {
  read_slot* slot = &queue->slots[sequence_modulo_depth];
  *received_bytes_no_line_on_underrun = 0;
  if(slot->is_in_flight == false || slot->sequence_number != sequence_number) {
    tell(queue->say_every_failure, queue->context,
         "\nflood read %ld: not in flight\n", sequence_number);
    return IO_READ_ERROR;
  }
  if(WaitForSingleObject(slot->request.hEvent, timeout_ms) != WAIT_OBJECT_0)
    return IO_READ_TIMEOUT;
  slot->is_in_flight = false;
  DWORD moved_bytes = 0;
  if(wait_until_the_driver_is_done(queue->device, &slot->request,
                                   &moved_bytes) == false) {
    DWORD windows_error = GetLastError();
    *received_bytes_no_line_on_underrun = moved_bytes;
    if(is_an_underrun(windows_error, slot)) return IO_READ_UNDERRUN;
    keep_the_failure_of(slot->srb, windows_error);
    tell(queue->say_every_failure, queue->context, "\nflood read %ld: %s\n",
         sequence_number,
         io_describe_last_failure(IO_COMPLETED_WITH_ERROR_STATUS));
    return IO_READ_ERROR;
  }
  *received_bytes_no_line_on_underrun = moved_bytes;
  return moved_bytes == queue->block_length_bytes ? IO_READ_FULL
                                                  : IO_READ_UNDERRUN;
}

static void end_the_slot(io_read_queue* queue, read_slot* slot,
                         bool is_drained_first) {
  if(slot->is_in_flight == false) return;
  bool is_done = is_drained_first &&
                 WaitForSingleObject(slot->request.hEvent, queue->timeout_ms) ==
                   WAIT_OBJECT_0;
  if(is_done == false) CancelIoEx(queue->device, &slot->request);
  DWORD ignored_moved_bytes = 0;
  wait_until_the_driver_is_done(queue->device, &slot->request,
                                &ignored_moved_bytes);
  slot->is_in_flight = false;
}

void io_read_queue_close(io_read_queue* queue, int32_t drain_in_flight_first) {
  for(int32_t i = 0; i < queue->depth; i++) {
    read_slot* slot = &queue->slots[i];
    end_the_slot(queue, slot, drain_in_flight_first != 0);
    free(slot->line);
    if(slot->request.hEvent != NULL) CloseHandle(slot->request.hEvent);
  }
  free(queue->slots);
  free(queue);
}

typedef struct port_devices {
  bool has_imacon;
  bool has_another_device;
  uint8_t imacon_path_id;
} port_devices;

static bool is_imacon(const SCSI_INQUIRY_DATA* device) {
  return device->InquiryDataLength >= INQUIRY_BYTES_READ &&
         memcmp(device->InquiryData + INQUIRY_VENDOR_OFFSET, IMACON_VENDOR,
                strlen(IMACON_VENDOR)) == 0;
}

static port_devices list_the_devices_of_a_port(const uint8_t* list,
                                               DWORD list_bytes,
                                               const char* port_path,
                                               io_failure_lines_function* say,
                                               void* context) {
  port_devices found = {false, false, 0};
  const SCSI_ADAPTER_BUS_INFO* adapter = (const void*)list;
  for(uint32_t bus = 0; bus < adapter->NumberOfBuses; bus++) {
    DWORD offset = adapter->BusData[bus].InquiryDataOffset;
    while(offset != 0 &&
          offset + sizeof(SCSI_INQUIRY_DATA) + INQUIRY_BYTES_READ <=
            list_bytes) {
      const SCSI_INQUIRY_DATA* device = (const void*)(list + offset);
      tell(say, context, "%s path %u target %u lun %u: type %u %.8s %.16s\n",
           port_path, device->PathId, device->TargetId, device->Lun,
           device->InquiryData[0] & INQUIRY_DEVICE_TYPE_MASK,
           (const char*)device->InquiryData + INQUIRY_VENDOR_OFFSET,
           (const char*)device->InquiryData + INQUIRY_PRODUCT_OFFSET);
      if(is_imacon(device)) {
        found.has_imacon = true;
        found.imacon_path_id = device->PathId;
      } else {
        found.has_another_device = true;
      }
      offset = device->NextInquiryDataOffset;
    }
  }
  return found;
}

static int32_t reset_the_bus(HANDLE port, const char* port_path,
                             uint8_t path_id, io_failure_lines_function* say,
                             void* context) {
  STORAGE_BUS_RESET_REQUEST request;
  request.PathId = path_id;
  DWORD ignored_bytes = 0;
  if(DeviceIoControl(port, IOCTL_STORAGE_RESET_BUS, &request, sizeof request,
                     NULL, 0, &ignored_bytes, NULL) == FALSE) {
    tell(say, context, "bus reset failed (Windows error %lu)\n",
         (unsigned long)GetLastError());
    return -1;
  }
  tell(say, context, "bus reset issued on %s path %u\n", port_path, path_id);
  return 0;
}

int32_t io_reset_bus_if_scanner_alone(io_scanner_handle scanner,
                                      io_failure_lines_function* say,
                                      void* context) {
  (void)scanner;
  static uint8_t list[INQUIRY_LIST_BYTES];
  for(uint32_t port_number = 0; port_number < SCSI_PORTS_TO_LOOK_AT;
      port_number++) {
    char port_path[SCSI_PORT_PATH_BYTES];
    snprintf(port_path, sizeof port_path,
             "\\\\.\\Scsi%u:", (unsigned)port_number);
    HANDLE port = CreateFileA(port_path, GENERIC_READ | GENERIC_WRITE,
                              FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                              OPEN_EXISTING, 0, NULL);
    if(port == INVALID_HANDLE_VALUE) continue;
    memset(list, 0, sizeof list);
    DWORD list_bytes = 0;
    if(DeviceIoControl(port, IOCTL_SCSI_GET_INQUIRY_DATA, NULL, 0, list,
                       sizeof list, &list_bytes, NULL) == FALSE) {
      tell(say, context, "%s: inquiry list failed (Windows error %lu)\n",
           port_path, (unsigned long)GetLastError());
      CloseHandle(port);
      continue;
    }
    port_devices found =
      list_the_devices_of_a_port(list, list_bytes, port_path, say, context);
    if(found.has_imacon == false) {
      CloseHandle(port);
      continue;
    }
    int32_t answer = -1;
    if(found.has_another_device) {
      tell(say, context, "refusing: %s hosts other devices too\n", port_path);
    } else {
      answer =
        reset_the_bus(port, port_path, found.imacon_path_id, say, context);
    }
    CloseHandle(port);
    return answer;
  }
  tell(say, context, "no SCSI port lists the Imacon\n");
  return -1;
}

uint32_t io_monotonic_ms(void) { return GetTickCount(); }

void io_sleep_ms(uint32_t ms) { Sleep(ms); }
