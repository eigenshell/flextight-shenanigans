/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _POSIX_C_SOURCE 200809L
#include "qx_cli_replay.h"

#include <errno.h>
#include <string.h>
#include <sys/stat.h>

#define SPOOL_LOOK_EVERY_MS 100

static qx_cli_replay_step take_up_to(const qx_cli_replay_source* source,
                                     qx_cli_spool_reader* records,
                                     uint64_t committed_bytes, ft_err* error) {
  qx_cli_replay_step step = QX_CLI_REPLAY_MORE;
  while(step == QX_CLI_REPLAY_MORE && records->read_bytes < committed_bytes) {
    qx_cli_record record;
    if(qx_cli_spool_reader_next(records, &record, error) != 0) {
      return QX_CLI_REPLAY_BROKEN;
    }
    step = source->take(source->context, &record, error);
  }
  if(step == QX_CLI_REPLAY_MORE && source->caught_up_or_null != NULL) {
    step = source->caught_up_or_null(source->context, error);
  }
  return step;
}

static qx_cli_replay_outcome outcome_of(qx_cli_replay_step step) {
  return step == QX_CLI_REPLAY_ENOUGH ? QX_CLI_REPLAY_DONE
                                      : QX_CLI_REPLAY_FAILED;
}

static qx_cli_replay_outcome replay_whole_file(
  const qx_cli_replay_source* source, qx_cli_spool_reader* records,
  ft_err* error) {
  struct stat seen;
  if(stat(source->path, &seen) != 0) {
    ft_fail(error, "%s: %s", source->path, strerror(errno));
    return QX_CLI_REPLAY_FAILED;
  }
  qx_cli_replay_step step =
    take_up_to(source, records, (uint64_t)seen.st_size, error);
  return step == QX_CLI_REPLAY_MORE ? QX_CLI_REPLAY_RAN_OUT : outcome_of(step);
}

static qx_cli_replay_outcome replay_live(const qx_cli_replay_source* source,
                                         qx_cli_spool_reader* records,
                                         ft_err* error) {
  for(;;) {
    uint64_t committed_bytes = 0;
    qx_cli_spool_wait wait =
      qx_cli_spool_wait_beyond(source->live_or_null, records->read_bytes,
                               SPOOL_LOOK_EVERY_MS, &committed_bytes);
    if(qx_cli_is_stop_asked(source->stop_or_null)) {
      return QX_CLI_REPLAY_STOPPED;
    }
    if(wait == QX_CLI_SPOOL_FINISHED) return QX_CLI_REPLAY_RAN_OUT;
    if(wait != QX_CLI_SPOOL_GREW) continue;
    qx_cli_replay_step step =
      take_up_to(source, records, committed_bytes, error);
    if(step != QX_CLI_REPLAY_MORE) return outcome_of(step);
  }
}

qx_cli_replay_outcome qx_cli_replay(const qx_cli_replay_source* source,
                                    ft_err* error) {
  qx_cli_spool_reader records;
  if(qx_cli_spool_reader_open(&records, source->path, error) != 0) {
    return QX_CLI_REPLAY_FAILED;
  }
  qx_cli_replay_outcome outcome =
    source->live_or_null != NULL ? replay_live(source, &records, error)
                                 : replay_whole_file(source, &records, error);
  qx_cli_spool_reader_close(&records);
  return outcome;
}
