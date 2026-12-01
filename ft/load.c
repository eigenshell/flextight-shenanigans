/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdio.h>

#include "cli_internal.h"
#include "ft_focus_io.h"

void cli_save_faul(const char* path, const uint8_t* table, uint32_t length) {
  FILE* f;
  f = fopen(path, "wb");
  if(!f) {
    perror(path);
    return;
  }
  fwrite(table, 1, (size_t)length, f);
  fclose(f);
}

ft_lens g_lens;

void cli_load_lens_from_focus_txt_or_built_in(void) {
  FILE* f = fopen("focus.txt", "r");
  ft_err e;
  g_lens = ft_lens_default;
  if(!f) return;
  if(ft_read_lens(&g_lens, f, &e)) {
    fprintf(stderr, "focus.txt: %s; using the built-in curve\n", e.message);
    g_lens = ft_lens_default;
  } else {
    printf("focus.txt: film=%.0f w=%.0f fl=%.0f p=%.4e\n", g_lens.film_steps,
           g_lens.image_distance_offset_steps, g_lens.focal_length_steps,
           g_lens.pixel_pitch_inches);
  }
  fclose(f);
}
