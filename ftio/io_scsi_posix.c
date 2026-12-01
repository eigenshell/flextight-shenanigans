/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _POSIX_C_SOURCE 200809L
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <scsi/sg.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

#include "io_host.h"
#include "io_scsi.h"
#include "sgio.h"

typedef char sgio_c_directions_match_the_kernels[SG_DXFER_NONE == -1 &&
                                                     SG_DXFER_TO_DEV == -2 &&
                                                     SG_DXFER_FROM_DEV == -3
                                                   ? 1
                                                   : -1];

#define SENSE_LEN 32
#define REAP_WAIT_PAST_KERNEL_TIMEOUT_MS 1000
#define POLL_STEP_MS 20

io_scanner_handle g_io_open_scanner_or_none = -1;
static const char* g_only_device_path_or_null;

static int g_last_rejected_errno;
static int g_last_failed_status, g_last_failed_host_status,
  g_last_failed_driver_status;
static uint8_t g_last_failed_sense[SENSE_LEN];

static void tell(io_failure_lines_function* say, void* context,
                 const char* format, ...) {
  char text[IO_PATH_MAX + 256];
  va_list arguments;
  if(say == NULL) return;
  va_start(arguments, format);
  vsnprintf(text, sizeof text, format, arguments);
  va_end(arguments);
  say(context, text);
}

int32_t io_scsi_init(io_failure_lines_function* say, void* context) {
  (void)say;
  (void)context;
  return 0;
}

void io_set_device_path(const char* only_device_path_or_null) {
  g_only_device_path_or_null = only_device_path_or_null;
}

#define SG_NODES 32

bool io_candidate_path(int32_t candidate_index, char* path,
                       size_t path_capacity_bytes) {
  if(g_only_device_path_or_null) {
    if(candidate_index > 0 ||
       strlen(g_only_device_path_or_null) >= path_capacity_bytes)
      return false;
    strcpy(path, g_only_device_path_or_null);
    return true;
  }
  if(candidate_index >= SG_NODES || path_capacity_bytes < 16) return false;
  sprintf(path, "/dev/sg%d", (int)candidate_index);
  return true;
}

uint32_t io_candidate_count(void) {
  if(g_only_device_path_or_null) {
    return 1;
  } else {
    return SG_NODES;
  }
}

static bool sysfs_names_another_vendor_than_imacon(const char* path) {
  char sys[96], v[16];
  const char* base = strrchr(path, '/');
  FILE* f;
  bool foreign;
  base = base ? base + 1 : path;
  if(strlen(base) > 32) return false;
  sprintf(sys, "/sys/class/scsi_generic/%s/device/vendor", base);
  f = fopen(sys, "r");
  if(!f) return false;
  foreign = !fgets(v, sizeof v, f) || strncmp(v, "Imacon", 6) != 0;
  fclose(f);
  return foreign;
}

