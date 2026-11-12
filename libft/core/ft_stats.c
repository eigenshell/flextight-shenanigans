/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ft_stats.h"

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

double ft_select_kth_double(double* values, int64_t count, int64_t k) {
  int64_t low = 0;
  int64_t high = count - 1;
  while(low < high) {
    /* the middle of low..high, as in ft_select_kth_float */
    double pivot = values[low + (high - low) / 2];
    int64_t left = low;
    int64_t right = high;
    while(left <= right) {
      while(values[left] < pivot) left++;
      while(values[right] > pivot) right--;
      if(left <= right) {
        double swap = values[left];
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

int ft_compare_doubles(const void* first, const void* second) {
  double a = *(const double*)first;
  double b = *(const double*)second;
  if(a < b) return -1;
  return a > b ? 1 : 0;
}

double ft_clamp(double value, double low, double high) {
  if(value < low) return low;
  if(value > high) return high;
  return value;
}
