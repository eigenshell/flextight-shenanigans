/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * io_scsi_posix.c — ftio's SCSI seam on Linux (io_scsi.h): SG_IO on
 * /dev/sgN. Also the device paths of io_host.h (--device), which the
 * probe here shares.
 *
 * The scanner sits on an sg node of its own (seen: /dev/sg1, SCSI
 * 0:0:2:0 on an Adaptec 2940AU) and keeps it across the microcode upload.
 * Only nodes whose sysfs vendor reads "Imacon" are opened, so no command
 * ever goes to another device. The node is opened O_EXCL: nothing else
 * may talk to the scanner meanwhile (the Windows driver opens
 * exclusively too).
 *
 * io_send_command is one blocking SG_IO ioctl. A resid underrun is a
 * normal, short completion (empty and partial reads while the host is
 * ahead of the CCD), never an error.
 *
 * The flood's queue uses the sg driver's own asynchronous interface:
 * write() queues a request (struct sg_io_hdr, pack_id = its sequence
 * number), read() with SG_SET_FORCE_PACK_ID collects exactly that one.
 * This is what the overlapped DeviceIoControl queue is on Windows: the
 * kernel holds DEPTH requests and the block layer dispatches the next
 * from the completion of the last, with no trip to user space between
 * reads, so the bus never idles while this process writes a line out.
 * Threads doing blocking SG_IO would add nothing and could complete out
 * of order. DEPTH (8) is below the driver's per-fd limit (SG_MAX_QUEUE,
 * 16).
 *
 * Signals: a signal that arrives during a blocking SG_IO orphans the
 * command; with SA_RESTART the ioctl then runs again (the CDB goes out a
 * second time), without it the result is lost. So the commands that
 * catch Ctrl+C block SIGINT and SIGTERM in every thread and one thread
 * takes them with sigwait() (io_catch_ctrl_c, io_host_posix.c), as the
 * console handler runs on a thread of its own on Windows.
 */
#define _POSIX_C_SOURCE 200809L
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <scsi/sg.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

#include "io_host.h"
#include "io_scsi.h"
#include "sgio.h"

/* sgio.c spells the direction constants out: they must be the kernel's */
typedef char dirs_are_linux[SG_DXFER_NONE == -1 &&
                                SG_DXFER_TO_DEV == -2 &&
                                SG_DXFER_FROM_DEV == -3
                              ? 1
                              : -1];

#define SENSE_LEN 32
/* A reap waits this much past the kernel's own timeout for the request,
 * so the kernel's verdict (DID_TIME_OUT, with status) arrives first. */
#define REAP_SLACK_MS 1000

io_scanner_handle g_io_scanner = -1;
static const char* g_device; /* --device */

/* the last failure: -1 errno, -3 status, host, driver and sense */
static int g_errno;
static int g_status, g_host, g_driver;
static uint8_t g_sense[SENSE_LEN];

/* Formats one message (printf style) and hands it to say; nothing when
 * say is NULL. Room for a whole path and the words around it. */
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
  (void)say;
  (void)context;
  return 0;
}

void io_set_device_path(const char* path) { g_device = path; }

#define SG_NODES 32

int32_t io_candidate_path(int32_t i, char* path, size_t cap) {
  if(g_device) {
    if(i > 0 || strlen(g_device) >= cap) return 0;
    strcpy(path, g_device);
    return 1;
  }
  if(i >= SG_NODES || cap < 16) return 0;
  sprintf(path, "/dev/sg%d", (int)i);
  return 1;
}

/* How many candidates sc_find_and_open_scanner should try:
 * one if --device was given, otherwise every /dev/sgN. */
uint32_t io_candidate_count(void) {
  if(g_device) {
    return 1;
  } else {
    return SG_NODES;
  }
}

/* 1: sysfs names another vendor than Imacon (the node is skipped), 0:
 * Imacon or no sysfs entry (then the INQUIRY decides) */
