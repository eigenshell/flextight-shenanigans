/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <setjmp.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
/* jpeglib.h uses FILE and size_t without including <stdio.h> itself,
 * so it has to come after the standard headers. Keep clang-format from
 * sorting it to the top. */
/* clang-format off */
#include <jpeglib.h>
/* clang-format on */

#include "ft_icc.h"
#include "ft_jpeg.h"
#include "test/ftest.h"

enum { W = 320, H = 200 };
#define COMMENT "look=hp5\ngrade=2\n"

static unsigned char rgb[W * H * 3], back[W * H * 3];

typedef struct {
  uint8_t* bytes;
  size_t length;
} collected;

static int32_t collect(void* context, const uint8_t* bytes, size_t length) {
  collected* c = context;
  c->bytes = realloc(c->bytes, c->length + length);
  CHECK(c->bytes != NULL);
  memcpy(c->bytes + c->length, bytes, length);
  c->length += length;
  return 0;
}

static int32_t encode_in_one_push(const uint8_t* pixels, uint32_t w, uint32_t h,
                                  int32_t quality, double ppi,
                                  const uint8_t* icc, size_t icc_length,
                                  const char* comment, uint8_t** jpeg,
                                  size_t* jpeg_length, ft_err* e) {
  ft_jpeg_settings set;
  ft_jpeg_stream* js;
  collected c = {NULL, 0};
  ft_init_jpeg_settings(&set);
  set.quality = quality;
  set.ppi = ppi;
  set.icc_profile = icc;
  set.icc_profile_length = icc_length;
  set.comment = comment;
  *jpeg = NULL;
  *jpeg_length = 0;
  if(ft_begin_jpeg_stream(w, h, &set, collect, &c, &js, e) != 0) return -1;
  int32_t rc =
    ft_push_jpeg_rows(js, pixels, h, e) != 0 || ft_end_jpeg_stream(js, e) != 0
      ? -1
      : 0;
  ft_free_jpeg_stream(js);
  if(rc != 0) {
    free(c.bytes);
    return -1;
  }
  *jpeg = c.bytes;
  *jpeg_length = c.length;
  return 0;
}

static void fill_ramp_left_grey_and_red_right(void) {
  int x, y;
  for(y = 0; y < H; y++)
    for(x = 0; x < W; x++) {
      unsigned char* p = rgb + (y * W + x) * 3;
      if(x < W / 2) {
        p[0] = (unsigned char)(x * 255 / (W / 2));
        p[1] = (unsigned char)(y * 255 / H);
        p[2] = 60;
      } else if(y < H / 2) {
        p[0] = p[1] = p[2] = 128;
      } else {
        p[0] = 200;
        p[1] = 30;
        p[2] = 40;
      }
    }
}

static void test_libjpeg_reads_comment_size_444_density_and_icc(void) {
  unsigned char icc[FT_ICC_MAX_BYTES];
  uint8_t* jpeg;
  size_t jpeg_length;
  ft_err e;
  size_t n = ft_build_icc_profile(FT_SPACE_DISPLAY_P3, icc, sizeof icc);
  CHECK(n > 0);
  CHECK(encode_in_one_push(rgb, W, H, FT_JPEG_EXPORT_QUALITY, 1411.2, icc, n,
                           COMMENT, &jpeg, &jpeg_length, &e) == 0);
  struct jpeg_decompress_struct d;
  struct jpeg_error_mgr em;
  unsigned char* prof = NULL;
  unsigned int plen = 0;
  d.err = jpeg_std_error(&em);
  jpeg_create_decompress(&d);
  jpeg_mem_src(&d, jpeg, (unsigned long)jpeg_length);
  jpeg_save_markers(&d, JPEG_APP0 + 2, 0xFFFF);
  jpeg_save_markers(&d, JPEG_COM, 0xFFFF);
  jpeg_read_header(&d, TRUE);
  jpeg_saved_marker_ptr m;
  int ncom = 0;
  for(m = d.marker_list; m; m = m->next)
    if(m->marker == JPEG_COM) {
      ncom++;
      CHECK(m->data_length == 17 && memcmp(m->data, COMMENT, 17) == 0);
    }
  CHECK(ncom == 1);
  CHECK(d.image_width == W && d.image_height == H);
  CHECK(d.num_components == 3 && d.jpeg_color_space == JCS_YCbCr);
  CHECK(d.comp_info[0].h_samp_factor == 1 &&
        d.comp_info[0].v_samp_factor == 1 &&
        d.comp_info[1].h_samp_factor == 1);
  CHECK(d.saw_JFIF_marker &&
        d.density_unit == 1 &&
        d.X_density == 1411 &&
        d.Y_density == 1411);
  CHECK(jpeg_read_icc_profile(&d, &prof, &plen));
  CHECK(plen == n && memcmp(prof, icc, n) == 0);
  free(prof);
  d.out_color_space = JCS_RGB;
  jpeg_start_decompress(&d);
  while(d.output_scanline < d.output_height) {
    JSAMPROW row = back + (size_t)d.output_scanline * W * 3;
    jpeg_read_scanlines(&d, &row, 1);
  }
  jpeg_finish_decompress(&d);
  jpeg_destroy_decompress(&d);
  free(jpeg);
}

static void test_flat_patches_survive_within_2_away_from_edges(void) {
  int x, y;
  for(y = 10; y < H / 2 - 10; y++)
    for(x = W / 2 + 10; x < W - 10; x++) {
      unsigned char* p = back + (y * W + x) * 3;
      CHECK(
        abs(p[0] - 128) <= 1 && abs(p[1] - 128) <= 1 && abs(p[2] - 128) <= 1);
    }
  for(y = H / 2 + 10; y < H - 10; y++)
    for(x = W / 2 + 10; x < W - 10; x++) {
      unsigned char* p = back + (y * W + x) * 3;
      CHECK(abs(p[0] - 200) <= 2 && abs(p[1] - 30) <= 2 && abs(p[2] - 40) <= 2);
    }
}

static void test_no_profile_density_or_comment_writes_no_com_marker(void) {
  uint8_t* jpeg;
  size_t jpeg_length;
  ft_err e;
  CHECK(encode_in_one_push(rgb, W, H, 75, 0, NULL, 0, NULL, &jpeg, &jpeg_length,
                           &e) == 0);
  for(size_t n = 0; n + 1 < jpeg_length; n++) {
    CHECK(!(jpeg[n] == 0xFF && jpeg[n + 1] == 0xFE));
  }
  free(jpeg);
}

static void test_quality_0_or_width_0_is_refused_with_no_jpeg(void) {
  uint8_t* jpeg;
  size_t jpeg_length;
  ft_err e;
  CHECK(encode_in_one_push(rgb, W, H, 0, 0, NULL, 0, NULL, &jpeg, &jpeg_length,
                           &e) == -1);
  CHECK(jpeg == NULL && jpeg_length == 0);
  CHECK(encode_in_one_push(rgb, 0, H, 90, 0, NULL, 0, NULL, &jpeg, &jpeg_length,
                           &e) == -1);
}

int main(void) {
  fill_ramp_left_grey_and_red_right();
  test_libjpeg_reads_comment_size_444_density_and_icc();
  test_flat_patches_survive_within_2_away_from_edges();
  test_no_profile_density_or_comment_writes_no_com_marker();
  test_quality_0_or_width_0_is_refused_with_no_jpeg();
  return TEST_DONE();
}
