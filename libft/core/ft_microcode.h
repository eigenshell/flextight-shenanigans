/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The microcode check (setup spec Part C): is the file a user picked a
 * MICROCOD.3XX this project has tested? It must be exactly
 * FT_MICROCODE_BYTES long and its sha256 must be on a known list. Any
 * other file is refused: a wrong image drives the drum, so there is no
 * "upload anyway".
 *
 * The page checks the file before it sends it (wasm), and Sancho checks
 * it again before it stores it. The list holds hashes only (a hash is
 * not vendor data); the file itself never ships with this project. */
#ifndef FT_MICROCODE_H
#define FT_MICROCODE_H

#include <stddef.h>
#include <stdint.h>

#include "ft_sha256.h"
#include "ft_upload.h"

/* the whole MICROCOD.3XX: the 16 chunks of 4096 bytes the loader gets */
#define FT_MICROCODE_BYTES (FT_UPLOAD_CHUNK_BYTES * FT_UPLOAD_CHUNK_COUNT)

/* One MICROCOD.3XX this project has tested. */
typedef struct ft_microcode_entry {
  /* the whole file's sha256, 64 lower-case hex digits */
  const char* sha256;
  /* which microcode it is, for people: the revision it answers INQUIRY
   * with and the FlexColor releases that ship it */
  const char* version;
  /* the scanner models it was tested on */
  const char* models;
} ft_microcode_entry;

/* How ft_check_microcode judged a file. */
typedef enum ft_microcode_result {
  /* the right size and on the list: entry says which it is */
  FT_MICROCODE_OK,
  /* not FT_MICROCODE_BYTES long: no microcode at all */
  FT_MICROCODE_WRONG_SIZE,
  /* the right size, but its sha256 is on no list: untested */
  FT_MICROCODE_UNKNOWN
} ft_microcode_result;

/* What ft_check_microcode found. */
typedef struct ft_microcode_match {
  /* the judgement */
  ft_microcode_result result;
  /* the file's sha256 as lower-case hex, whatever the result (a refusal
   * names it, so the user can report it) */
  char sha256[FT_SHA256_HEX_BYTES];
  /* FT_MICROCODE_OK: the entry it matched (in the list given); else NULL */
  const ft_microcode_entry* entry;
} ft_microcode_match;

/* libft's known list: every MICROCOD.3XX tested on a scanner */
extern const ft_microcode_entry ft_microcode_known[];
/* how many entries ft_microcode_known holds */
extern const uint32_t ft_microcode_known_count;

/* Check a file against a known list.
 *
 * image        the file's bytes (NULL only with length 0)
 * length       how many bytes the file has
 * known        the list: ft_microcode_known, or a test's own list
 * known_count  how many entries known holds
 *
 * Returns the result, the file's sha256 and, when it is OK, its entry. */
ft_microcode_match ft_check_microcode(const uint8_t* image, size_t length,
                                      const ft_microcode_entry* known,
                                      uint32_t known_count);

#endif
