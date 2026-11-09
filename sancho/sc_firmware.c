/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "sc_firmware.h"

#include <errno.h>
#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "../ftio/ftio.h"
#include "../libft/ft_upload.h"
#include "sc_commands.h"
#include "sc_internal.h"

/* a chunk or the trailer may take longer than a basic command */
#define UPLOAD_TIMEOUT_MS 10000
/* the commit: give up after a minute of polling */
#define COMMIT_TIMEOUT_MS 60000
#define COMMIT_POLL_MS 200
/* 10 failed polls of COMMIT_POLL_MS = 2 s: probe for the microcode */
#define COMMIT_FAILS_BEFORE_PROBE 10
/* after the commit the microcode must answer within 30 s */
#define AWAIT_TIMEOUT_MS 30000
#define AWAIT_PROBE_MS 1000
/* no poll status is this big: "nothing seen yet" */
#define NO_STATUS 0x10000
/* the loader's D800 page: what FlexColor reads before the chunks */
#define LOADER_PAGE_LENGTH 0x42

/* --microcode PATH (NULL: beside ftpoc.exe, then the current directory) */
const char* g_microcode;

int32_t sc_find_microcode(char* path, size_t cap,
                          sc_message_function* message) {
  static char candidates[2][FT_UPLOAD_PATH_BYTES];
  char exe[PATH_BUF_MAX + 1];
  own_exe_path(exe);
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

  sc_say(message, SC_MESSAGE_ERROR, "ftpoc: no microcode file. Tried:\n");
  for(uint32_t i = 0; i < count; i++) {
    /* the last candidate is the current directory, unless --microcode
     * named the file */
    bool is_current_directory = i == count - 1 && g_microcode == NULL;
    sc_say(message, SC_MESSAGE_ERROR, "  %s%s\n", candidates[i],
           is_current_directory ? " (current directory)" : "");
  }
  if(count == 0) {
    sc_say(message, SC_MESSAGE_ERROR,
           "  (--microcode: empty or too long a path)\n");
  }
  sc_say(message, SC_MESSAGE_ERROR,
         "Put %s beside ftpoc.exe or give --microcode PATH.\n",
         FT_MICROCODE_FILE);
  return -1;
}

/* After the commit the microcode, not the loader, must answer INQUIRY;
 * it can come up on another \\.\ScannerN (seen: Scanner0 -> Scanner4),
 * so probe again (INQUIRY only) for up to 30 s. 0: g_scanner is the
 * microcode's handle, -1: it never answered. */
static int32_t await_microcode(sc_message_function* message,
                               sc_inquiry_report* report) {
  uint32_t start_ms = now_ms();
  memset(g_inq, 0, sizeof g_inq);
  int32_t response = -1;
  if(g_scanner != NO_SCANNER) response = sc_inquiry(g_inq);
  g_inq_n = response < 0 ? 0 : response;

  /* safe: inside this condition response is never negative */
  if(response >= 0 &&
     memcmp(g_inq + 8, "Imacon", 6) == 0 &&
     ft_is_loader(g_inq, (size_t)response) == false) {
    /* bytes 16 and 32: product name and version */
    sc_say(message, SC_MESSAGE_OUT, "microcode: %.16s %.4s\n", g_inq + 16,
           g_inq + 32);
    return 0;
  }
  sc_say(message, SC_MESSAGE_OUT,
         "the microcode does not answer on this handle yet; probing\n");
  for(;;) {
    if(g_scanner != NO_SCANNER) scanner_close(g_scanner);
    g_scanner = NO_SCANNER;
    scanner_info found = sc_find_and_open_scanner(SC_MICROCODE_ONLY, report);
    if(found.device_handle != NO_SCANNER) return 0;
    if(now_ms() - start_ms > AWAIT_TIMEOUT_MS) break;
    sleep_ms(AWAIT_PROBE_MS);
  }
  sc_say(message, SC_MESSAGE_ERROR,
         "ftpoc: the microcode did not answer within 30 s of the upload\n"
         "(only the loader, or nothing). Power the scanner off (>= 10 s) and\n"
         "on, then retry.\n");
  return -1;
}

/* Polls until the loader reports idle after the run trailer. 0 idle, -1
 * timed out. */
static int32_t wait_for_commit(uint32_t start_ms, sc_message_function* message,
                               sc_inquiry_report* report) {
  int32_t last = NO_STATUS;
  uint32_t fails = 0;
  for(;;) {
    int32_t status = sc_poll_once();
    if(status == 0x0000) return 0;
    if(status != last) {
      unsigned long elapsed_ms = (unsigned long)(now_ms() - start_ms);
      if(status < 0) {
        sc_say(message, SC_MESSAGE_OUT, "  %5lu ms: poll %s\n", elapsed_ms,
               scsi_error_text(status));
      } else {
        sc_say(message, SC_MESSAGE_OUT, "  %5lu ms: %04" PRIx32 " %s\n",
               elapsed_ms, (uint32_t)status, sc_poll_name((uint32_t)status));
      }
      last = status;
    }
    /* the microcode may answer on another \\.\ScannerN than the
     * loader did: after 2 s of failed polls, probe again */
    if(status < 0) {
      fails++;
    } else {
      fails = 0;
    }
    if(fails >= COMMIT_FAILS_BEFORE_PROBE) {
      fails = 0;
      if(g_scanner != NO_SCANNER) scanner_close(g_scanner);
      g_scanner = NO_SCANNER;
      scanner_info found = sc_find_and_open_scanner(SC_MICROCODE_ONLY, report);
      if(found.device_handle == NO_SCANNER) {
        sc_say(message, SC_MESSAGE_OUT, "  no microcode answering yet\n");
      }
      last = NO_STATUS;
    }
    if(now_ms() - start_ms > COMMIT_TIMEOUT_MS) {
      sc_say(message, SC_MESSAGE_OUT, "timed out; upload may have failed\n");
      return -1;
    }
    sleep_ms(COMMIT_POLL_MS);
  }
}

