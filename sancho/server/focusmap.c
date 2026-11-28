/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "focusmap.h"

#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "ft_focusmap.h"
#include "sc_focusmap.h"
#include "task.h"

/* focusmap_init's path, and its .bad beside it */
static const char* g_path;
#define BAD_PATH_MAX 512
/* a corrupt map that could not be moved aside: never stored over */
static bool g_is_store_blocked;

/* sc_focusmap_store: the whole text, synced (formatted on the heap
 * for the write: Sancho keeps no copy) */
static int32_t store(void* context, const ft_focusmap* map) {
  (void)context;
  if(g_is_store_blocked) {
    fprintf(stderr, "ftwebd: %s is corrupt and still there: not written\n",
            g_path);
    return -1;
  }
  char* text = malloc(FT_FOCUSMAP_TEXT_MAX);
  if(text == NULL) {
    fprintf(stderr, "ftwebd: cannot write %s (out of memory)\n", g_path);
    return -1;
  }
  size_t length = ft_format_focusmap(map, text, FT_FOCUSMAP_TEXT_MAX);
  int written =
    length < FT_FOCUSMAP_TEXT_MAX ? task_sync_file(g_path, text, length) : -1;
  free(text);
  if(written != 0) {
    fprintf(stderr, "ftwebd: cannot write %s\n", g_path);
    return -1;
  }
  return 0;
}

static int32_t refuse(const char* why) {
  fprintf(stderr, "ftwebd: cannot read %s (%s); not started\n", g_path, why);
  return -1;
}

int32_t focusmap_init(sc_focusmap* focusmap, const char* path) {
  char reason[SC_FOCUSMAP_REASON_MAX], bad[BAD_PATH_MAX];
  struct stat status;
  g_path = path;
  sc_focusmap_init(focusmap, store, NULL);
  if(stat(path, &status) != 0 && errno == ENOENT) {
    sc_focusmap_load(focusmap, NULL, 0, reason);
    printf("%s: none; an empty focus map\n", path);
    return 0;
  }
  FILE* file = fopen(path, "rb");
  if(file == NULL) return refuse(strerror(errno));
  /* one byte past the largest map: a longer file is seen */
  char* text = malloc(FT_FOCUSMAP_TEXT_MAX + 1);
  if(text == NULL) {
    fclose(file);
    return refuse("out of memory");
  }
  size_t length = fread(text, 1, FT_FOCUSMAP_TEXT_MAX + 1, file);
  int is_error = ferror(file);
  fclose(file);
  if(is_error) {
    free(text);
    return refuse("a read error");
  }
  sc_focusmap_origin origin = sc_focusmap_load(focusmap, text, length, reason);
  free(text);
  if(origin == SC_FOCUSMAP_CORRUPT) {
    snprintf(bad, sizeof bad, "%s.bad", path);
    /* Windows' rename does not replace: the older .bad goes first */
    remove(bad);
    if(rename(path, bad) != 0) {
      g_is_store_blocked = true;
      fprintf(stderr,
              "ftwebd: cannot rename %s to %s; the corrupt map stays, never "
              "written over: move it away and restart\n",
              path, bad);
      fprintf(stderr, "%s: %s; an empty focus map\n", path, reason);
      return 0;
    }
    fprintf(stderr, "%s: %s; kept as %s, an empty focus map\n", path, reason,
            bad);
    return 0;
  }
  printf("%s: %u records\n", path,
         (unsigned)sc_focusmap_get_status(focusmap).records);
  return 0;
}
