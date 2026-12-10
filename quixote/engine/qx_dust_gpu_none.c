/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qx_dust_gpu.h"

uint32_t qx_dust_gpu_buffer(size_t size_bytes, uint32_t usage_bits) {
  (void)size_bytes;
  (void)usage_bits;
  return 0;
}

void qx_dust_gpu_write(uint32_t buffer, size_t offset_bytes, const void* bytes,
                       size_t length_bytes) {
  (void)buffer;
  (void)offset_bytes;
  (void)bytes;
  (void)length_bytes;
}

uint32_t qx_dust_gpu_bind(const char* pipeline_name, uint32_t uniform_buffer,
                          size_t uniform_offset_bytes,
                          size_t uniform_length_bytes,
                          const uint32_t* storage_buffers,
                          uint32_t storage_buffer_count) {
  (void)pipeline_name;
  (void)uniform_buffer;
  (void)uniform_offset_bytes;
  (void)uniform_length_bytes;
  (void)storage_buffers;
  (void)storage_buffer_count;
  return 0;
}

void qx_dust_gpu_dispatch(uint32_t bind_group, uint32_t workgroups_x,
                          uint32_t workgroups_y, uint32_t workgroups_z) {
  (void)bind_group;
  (void)workgroups_x;
  (void)workgroups_y;
  (void)workgroups_z;
}

void qx_dust_gpu_copy(uint32_t from_buffer, size_t from_offset_bytes,
                      uint32_t to_buffer, size_t to_offset_bytes,
                      size_t length_bytes) {
  (void)from_buffer;
  (void)from_offset_bytes;
  (void)to_buffer;
  (void)to_offset_bytes;
  (void)length_bytes;
}

void qx_dust_gpu_submit(void) {}

int32_t qx_dust_gpu_read(uint32_t map_read_buffer, size_t length_bytes,
                         void* into) {
  (void)map_read_buffer;
  (void)length_bytes;
  (void)into;
  return -1;
}

void qx_dust_gpu_release(uint32_t buffer_or_bind_group) {
  (void)buffer_or_bind_group;
}
