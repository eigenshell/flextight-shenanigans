/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ft_stats.h"

#include <math.h>
#include <stdint.h>

static int64_t midpoint_without_overflow(int64_t low, int64_t high) {
  return low + (high - low) / 2;
}

float ft_select_kth_float(float* values_reordered, int64_t count_at_least_1,
                          int64_t k_from_0_below_count) {
  float* values = values_reordered;
  int64_t k = k_from_0_below_count;
  int64_t low = 0;
  int64_t high = count_at_least_1 - 1;
  while(low < high) {
    float pivot = values[midpoint_without_overflow(low, high)];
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
