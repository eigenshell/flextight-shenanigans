/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <errno.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "cli_internal.h"
#include "ft_upload.h"
#include "io_host.h"
#include "sancho.h"
#include "sc_commands.h"
#include "sc_firmware.h"

#define MICROCODE_BYTES (FT_UPLOAD_CHUNK_BYTES * FT_UPLOAD_CHUNK_COUNT)

const char* g_microcode_path_or_null;

static void print_error(const char* format, ...) {
  char text[IO_PATH_MAX + 512];
  va_list arguments;
  va_start(arguments, format);
  vsnprintf(text, sizeof text, format, arguments);
  va_end(arguments);
  cli_print_message(SC_MESSAGE_ERROR, text);
}

static int find_microcode_file(char* path, size_t path_capacity_bytes) {
  static char candidates[2][FT_UPLOAD_PATH_BYTES];
  char exe[IO_PATH_MAX + 1];
  io_own_exe_path(exe);
  uint32_t count =
    ft_find_microcode_paths(g_microcode_path_or_null, exe, candidates);

  for(uint32_t i = 0; i < count; i++) {
    FILE* file = fopen(candidates[i], "rb");
    if(file != NULL && strlen(candidates[i]) < path_capacity_bytes) {
      fclose(file);
      strcpy(path, candidates[i]);
      return 0;
    }
    if(file != NULL) fclose(file);
  }

  print_error("ft: no microcode file. Tried:\n");
  for(uint32_t i = 0; i < count; i++) {
    bool is_current_directory =
      i == count - 1 && g_microcode_path_or_null == NULL;
    print_error("  %s%s\n", candidates[i],
                is_current_directory ? " (current directory)" : "");
  }
  if(count == 0) print_error("  (--microcode: empty or too long a path)\n");
  print_error("Put %s beside ft.exe or give --microcode PATH.\n",
              FT_MICROCODE_FILE);
  return 1;
}

typedef enum { READ_DONE, READ_NOT_OPENED, READ_WRONG_SIZE } read_outcome;

typedef struct microcode_file {
  read_outcome outcome;
  int fopen_errno;
  long file_size_bytes_or_minus_one;
  size_t bytes_read;
} microcode_file;

/* Reads file_name into image. Says nothing: Sancho first checks that
 * the scanner is the loader, and only then may a file problem be told
 * (see report_file_problem). */
static microcode_file read_microcode(const char* file_name,
                                     uint8_t image[MICROCODE_BYTES]) {
  microcode_file result = {READ_WRONG_SIZE, 0, 0, 0};
  FILE* file = fopen(file_name, "rb");
  if(file == NULL) {
    /* the INQUIRY sent before the message may change errno: keep it */
    result.outcome = READ_NOT_OPENED;
    result.fopen_errno = errno;
    return result;
  }
  fseek(file, 0, SEEK_END);
  result.file_size_bytes_or_minus_one = ftell(file);
  fseek(file, 0, SEEK_SET);
  if(result.file_size_bytes_or_minus_one == (long)MICROCODE_BYTES) {
    result.bytes_read = fread(image, 1, MICROCODE_BYTES, file);
    result.outcome = READ_DONE;
  }
  fclose(file);
  return result;
}

static void report_file_problem(const char* file_name,
                                const microcode_file* file) {
  switch(file->outcome) {
    case READ_DONE:
      break;
    case READ_NOT_OPENED:
      print_error("%s: %s\n", file_name, strerror(file->fopen_errno));
      break;
    case READ_WRONG_SIZE:
      print_error("%s is %ld bytes, expected 65536 (MICROCOD.3XX)\n", file_name,
                  file->file_size_bytes_or_minus_one);
      break;
  }
}

static int upload_microcode(const char* file_name) {
  static uint8_t image[MICROCODE_BYTES];
  microcode_file file = read_microcode(file_name, image);
  const uint8_t* image_or_null = file.outcome == READ_DONE ? image : NULL;

  sc_upload_result result =
    sc_upload_microcode(image_or_null, file.bytes_read, cli_print_message,
                        cli_print_inquiry_answer);
  switch(result) {
    case SC_UPLOAD_DONE:
      return 0;
    case SC_UPLOAD_FAILED:
      return 1;
    case SC_UPLOAD_BAD_IMAGE_NOTHING_SENT:
      report_file_problem(file_name, &file);
      return 1;
    case SC_UPLOAD_NO_MICROCODE_ANSWER:
      print_error(
        "ft: the microcode did not answer within 30 s of the upload\n"
        "(only the loader, or nothing). Power the scanner off (>= 10 s) and\n"
        "on, then retry.\n");
      return 1;
  }
  return 1;
}

int cli_cmd_upload(const char* file) {
  char path[FT_UPLOAD_PATH_BYTES];
  if(!file) {
    if(find_microcode_file(path, sizeof path)) return 1;
    file = path;
  }
  return upload_microcode(file);
}

static void print_the_probe_s_stdout_lines_before_stderr(void) {
  fflush(stdout);
}

int cli_auto_upload(void) {
  char path[FT_UPLOAD_PATH_BYTES];
  uint8_t inquiry_response[SC_INQUIRY_LENGTH];
  sc_copy_kept_inquiry(inquiry_response);
  print_the_probe_s_stdout_lines_before_stderr();
  fprintf(stderr,
          "ft: the scanner is in its loader (\"%.16s\", "
          "after a power-up): uploading its microcode first\n",
          inquiry_response + 16);
  if(find_microcode_file(path, sizeof path)) return 1;
  fprintf(stderr, "ft: microcode %s\n", path);
  if(upload_microcode(path)) {
    fprintf(stderr,
            "ft: the microcode upload failed (above); the "
            "command did not run\n");
    return 1;
  }
  fprintf(stderr, "ft: microcode running; carrying on\n");
  g_first_scan_minimum_hold_ms = FIRST_SCAN_HOLD_AFTER_POWER_UP_MS;
  return 0;
}