static int foreign_vendor(const char* path) {
  char sys[96], v[16];
  const char* base = strrchr(path, '/');
  FILE* f;
  int foreign;
  base = base ? base + 1 : path;
  if(strlen(base) > 32) return 0;
  sprintf(sys, "/sys/class/scsi_generic/%s/device/vendor", base);
  f = fopen(sys, "r");
  if(!f) return 0;
  foreign = !fgets(v, sizeof v, f) || strncmp(v, "Imacon", 6) != 0;
  fclose(f);
  return foreign;
}

/* Opens path; -1 if it is absent, another vendor's, or unusable (the
 * reportable reasons go to say). */
static io_scanner_handle open_path(const char* path, io_text_function* say,
                                   void* context) {
  int fd, ver = 0;
  if(!g_device && foreign_vendor(path)) return -1;
  fd = open(path, O_RDWR | O_NONBLOCK | O_EXCL);
  if(fd < 0) {
    if(g_device || (errno != ENOENT && errno != ENXIO && errno != ENODEV))
      tell(say, context, "%s: %s%s\n", path, strerror(errno),
           errno == EBUSY    ? " (another program has it open)"
           : errno == EACCES ? " (run as root, or a udev rule)"
                             : "");
    return -1;
  }
  if(ioctl(fd, SG_GET_VERSION_NUM, &ver) < 0 || ver < 30000) {
    tell(say, context, "%s: not an sg device\n", path);
    close(fd);
    return -1;
  }
  return fd;
}

/* Open candidate number index (/dev/sg<index>, or the --device path).
 * IO_NO_SCANNER if it doesn't exist, isn't usable, or belongs to
 * another vendor. */
io_scanner_handle io_open_candidate(uint32_t index, io_text_function* say,
                                    void* context) {
  char path[IO_PATH_MAX + 1];

  if(io_candidate_path((int32_t)index, path, sizeof path) == 0) {
    return IO_NO_SCANNER;
  }
  return open_path(path, say, context);
}

void io_close_scanner(io_scanner_handle device) { close(device); }

static void fill_hdr(sg_io_hdr_t* h, const uint8_t* cdb, int cdb_len,
                     uint8_t dir, uint8_t* data, uint32_t data_len,
                     uint8_t* sense, uint32_t timeout_ms) {
  memset(h, 0, sizeof *h);
  h->interface_id = 'S';
  h->dxfer_direction = io_sgio_dir(dir, data_len);
  h->cmd_len = (unsigned char)cdb_len;
  h->mx_sb_len = SENSE_LEN;
  h->dxfer_len = data_len;
  h->dxferp = data_len ? data : NULL;
  /* the kernel only reads it */
  h->cmdp = (unsigned char*)cdb;
  h->sbp = sense;
  h->timeout = timeout_ms;
}

/* the completed h as ft's code (bytes or -2/-3), the failure kept */
static int finish(const sg_io_hdr_t* h, const uint8_t* sense) {
  unsigned got;
  int r = io_sgio_result(h->status, h->host_status, h->driver_status, h->resid,
                         h->dxfer_len, &got);
  if(r < 0) {
    g_status = h->status;
    g_host = h->host_status;
    g_driver = h->driver_status;
    memcpy(g_sense, sense, SENSE_LEN);
    return r;
  }
  return (int)got;
}

/* Zero padding for data-out commands whose CDB asks for more than the
 * host's payload (io_sgio_out_len: SetWindow's 84-byte descriptor in a
 * 21504-byte transfer). Linux must move every byte the target asks for:
 * aic7xxx fails a short data-out as an overrun (DID_ERROR) after the
 * target has already acted on it. Windows pads the same way unseen. */
#define OUT_PAD_MAX 0x10000
static uint8_t g_pad[OUT_PAD_MAX];

