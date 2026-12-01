/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <dirent.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fuzz_require.h"

#define SEED_FILE_BYTES_MAX (256 * 1024)
#define SEED_PATH_MAX 1024
#define SEED_SUFFIX ".hex"

static int hex_digit_value_or_minus_one(int c) {
  if(c >= '0' && c <= '9') return c - '0';
  if(c >= 'a' && c <= 'f') return c - 'a' + 10;
  if(c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

static bool is_hex_layout_space(int c) {
  return c == ' ' || c == '\n' || c == '\r' || c == '\t';
}

static bool has_seed_suffix(const char* name) {
  size_t length = strlen(name);
  size_t suffix_length = strlen(SEED_SUFFIX);
  return length > suffix_length &&
         strcmp(name + length - suffix_length, SEED_SUFFIX) == 0;
}

static int32_t read_hex_seed(const char* path, uint8_t* out, size_t* length) {
  FILE* file = fopen(path, "rb");
  if(file == NULL) return -1;
  size_t count = 0;
  int high_nibble = -1;
  int c;
  while((c = fgetc(file)) != EOF) {
    if(is_hex_layout_space(c)) continue;
    int value = hex_digit_value_or_minus_one(c);
    if(value < 0 || count == SEED_FILE_BYTES_MAX) {
      fclose(file);
      return -1;
    }
    if(high_nibble < 0) {
      high_nibble = value;
    } else {
      out[count++] = (uint8_t)(high_nibble << 4 | value);
      high_nibble = -1;
    }
  }
  fclose(file);
  if(high_nibble >= 0) return -1;
  *length = count;
  return 0;
}

static void replay_exactly_sized_so_asan_sees_overreads(const uint8_t* bytes,
                                                        size_t length) {
  uint8_t* input = malloc(length > 0 ? length : 1);
  if(input == NULL) abort();
  memcpy(input, bytes, length);
  LLVMFuzzerTestOneInput(input, length);
  free(input);
}

static int32_t replay_directory(const char* directory, uint32_t* replayed) {
  DIR* listing = opendir(directory);
  if(listing == NULL) {
    fprintf(stderr, "fuzz replay: cannot open %s\n", directory);
    return -1;
  }
  static uint8_t seed[SEED_FILE_BYTES_MAX];
  uint32_t count_here = 0;
  struct dirent* entry;
  while((entry = readdir(listing)) != NULL) {
    if(has_seed_suffix(entry->d_name) == false) continue;
    char path[SEED_PATH_MAX];
    snprintf(path, sizeof path, "%s/%s", directory, entry->d_name);
    size_t length = 0;
    if(read_hex_seed(path, seed, &length) != 0) {
      fprintf(stderr, "fuzz replay: %s is not hex text\n", path);
      closedir(listing);
      return -1;
    }
    replay_exactly_sized_so_asan_sees_overreads(seed, length);
    count_here++;
  }
  closedir(listing);
  if(count_here == 0) {
    fprintf(stderr, "fuzz replay: no %s seeds in %s\n", SEED_SUFFIX, directory);
    return -1;
  }
  *replayed += count_here;
  return 0;
}

int main(int argc, char** argv) {
  uint32_t replayed = 0;
  for(int i = 1; i < argc; i++) {
    if(replay_directory(argv[i], &replayed) != 0) return 1;
  }
  printf("%s: %u seeds replayed\n", argv[0], replayed);
  return 0;
}