static io_scanner_handle open_path(const char* path,
                                   io_failure_lines_function* say,
                                   void* context) {
  int fd, ver = 0;
  if(!g_only_device_path_or_null &&
     sysfs_names_another_vendor_than_imacon(path))
    return -1;
  fd = open(path, O_RDWR | O_NONBLOCK | O_EXCL);
  if(fd < 0) {
    if(g_only_device_path_or_null ||
       (errno != ENOENT && errno != ENXIO && errno != ENODEV))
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

io_scanner_handle io_open_candidate(uint32_t candidate_index,
                                    io_failure_lines_function* say,
                                    void* context) {
  char path[IO_PATH_MAX + 1];

  if(io_candidate_path((int32_t)candidate_index, path, sizeof path) == false) {
    return IO_NO_SCANNER;
  }
  return open_path(path, say, context);
}

void io_close_scanner(io_scanner_handle device) { close(device); }

static unsigned char* drop_const_the_kernel_only_reads(const uint8_t* bytes) {
  return (unsigned char*)bytes;
}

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
  h->cmdp = drop_const_the_kernel_only_reads(cdb);
  h->sbp = sense;
  h->timeout = timeout_ms;
}

static int count_bytes_or_keep_failure(const sg_io_hdr_t* h,
                                       const uint8_t* sense) {
  unsigned got;
  int r = io_sgio_result(h->status, h->host_status, h->driver_status, h->resid,
                         h->dxfer_len, &got);
  if(r < 0) {
    g_last_failed_status = h->status;
    g_last_failed_host_status = h->host_status;
    g_last_failed_driver_status = h->driver_status;
    memcpy(g_last_failed_sense, sense, SENSE_LEN);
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

int32_t io_send_command_to_candidate(io_scanner_handle candidate_device,
                                     const uint8_t* cdb, int32_t cdb_length,
                                     uint8_t direction_or_zero_for_no_data,
                                     uint8_t* data, uint32_t data_length_bytes,
                                     uint32_t timeout_ms) {
  sg_io_hdr_t h;
  uint8_t sense[SENSE_LEN];
  uint32_t want = data_length_bytes;
  int r;
  memset(sense, 0, sizeof sense);
  if(direction_or_zero_for_no_data == IO_TO_DEVICE && data_length_bytes)
    want = io_sgio_out_len(cdb, cdb_length, data_length_bytes);
  if(want > data_length_bytes) {
    if(want > OUT_PAD_MAX) {
      g_last_rejected_errno = EINVAL;
      return IO_REJECTED_BY_OS;
    }
    memcpy(g_pad, data, data_length_bytes);
    memset(g_pad + data_length_bytes, 0, want - data_length_bytes);
    fill_hdr(&h, cdb, cdb_length, direction_or_zero_for_no_data, g_pad, want,
             sense, timeout_ms);
  } else {
    fill_hdr(&h, cdb, cdb_length, direction_or_zero_for_no_data, data,
             data_length_bytes, sense, timeout_ms);
  }
  if(ioctl(candidate_device, SG_IO, &h) < 0) {
    g_last_rejected_errno = errno;
    return IO_REJECTED_BY_OS;
  }
  r = count_bytes_or_keep_failure(&h, sense);
  /* the caller's bytes, as on Windows (SetWindow: 84) */
  return r > (int)data_length_bytes ? (int32_t)data_length_bytes : r;
}

int32_t io_send_command(const uint8_t* cdb, int32_t cdb_length,
                        uint8_t direction_or_zero_for_no_data, uint8_t* data,
                        uint32_t data_length_bytes, uint32_t timeout_ms) {
  return io_send_command_to_candidate(g_io_open_scanner_or_none, cdb,
                                      cdb_length, direction_or_zero_for_no_data,
                                      data, data_length_bytes, timeout_ms);
}

const char* io_describe_last_failure(int32_t negative_io_result) {
  static char buf[160];
  switch(negative_io_result) {
    case IO_REJECTED_BY_OS:
      sprintf(buf, "SG_IO rejected (errno %d: %.60s)", g_last_rejected_errno,
              strerror(g_last_rejected_errno));
      break;
    case IO_TIMED_OUT:
      sprintf(buf, "timed out after wait");
      break;
    case IO_SHORT_REPLY_FOUND_BY_CALLER:
      sprintf(buf, "short reply (underrun)");
      break;
    case IO_COMPLETED_WITH_ERROR_STATUS:
      sprintf(buf,
              "I/O completed with error status=%02x host=%02x%s%s "
              "driver=%02x sense key=%x asc=%02x ascq=%02x",
              g_last_failed_status, g_last_failed_host_status,
              *io_sgio_host_name(g_last_failed_host_status) ? " " : "",
              io_sgio_host_name(g_last_failed_host_status),
              g_last_failed_driver_status, g_last_failed_sense[2] & 0x0f,
              g_last_failed_sense[12], g_last_failed_sense[13]);
      break;
    default:
      sprintf(buf, "code %d", (int)negative_io_result);
      break;
  }
  return buf;
}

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
  io_failure_lines_function* failure_say;
  void* failure_context;
};

static int read_collects_only_the_named_pack_id(int enabled) {
  return ioctl(g_io_open_scanner_or_none, SG_SET_FORCE_PACK_ID, &enabled);
}

io_read_queue* io_read_queue_open(int32_t queue_depth, const uint8_t cdb[10],
                                  uint16_t block_length_bytes,
                                  uint32_t timeout_ms,
                                  io_failure_lines_function* say,
                                  void* context) {
  io_read_queue* q = calloc(1, sizeof *q);
  int i;
  if(!q) return NULL;
  q->sl = calloc(queue_depth, sizeof *q->sl);
  if(!q->sl) {
    free(q);
    return NULL;
  }
  q->depth = queue_depth;
  memcpy(q->cdb, cdb, 10);
  q->blklen = block_length_bytes;
  q->timeout_ms = timeout_ms;
  q->failure_say = say;
  q->failure_context = context;
  for(i = 0; i < queue_depth; i++) {
    q->sl[i].buf = malloc(block_length_bytes);
    if(!q->sl[i].buf) {
      io_read_queue_close(q, 0);
      return NULL;
    }
  }
  if(read_collects_only_the_named_pack_id(1) < 0) {
    tell(say, context, "\nflood: SG_SET_FORCE_PACK_ID: %s\n", strerror(errno));
    io_read_queue_close(q, 0);
    return NULL;
  }
  return q;
}

uint8_t* io_read_queue_buffer(io_read_queue* queue, int32_t slot) {
  return queue->sl[slot].buf;
}

int32_t io_read_queue_issue(io_read_queue* queue, int32_t slot,
                            long sequence_number) {
  struct slot* s = &queue->sl[slot];
  ssize_t n;
  memset(s->sense, 0, sizeof s->sense);
  fill_hdr(&s->h, queue->cdb, 10, IO_FROM_DEVICE, s->buf, queue->blklen,
           s->sense, queue->timeout_ms);
  s->h.pack_id = (int)sequence_number;
  do n = write(g_io_open_scanner_or_none, &s->h, sizeof s->h);
  while(n < 0 && errno == EINTR);
  if(n != (ssize_t)sizeof s->h) {
    tell(queue->failure_say, queue->failure_context, "\nflood issue %ld: %s\n",
         sequence_number, n < 0 ? strerror(errno) : "short write");
    return -1;
  }
  s->busy = 1;
  s->seq = sequence_number;
  return 0;
}

static void build_v3_read_header_naming(sg_io_hdr_t* header,
                                        long sequence_number) {
  memset(header, 0, sizeof *header);
  header->interface_id = 'S';
  header->dxfer_direction = SG_DXFER_FROM_DEV;
  header->pack_id = (int)sequence_number;
}

static void wait_until_any_request_is_done(uint32_t wait_ms) {
  struct pollfd any_request_done;
  any_request_done.fd = g_io_open_scanner_or_none;
  any_request_done.events = POLLIN;
  any_request_done.revents = 0;
  poll(&any_request_done, 1, (int)wait_ms);
}

static int collect_completion_into_slot(const io_read_queue* q, struct slot* s,
                                        uint32_t timeout_ms) {
  uint32_t t0 = io_monotonic_ms();
  sg_io_hdr_t r;
  for(;;) {
    ssize_t n;
    uint32_t dt;
    build_v3_read_header_naming(&r, s->seq);
    n = read(g_io_open_scanner_or_none, &r, sizeof r);
    if(n == (ssize_t)sizeof r) break;
    if(n >= 0 || (errno != EAGAIN && errno != EINTR)) {
      tell(q->failure_say, q->failure_context, "\nflood read %ld: %s\n", s->seq,
           n < 0 ? strerror(errno) : "short header");
      return IO_READ_ERROR;
    }
    dt = io_monotonic_ms() - t0;
    if(dt >= timeout_ms) return IO_READ_TIMEOUT;
    wait_until_any_request_is_done(
      timeout_ms - dt < POLL_STEP_MS ? timeout_ms - dt : POLL_STEP_MS);
  }
  s->busy = 0;
  if(r.pack_id != (int)s->seq) {
    tell(q->failure_say, q->failure_context,
         "\nflood read %ld: got request %d instead\n", s->seq, r.pack_id);
    return IO_READ_ERROR;
  }
  s->h.status = r.status;
  s->h.host_status = r.host_status;
  s->h.driver_status = r.driver_status;
  s->h.resid = r.resid;
  return 0;
}

io_read_result io_read_queue_wait(io_read_queue* queue, int32_t slot,
                                  long sequence_number, uint32_t timeout_ms,
                                  uint32_t* received_bytes) {
  struct slot* s = &queue->sl[slot];
  int r;
  *received_bytes = 0;
  if(!s->busy || s->seq != sequence_number) {
    tell(queue->failure_say, queue->failure_context,
         "\nflood read %ld: not in flight\n", sequence_number);
    return IO_READ_ERROR;
  }
  r = collect_completion_into_slot(
    queue, s, timeout_ms + REAP_WAIT_PAST_KERNEL_TIMEOUT_MS);
  if(r) return (io_read_result)r;
  r = count_bytes_or_keep_failure(&s->h, s->sense);
  if(r == IO_SGIO_TIMEOUT) {
    tell(queue->failure_say, queue->failure_context, "\nflood read %ld: %s\n",
         sequence_number, io_describe_last_failure(IO_TIMED_OUT));
    return IO_READ_TIMEOUT;
  }
  if(r < 0) {
    tell(queue->failure_say, queue->failure_context, "\nflood read %ld: %s\n",
         sequence_number,
         io_describe_last_failure(IO_COMPLETED_WITH_ERROR_STATUS));
    return IO_READ_ERROR;
  }
  *received_bytes = (uint32_t)r;
  return *received_bytes == queue->blklen ? IO_READ_FULL : IO_READ_UNDERRUN;
}

void io_read_queue_close(io_read_queue* queue, int32_t drain_in_flight_first) {
  int i;
  if(drain_in_flight_first)
    for(i = 0; i < queue->depth; i++)
      if(queue->sl[i].busy)
        collect_completion_into_slot(
          queue, &queue->sl[i],
          queue->timeout_ms + REAP_WAIT_PAST_KERNEL_TIMEOUT_MS);
  if(g_io_open_scanner_or_none >= 0) read_collects_only_the_named_pack_id(0);
  for(i = 0; i < queue->depth; i++) free(queue->sl[i].buf);
  free(queue->sl);
  free(queue);
}

static void read_scsi_device_attribute(const char* device_hctl,
                                       const char* attribute, char* value,
                                       size_t value_capacity) {
  char p[300];
  FILE* f;
  size_t n;
  value[0] = 0;
  if(strlen(device_hctl) > 200) return;
  sprintf(p, "/sys/bus/scsi/devices/%s/%s", device_hctl, attribute);
  f = fopen(p, "r");
  if(!f) return;
  if(!fgets(value, (int)value_capacity, f)) value[0] = 0;
  fclose(f);
  n = strlen(value);
  while(n && (value[n - 1] == '\n' || value[n - 1] == ' ')) value[--n] = 0;
}

int32_t io_reset_bus_if_scanner_alone(io_failure_lines_function* say,
                                      void* context) {
  struct sg_scsi_id id;
  DIR* d;
  struct dirent* e;
  int foreign = 0, op = SG_SCSI_RESET_BUS;

  memset(&id, 0, sizeof id);
  if(ioctl(g_io_open_scanner_or_none, SG_GET_SCSI_ID, &id) < 0) {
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
    read_scsi_device_attribute(e->d_name, "vendor", vendor, sizeof vendor);
    read_scsi_device_attribute(e->d_name, "model", model, sizeof model);
    read_scsi_device_attribute(e->d_name, "type", type, sizeof type);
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
  if(ioctl(g_io_open_scanner_or_none, SG_SCSI_RESET, &op) < 0) {
    tell(say, context, "bus reset failed (%s)\n", strerror(errno));
    return -1;
  }
  tell(say, context, "bus reset issued on scsi host %d channel %d\n",
       id.host_no, id.channel);
  return 0;
}

uint32_t io_monotonic_ms(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (uint32_t)((unsigned long long)ts.tv_sec * 1000u +
                    (unsigned long long)ts.tv_nsec / 1000000u);
}

void io_sleep_ms(uint32_t duration_ms) {
  struct timespec ts;
  ts.tv_sec = duration_ms / 1000;
  ts.tv_nsec = (long)(duration_ms % 1000) * 1000000L;
  while(nanosleep(&ts, &ts) < 0 && errno == EINTR);
}
