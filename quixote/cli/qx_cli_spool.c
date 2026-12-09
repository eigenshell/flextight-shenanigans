/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _POSIX_C_SOURCE 200809L
#include "qx_cli_spool.h"

#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define CACHE_FOLDER_VARIABLE "XDG_CACHE_HOME"
#define CACHE_FOLDER_UNDER_HOME ".cache"
#define SPOOL_FOLDER_IN_CACHE "qx/spool"
#define PRIVATE_FOLDER_MODE 0700
#define MS_PER_SECOND 1000
#define NS_PER_MS 1000000
#define NS_PER_SECOND 1000000000L
#define SPOOL_FILE_ENDING ".rec"
#define DECIMAL_BASE 10

static int32_t make_folder_unless_there(const char* path, ft_err* error) {
  if(mkdir(path, PRIVATE_FOLDER_MODE) == 0 || errno == EEXIST) return 0;
  return ft_fail(error, "%s: %s", path, strerror(errno));
}

static int32_t make_folders_along(char* path, size_t from, ft_err* error) {
  for(size_t at = from + 1; path[at] != '\0'; at++) {
    if(path[at] != '/') continue;
    path[at] = '\0';
    int32_t result = make_folder_unless_there(path, error);
    path[at] = '/';
    if(result != 0) return -1;
  }
  return 0;
}

int32_t qx_cli_spool_path(const char* strip, const char* name, uint32_t boot,
                          uint32_t task_id, char path[QX_CLI_SPOOL_PATH_BYTES],
                          ft_err* error) {
  const char* cache = getenv(CACHE_FOLDER_VARIABLE);
  const char* home = getenv("HOME");
  int written = 0;
  if(cache != NULL && cache[0] == '/') {
    written = snprintf(path, QX_CLI_SPOOL_PATH_BYTES, "%s/%s/%s/%s@%u.%u.rec",
                       cache, SPOOL_FOLDER_IN_CACHE, strip, name,
                       (unsigned)boot, (unsigned)task_id);
  } else if(home != NULL && home[0] == '/') {
    written =
      snprintf(path, QX_CLI_SPOOL_PATH_BYTES, "%s/%s/%s/%s/%s@%u.%u.rec", home,
               CACHE_FOLDER_UNDER_HOME, SPOOL_FOLDER_IN_CACHE, strip, name,
               (unsigned)boot, (unsigned)task_id);
  } else {
    return ft_fail(error, "no cache folder for the spool: set HOME or %s",
                   CACHE_FOLDER_VARIABLE);
  }
  if(written < 0 || written >= QX_CLI_SPOOL_PATH_BYTES) {
    return ft_fail(error, "the spool's path is too long");
  }
  return make_folders_along(path, 0, error);
}

int32_t qx_cli_spool_create(qx_cli_spool* spool, const char* path,
                            ft_err* error) {
  memset(spool, 0, sizeof *spool);
  snprintf(spool->path, sizeof spool->path, "%s", path);
  spool->written = fopen(path, "wb");
  if(spool->written == NULL) {
    return ft_fail(error, "%s: %s", path, strerror(errno));
  }
  pthread_mutex_init(&spool->lock, NULL);
  pthread_cond_init(&spool->grown, NULL);
  return 0;
}

int32_t qx_cli_spool_append(qx_cli_spool* spool, const uint8_t* bytes,
                            size_t length, ft_err* error) {
  if(fwrite(bytes, 1, length, spool->written) != length) {
    return ft_fail(error, "%s: %s", spool->path, strerror(errno));
  }
  spool->written_bytes += length;
  return 0;
}

int32_t qx_cli_spool_commit(qx_cli_spool* spool, ft_err* error) {
  if(fflush(spool->written) != 0) {
    return ft_fail(error, "%s: %s", spool->path, strerror(errno));
  }
  pthread_mutex_lock(&spool->lock);
  spool->committed_bytes = spool->written_bytes;
  pthread_cond_broadcast(&spool->grown);
  pthread_mutex_unlock(&spool->lock);
  return 0;
}

void qx_cli_spool_finish(qx_cli_spool* spool) {
  pthread_mutex_lock(&spool->lock);
  spool->is_finished = true;
  pthread_cond_broadcast(&spool->grown);
  pthread_mutex_unlock(&spool->lock);
}

static struct timespec deadline_after(uint32_t timeout_ms) {
  struct timespec deadline;
  clock_gettime(CLOCK_REALTIME, &deadline);
  deadline.tv_sec += timeout_ms / MS_PER_SECOND;
  deadline.tv_nsec += (long)(timeout_ms % MS_PER_SECOND) * NS_PER_MS;
  if(deadline.tv_nsec >= NS_PER_SECOND) {
    deadline.tv_sec += 1;
    deadline.tv_nsec -= NS_PER_SECOND;
  }
  return deadline;
}

