/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * io_scsi_win.c — ftio's SCSI seam on Windows (io_scsi.h). Also the
 * device paths of io_host.h (--device), which the probe here shares.
 *
 * Talks to the scanner directly through the Microsoft scsiscan.sys driver,
 * replicating the exact 44-byte SRB + ioctl 0x190012 transport that
 * FlexColor.exe uses (validated against 67k+ hooked DeviceIoControl calls,
 * sessions 2-6). Moved here unchanged from ft's original single source file.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "io_host.h"
#include "io_scsi.h"

#define IOCTL_SRB 0x190012

io_scanner_handle g_io_scanner = INVALID_HANDLE_VALUE;
static HANDLE g_evt = NULL;
static const char* g_device; /* --device */

/* SRB status byte and 14-byte sense buffer of the last -3 failure
 * (SCSISCAN_CMD pSrbStatus @0x24 / pSenseBuffer @0x28). ERROR_IO_DEVICE
 * (1117) is a CHECK CONDITION; the sense data says why. */
static BYTE g_srb_status;
static BYTE g_sense[14];

/* Formats one message (printf style) and hands it to say; nothing when
 * say is NULL. */
static void tell(io_text_function* say, void* context, const char* format,
                 ...) {
  char text[IO_PATH_MAX + 256];
  va_list arguments;
  if(say == NULL) return;
  va_start(arguments, format);
  vsnprintf(text, sizeof text, format, arguments);
  va_end(arguments);
  say(context, text);
}

int32_t io_scsi_init(io_text_function* say, void* context) {
  g_evt = CreateEventA(NULL, TRUE, FALSE, NULL);
  if(!g_evt) {
    tell(say, context, "CreateEvent failed, GetLastError=%lu\n",
         GetLastError());
    return -1;
  }
  return 0;
}

void io_set_device_path(const char* path) { g_device = path; }

/* \\.\Scanner0..15, as FlexColor's FindDevices */
int32_t io_candidate_path(int32_t i, char* path, size_t cap) {
  if(g_device) {
    if(i > 0 || strlen(g_device) >= cap) return 0;
    strcpy(path, g_device);
    return 1;
  }
  if(i >= 16 || cap < 24) return 0;
  sprintf(path, "\\\\.\\Scanner%d", (int)i);
  return 1;
}

static io_scanner_handle open_path(const char* path) {
  return CreateFileA(path, GENERIC_READ | GENERIC_WRITE,
                     FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING,
                     FILE_FLAG_OVERLAPPED, NULL);
}

void io_close_scanner(io_scanner_handle device) { CloseHandle(device); }

/* How many candidates sc_find_and_open_scanner should try: one if
 * --device was given, otherwise \\.\Scanner0..15. */
uint32_t io_candidate_count(void) {
  if(g_device) {
    return 1;
  } else {
    return 16;
  }
}

/* Open candidate number index; IO_NO_SCANNER if absent or unusable
 * (nothing is said on Windows). */
io_scanner_handle io_open_candidate(uint32_t index, io_text_function* say,
                                    void* context) {
  char path[IO_PATH_MAX + 1];

  (void)say;
  (void)context;
  if(io_candidate_path((int32_t)index, path, sizeof path) == 0) {
    return IO_NO_SCANNER;
  }
  return open_path(path);
}

/* Send one 44-byte SRB; SCSI payload rides lpOutBuffer (METHOD_OUT_DIRECT).
 * Returns bytes transferred, or a negative code:
 *  -1 DeviceIoControl rejected, -2 timed out (cancelled), -3 completion error
 */
int32_t io_send_command_to(io_scanner_handle device, const uint8_t* cdb,
                           int32_t cdb_length, uint8_t dir, uint8_t* data,
                           uint32_t data_length, uint32_t timeout_ms) {
  BYTE srb[0x70];
  OVERLAPPED ov;
  DWORD transferred = 0;

  memset(srb, 0, sizeof srb);
  *(DWORD*)(srb + 0x04) = 44;          /* SRB header length      */
  srb[0x08] = dir;                     /* 0x40 in / 0x80 out     */
  srb[0x0c] = (BYTE)cdb_length;        /* 6 or 10 on the wire    */
  srb[0x0d] = 0x0e;                    /* constant in all traces */
  *(DWORD*)(srb + 0x10) = data_length; /* payload length (LE)    */
  memcpy(srb + 0x14, cdb, cdb_length); /* 16-byte CDB slot       */
  *(DWORD*)(srb + 0x24) = (DWORD)(ULONG_PTR)(srb + 0x2c); /* postproc ptr  */
  *(DWORD*)(srb + 0x28) = (DWORD)(ULONG_PTR)(srb + 0x34); /* sense ptr     */
  *(DWORD*)(srb + 0x30) = (DWORD)(ULONG_PTR)data;         /* data ptr      */
  *(DWORD*)(srb + 0x68) = (DWORD)(ULONG_PTR)g_evt;        /* event (async) */

  memset(&ov, 0, sizeof ov);
  ov.hEvent = g_evt;
  ResetEvent(g_evt);

  if(!DeviceIoControl(device, IOCTL_SRB, srb, 44, data, data_length,
                      &transferred, &ov)) {
    if(GetLastError() != ERROR_IO_PENDING) return IO_REJECTED;
    if(WaitForSingleObject(g_evt, timeout_ms) != WAIT_OBJECT_0) {
      CancelIo(device);
      return IO_TIMED_OUT;
    }
    if(!GetOverlappedResult(device, &ov, &transferred, TRUE)) {
      g_srb_status = srb[0x2c];
      memcpy(g_sense, srb + 0x34, sizeof g_sense);
      return IO_COMPLETED_WITH_ERROR;
    }
  }
  return (int32_t)transferred;
}

