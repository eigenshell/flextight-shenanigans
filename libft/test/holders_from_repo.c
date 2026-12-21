/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _POSIX_C_SOURCE 200809L
#include "test/holders_from_repo.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ft_holder.h"

#define HOLDER_FILE_BYTES_MAX 4096
#define DIRECTORY_CANDIDATES_COUNT 2

static const char* const DIRECTORY_CANDIDATES[DIRECTORY_CANDIDATES_COUNT] = {
  "../holders", "../../holders"};

static char names[FT_HOLDER_COUNT_MAX][256];
static uint8_t contents[FT_HOLDER_COUNT_MAX][HOLDER_FILE_BYTES_MAX];
static ft_holder_file files[FT_HOLDER_COUNT_MAX];

static DIR* open_holders_directory(const char** directory) {
  for(int index = 0; index < DIRECTORY_CANDIDATES_COUNT; index++) {
    DIR* opened = opendir(DIRECTORY_CANDIDATES[index]);
    if(opened != NULL) {
      *directory = DIRECTORY_CANDIDATES[index];
      return opened;
    }
  }
  fprintf(stderr, "holders_from_repo: no holders directory\n");
  exit(1);
}

static size_t read_whole_file(const char* path, uint8_t* bytes) {
  FILE* file = fopen(path, "rb");
  if(file == NULL) {
    fprintf(stderr, "holders_from_repo: cannot read %s\n", path);
    exit(1);
  }
  size_t length = fread(bytes, 1, HOLDER_FILE_BYTES_MAX, file);
  fclose(file);
  return length;
}

void load_repo_holders(void) {
  const char* directory;
  DIR* opened = open_holders_directory(&directory);
  uint32_t count = 0;
  struct dirent* entry;
  while((entry = readdir(opened)) != NULL) {
    if(!ft_is_holder_file_name(entry->d_name)) continue;
    if(count >= FT_HOLDER_COUNT_MAX) {
      fprintf(stderr, "holders_from_repo: too many holders\n");
      exit(1);
    }
    char path[512];
    snprintf(path, sizeof path, "%s/%s", directory, entry->d_name);
    snprintf(names[count], sizeof names[count], "%s", entry->d_name);
    files[count].name = names[count];
    files[count].bytes = contents[count];
    files[count].length = read_whole_file(path, contents[count]);
    count++;
  }
  closedir(opened);
  if(ft_load_holders(files, count) != 0) {
    fprintf(stderr, "holders_from_repo: holders did not load\n");
    exit(1);
  }
}
