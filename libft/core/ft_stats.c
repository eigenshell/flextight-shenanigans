/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ft_stats.h"

#include <math.h>
#include <stdint.h>

float ft_select_kth_float(float* values, int64_t count, int64_t k) {
  int64_t low = 0;
  int64_t high = count - 1;
  while(low < high) {
    /* the middle of low..high; written this way, low + high cannot
     * overflow */
    float pivot = values[low + (high - low) / 2];
    int64_t left = low;
    int64_t right = high;
    while(left <= right) {
      while(values[left] < pivot) left++;
      while(values[right] > pivot) right--;
      if(left <= right) {
        float swap = values[left];
        values[left] = values[right];
        values[right] = swap;
        left++;
        right--;
      }
    }
    /* keep searching only the side that holds position k */
    if(k <= right) {
      high = right;
    } else if(k >= left) {
      low = left;
    } else {
      break;
    }
  }
  return values[k];
}

double ft_clamp(double value, double low, double high) {
  if(value < low) return low;
  if(value > high) return high;
  return value;
}

double ft_encode_srgb(double value) {
  if(!(value > 0)) return 0;
  /* exact: 1.055 - 0.055 is not 1 in double */
  if(value >= 1) return 1;
  if(value <= 0.0031308) return 12.92 * value;
  return 1.055 * pow(value, 1 / 2.4) - 0.055;
}

double ft_decode_srgb(double value) {
  if(!(value > 0)) return 0;
  if(value >= 1) return 1;
  if(value <= 0.04045) return value / 12.92;
  return pow((value + 0.055) / 1.055, 2.4);
}
