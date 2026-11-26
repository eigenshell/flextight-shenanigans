/* SPDX-License-Identifier: GPL-2.0-or-later */
/* ft_share_cut: a window scan's share keys read and written, and a
 * frame's box located in the window. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ft_geom.h"
#include "ft_share_cut.h"
#include "test/ftest.h"

int main(void) {
  ft_share_metadata m;
  ft_err e;
  int i;

  /* meta: parse, required keys, write from a job */
  {
    static const char txt[] =
      "preset=crop\nppi=1500\npx=1890\nx=12\nlines=2400\ny=5787\n"
      "bin=1\nkept=2400\nfilm=slide\nholder=24x217\nshare=2000\n"
      "hf_half_res=1\nfilm_base=0.4120 0.6810 0.9929\n"
      "share_frame=3 half 41.000 18.000 4.100 24.000\n"
      "share_frame=4 half 60.000 18.000 4.100 24.000\n";
    static ft_job j;
    char buf[2048], *p;
    size_t n;
    CHECK(ft_parse_share_metadata(txt, sizeof txt - 1, &m, &e) == 0);
    CHECK(m.ppi == 1500 &&
          m.pixel_count == 1890 &&
          m.first_pixel == 12 &&
          m.first_line == 5787 &&
          m.lines == 2400);
    CHECK(m.bin == 1 && m.film == FT_FILM_SLIDE && m.share_pixels == 2000);
    CHECK(m.half_frames_at_full_frame_ppi == 1 &&
          m.has_film_base &&
          m.frame_count == 2);
    CHECK_NEAR(m.film_base_density[2], 0.9929, 1e-9);
    CHECK(m.frames[1].index == 4 && m.frames[1].type == FT_FRAME_HALF);
    CHECK_NEAR(m.frames[1].along_start_mm, 60, 1e-9);
    CHECK_NEAR(m.frames[1].width_mm, 24, 1e-9);
    /* the fifth type word, through a window's share_frame line */
    {
      char text[256];
      ft_share_metadata window;
      snprintf(text, sizeof text,
               "ppi=1729\npx=666\nx=2\ny=0\nbin=1\nshare=2000\n"
               "hf_half_res=1\nshare_frame=7 user 4.000 36.000 1.600 24.400\n");
      CHECK(ft_parse_share_metadata(text, strlen(text), &window, &e) == 0);
      CHECK(window.frame_count == 1 && window.frames[0].type == FT_FRAME_USER);
    }
    /* each required key */
    {
      static const char* req[] = {
        "ppi=", "px=", "\nx=", "\ny=", "bin=", "share=", "share_frame="};
      for(i = 0; i < 7; i++) {
        strcpy(buf, txt);
        while((p = strstr(buf, req[i])) != NULL)
          p[req[i][0] == '\n' ? 1 : 0] = '#'; /* key renamed */
        CHECK(ft_parse_share_metadata(buf, strlen(buf), &m, &e) == -1);
        CHECK(strstr(e.message, "missing") || strstr(e.message, "no share"));
      }
    }
    strcpy(buf, txt);
    strcat(buf, "share_frame=5 sideways 1 2 3 4\n");
    CHECK(ft_parse_share_metadata(buf, strlen(buf), &m, &e) == -1);
    strcpy(buf, txt);
    strcat(buf, "share_frame=3 half 1.000 18.000 4.100 24.000\n");
    CHECK(ft_parse_share_metadata(buf, strlen(buf), &m, &e) == -1);
    CHECK(strstr(e.message, "listed twice") != NULL);
    strcpy(buf, txt);
    strcat(buf, "bin=5\n");
    CHECK(ft_parse_share_metadata(buf, strlen(buf), &m, &e) == -1);
    /* write: only group 2's included frames */
    memset(&j, 0, sizeof j);
    strcpy(j.holder, "24x217");
    j.share_pixels = 2000;
    j.frame_count = 3;
    for(i = 0; i < 3; i++) {
      j.frames[i].index = i + 1;
      j.frames[i].type = FT_FRAME_FULL;
      j.frames[i].is_included = i != 2;
      j.frames[i].group = i == 0 ? 1 : 2;
      j.frames[i].along_start_mm = 4 + 38.0 * i;
      j.frames[i].length_mm = 36;
      j.frames[i].across_start_mm = 4.1;
      j.frames[i].width_mm = 24;
    }
    n = (size_t)ft_format_share_metadata(buf, sizeof buf, &j, 2, NULL, 0, 2000);
    CHECK(n == strlen(buf));
    CHECK(strcmp(buf,
                 "film=negative\nholder=24x217\nshare=2000\nhf_half_res=0\n"
                 "share_frame=2 full 42.000 36.000 4.100 24.000\n") == 0);
    /* round trip through the parser with the scan's own keys */
    {
      char all[2100];
      snprintf(all, sizeof all,
               "ppi=1500\npx=1890\nx=12\ny=5787\n"
               "bin=1\n%s",
               buf);
      CHECK(ft_parse_share_metadata(all, strlen(all), &m, &e) == 0);
    }
    CHECK(m.frame_count == 1 &&
          m.frames[0].index == 2 &&
          m.frames[0].length_mm == 36);
    /* the frames listed (group 0, included or not), a user frame, slide
     * film and its base */
    {
      static const int32_t listed[] = {1, 3};
      static const char want[] =
        "film=slide\nholder=24x217\nshare=3000\nhf_half_res=1\n"
        "film_base=0.4100 0.6800 0.9900\n"
        "share_frame=1 full 4.000 36.000 4.100 24.000\n"
        "share_frame=3 user 80.000 36.000 4.100 24.000\n";
      j.film = FT_FILM_SLIDE;
      j.half_frames_at_full_frame_ppi = true;
      j.has_film_base = true;
      j.film_base_density[0] = 0.41;
      j.film_base_density[1] = 0.68;
      j.film_base_density[2] = 0.99;
      j.frames[2].type = FT_FRAME_USER;
      CHECK(ft_format_share_metadata(buf, sizeof buf, &j, 0, listed, 2, 3000) ==
            (int32_t)strlen(want));
      CHECK(strcmp(buf, want) == 0);
      /* cut short: the full length, NUL-terminated */
      CHECK(ft_format_share_metadata(buf, 10, &j, 0, listed, 2, 3000) ==
            (int32_t)strlen(want));
      CHECK(strlen(buf) == 9 && memcmp(buf, want, 9) == 0);
      CHECK(ft_format_share_metadata(NULL, 0, &j, 0, listed, 2, 3000) ==
            (int32_t)strlen(want));
    }
  }

  /* locate: a frame running past the window's lines ends at its last
   * aligned line (lines= less twice the row spacing); without lines= it
   * is not clamped along */
  {
    static const char txt[] =
      "ppi=1000\npx=1000\nx=1400\ny=394\nlines=500\nbin=2\nshare=2000\n"
      "share_frame=7 half 10.000 20.000 4.100 20.000\n";
    int64_t ro = FT_CCD_ROW_SPACING_LINES / 2, box[4];
    CHECK(ft_parse_share_metadata(txt, sizeof txt - 1, &m, &e) == 0);
    CHECK(ft_locate_share_frame(&m, 7, box, &e) == 0);
    CHECK(box[0] == 0 && box[0] + box[2] == 500 - 2 * ro);
    m.lines = 0;
    CHECK(ft_locate_share_frame(&m, 7, box, &e) == 0);
    CHECK(box[0] + box[2] == 1181 - 394 - ro);
    /* lines past the frame: its own end */
    m.lines = 2000;
    CHECK(ft_locate_share_frame(&m, 7, box, &e) == 0);
    CHECK(box[0] + box[2] == 1181 - 394 - ro);
  }
  return TEST_DONE();
}