qx_cli_spool_wait qx_cli_spool_wait_beyond(qx_cli_spool* spool,
                                           uint64_t seen_bytes,
                                           uint32_t timeout_ms,
                                           uint64_t* committed_bytes) {
  struct timespec deadline = deadline_after(timeout_ms);
  pthread_mutex_lock(&spool->lock);
  while(spool->committed_bytes <= seen_bytes && spool->is_finished == false) {
    if(pthread_cond_timedwait(&spool->grown, &spool->lock, &deadline) ==
       ETIMEDOUT) {
      break;
    }
  }
  qx_cli_spool_wait result = QX_CLI_SPOOL_STILL;
  if(spool->committed_bytes > seen_bytes) {
    result = QX_CLI_SPOOL_GREW;
  } else if(spool->is_finished) {
    result = QX_CLI_SPOOL_FINISHED;
  }
  *committed_bytes = spool->committed_bytes;
  pthread_mutex_unlock(&spool->lock);
  return result;
}

void qx_cli_spool_close(qx_cli_spool* spool) {
  if(spool->written == NULL) return;
  fclose(spool->written);
  spool->written = NULL;
  pthread_cond_destroy(&spool->grown);
  pthread_mutex_destroy(&spool->lock);
}

int32_t qx_cli_spool_reader_open(qx_cli_spool_reader* reader, const char* path,
                                 ft_err* error) {
  memset(reader, 0, sizeof *reader);
  reader->file = fopen(path, "rb");
  if(reader->file == NULL) {
    return ft_fail(error, "%s: %s", path, strerror(errno));
  }
  return 0;
}

static int32_t read_exactly_at(qx_cli_spool_reader* reader, uint8_t* bytes,
                               size_t length, ft_err* error) {
  int descriptor = fileno(reader->file);
  size_t got = 0;
  while(got < length) {
    ssize_t read_now = pread(descriptor, bytes + got, length - got,
                             (off_t)(reader->read_bytes + got));
    if(read_now < 0 && errno == EINTR) continue;
    if(read_now <= 0) return ft_fail(error, "the spool ends inside a record");
    got += (size_t)read_now;
  }
  reader->read_bytes += length;
  return 0;
}

int32_t qx_cli_spool_reader_next(qx_cli_spool_reader* reader,
                                 qx_cli_record* record, ft_err* error) {
  uint8_t head[QX_CLI_RECORD_HEAD_BYTES];
  if(read_exactly_at(reader, head, sizeof head, error) != 0) return -1;
  qx_cli_record_read_head(head, record);
  if(record->length >= reader->body_capacity) {
    uint8_t* grown = realloc(reader->body, (size_t)record->length + 1);
    if(grown == NULL) return ft_fail(error, "out of memory for a record");
    reader->body = grown;
    reader->body_capacity = (size_t)record->length + 1;
  }
  if(read_exactly_at(reader, reader->body, record->length, error) != 0) {
    return -1;
  }
  reader->body[record->length] = 0;
  record->body = reader->body;
  return 0;
}

void qx_cli_spool_reader_close(qx_cli_spool_reader* reader) {
  if(reader->file != NULL) fclose(reader->file);
  free(reader->body);
  memset(reader, 0, sizeof *reader);
}

static int32_t copy_part(const char* from, size_t length, char* into,
                         size_t into_bytes, ft_err* error) {
  if(length == 0 || length >= into_bytes) {
    return ft_fail(error, "not a spool qx wrote");
  }
  memcpy(into, from, length);
  into[length] = '\0';
  return 0;
}

static int32_t read_number(const char* from, const char* end, uint32_t* number,
                           ft_err* error) {
  char* stopped = NULL;
  unsigned long value = strtoul(from, &stopped, DECIMAL_BASE);
  if(stopped != end || from == end) {
    return ft_fail(error, "not a spool qx wrote");
  }
  *number = (uint32_t)value;
  return 0;
}

int32_t qx_cli_spool_parse_path(const char* path, qx_cli_spool_named* named,
                                ft_err* error) {
  memset(named, 0, sizeof *named);
  const char* file = strrchr(path, '/');
  file = file != NULL ? file + 1 : path;
  size_t folder_length = (size_t)(file - path);
  const char* strip_end = folder_length > 0 ? file - 1 : path;
  const char* strip = strip_end;
  while(strip > path && strip[-1] != '/') strip--;
  const char* at = strchr(file, '@');
  const char* dot = at != NULL ? strchr(at, '.') : NULL;
  const char* ending = strstr(file, SPOOL_FILE_ENDING);
  if(at == NULL ||
     dot == NULL ||
     ending == NULL ||
     strcmp(ending, SPOOL_FILE_ENDING) != 0 ||
     ending < dot) {
    return ft_fail(error, "%s: not a spool qx wrote", path);
  }
  if(copy_part(path, folder_length, named->folder, sizeof named->folder,
               error) != 0 ||
     copy_part(strip, (size_t)(strip_end - strip), named->strip,
               sizeof named->strip, error) != 0 ||
     copy_part(file, (size_t)(at - file), named->name, sizeof named->name,
               error) != 0 ||
     read_number(at + 1, dot, &named->boot, error) != 0 ||
     read_number(dot + 1, ending, &named->task_id, error) != 0) {
    return ft_fail(error, "%s: not a spool qx wrote", path);
  }
  return 0;
}