int32_t io_send_command_to(io_scanner_handle device, const uint8_t* cdb,
                           int32_t cdb_length, uint8_t dir, uint8_t* data,
                           uint32_t data_length, uint32_t timeout_ms) {
  sg_io_hdr_t h;
  uint8_t sense[SENSE_LEN];
  uint32_t want = data_length;
  int r;
  memset(sense, 0, sizeof sense);
  if(dir == IO_TO_DEVICE && data_length)
    want = io_sgio_out_len(cdb, cdb_length, data_length);
  if(want > data_length) {
    if(want > OUT_PAD_MAX) {
      g_errno = EINVAL;
      return IO_REJECTED;
    }
    memcpy(g_pad, data, data_length);
    memset(g_pad + data_length, 0, want - data_length);
    fill_hdr(&h, cdb, cdb_length, dir, g_pad, want, sense, timeout_ms);
  } else {
    fill_hdr(&h, cdb, cdb_length, dir, data, data_length, sense, timeout_ms);
  }
  if(ioctl(device, SG_IO, &h) < 0) {
    g_errno = errno;
    return IO_REJECTED;
  }
  r = finish(&h, sense);
  /* the caller's bytes, as on Windows (SetWindow: 84) */
  return r > (int)data_length ? (int32_t)data_length : r;
}

int32_t io_send_command(const uint8_t* cdb, int32_t cdb_length, uint8_t dir,
                        uint8_t* data, uint32_t data_length,
                        uint32_t timeout_ms) {
  return io_send_command_to(g_io_scanner, cdb, cdb_length, dir, data,
                            data_length, timeout_ms);
}

const char* io_error_text(int32_t code) {
  static char buf[160];
  switch(code) {
    case IO_REJECTED:
      sprintf(buf, "SG_IO rejected (errno %d: %.60s)", g_errno,
              strerror(g_errno));
      break;
    case IO_TIMED_OUT:
      sprintf(buf, "timed out after wait");
      break;
    case IO_SHORT_REPLY:
      sprintf(buf, "short reply (underrun)");
      break;
    case IO_COMPLETED_WITH_ERROR:
      sprintf(buf,
              "I/O completed with error status=%02x host=%02x%s%s "
              "driver=%02x sense key=%x asc=%02x ascq=%02x",
              g_status, g_host, *io_sgio_host_name(g_host) ? " " : "",
              io_sgio_host_name(g_host), g_driver, g_sense[2] & 0x0f,
              g_sense[12], g_sense[13]);
      break;
    default:
      sprintf(buf, "code %d", (int)code);
      break;
  }
  return buf;
}

/* ------------------------------------------------------------ flood queue */

struct slot {
  sg_io_hdr_t h;
  uint8_t sense[SENSE_LEN];
  uint8_t* buf;
  int busy;
  long seq;
};

struct io_read_queue {
  struct slot* sl;
  int depth;
  uint8_t cdb[10];
  uint16_t blklen;
  uint32_t timeout_ms;
  /* where the queue's failures are told */
  io_text_function* say;
  void* context;
};

io_read_queue* io_read_queue_open(int32_t depth, const uint8_t cdb[10],
                                  uint16_t block_length, uint32_t timeout_ms,
                                  io_text_function* say, void* context) {
  io_read_queue* q = calloc(1, sizeof *q);
  int i, one = 1;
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
    if(!q->sl[i].buf) {
      io_read_queue_close(q, 0);
      return NULL;
    }
  }
  /* read() collects the request named by pack_id, not just any */
  if(ioctl(g_io_scanner, SG_SET_FORCE_PACK_ID, &one) < 0) {
    tell(say, context, "\nflood: SG_SET_FORCE_PACK_ID: %s\n", strerror(errno));
    io_read_queue_close(q, 0);
    return NULL;
  }
  return q;
}

uint8_t* io_read_queue_buffer(io_read_queue* queue, int32_t slot) {
  return queue->sl[slot].buf;
}

