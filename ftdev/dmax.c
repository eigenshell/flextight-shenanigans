/* SPDX-License-Identifier: GPL-2.0-or-later */
/* ftdev dmax <scan.raw>... [-o dmax.txt]
 *
 * Measures Dmax from each scan's calibration lines (<scan.raw>.cal and
 * .txt; the .raw itself is not read) with ft_measure_dmax, and prints
 * one line per scan: the optical scale, the dark and white lines used,
 * and per channel the dark level, the span, the read noise sigma, the
 * Dmax and the brightest raw value of the burst. A scan it cannot
 * measure prints why. -o also writes the measurements as a dmax.txt
 * (ft_dmax_text.h), the newest per scale, in the order given: a
 * scanner's file can be seeded from scans it already made. */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ft_dmax_cal.h"
#include "ft_dmax_text.h"
#include "util.h"

/* Measure one scan into measure. Returns 0, or -1 after printing why. */
static int32_t measure_scan(const char* scan, ft_dmax_measure* measure) {
  char path[1024];
  snprintf(path, sizeof path, "%s.txt", scan);
  long meta_size = 0;
  char* meta = ftdev_load(path, &meta_size);
  snprintf(path, sizeof path, "%s.cal", scan);
  long calibration_size = 0;
  uint16_t* calibration = ftdev_load(path, &calibration_size);
  int32_t result = -1;

  if(meta == NULL || calibration == NULL) {
    printf("%s: cannot read its .txt or .cal\n", scan);
    goto cleanup;
  }
  long pixels = meta_long(meta, "px", 0);
  double ppi = meta_double(meta, "ppi", 0);
  long bin = meta_long(meta, "bin", 0);
  long bytes_per_line = pixels * 6;
  if(pixels < 1 || bin < 1 || calibration_size % bytes_per_line != 0) {
    printf("%s: px=%ld bin=%ld and a .cal of %ld bytes do not fit\n", scan,
           pixels, bin, calibration_size);
    goto cleanup;
  }
  uint32_t lines = (uint32_t)(calibration_size / bytes_per_line);
  ft_err error;
  if(ft_measure_dmax(calibration, lines, (uint32_t)pixels, ppi * bin, measure,
                     &error) != 0) {
    printf("%s: %s\n", scan, error.message);
    goto cleanup;
  }

  /* the brightest raw value per channel: how near the ADC's top */
  uint32_t peak[3] = {0, 0, 0};
  for(size_t index = 0; index < (size_t)lines * pixels * 3; index++) {
    if(calibration[index] > peak[index % 3]) {
      peak[index % 3] = calibration[index];
    }
  }
  printf("%s: scale %g (%g ppi x bin %ld), %u dark + %u white of %u lines\n",
         scan, measure->scale_ppi, ppi, bin, (unsigned)measure->dark_lines,
         (unsigned)measure->white_lines, (unsigned)lines);
  static const char CHANNELS[] = "RGB";
  for(uint32_t channel = 0; channel < 3; channel++) {
    printf("  %c  dark %7.1f  span %8.1f  sigma %5.2f  Dmax %.2f  "
           "peak %5u\n",
           CHANNELS[channel], measure->dark[channel], measure->span[channel],
           measure->sigma[channel], measure->dmax[channel],
           (unsigned)peak[channel]);
  }
  result = 0;

cleanup:
  free(meta);
  free(calibration);
  return result;
}

int ftdev_dmax(int argc, char** argv) {
  const char* out_path = NULL;
  static ft_dmax_table table;
  int scan_count = 0;
  int failed_count = 0;

  for(int index = 0; index < argc; index++) {
    if(strcmp(argv[index], "-o") == 0 && index + 1 < argc) {
      out_path = argv[index + 1];
      index++;
      continue;
    }
    ft_dmax_measure measure;
    scan_count++;
    if(measure_scan(argv[index], &measure) != 0) {
      failed_count++;
      continue;
    }
    ft_put_dmax_measure(&table, &measure);
  }
  if(scan_count == 0) {
    fprintf(stderr, "usage: ftdev dmax <scan.raw>... [-o dmax.txt]\n");
    return 2;
  }
  if(out_path != NULL) {
    char text[4096];
    size_t length = ft_format_dmax_table(&table, text, sizeof text);
    FILE* file = fopen(out_path, "w");
    bool is_written = file != NULL &&
                      length < sizeof text &&
                      fwrite(text, 1, length, file) == length;
    if(file != NULL && fclose(file) != 0) is_written = false;
    if(is_written == false) {
      fprintf(stderr, "ftdev: cannot write %s\n", out_path);
      return 1;
    }
    printf("%s: %u rows\n", out_path, (unsigned)table.count);
  }
  return failed_count > 0 ? 1 : 0;
}
