/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "ftweb.h"
#include "qx_cli_dust.h"
#include "qx_cli_gpu.h"

#define THE_GPU_DID_NOT_OPEN 3
#define BYTES_PER_SAMPLE 2
#define SAMPLES_PER_PIXEL 3

typedef struct dust_case {
  int32_t columns;
  int32_t rows;
  double ppi;
  int32_t band_rows;
} dust_case;

static const dust_case PAGE_TEST_CASES[] = {{1100, 1300, 3000, 100},
                                            {65, 65, 525, 65}};
#define CASE_COUNT (sizeof PAGE_TEST_CASES / sizeof PAGE_TEST_CASES[0])

static uint8_t* samples_as_the_page_test_makes_them(const dust_case* c,
                                                    uint32_t nth) {
  size_t count = (size_t)c->columns * c->rows * SAMPLES_PER_PIXEL;
  uint8_t* bytes = malloc(count * BYTES_PER_SAMPLE);
  uint32_t x = nth + 1;
  for(size_t index = 0; bytes != NULL && index < count; index++) {
    x = x * 1664525u + 1013904223u;
    uint32_t sample = 2000 + (x >> 16) % 50000;
    bytes[BYTES_PER_SAMPLE * index] = (uint8_t)(sample & 0xff);
    bytes[BYTES_PER_SAMPLE * index + 1] = (uint8_t)(sample >> 8);
  }
  return bytes;
}

static int32_t clean_one_case(ftw* engine, const dust_case* c, uint32_t nth,
                              FILE* cleaned_file, ft_err* error) {
  uint8_t* bytes = samples_as_the_page_test_makes_them(c, nth);
  if(bytes == NULL) return ft_fail(error, "out of memory");
  qx_cli_dust dust;
  int32_t result =
    qx_cli_dust_begin(&dust, engine, c->columns, c->rows, c->ppi, error);
  size_t row_bytes = (size_t)c->columns * BYTES_PER_SAMPLE * SAMPLES_PER_PIXEL;
  for(int32_t row = 0; result == 0 && row < c->rows; row += c->band_rows) {
    int32_t count = c->rows - row < c->band_rows ? c->rows - row : c->band_rows;
    const uint8_t* cleaned = NULL;
    size_t cleaned_bytes = 0;
    result = qx_cli_dust_push(&dust, bytes + (size_t)row * row_bytes,
                              (size_t)count * row_bytes, &cleaned,
                              &cleaned_bytes, error);
    if(result == 0 &&
       cleaned_bytes > 0 &&
       fwrite(cleaned, 1, cleaned_bytes, cleaned_file) != cleaned_bytes) {
      result = ft_fail(error, "the cleaned rows were not written");
    }
  }
  if(result == 0) result = qx_cli_dust_end(&dust, error);
  qx_cli_dust_free(&dust);
  free(bytes);
  return result;
}

int main(int argc, char** argv) {
  if(argc != 1 + (int)CASE_COUNT) {
    fprintf(stderr, "usage: qx_dust_frames CLEANED_FILE_PER_CASE...\n");
    return 2;
  }
  char adapter_name[QX_CLI_GPU_ADAPTER_NAME_BYTES];
  ft_err error = {""};
  if(qx_cli_gpu_open_for_dust(adapter_name, &error) != 0) {
    fprintf(stderr, "%s\n", error.message);
    return THE_GPU_DID_NOT_OPEN;
  }
  printf("%s\n", adapter_name);
  ftw* engine = ftw_new();
  int32_t result = 0;
  for(uint32_t nth = 0; result == 0 && nth < CASE_COUNT; nth++) {
    FILE* cleaned_file = fopen(argv[1 + nth], "wb");
    if(cleaned_file == NULL) {
      result = ft_fail(&error, "%s: not writable", argv[1 + nth]);
      break;
    }
    result =
      clean_one_case(engine, &PAGE_TEST_CASES[nth], nth, cleaned_file, &error);
    if(fclose(cleaned_file) != 0 && result == 0) {
      result = ft_fail(&error, "%s: not written whole", argv[1 + nth]);
    }
  }
  ftw_free(engine);
  qx_cli_gpu_close();
  if(result != 0) fprintf(stderr, "%s\n", error.message);
  return result == 0 ? 0 : 1;
}
