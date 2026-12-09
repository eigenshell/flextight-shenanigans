/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_CLI_TRUST_H
#define QX_CLI_TRUST_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ft.h"
#include "ft_sha256.h"

#define QX_CLI_FINGERPRINT_BYTES FT_SHA256_HEX_BYTES
#define QX_CLI_TRUST_PATH_BYTES 4096

typedef enum qx_cli_trust_verdict {
  QX_CLI_TRUST_FIRST_USE,
  QX_CLI_TRUST_KNOWN,
  QX_CLI_TRUST_PINNED,
  QX_CLI_TRUST_CHANGED,
  QX_CLI_TRUST_NOT_THE_PINNED
} qx_cli_trust_verdict;

qx_cli_trust_verdict qx_cli_trust_judge(const char* kept_or_empty,
                                        const char* pinned_or_empty,
                                        const char* seen);

bool qx_cli_trust_is_accepted(qx_cli_trust_verdict verdict);

int32_t qx_cli_trust_read_fingerprint(
  const char* given, char fingerprint[QX_CLI_FINGERPRINT_BYTES], ft_err* error);

int32_t qx_cli_trust_file_path(char path[QX_CLI_TRUST_PATH_BYTES],
                               ft_err* error);

int32_t qx_cli_trust_find(const char* path, const char* host,
                          char kept_or_empty[QX_CLI_FINGERPRINT_BYTES],
                          ft_err* error);

int32_t qx_cli_trust_keep(const char* path, const char* host,
                          const char* fingerprint, ft_err* error);

#endif
