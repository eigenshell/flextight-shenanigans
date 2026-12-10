/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "qx_dust.h"
#include "qx_dust_gpu.h"
#include "test/ftest.h"

static void test_there_is_no_buffer_and_no_read(void) {
  CHECK(qx_dust_gpu_buffer(16, QX_DUST_GPU_STORAGE) == 0);
  uint8_t into[4] = {7, 7, 7, 7};
  CHECK(qx_dust_gpu_read(1, sizeof into, into) == -1);
  CHECK(into[0] == 7);
}

static void test_the_measured_network_never_opens_so_no_frame_is_cleaned(void) {
  FILE* file = fopen("../www/dust.bin", "rb");
  CHECK(file != NULL);
  static uint8_t dust_bin[1 << 21];
  size_t length = fread(dust_bin, 1, sizeof dust_bin, file);
  fclose(file);
  qx_dust_network network;
  ft_err error;
  CHECK(qx_dust_network_open(dust_bin, length, &network, &error) == -1);
  CHECK(strstr(error.message, "dust removal: the GPU gave no buffer") ==
        error.message);
  CHECK(network.weights_buffer == 0);
  qx_dust_network_close(&network);
}

int main(void) {
  test_there_is_no_buffer_and_no_read();
  test_the_measured_network_never_opens_so_no_frame_is_cleaned();
  return TEST_DONE();
}
