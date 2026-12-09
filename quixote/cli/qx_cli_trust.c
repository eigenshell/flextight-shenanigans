/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _POSIX_C_SOURCE 200809L
#include "qx_cli_trust.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define KNOWN_FILE_UNDER_THE_CONFIG_FOLDER "qx/known_sanchos"
#define CONFIG_FOLDER_UNDER_HOME ".config"
#define KNOWN_LINE_BYTES 512
#define FINGERPRINT_HEX_DIGITS (QX_CLI_FINGERPRINT_BYTES - 1)
#define FOLDER_MODE 0700

static char lower_case_of(char character) {
  if(character >= 'A' && character <= 'Z') return (char)(character - 'A' + 'a');
  return character;
}

static bool is_lower_case_hex_digit(char character) {
  return (character >= '0' && character <= '9') ||
         (character >= 'a' && character <= 'f');
}

qx_cli_trust_verdict qx_cli_trust_judge(const char* kept_or_empty,
                                        const char* pinned_or_empty,
                                        const char* seen) {
  if(pinned_or_empty[0] != '\0') {
    return strcmp(pinned_or_empty, seen) == 0 ? QX_CLI_TRUST_PINNED
                                              : QX_CLI_TRUST_NOT_THE_PINNED;
  }
  if(kept_or_empty[0] == '\0') return QX_CLI_TRUST_FIRST_USE;
  return strcmp(kept_or_empty, seen) == 0 ? QX_CLI_TRUST_KNOWN
                                          : QX_CLI_TRUST_CHANGED;
}

bool qx_cli_trust_is_accepted(qx_cli_trust_verdict verdict) {
  switch(verdict) {
    case QX_CLI_TRUST_FIRST_USE:
    case QX_CLI_TRUST_KNOWN:
    case QX_CLI_TRUST_PINNED:
      return true;
    case QX_CLI_TRUST_CHANGED:
    case QX_CLI_TRUST_NOT_THE_PINNED:
      return false;
  }
  return false;
}

int32_t qx_cli_trust_read_fingerprint(
  const char* given, char fingerprint[QX_CLI_FINGERPRINT_BYTES],
  ft_err* error) {
  size_t digits = 0;
  for(const char* at = given; *at != '\0'; at++) {
    if(*at == ':') continue;
    char digit = lower_case_of(*at);
    if(is_lower_case_hex_digit(digit) == false ||
       digits == FINGERPRINT_HEX_DIGITS) {
      return ft_fail(error,
                     "%s: a fingerprint is the certificate's SHA-256, %d hex "
                     "digits (colons allowed)",
                     given, FINGERPRINT_HEX_DIGITS);
    }
    fingerprint[digits++] = digit;
  }
  fingerprint[digits] = '\0';
  if(digits != FINGERPRINT_HEX_DIGITS) {
    return ft_fail(error, "%s: a fingerprint has %d hex digits", given,
                   FINGERPRINT_HEX_DIGITS);
  }
  return 0;
}

int32_t qx_cli_trust_file_path(char path[QX_CLI_TRUST_PATH_BYTES],
                               ft_err* error) {
  const char* config = getenv("XDG_CONFIG_HOME");
  const char* home = getenv("HOME");
  int written = -1;
  if(config != NULL && config[0] == '/') {
    written = snprintf(path, QX_CLI_TRUST_PATH_BYTES, "%s/%s", config,
                       KNOWN_FILE_UNDER_THE_CONFIG_FOLDER);
  } else if(home != NULL && home[0] != '\0') {
    written =
      snprintf(path, QX_CLI_TRUST_PATH_BYTES, "%s/%s/%s", home,
               CONFIG_FOLDER_UNDER_HOME, KNOWN_FILE_UNDER_THE_CONFIG_FOLDER);
  } else {
    return ft_fail(error,
                   "neither XDG_CONFIG_HOME nor HOME is set: no place "
                   "to keep trusted certificates");
  }
  if(written < 0 || written >= QX_CLI_TRUST_PATH_BYTES) {
    return ft_fail(error, "the config folder's path is too long");
  }
  return 0;
}

static bool split_known_line(char* line, char** host, char** fingerprint) {
  line[strcspn(line, "\r\n")] = '\0';
  char* space = strchr(line, ' ');
  if(space == NULL) return false;
  *space = '\0';
  *host = line;
  *fingerprint = space + 1;
  return strlen(*fingerprint) == FINGERPRINT_HEX_DIGITS;
}

int32_t qx_cli_trust_find(const char* path, const char* host,
                          char kept_or_empty[QX_CLI_FINGERPRINT_BYTES],
                          ft_err* error) {
  kept_or_empty[0] = '\0';
  FILE* file = fopen(path, "r");
  if(file == NULL) {
    if(errno == ENOENT) return 0;
    return ft_fail(error, "%s: %s", path, strerror(errno));
  }
  char line[KNOWN_LINE_BYTES];
  while(fgets(line, sizeof line, file) != NULL) {
    char* line_host = NULL;
    char* fingerprint = NULL;
    if(split_known_line(line, &line_host, &fingerprint) &&
       strcmp(line_host, host) == 0) {
      memcpy(kept_or_empty, fingerprint, QX_CLI_FINGERPRINT_BYTES);
    }
  }
  fclose(file);
  return 0;
}

static int32_t make_the_folders_above(const char* path, ft_err* error) {
  char folder[QX_CLI_TRUST_PATH_BYTES];
  snprintf(folder, sizeof folder, "%s", path);
  for(char* slash = strchr(folder + 1, '/'); slash != NULL;
      slash = strchr(slash + 1, '/')) {
    *slash = '\0';
    if(mkdir(folder, FOLDER_MODE) != 0 && errno != EEXIST) {
      return ft_fail(error, "%s: %s", folder, strerror(errno));
    }
    *slash = '/';
  }
  return 0;
}

static int32_t copy_other_hosts(const char* path, const char* host, FILE* out) {
  FILE* file = fopen(path, "r");
  if(file == NULL) return errno == ENOENT ? 0 : -1;
  char line[KNOWN_LINE_BYTES];
  char copy[KNOWN_LINE_BYTES];
  while(fgets(line, sizeof line, file) != NULL) {
    memcpy(copy, line, sizeof copy);
    char* line_host = NULL;
    char* fingerprint = NULL;
    if(split_known_line(copy, &line_host, &fingerprint) &&
       strcmp(line_host, host) == 0) {
      continue;
    }
    fputs(line, out);
  }
  fclose(file);
  return 0;
}

int32_t qx_cli_trust_keep(const char* path, const char* host,
                          const char* fingerprint, ft_err* error) {
  char temporary[QX_CLI_TRUST_PATH_BYTES + 8];
  snprintf(temporary, sizeof temporary, "%s.tmp", path);
  if(make_the_folders_above(path, error) != 0) return -1;
  FILE* out = fopen(temporary, "w");
  if(out == NULL) return ft_fail(error, "%s: %s", temporary, strerror(errno));
  bool is_written = copy_other_hosts(path, host, out) == 0 &&
                    fprintf(out, "%s %s\n", host, fingerprint) > 0;
  if(fclose(out) != 0 || is_written == false) {
    remove(temporary);
    return ft_fail(error, "%s: cannot write it", temporary);
  }
  if(rename(temporary, path) != 0) {
    remove(temporary);
    return ft_fail(error, "%s: %s", path, strerror(errno));
  }
  return 0;
}
