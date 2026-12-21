/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "holders_dir.h"

#include <dirent.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define PATH_BYTES_MAX 1024

static bool read_whole_file(const char* path, uint8_t** bytes, size_t* length) {
  struct stat info;
  if(stat(path, &info) != 0 || !S_ISREG(info.st_mode)) return false;
  FILE* file = fopen(path, "rb");
  if(file == NULL) return false;
  size_t size = (size_t)info.st_size;
  uint8_t* content = malloc(size + 1);
  bool is_read = content != NULL && fread(content, 1, size, file) == size;
  fclose(file);
  if(!is_read) {
    free(content);
    return false;
  }
  *bytes = content;
  *length = size;
  return true;
}

static void free_files(holders_dir_files* read) {
  for(uint32_t index = 0; index < read->count; index++) {
    free((void*)read->files[index].name);
    free((void*)read->files[index].bytes);
  }
  free(read);
}

static int add_file(const char* folder, const char* name,
                    holders_dir_files* read,
                    char error[HOLDERS_DIR_ERROR_BYTES]) {
  char path[PATH_BYTES_MAX];
  if(snprintf(path, sizeof path, "%s/%s", folder, name) >= (int)sizeof path) {
    snprintf(error, HOLDERS_DIR_ERROR_BYTES, "%s: the path is too long", name);
    return -1;
  }
  uint8_t* bytes;
  size_t length;
  if(!read_whole_file(path, &bytes, &length)) {
    snprintf(error, HOLDERS_DIR_ERROR_BYTES, "cannot read the file %s", path);
    return -1;
  }
  if(read->count >= FT_HOLDER_COUNT_MAX) {
    free(bytes);
    snprintf(error, HOLDERS_DIR_ERROR_BYTES,
             "more than %d holder files (at %s)", FT_HOLDER_COUNT_MAX, name);
    return -1;
  }
  size_t name_bytes = strlen(name) + 1;
  char* kept_name = malloc(name_bytes);
  if(kept_name == NULL) {
    free(bytes);
    snprintf(error, HOLDERS_DIR_ERROR_BYTES, "no memory for %s", name);
    return -1;
  }
  memcpy(kept_name, name, name_bytes);
  read->files[read->count].name = kept_name;
  read->files[read->count].bytes = bytes;
  read->files[read->count].length = length;
  read->count++;
  return 0;
}

holders_dir_files* holders_dir_read(const char* folder,
                                    char error[HOLDERS_DIR_ERROR_BYTES]) {
  DIR* directory = opendir(folder);
  if(directory == NULL) {
    snprintf(error, HOLDERS_DIR_ERROR_BYTES, "cannot open the folder %s",
             folder);
    return NULL;
  }
  holders_dir_files* read = calloc(1, sizeof *read);
  int result = 0;
  if(read == NULL) {
    snprintf(error, HOLDERS_DIR_ERROR_BYTES, "no memory");
    result = -1;
  }
  struct dirent* entry;
  while(result == 0 && (entry = readdir(directory)) != NULL) {
    if(ft_is_holder_file_name(entry->d_name))
      result = add_file(folder, entry->d_name, read, error);
  }
  closedir(directory);
  if(result != 0) {
    if(read != NULL) free_files(read);
    return NULL;
  }
  return read;
}
