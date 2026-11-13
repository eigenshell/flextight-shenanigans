/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The microcode upload from ft's side: find MICROCOD.3XX, read it into
 * memory and hand it to Sancho (sc_upload_microcode), which sends it.
 * Also the automatic upload after a power-up. */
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

/* the whole MICROCOD.3XX: 16 chunks of 4096 bytes */
#define MICROCODE_BYTES (FT_UPLOAD_CHUNK_BYTES * FT_UPLOAD_CHUNK_COUNT)

const char* g_microcode;

/* Prints a problem on stderr as Sancho's messages were printed (one
 * buffer of the same size, so a very long path is cut off the same). */
static void print_error(const char* format, ...) {
  char text[IO_PATH_MAX + 512];
  va_list arguments;
  va_start(arguments, format);
  vsnprintf(text, sizeof text, format, arguments);
  va_end(arguments);
  cli_print_message(SC_MESSAGE_ERROR, text);
}

/* The MICROCOD.3XX to upload into path (cap bytes): libft
 * ft_find_microcode_paths gives the candidates (g_microcode, else beside
 * the program, then the current directory), the first that opens wins.
 * 0, or 1 with the paths tried on stderr. Nothing else is ever tried. */
static int find_microcode(char* path, size_t cap) {
  static char candidates[2][FT_UPLOAD_PATH_BYTES];
  char exe[IO_PATH_MAX + 1];
  io_own_exe_path(exe);
  uint32_t count = ft_find_microcode_paths(g_microcode, exe, candidates);

  for(uint32_t i = 0; i < count; i++) {
    FILE* file = fopen(candidates[i], "rb");
    if(file != NULL && strlen(candidates[i]) < cap) {
      fclose(file);
      strcpy(path, candidates[i]);
      return 0;
    }
    if(file != NULL) fclose(file);
  }

  print_error("ft: no microcode file. Tried:\n");
  for(uint32_t i = 0; i < count; i++) {
    /* the last candidate is the current directory, unless --microcode
     * named the file */
    bool is_current_directory = i == count - 1 && g_microcode == NULL;
    print_error("  %s%s\n", candidates[i],
                is_current_directory ? " (current directory)" : "");
  }
  if(count == 0) print_error("  (--microcode: empty or too long a path)\n");
  print_error("Put %s beside ft.exe or give --microcode PATH.\n",
              FT_MICROCODE_FILE);
  return 1;
}

/* What reading the microcode file came to. */
typedef enum {
  /* image holds the whole file */
  READ_DONE,
  /* fopen failed: open_errno says why */
  READ_NOT_OPENED,
  /* the file is not MICROCODE_BYTES long (file_size) */
  READ_WRONG_SIZE
} read_outcome;

typedef struct microcode_file {
  /* what happened */
  read_outcome outcome;
  /* errno right after the failed fopen (READ_NOT_OPENED) */
  int open_errno;
  /* ftell's answer: the file's size, or -1 */
  long file_size;
  /* bytes of image read (MICROCODE_BYTES when READ_DONE) */
  size_t length;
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
    result.open_errno = errno;
    return result;
  }
  fseek(file, 0, SEEK_END);
  result.file_size = ftell(file);
  fseek(file, 0, SEEK_SET);
  if(result.file_size == (long)MICROCODE_BYTES) {
    result.length = fread(image, 1, MICROCODE_BYTES, file);
    result.outcome = READ_DONE;
  }
  fclose(file);
  return result;
}

/* Tells why file_name could not be uploaded (READ_DONE: nothing). */
static void report_file_problem(const char* file_name,
                                const microcode_file* file) {
  switch(file->outcome) {
    case READ_DONE:
      break;
    case READ_NOT_OPENED:
      /* what perror(file_name) printed */
      print_error("%s: %s\n", file_name, strerror(file->open_errno));
      break;
    case READ_WRONG_SIZE:
      print_error("%s is %ld bytes, expected 65536 (MICROCOD.3XX)\n", file_name,
                  file->file_size);
      break;
  }
}

/* MICROCOD.3XX upload (sc_upload_microcode): 1 when it failed */
static int upload_microcode(const char* file_name) {
  static uint8_t image[MICROCODE_BYTES];
  microcode_file file = read_microcode(file_name, image);
  const uint8_t* image_or_null = file.outcome == READ_DONE ? image : NULL;

  sc_upload_result result = sc_upload_microcode(
    image_or_null, file.length, cli_print_message, cli_print_inquiry_answer);
  switch(result) {
    case SC_UPLOAD_DONE:
      return 0;
    case SC_UPLOAD_FAILED:
      return 1;
    case SC_UPLOAD_BAD_IMAGE:
      report_file_problem(file_name, &file);
      return 1;
    case SC_UPLOAD_NO_ANSWER:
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
    if(find_microcode(path, sizeof path)) return 1;
    file = path;
  }
  return upload_microcode(file);
}

/* main, before every command but upload and inquiry: the scanner answers
 * as its loader after a power-up; upload the microcode (as FlexColor
 * does at its start) and carry on on the microcode's handle. */
int cli_auto_upload(void) {
  char path[FT_UPLOAD_PATH_BYTES];
  uint8_t inquiry_response[SC_INQUIRY_LENGTH];
  sc_get_kept_inquiry(inquiry_response);
  /* the probe's lines first in a pipe */
  fflush(stdout);
  fprintf(stderr,
          "ft: the scanner is in its loader (\"%.16s\", "
          "after a power-up): uploading its microcode first\n",
          inquiry_response + 16);
  if(find_microcode(path, sizeof path)) return 1;
  fprintf(stderr, "ft: microcode %s\n", path);
  cli_pg_begin(FT_PROGRESS_UPLOAD, 1);
  if(upload_microcode(path)) {
    fprintf(stderr,
            "ft: the microcode upload failed (above); the "
            "command did not run\n");
    return 1;
  }
  fprintf(stderr, "ft: microcode running; carrying on\n");
  /* after a power-up: lamp cold */
  g_first_hold = FIRST_HOLD_COLD;
  return 0;
}
