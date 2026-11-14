/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Files ft reads and writes around a scan: the Faul Pixs table and
 * the focus curve (focus.txt). */
#include <stdio.h>

#include "cli_internal.h"
#include "ft_focus_io.h"

/* Save the device's Faul Pixs table (e0 @ 0x400, 318 B; ASCII, per
 * channel a "100 0" line then "<ccd pixel>\t<+999 | -n>" lines; sancho
 * reads it during a scan) so the host can interpolate the defective CCD
 * pixels, as FlexColor does. */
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

/* Focus: thin lens on one rail (libft/core/ft_focus.h), fitted to the sharpest
 * point of eight CCD focus brackets at 3807..6230 px/inch (2026-10-12).
 * FlexColor's own crop/preview pairs sit 9000-10000 CCD steps short of
 * that peak on this scanner, and are visibly softer, so crop does not use
 * them. The curve: focus.txt in the current directory if present, else
 * this scanner's fit compiled into libft. */
ft_lens g_lens;

void cli_load_lens(void) {
  FILE* f = fopen("focus.txt", "r");
  ft_err e;
  g_lens = ft_lens_default;
  if(!f) return;
  if(ft_read_lens(&g_lens, f, &e)) {
    fprintf(stderr, "focus.txt: %s; using the built-in curve\n", e.message);
    g_lens = ft_lens_default;
  } else {
    printf("focus.txt: film=%.0f w=%.0f fl=%.0f p=%.4e\n", g_lens.film_steps,
           g_lens.gap_offset_steps, g_lens.focal_length_steps,
           g_lens.pixel_pitch_inches);
  }
  fclose(f);
}