int32_t io_send_command(const uint8_t* cdb, int32_t cdb_length, uint8_t dir,
                        uint8_t* data, uint32_t data_length,
                        uint32_t timeout_ms) {
  return io_send_command_to(g_io_scanner, cdb, cdb_length, dir, data,
                            data_length, timeout_ms);
}

const char* io_error_text(int32_t code) {
  static char buf[128];
  switch(code) {
    case IO_REJECTED:
      sprintf(buf, "DeviceIoControl rejected (GLE=%lu)", GetLastError());
      break;
    case IO_TIMED_OUT:
      sprintf(buf, "timed out after wait");
      break;
    case IO_COMPLETED_WITH_ERROR:
      sprintf(buf,
              "I/O completed with error (GLE=%lu) srb=%02x "
              "sense key=%x asc=%02x ascq=%02x",
              GetLastError(), g_srb_status, g_sense[2] & 0x0f, g_sense[12],
              g_sense[13]);
      break;
    default:
      sprintf(buf, "code %d", (int)code);
      break;
  }
  return buf;
}

/* Pipelined flood (sancho/sc_stream.c sc_read_flood): each slot owns its SRB
 * (the driver writes status/sense back through pointers into it), buffer, event
 * and OVERLAPPED; the port driver issues the queued requests back-to-back. */
struct slot {
  BYTE srb[0x70];
  OVERLAPPED ov;
  BYTE* buf;
  int busy;
};

struct io_read_queue {
  struct slot* sl;
  int depth;
  BYTE cdb[10];
  WORD blklen;
  DWORD timeout_ms; /* the cancel's wait per slot */
  /* where the queue's failures are told */
  io_text_function* say;
  void* context;
};

io_read_queue* io_read_queue_open(int32_t depth, const uint8_t cdb[10],
                                  uint16_t block_length, uint32_t timeout_ms,
                                  io_text_function* say, void* context) {
  io_read_queue* q = calloc(1, sizeof *q);
  int i;
  if(!q) return NULL;
  q->sl = calloc(depth, sizeof *q->sl);
  if(!q->sl) {
    free(q);
    return NULL;
  }
  q->depth = depth;
  memcpy(q->cdb, cdb, 10);
  q->blklen = block_length;
  q->timeout_ms = timeout_ms;
  q->say = say;
  q->context = context;
  for(i = 0; i < depth; i++) {
    q->sl[i].buf = malloc(block_length);
    q->sl[i].ov.hEvent = CreateEventA(NULL, TRUE, FALSE, NULL);
    if(!q->sl[i].buf || !q->sl[i].ov.hEvent) {
      io_read_queue_close(q, 0);
      return NULL;
    }
  }
  return q;
}

uint8_t* io_read_queue_buffer(io_read_queue* queue, int32_t slot) {
  return queue->sl[slot].buf;
}

int32_t io_read_queue_issue(io_read_queue* queue, int32_t slot, long seq) {
  struct slot* s = &queue->sl[slot];
  BYTE* srb = s->srb;
  memset(srb, 0, sizeof s->srb);
  *(DWORD*)(srb + 0x04) = 44;
  srb[0x08] = IO_FROM_DEVICE;
  srb[0x0c] = 10;
  srb[0x0d] = 0x0e;
  *(DWORD*)(srb + 0x10) = queue->blklen;
  memcpy(srb + 0x14, queue->cdb, 10);
  *(DWORD*)(srb + 0x24) = (DWORD)(ULONG_PTR)(srb + 0x2c);
  *(DWORD*)(srb + 0x28) = (DWORD)(ULONG_PTR)(srb + 0x34);
  ResetEvent(s->ov.hEvent);
  s->ov.Internal = s->ov.InternalHigh = 0;
  if(!DeviceIoControl(g_io_scanner, IOCTL_SRB, srb, 44, s->buf, queue->blklen,
                      NULL, &s->ov) &&
     GetLastError() != ERROR_IO_PENDING) {
    tell(queue->say, queue->context, "\nflood issue %ld: GLE=%lu\n", seq,
         GetLastError());
    return -1;
  }
  s->busy = 1;
  return 0;
}