int32_t io_read_queue_issue(io_read_queue* queue, int32_t slot, long seq) {
  struct slot* s = &queue->sl[slot];
  ssize_t n;
  memset(s->sense, 0, sizeof s->sense);
  fill_hdr(&s->h, queue->cdb, 10, IO_FROM_DEVICE, s->buf, queue->blklen,
           s->sense, queue->timeout_ms);
  s->h.pack_id = (int)seq;
  do n = write(g_io_scanner, &s->h, sizeof s->h);
  while(n < 0 && errno == EINTR);
  if(n != (ssize_t)sizeof s->h) {
    tell(queue->say, queue->context, "\nflood issue %ld: %s\n", seq,
         n < 0 ? strerror(errno) : "short write");
    return -1;
  }
  s->busy = 1;
  s->seq = seq;
  return 0;
}

/* the slot's completion into s->h: 0, IO_READ_TIMEOUT, or IO_READ_ERROR
 * (errno told to q's say) */
static int collect(const io_read_queue* q, struct slot* s,
                   uint32_t timeout_ms) {
  uint32_t t0 = io_now_ms();
  sg_io_hdr_t r;
  for(;;) {
    ssize_t n;
    uint32_t dt;
    struct pollfd p;
    /* a v3 header (negative direction) naming the request wanted */
    memset(&r, 0, sizeof r);
    r.interface_id = 'S';
    r.dxfer_direction = SG_DXFER_FROM_DEV;
    r.pack_id = (int)s->seq;
    n = read(g_io_scanner, &r, sizeof r);
    if(n == (ssize_t)sizeof r) break;
    if(n >= 0 || (errno != EAGAIN && errno != EINTR)) {
      tell(q->say, q->context, "\nflood read %ld: %s\n", s->seq,
           n < 0 ? strerror(errno) : "short header");
      return IO_READ_ERROR;
    }
    dt = io_now_ms() - t0;
    if(dt >= timeout_ms) return IO_READ_TIMEOUT;
    p.fd = g_io_scanner;
    p.events = POLLIN;
    p.revents = 0;
    /* POLLIN: some request is done; it is ours unless out of order,
     * then the next read says EAGAIN again: wait in small steps */
    poll(&p, 1, (int)(timeout_ms - dt < 20 ? timeout_ms - dt : 20));
  }
  s->busy = 0;
  if(r.pack_id != (int)s->seq) {
    tell(q->say, q->context, "\nflood read %ld: got request %d instead\n",
         s->seq, r.pack_id);
    return IO_READ_ERROR;
  }
  s->h.status = r.status;
  s->h.host_status = r.host_status;
  s->h.driver_status = r.driver_status;
  s->h.resid = r.resid;
  return 0;
}

io_read_result io_read_queue_wait(io_read_queue* queue, int32_t slot, long seq,
                                  uint32_t timeout_ms, uint32_t* got) {
  struct slot* s = &queue->sl[slot];
  int r;
  *got = 0;
  if(!s->busy || s->seq != seq) {
    tell(queue->say, queue->context, "\nflood read %ld: not in flight\n", seq);
    return IO_READ_ERROR;
  }
  r = collect(queue, s, timeout_ms + REAP_SLACK_MS);
  if(r) return (io_read_result)r;
  r = finish(&s->h, s->sense);
  if(r == IO_SGIO_TIMEOUT) {
    tell(queue->say, queue->context, "\nflood read %ld: %s\n", seq,
         io_error_text(IO_TIMED_OUT));
    return IO_READ_TIMEOUT;
  }
  if(r < 0) {
    tell(queue->say, queue->context, "\nflood read %ld: %s\n", seq,
         io_error_text(IO_COMPLETED_WITH_ERROR));
    return IO_READ_ERROR;
  }
  *got = (uint32_t)r;
  return *got == queue->blklen ? IO_READ_FULL : IO_READ_SHORT;
}

