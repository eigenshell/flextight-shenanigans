/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _POSIX_C_SOURCE 200809L

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static uint32_t g_failures;

static void check(bool is_true, const char* what) {
  if(is_true == false) g_failures++;
  printf("%s %s\n", is_true ? "ok" : "not ok", what);
}

static bool write_text(const char* path, const char* mode, const char* text) {
  FILE* file = fopen(path, mode);
  if(file == NULL) return false;
  bool is_written = fputs(text, file) >= 0;
  return fclose(file) == 0 && is_written;
}

static bool read_text(const char* path, char* text, size_t size) {
  FILE* file = fopen(path, "rb");
  if(file == NULL) return false;
  size_t length = fread(text, 1, size - 1, file);
  text[length] = '\0';
  fclose(file);
  return true;
}

static int64_t size_of(const char* path) {
  struct stat status;
  if(stat(path, &status) != 0) return -1;
  return (int64_t)status.st_size;
}

static void check_arguments_and_environment(int argc, char** argv) {
  check(argc == 2 && strcmp(argv[1], "first") == 0, "arguments arrive");
  const char* devices = getenv("FTIO_FAKE_DEVS");
  check(devices != NULL && strcmp(devices, "micro-scan") == 0,
        "the environment arrives");
  check(getenv("NOT_SET") == NULL, "an unset variable is missing");
}

static void check_files_and_folders(void) {
  char text[64];
  check(mkdir("state", 0777) == 0, "mkdir of a relative path");
  check(mkdir("/state", 0777) != 0 && errno == EEXIST,
        "mkdir of an existing folder says EEXIST");
  check(write_text("state/a.txt", "w", "hello"), "fopen for writing");
  check(size_of("/state/a.txt") == 5, "stat of an absolute path");
  check(
    read_text("/state/a.txt", text, sizeof text) && strcmp(text, "hello") == 0,
    "read back what was written");
  check(rename("state/a.txt", "state/b.txt") == 0, "rename");
  check(size_of("state/a.txt") == -1 && errno == ENOENT,
        "the old name is gone");
  check(write_text("state/b.txt", "ab", " world"), "fopen for appending");
  check(read_text("state/b.txt", text, sizeof text) &&
          strcmp(text, "hello world") == 0,
        "append adds at the end");
  check(write_text("state/c.txt", "w", "replaced"), "a second file");
  check(rename("state/c.txt", "state/b.txt") == 0, "rename over a file");
  check(read_text("state/b.txt", text, sizeof text) &&
          strcmp(text, "replaced") == 0,
        "rename replaced the file");
  check(rmdir("state") != 0 && errno == ENOTEMPTY,
        "a folder with files is not removed");
  check(remove("state/b.txt") == 0, "remove of a file");
  check(remove("state") == 0, "remove of an empty folder");
  check(size_of("state") == -1, "the folder is gone");
  check(fopen("missing/file.txt", "w") == NULL && errno == ENOENT,
        "fopen in a missing folder fails");
}

static void check_seek_and_unlinked_file(void) {
  FILE* file = fopen("seek.bin", "w+b");
  check(file != NULL && fwrite("0123456789", 1, 10, file) == 10, "fopen w+b");
  check(fseek(file, 4, SEEK_SET) == 0 && ftell(file) == 4, "fseek, ftell");
  check(fgetc(file) == '4', "read after a seek");
  check(fseek(file, -1, SEEK_END) == 0 && fgetc(file) == '9',
        "seek from the end");
  fclose(file);

  int descriptor = open("flash.bin", O_RDWR | O_CREAT, 0600);
  check(descriptor >= 0, "open O_RDWR | O_CREAT");
  check(unlink("flash.bin") == 0, "unlink while open");
  check(pwrite(descriptor, "abc", 3, 100) == 3, "pwrite past the end");
  struct stat status;
  check(fstat(descriptor, &status) == 0 && status.st_size == 103,
        "fstat of an unlinked file");
  char bytes[3] = {0};
  check(pread(descriptor, bytes, 3, 100) == 3 && memcmp(bytes, "abc", 3) == 0,
        "pread of an unlinked file");
  check(ftruncate(descriptor, 10) == 0 &&
          fstat(descriptor, &status) == 0 &&
          status.st_size == 10,
        "ftruncate");
  check(fsync(descriptor) == 0 && close(descriptor) == 0, "fsync, close");
  check(remove("seek.bin") == 0, "clean up");
}

static void check_folder_listing(void) {
  DIR* folder = opendir("/");
  bool has_image = false;
  bool has_dev = false;
  struct dirent* entry;
  while(folder != NULL && (entry = readdir(folder)) != NULL) {
    if(strcmp(entry->d_name, "image") == 0) has_image = true;
    if(strcmp(entry->d_name, "dev") == 0) has_dev = true;
  }
  if(folder != NULL) closedir(folder);
  check(has_image && has_dev, "readdir lists the root");
}

static void check_host_files_random_and_clock(void) {
  char text[64];
  check(read_text("/image/fake.txt", text, sizeof text) &&
          strcmp(text, "from the host") == 0,
        "a file the host put there");
  check(mkdir("out", 0777) == 0 && write_text("out/result.txt", "w", "done"),
        "a file the host reads afterwards");
  uint8_t random_bytes[32] = {0};
  FILE* random_file = fopen("/dev/urandom", "rb");
  check(random_file != NULL && fread(random_bytes, 1, sizeof random_bytes,
                                     random_file) == sizeof random_bytes,
        "/dev/urandom reads");
  if(random_file != NULL) fclose(random_file);
  bool is_any_set = false;
  for(uint32_t i = 0; i < sizeof random_bytes; i++) {
    if(random_bytes[i] != 0) is_any_set = true;
  }
  check(is_any_set, "/dev/urandom is random");
  struct timespec first, second;
  clock_gettime(CLOCK_MONOTONIC, &first);
  for(volatile uint32_t spin = 0; spin < 1000000; spin++) {
  }
  clock_gettime(CLOCK_MONOTONIC, &second);
  check(second.tv_sec > first.tv_sec ||
          (second.tv_sec == first.tv_sec && second.tv_nsec >= first.tv_nsec),
        "the monotonic clock does not go back");
  check(time(NULL) > 1700000000, "the wall clock is today");
  fprintf(stderr, "a line on stderr\n");
}

int main(int argc, char** argv) {
  if(argc == 2 && strcmp(argv[1], "exit") == 0) exit(7);
  check_arguments_and_environment(argc, argv);
  check_files_and_folders();
  check_seek_and_unlinked_file();
  check_folder_listing();
  check_host_files_random_and_clock();
  printf("done: %u failed\n", (unsigned)g_failures);
  return g_failures == 0 ? 0 : 3;
}