io_read_result io_read_queue_wait(io_read_queue* queue, int32_t slot, long seq,
                                  uint32_t timeout_ms, uint32_t* got) {
  struct slot* s = &queue->sl[slot];
  DWORD moved = 0;
  *got = 0;
  if(WaitForSingleObject(s->ov.hEvent, timeout_ms) != WAIT_OBJECT_0)
    return IO_READ_TIMEOUT;
  s->busy = 0;
  if(!GetOverlappedResult(g_io_scanner, &s->ov, &moved, TRUE)) {
    DWORD gle = GetLastError();
    *got = moved;
    /* SRB_STATUS_DATA_OVERRUN (0x12) also means UNDERRUN on
     * Windows: a short transfer, the host is ahead of the CCD.
     * Keep the bytes that did arrive and carry on. */
    if(gle == ERROR_MORE_DATA && (s->srb[0x2c] & 0x3f) == 0x12)
      return IO_READ_SHORT;
    tell(queue->say, queue->context, "\nflood read %ld: GLE=%lu srb=%02x\n",
         seq, gle, s->srb[0x2c]);
    return IO_READ_ERROR;
  }
  *got = moved;
  return IO_READ_FULL;
}

void io_read_queue_close(io_read_queue* queue, int32_t cancel) {
  int i;
  if(cancel) {
    CancelIo(g_io_scanner);
    for(i = 0; i < queue->depth; i++)
      if(queue->sl[i].busy && queue->sl[i].ov.hEvent)
        WaitForSingleObject(queue->sl[i].ov.hEvent, queue->timeout_ms);
  }
  for(i = 0; i < queue->depth; i++) {
    free(queue->sl[i].buf);
    if(queue->sl[i].ov.hEvent) CloseHandle(queue->sl[i].ov.hEvent);
  }
  free(queue->sl);
  free(queue);
}

typedef struct {
  BYTE PathId;
} STORAGE_BUS_RESET_REQUEST_;

/* SCSI bus reset on the HBA port that hosts the Imacon: every device on the
 * bus returns to its power-on state. Refuses if the port has a disk (type
 * 0) or anything that is not the scanner on it. Needs admin. */
#define IOCTL_SCSI_GET_INQUIRY_DATA 0x0004100c
#define IOCTL_STORAGE_RESET_BUS 0x002d5000

int32_t io_bus_reset(io_text_function* say, void* context) {
  static BYTE info[16384];
  int port;
  for(port = 0; port < 8; port++) {
    char path[24];
    HANDLE h;
    DWORD n = 0, nbus, b, off;
    int has_imacon = 0, foreign = 0, path_id = -1;
    sprintf(path, "\\\\.\\Scsi%d:", port);
    h = CreateFileA(path, GENERIC_READ | GENERIC_WRITE,
                    FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0,
                    NULL);
    if(h == INVALID_HANDLE_VALUE) continue;
    memset(info, 0, sizeof info);
    if(!DeviceIoControl(h, IOCTL_SCSI_GET_INQUIRY_DATA, NULL, 0, info,
                        sizeof info, &n, NULL)) {
      tell(say, context, "%s: inquiry list failed (GLE=%lu)\n", path,
           GetLastError());
      CloseHandle(h);
      continue;
    }
    /* SCSI_ADAPTER_BUS_INFO { u8 NumberOfBuses; SCSI_BUS_DATA[] (8 B:
     * u8 NumberOfLogicalUnits, u8 InitiatorBusId, u32 InquiryDataOffset) }
     * -> chain of SCSI_INQUIRY_DATA { u8 PathId, TargetId, Lun,
     * DeviceClaimed; u32 InquiryDataLength; u32 NextInquiryDataOffset;
     * u8 InquiryData[] } */
    nbus = info[0];
    for(b = 0; b < nbus; b++) {
      off = *(DWORD*)(info + 4 + b * 8 + 4);
      while(off && off + 16 + 36 <= n) {
        BYTE* e = info + off;
        BYTE* inq = e + 12;
        tell(say, context, "%s path %u target %u lun %u: type %u %.8s %.16s\n",
             path, e[0], e[1], e[2], inq[0] & 0x1f, inq + 8, inq + 16);
        if(memcmp(inq + 8, "Imacon", 6) == 0) {
          has_imacon = 1;
          path_id = e[0];
        } else {
          foreign = 1;
        }
        off = *(DWORD*)(e + 8);
      }
    }
    if(has_imacon) {
      STORAGE_BUS_RESET_REQUEST_ rq;
      if(foreign) {
        tell(say, context, "refusing: %s hosts other devices too\n", path);
        CloseHandle(h);
        return -1;
      }
      rq.PathId = (BYTE)path_id;
      if(!DeviceIoControl(h, IOCTL_STORAGE_RESET_BUS, &rq, sizeof rq, NULL, 0,
                          &n, NULL)) {
        tell(say, context, "bus reset failed (GLE=%lu)\n", GetLastError());
        CloseHandle(h);
        return -1;
      }
      tell(say, context, "bus reset issued on %s path %d\n", path, path_id);
      CloseHandle(h);
      return 0;
    }
    CloseHandle(h);
  }
  tell(say, context, "no SCSI port lists the Imacon\n");
  return -1;
}

uint32_t io_now_ms(void) { return GetTickCount(); }

void io_sleep_ms(uint32_t ms) { Sleep(ms); }