void io_read_queue_close(io_read_queue* queue, int32_t cancel) {
  int i, zero = 0;
  /* sg cannot cancel: collect what is still queued (each request ends
   * by its own kernel timeout at the latest). Whatever is left is
   * discarded by the driver; it copies into our buffers only on
   * read(), so freeing them is safe. */
  if(cancel)
    for(i = 0; i < queue->depth; i++)
      if(queue->sl[i].busy)
        collect(queue, &queue->sl[i], queue->timeout_ms + REAP_SLACK_MS);
  if(g_io_scanner >= 0) ioctl(g_io_scanner, SG_SET_FORCE_PACK_ID, &zero);
  for(i = 0; i < queue->depth; i++) free(queue->sl[i].buf);
  free(queue->sl);
  free(queue);
}

/* -------------------------------------------------------------- bus reset */

/* sysfs attribute of SCSI device "h:c:t:l" into v ("" if none) */
static void sysattr(const char* dev, const char* attr, char* v, size_t cap) {
  char p[300];
  FILE* f;
  size_t n;
  v[0] = 0;
  if(strlen(dev) > 200) return;
  sprintf(p, "/sys/bus/scsi/devices/%s/%s", dev, attr);
  f = fopen(p, "r");
  if(!f) return;
  if(!fgets(v, (int)cap, f)) v[0] = 0;
  fclose(f);
  n = strlen(v);
  while(n && (v[n - 1] == '\n' || v[n - 1] == ' ')) v[--n] = 0;
}

/* SCSI bus reset of the bus that hosts the scanner: every device on it
 * returns to its power-on state. Refused if anything but the Imacon is
 * on that bus (the sysfs list, as the Windows port list). Needs root
 * (CAP_SYS_ADMIN). */
int32_t io_bus_reset(io_text_function* say, void* context) {
  struct sg_scsi_id id;
  DIR* d;
  struct dirent* e;
  int foreign = 0, op = SG_SCSI_RESET_BUS;

  memset(&id, 0, sizeof id);
  if(ioctl(g_io_scanner, SG_GET_SCSI_ID, &id) < 0) {
    tell(say, context, "SG_GET_SCSI_ID failed (%s)\n", strerror(errno));
    return -1;
  }
  d = opendir("/sys/bus/scsi/devices");
  if(!d) {
    tell(say, context, "no /sys/bus/scsi/devices; refusing\n");
    return -1;
  }
  while((e = readdir(d)) != NULL) {
    int h, c, t, l;
    char end, vendor[32], model[32], type[8];
    if(sscanf(e->d_name, "%d:%d:%d:%d%c", &h, &c, &t, &l, &end) != 4 ||
       h != id.host_no ||
       c != id.channel)
      continue;
    sysattr(e->d_name, "vendor", vendor, sizeof vendor);
    sysattr(e->d_name, "model", model, sizeof model);
    sysattr(e->d_name, "type", type, sizeof type);
    tell(say, context, "scsi %s: type %s %s %s\n", e->d_name, type, vendor,
         model);
    if(strncmp(vendor, "Imacon", 6) != 0) foreign = 1;
  }
  closedir(d);
  if(foreign) {
    tell(say, context,
         "refusing: scsi host %d channel %d hosts other devices too\n",
         id.host_no, id.channel);
    return -1;
  }
  if(ioctl(g_io_scanner, SG_SCSI_RESET, &op) < 0) {
    tell(say, context, "bus reset failed (%s)\n", strerror(errno));
    return -1;
  }
  tell(say, context, "bus reset issued on scsi host %d channel %d\n",
       id.host_no, id.channel);
  return 0;
}

/* ------------------------------------------------------------------ clock */

uint32_t io_now_ms(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (uint32_t)((unsigned long long)ts.tv_sec * 1000u +
                    (unsigned long long)ts.tv_nsec / 1000000u);
}

void io_sleep_ms(uint32_t ms) {
  struct timespec ts;
  ts.tv_sec = ms / 1000;
  ts.tv_nsec = (long)(ms % 1000) * 1000000L;
  while(nanosleep(&ts, &ts) < 0 && errno == EINTR);
}
