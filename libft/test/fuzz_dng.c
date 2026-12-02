/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "ft_dng.h"
#include "ft_image.h"
#include "fuzz_require.h"

#define RGB_FLOATS_PER_PIXEL 3

int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  ft_err error;
  memset(&error, 0, sizeof error);
  ft_dng_header header;
  memset(&header, 0, sizeof header);
  if(ft_parse_dng_header(data, size, size, &header, &error) != 0) {
    fuzz_require(error.message[0] != 0, "a refused DNG header says why");
  }
  memset(&error, 0, sizeof error);
  ft_image image;
  ft_init_image(&image);
  if(ft_parse_dng(data, size, &image, &error) != 0) {
    fuzz_require(error.message[0] != 0, "a refused DNG says why");
  } else {
    fuzz_require(image.width > 0 && image.height > 0 && image.pixels != NULL,
                 "a read DNG has pixels");
    volatile float last =
      image
        .pixels[(size_t)image.width * image.height * RGB_FLOATS_PER_PIXEL - 1];
    (void)last;
  }
  ft_free_image(&image);
  return 0;
}