/* Sends the 16 chunks of file, then closes it. 0, or -1 (nothing more may
 * be sent: never the run trailer after a partial load). */
static int32_t send_chunks(FILE* file, uint8_t* packet, size_t packet_size,
                           sc_message_function* message) {
  static uint8_t code[FT_UPLOAD_CHUNK_BYTES];
  for(uint32_t i = 0; i < FT_UPLOAD_CHUNK_COUNT; i++) {
    if(fread(code, 1, sizeof code, file) != sizeof code) {
      fclose(file);
      return -1;
    }
    uint8_t command[10];
    ft_err error;
    int32_t length =
      ft_build_upload_chunk(i, code, command, packet, packet_size, &error);
    if(length < 0) {
      sc_say(message, SC_MESSAGE_ERROR, "%s\n", error.message);
      fclose(file);
      return -1;
    }
    /* safe: length is positive here */
    int32_t response = scsi_send_command(command, 10, SCSI_TO_DEVICE, packet,
                                         (uint32_t)length, UPLOAD_TIMEOUT_MS);
    /* chunk i goes to segment 3000 + i * 0x100 */
    sc_say(message, SC_MESSAGE_OUT,
           "chunk %2" PRIu32 " (to %02" PRIx32 "00:0000): %s\n", i, 0x30 + i,
           response < 0 ? scsi_error_text(response) : "ok");
    if(response < 0) {
      fclose(file);
      sc_say(message, SC_MESSAGE_OUT,
             "upload aborted; power-cycle and retry\n");
      return -1;
    }
  }
  fclose(file);
  return 0;
}

int32_t sc_upload_microcode(const char* file_name, sc_message_function* message,
                            sc_inquiry_report* report) {
  /* a chunk's packet: the 10-byte header + 4096 code bytes */
  static uint8_t packet[FT_UPLOAD_CHUNK_BYTES + 10];
  uint8_t inquiry_response[SC_INQUIRY_LENGTH];

  int32_t response = sc_inquiry(inquiry_response);
  if(response < 0) {
    sc_say(message, SC_MESSAGE_OUT, "INQUIRY: %s; not uploading\n",
           scsi_error_text(response));
    return -1;
  }
  /* safe: response is not negative here */
  if(ft_is_loader(inquiry_response, (size_t)response) == false) {
    sc_say(message, SC_MESSAGE_ERROR,
           "upload: device is not the loader (product \"%.16s\"); "
           "refusing. Power-cycle first.\n",
           inquiry_response + 16);
    return -1;
  }

  FILE* file = fopen(file_name, "rb");
  if(file == NULL) {
    /* what perror(file_name) printed */
    sc_say(message, SC_MESSAGE_ERROR, "%s: %s\n", file_name, strerror(errno));
    return -1;
  }
  fseek(file, 0, SEEK_END);
  long file_size = ftell(file);
  fseek(file, 0, SEEK_SET);
  if(file_size != (long)FT_UPLOAD_CHUNK_BYTES * FT_UPLOAD_CHUNK_COUNT) {
    sc_say(message, SC_MESSAGE_ERROR,
           "%s is %ld bytes, expected 65536 (MICROCOD.3XX)\n", file_name,
           file_size);
    fclose(file);
    return -1;
  }

  /* FlexColor reads the D800 page from the loader right before the
   * chunks (cold-boot traces); do the same */
  static const uint8_t page_command[10] = {
    0x3c, 0, 0xd8, 0, 0, 0, 0, 0, LOADER_PAGE_LENGTH, 0};
  response = scsi_send_command(page_command, 10, SCSI_FROM_DEVICE, packet,
                               LOADER_PAGE_LENGTH, SC_COMMAND_TIMEOUT_MS);
  sc_say(message, SC_MESSAGE_OUT, "loader page d800 (0x42): %s\n",
         response < 0 ? scsi_error_text(response) : "ok");

  if(send_chunks(file, packet, sizeof packet, message) != 0) return -1;

  uint8_t command[10];
  ft_err error;
  int32_t length =
    ft_build_upload_trailer(command, packet, sizeof packet, &error);
  if(length < 0) {
    sc_say(message, SC_MESSAGE_ERROR, "%s\n", error.message);
    return -1;
  }
  /* safe: length is positive here */
  response = scsi_send_command(command, 10, SCSI_TO_DEVICE, packet,
                               (uint32_t)length, UPLOAD_TIMEOUT_MS);
  sc_say(message, SC_MESSAGE_OUT, "trailer: %s\n",
         response < 0 ? scsi_error_text(response) : "ok");
  sc_say(message, SC_MESSAGE_OUT,
         "waiting for firmware commit (poll until idle)\n");

  uint32_t start_ms = now_ms();
  if(wait_for_commit(start_ms, message, report) != 0) return -1;
  sc_say(message, SC_MESSAGE_OUT, "device idle after %lu ms\n",
         (unsigned long)(now_ms() - start_ms));
  if(await_microcode(message, report) != 0) return -1;
  sc_say(message, SC_MESSAGE_OUT,
         "upload complete. Don't upload again until a power cycle\n");
  return 0;
}
